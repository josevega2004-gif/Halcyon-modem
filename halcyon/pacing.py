"""Diagnostics for transmit pacing: where a keyed burst actually spends its time.

The radio consumes 126-sample frames at its sample rate, so a keyed 384 kHz
transmission needs 3047.6 frames a second, sent eight at a time once per
2.625 ms block.  A host that misses that rate starves the radio with silence
rather than playing the IQ late, and an average rate measured afterwards cannot
say which of three things went wrong: the socket, the scheduler, or the packing.
These helpers record enough to tell them apart::

    sock = TimingSock(radio._sock)
    radio._sock = sock              # _run_tx reads self._sock per frame
    trace = RateTrace(radio)
    trace.start()
    radio.transmit(iq, 384_000)
    trace.stop()
    for line in pacing_report(sock.sample(), trace.samples,
                              wall=elapsed, rate=384_000):
        print(line)

Attribution is the point of the report:

  * time inside ``send()`` is the socket or the link;
  * blocks that start late while little time went into ``send()`` are the
    scheduler losing the thread;
  * long block spans made mostly of frame sends are packing cost.
"""

from __future__ import annotations

import threading
import time

import numpy as np

SAMPLES_PER_FRAME = 126
#: The radio's control block: one 126-sample frame at 48 kHz, whatever the rate.
BLOCK_PERIOD = SAMPLES_PER_FRAME / 48_000.0


class TimingSock:
    """Delegates to a radio socket, timing every ``send()``.

    Everything except ``send`` is forwarded untouched, so the receive thread,
    ``close()`` and the shutdown packet keep working through the wrapper.
    """

    def __init__(self, sock):
        # object.__setattr__ because __getattr__ forwards unknown names to the
        # wrapped socket, and a half-initialised wrapper must not recurse.
        object.__setattr__(self, "_sock", sock)
        object.__setattr__(self, "_lock", threading.Lock())
        object.__setattr__(self, "sends", [])

    def send(self, data):
        started = time.perf_counter()
        sent = self._sock.send(data)
        elapsed_us = (time.perf_counter() - started) * 1e6
        with self._lock:
            self.sends.append((started, elapsed_us))
        return sent

    def sample(self) -> list[tuple[float, float]]:
        """A snapshot of ``(start, microseconds)`` for every send so far."""
        with self._lock:
            return list(self.sends)

    def __getattr__(self, name):
        return getattr(self._sock, name)


class RateTrace(threading.Thread):
    """Samples ``radio.tx_frames`` on a fixed cadence for a rolling rate trace."""

    def __init__(self, radio, interval: float = 0.1):
        super().__init__(daemon=True, name="pacing-trace")
        self.radio = radio
        self.interval = interval
        self.samples: list[tuple[float, int]] = []
        self._halt = threading.Event()

    def run(self) -> None:
        while not self._halt.is_set():
            self.samples.append((time.perf_counter(), self.radio.tx_frames))
            self._halt.wait(self.interval)

    def stop(self) -> None:
        self._halt.set()
        self.join(timeout=1.0)


def _pct(values, q):
    return float(np.percentile(values, q)) if len(values) else 0.0


