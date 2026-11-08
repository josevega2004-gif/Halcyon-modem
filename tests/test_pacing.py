"""Transmit pacing diagnostics, checked against a fake socket.

No radio is involved: the socket's ``send()`` spins for a known delay, so the
latency figures have a ground truth to be measured against, and the report is
fed deterministic blocks so its block, stall and trace lines can be asserted
exactly.  The last cases run the real transmit thread against that socket,
which is the same path a keyed 384 kHz burst takes on the wire.
"""

from __future__ import annotations

import re
import threading
import time

import numpy as np
import pytest

from halcyon.hl2 import HermesLite
from halcyon.pacing import BLOCK_PERIOD, RateTrace, TimingSock, pacing_report

NEED_384K = 384_000 / 126  # 3047.6 frames a second


class SpinSock:
    """A socket whose send() takes a known delay, with an optional slow period."""

    def __init__(self, spin=20e-6, hiccup_every=0, hiccup=0.0):
        self.spin = spin
        self.hiccup_every = hiccup_every
        self.hiccup = hiccup
        self.sent = 0
        self.recv_calls = 0
        self.closed = False

    @staticmethod
    def _wait(seconds):
        end = time.perf_counter() + seconds
        while time.perf_counter() < end:
            pass

    def send(self, data):
        self._wait(self.spin)
        self.sent += 1
        if self.hiccup_every and self.sent % self.hiccup_every == 0:
            self._wait(self.hiccup)
        return len(data)

    def recv(self, size):
        self.recv_calls += 1
        return b""

    def close(self):
        self.closed = True


class DyingSock:
    """A socket that carries `after` keyed frames, then the link drops.

    Only MOX frames spend the budget: the TX thread sends idle control frames
    before transmit() is called, so counting those would make the test depend
    on how long the thread ran first.
    """

    def __init__(self, after=0):
        self.after = after
        self.sent = 0  # keyed frames carried

    def send(self, data):
        if data[11] & 0x01:
            if self.sent >= self.after:
                raise OSError(101, "Network is unreachable")
            self.sent += 1
        return len(data)

    def recv(self, size):
        raise OSError(101, "Network is unreachable")

    def close(self):
        pass


def synthetic_blocks(blocks=40, per_block=8, period=BLOCK_PERIOD, send_us=30.0,
                     stall_at=None, stall=0.0):
    """Sends that look like `blocks` well-paced 384 kHz blocks."""
    sends = []
    at = 0.0
    for b in range(blocks):
        if stall_at is not None and b == stall_at:
            at += stall
        for k in range(per_block):
            sends.append((at + k * send_us * 1e-6, send_us))
        at += period
    wall = (sends[-1][0] + sends[-1][1] * 1e-6) - sends[0][0]
    return sends, wall


def report_for(sends, wall, samples=()):
    return "\n".join(pacing_report(sends, samples, wall=wall, frames=len(sends),
                                   rate=384_000))


# --------------------------------------------------------------------- socket
def test_timing_sock_times_each_send_and_forwards_everything_else():
    inner = SpinSock(spin=40e-6)
    sock = TimingSock(inner)
    for _ in range(20):
        assert sock.send(b"frame") == 5
    sends = sock.sample()
    assert len(sends) == 20 and inner.sent == 20
    latency = np.array([us for _, us in sends])
    # Ground truth is the 40 us spin.  A wildly different figure means the timer
    # is measuring the wrong span, or the wrapper is not on the send path at all.
    assert 25 < float(np.median(latency)) < 80, latency
    assert np.all(np.diff([t for t, _ in sends]) >= 0), "send times must be ordered"
    sock.recv(16)
    sock.close()
    assert inner.recv_calls == 1 and inner.closed, "the wrapper must forward"


# --------------------------------------------------------------------- report
def test_a_clean_384k_run_keeps_every_block_inside_its_period():
    sends, wall = synthetic_blocks()
    text = report_for(sends, wall)
    assert "need 3047.6" in text
    assert "sizes 8-8" in text
    assert "0 overran" in text
    assert "stalls: 0 gaps >5ms" in text
    assert "trace:" not in text, "no samples were given, so no trace is drawn"


def test_idle_frames_after_a_burst_do_not_fake_blocks_or_stalls():
    """PTT is down again: one control frame per block, recorded after the burst.

    A recorder that stops after the transmit call returns still sees these.  They
    must read as solo blocks at the radio's period, not as one long block, an
    overrun, or a stall.
    """
    sends, wall = synthetic_blocks(blocks=10)
    at = sends[-1][0] + BLOCK_PERIOD
    for _ in range(6):
        sends.append((at, 30.0))
        at += BLOCK_PERIOD
    text = report_for(sends, wall)
    assert "sizes 1-8" in text, text
    assert "0 overran" in text, text
    assert "stalls: 0 gaps >5ms" in text, text


def test_a_stall_is_reported_with_its_length_and_costs_rate():
    sends, wall = synthetic_blocks(blocks=20, stall_at=10, stall=0.012)
    text = report_for(sends, wall)
    assert "stalls: 1 gaps >5ms" in text
    # The stall lands in the period *between* block starts: 12 ms of stall
    # plus the 2.625 ms the block would have taken anyway.
    assert "worst 14.6ms" in text
    assert "1 late by >10%" in text
    rate_line = [x for x in text.splitlines() if x.startswith("pacing:")][0]
    assert "-" in rate_line.split("(", 1)[1].split(",")[1], rate_line