def pacing_report(sends, samples=(), *, wall: float, airtime: float | None = None,
                  frames: int | None = None, rate: int = 384_000,
                  per_block: int | None = None, clip_s: float | None = None,
                  block_period: float = BLOCK_PERIOD) -> list[str]:
    """Turn recorded sends into lines that say where the time went."""
    wall = max(float(wall), 1e-9)
    need = rate / SAMPLES_PER_FRAME
    per_block = per_block or max(1, int(round(rate / 48_000)))
    if frames is None:
        frames = len(sends)
    airtime = wall if airtime is None else airtime

    out = [f"pacing: {frames} frames in {wall:.3f}s -> {frames / wall:.1f}/s "
           f"(need {need:.1f}, {100 * (frames / wall / need - 1):+.1f}%); "
           f"audio {frames * SAMPLES_PER_FRAME / rate:.3f}s"
           + (f" of clip {clip_s:.3f}s" if clip_s is not None else "")
           + f"; airtime {airtime:.3f}s"]
    if not sends:
        out.append("send(): nothing was sent")
        return out

    latency = np.array([us for _, us in sends], dtype=float)
    starts_all = np.array([t for t, _ in sends], dtype=float)
    in_send = float(latency.sum()) / 1e6
    out.append(f"send(): {latency.size} calls, p50 {_pct(latency, 50):.0f}us "
               f"p95 {_pct(latency, 95):.0f}us max {latency.max():.0f}us "
               f"(budget {1e6 / need:.0f}us/frame); inside send() {in_send:.3f}s "
               f"= {100 * in_send / wall:.0f}% of wall")

    # Group sends back into the radio blocks they were paced in.  Sends inside a
    # block follow each other with no idle gap, the next block waits out what is
    # left of the period, and an idle control frame is alone in its block.  Cut
    # on that idle gap rather than every `per_block` sends, so a run that starts
    # mid-burst or ends in idle frames cannot merge blocks or invent them; the
    # cap keeps a block that overruns its period from swallowing the next one.
    #
    # The threshold is most of a period, not half of one: an idle frame leaves
    # almost the whole period empty behind it, while a host that preempts a
    # burst can leave a millisecond between two sends of the same block.
    gap_limit = block_period * 0.9
    groups, start_i = [], 0
    for i in range(1, len(starts_all)):
        idle = starts_all[i] - (starts_all[i - 1] + latency[i - 1] / 1e6)
        if idle > gap_limit or i - start_i >= per_block:
            groups.append(slice(start_i, i))
            start_i = i
    groups.append(slice(start_i, len(starts_all)))

    starts = np.array([starts_all[sl][0] for sl in groups], dtype=float)
    spans = np.array([float((starts_all[sl] + latency[sl] / 1e6).max()
                            - starts_all[sl][0]) for sl in groups])
    counts = [sl.stop - sl.start for sl in groups]
    overran = int((spans > block_period).sum())
    out.append(f"blocks: {spans.size} x up to {per_block} frames "
               f"(sizes {min(counts)}-{max(counts)}), span p50 "
               f"{1000 * _pct(spans, 50):.2f}ms p95 {1000 * _pct(spans, 95):.2f}ms "
               f"max {1000 * spans.max():.2f}ms vs {1000 * block_period:.3f}ms "
               f"period; {overran} overran")

    if starts.size > 1:
        periods = np.diff(starts)
        late = int((periods > block_period * 1.1).sum())
        out.append(f"block starts: p50 {1000 * _pct(periods, 50):.3f}ms max "
                   f"{1000 * periods.max():.3f}ms; {late} late by >10%")
        stalls = periods[periods > 0.005]
        out.append(f"stalls: {stalls.size} gaps >5ms, worst "
                   f"{1000 * (float(stalls.max()) if stalls.size else 0.0):.1f}ms, "
                   f"total lost {1000 * float(stalls.sum()):.0f}ms")

    if len(samples) > 2:
        sample_t = np.array([s[0] for s in samples], dtype=float)
        sample_f = np.array([s[1] for s in samples], dtype=float)
        dt = np.diff(sample_t)
        df = np.diff(sample_f)
        usable = dt > 1e-4
        fps = df[usable] / dt[usable]
        if fps.size:
            out.append(f"rate trace ({1000 * _pct(dt, 50):.0f}ms): min "
                       f"{fps.min():.0f}/s p50 {_pct(fps, 50):.0f}/s "
                       f"max {fps.max():.0f}/s")
            levels = " ▁▂▃▄▅▆▇█"
            out.append("trace: " + "".join(
                levels[min(8, int(8 * min(1.0, v / (need * 1.2))))] for v in fps))
    return out