def test_a_slow_socket_is_attributed_to_send_time():
    sends, wall = synthetic_blocks(blocks=10, send_us=2000.0)
    text = report_for(sends, wall)
    assert "10 overran" in text, "a 14 ms block cannot fit a 2.625 ms period"
    send_line = [x for x in text.splitlines() if x.startswith("send():")][0]
    share = int(send_line.rsplit("= ", 1)[1].split("%")[0])
    assert share >= 60, f"{share}% of the wall inside send(); expected most of it"


def test_the_rate_trace_renders_one_mark_per_sample():
    sends, wall = synthetic_blocks(blocks=10)
    samples = [(i * 0.05, int(i * 0.05 * NEED_384K)) for i in range(20)]
    text = report_for(sends, wall, samples=samples)
    trace_line = [x for x in text.splitlines() if x.startswith("trace:")][0]
    assert len(trace_line.split("trace: ", 1)[1]) == len(samples) - 1
    assert "rate trace (50ms)" in text
    p50 = float(text.split("p50 ")[-1].split("/s")[0])
    assert 2900 < p50 < 3150, f"a steady {NEED_384K:.0f}/s trace reported {p50:.0f}/s"


def test_rate_trace_follows_the_frame_counter():
    class Stub:
        tx_frames = 0

    stub = Stub()
    trace = RateTrace(stub, interval=0.02)
    trace.start()
    try:
        time.sleep(0.06)
        stub.tx_frames = 100
        time.sleep(0.06)
        stub.tx_frames = 250
        time.sleep(0.06)   # let the sampler see it
    finally:
        trace.stop()
    assert len(trace.samples) >= 4
    assert trace.samples[-1][1] == 250
    assert trace.samples[-1][0] > trace.samples[0][0]


# ----------------------------------------------------------------- end to end
def test_a_keyed_384k_run_emits_whole_eight_frame_blocks():
    radio = HermesLite("127.0.0.1", rate=384_000)
    radio._sock = TimingSock(SpinSock(spin=15e-6))
    radio._stop.clear()
    thread = threading.Thread(target=radio._run_tx, name="pacing-under-test",
                              daemon=True)
    thread.start()
    try:
        time.sleep(0.2)
        with radio._lock:
            radio._tx_iq = np.ones(384_000, dtype=np.complex64)
            radio._tx_pos = 0
            radio._mox = True
        first = len(radio._sock.sample())
        time.sleep(0.35)
        sends = radio._sock.sample()[first:]
        counted = radio.tx_frames
    finally:
        radio._mox = False
        radio._stop.set()
        thread.join(timeout=2.0)

    assert sends, "the transmit thread sent nothing"
    assert counted >= len(sends), "tx_frames must account for every timed send"

    # Start on a block boundary and drop a trailing partial block, so every
    # block counted below is a real one.
    gap = np.diff([t for t, _ in sends])
    first_boundary = next((i + 1 for i, g in enumerate(gap) if g > 0.001), 0)
    sends = sends[first_boundary:]
    sends = sends[: len(sends) - len(sends) % 8]
    assert len(sends) >= 16, f"only {len(sends)} sends in the window"

    wall = (sends[-1][0] + sends[-1][1] * 1e-6) - sends[0][0]
    text = "\n".join(pacing_report(sends, (), wall=wall, frames=len(sends),
                                   rate=384_000))
    fps = float(text.split("-> ")[1].split("/s")[0])
    assert 0.7 * NEED_384K < fps < 1.3 * NEED_384K, f"{fps:.0f}/s: {text}"
    assert "inside send()" in text

    # The burst loop sends eight frames per block, and the report must see that
    # structure: no block can be larger than that, and a host that preempts the
    # thread mid-burst may split one but cannot multiply them.  A regression to
    # one frame per block would report eight times this many blocks.
    assert "up to 8 frames" in text, text
    blocks = int(re.search(r"blocks: (\d+) x up to 8 frames", text).group(1))
    whole = len(sends) / 8
    assert 0.95 * whole <= blocks <= 1.3 * whole, (
        f"{blocks} blocks for {len(sends)} sends: {text}")


def _transmit_on(sock, samples=9600, rate=48_000, timeout=20.0):
    """One transmit() against `sock`, with the TX thread started and stopped."""
    radio = HermesLite("127.0.0.1", rate=rate)
    radio._sock = sock
    radio._stop.clear()
    threading.Thread(target=radio._run_tx, daemon=True).start()
    try:
        return radio, radio.transmit(np.ones(samples, dtype=np.complex64),
                                     rate, timeout=timeout)
    finally:
        radio._stop.set()
        radio.close()


def test_a_socket_that_is_already_gone_reports_no_airtime():
    """The clip's samples were consumed, but nothing reached the radio."""
    sock = DyingSock(after=0)
    radio, air = _transmit_on(sock, samples=48_000)
    assert sock.sent == 0
    assert air == 0.0, f"a second of audio reported as sent on a dead link: {air}"
    assert "unreachable" in radio.last_error


def test_a_socket_that_dies_mid_burst_reports_only_what_went_out():
    sock = DyingSock(after=24)
    radio, air = _transmit_on(sock, samples=48_000)
    assert sock.sent == 24
    # 24 frames of 126 samples at 48 kHz, not the whole second of audio.
    assert air == pytest.approx(24 * 126 / 48_000, abs=0.004), air
    assert radio.last_error


def test_a_healthy_socket_still_reports_the_whole_clip():
    sock = SpinSock(spin=20e-6)
    radio, air = _transmit_on(sock, samples=9600)  # 0.2 s at 48 kHz
    assert air == pytest.approx(0.2, abs=0.006), air
    assert radio.last_error == ""
