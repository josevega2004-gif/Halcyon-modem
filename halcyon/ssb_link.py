"""Selective-repeat ARQ over the SSB front end.

The simulated :class:`halcyon.link.Link` measures goodput; this module runs the
same block-level protocol over a real half-duplex audio path.  A background
thread captures continuously, decodes frames and acknowledges data; ``send``
transmits a window, waits for its ACK bitmap and retransmits only the blocks the
peer did not get.

Protocol, on the existing frame header fields:

* A data frame carries up to ``MAX_BLOCKS`` blocks and a sequence number.
* The receiver answers every data frame with an ACK carrying a bitmap of the
  blocks that decoded.  Bit ``k`` refers to the ``k``-th block in that frame.
* The sender's remaining list is its window's block indices, in order.  A
  retransmission concatenates only those blocks, so the receiver maps frame
  block ``k`` back to ``remaining[k]``.  A repeated full frame (the ACK was
  lost) maps block ``k`` to ``k`` instead.
* The receiver commits the payload only when every block of the window has
  arrived, in original order, and remembers recent sequence numbers so a
  repeated window is acknowledged without being delivered twice.
* A header-only EOT frame announces an intentional session end.  The peer
  answers EOT-ACK, so an absent EOT means the link failed rather than the far
  station hanging up cleanly.

Half-duplex rules: input is paused while the radio transmits, the TX tail is
included, and ACK and data transmissions share one lock.  There is no carrier
sense: one station sends at a time, as on any manual HF data link.

:meth:`SsbArq.end_session` performs the EOT/EOT-ACK handshake, and
:meth:`SsbArq.teardown` is the local cleanup: it stops the receive thread,
closes the capture stream, drops queued and partial windows, and closes PTT.
"""

from __future__ import annotations

import queue
import threading
import time
from collections import OrderedDict
from dataclasses import dataclass, field

import numpy as np

from .frame import (
    FT_ACK,
    FT_DATA,
    FT_EOT,
    FT_EOT_ACK,
    MAX_BLOCKS,
    MCS_SUGG_MAX,
    best_mcs,
    chunk_bits,
    header_repeat,
    is_ladder_floor,
    mcs as mcs_at,
    step_down,
    step_up,
    table_for,
)
from .modem import Modem
from .ofdm import Phy
from .ssb import SsbError, downconvert


@dataclass
class SsbLinkStats:
    """What one :meth:`SsbArq.send` did."""

    complete: bool = False
    total_bits: int = 0
    bytes_sent: int = 0
    frames: int = 0
    retransmissions: int = 0
    acks: int = 0
    mcs_used: list[int] = field(default_factory=list)
    mcs_changes: int = 0
    airtime_s: float = 0.0
    error: str = ""

    @property
    def mean_mcs(self) -> float:
        return float(np.mean(self.mcs_used)) if self.mcs_used else 0.0


@dataclass
class _Pending:
    """One receive window being reassembled."""

    total_blocks: int
    total_bits: int
    mcs: int
    blocks: dict[int, np.ndarray] = field(default_factory=dict)
    remaining: list[int] = field(default_factory=list)


class SsbArq:
    """A half-duplex ARQ session over :class:`halcyon.ssb.SsbFrontEnd`.

    ``stream`` is an injection point for tests and for callers that already own
    a capture device; in normal use :meth:`start` opens one from the front end.
    """

    def __init__(
        self,
        front,
        phy: Phy | None = None,
        mcs: int = 4,
        max_blocks: int = MAX_BLOCKS,
        ack_timeout: float = 3.0,
        max_attempts: int = 8,
        margin_db: float = 3.0,
        adaptive: bool = True,
        stream=None,
        chunk_s: float = 0.2,
        scan_s: float = 0.3,
        turnaround_s: float = 0.25,
    ):
        self.front = front
        self.modem = getattr(front, "modem", None) or Modem(phy or Phy())
        self.phy = self.modem.phy
        cfg = getattr(front, "cfg", None)
        self.rate = int(getattr(cfg, "rate", 48000))
        self.fs = int(getattr(cfg, "fs", 12000))
        self.offset_hz = float(getattr(cfg, "offset_hz", 0.0))
        self.rx_gain = float(getattr(cfg, "rx_gain", 1.0))
        self.mcs = int(np.clip(int(mcs), 0, len(table_for(self.phy)) - 1))
        self.max_blocks = max(1, min(int(max_blocks), MAX_BLOCKS))
        self.ack_timeout = max(0.05, float(ack_timeout))
        self.max_attempts = max(1, int(max_attempts))
        self.margin_db = float(margin_db)
        self.adaptive = bool(adaptive)
        self.chunk_s = max(0.02, float(chunk_s))
        self.scan_s = max(0.0, float(scan_s))
        self.turnaround_s = max(0.0, float(turnaround_s))

        self.stats = SsbLinkStats()
        self.rx_messages = 0
        self.rx_bytes = 0

        self._stream = stream
        self._own_stream = stream is None
        self._stop = threading.Event()
        self._rx_thread: threading.Thread | None = None
        self._tx_lock = threading.Lock()
        self._send_lock = threading.Lock()
        self._modem_lock = threading.Lock()
        self._txing = threading.Event()
        self._acks: queue.Queue = queue.Queue()
        self._eot_acks: queue.Queue = queue.Queue()
        self._inbox: queue.Queue = queue.Queue()
        self._pending: dict[int, _Pending] = {}
        # A lost ACK makes the sender repeat a window that was already
        # delivered.  Keep a bounded history keyed by sequence number; a
        # different payload with the same key means the 8-bit sequence wrapped
        # and is treated as a new message.
        self._delivered: OrderedDict[int, tuple[bytes, int]] = OrderedDict()
        self._delivered_limit = 64
        self.duplicates = 0
        self._seq = 0
        self._ack_air: dict[int, float] = {}
        self._min_scan = int(0.15 * self.fs)
        # Adaptive downgrade only moves to lower rungs, whose frames are
        # longer per block, so the keep budget must cover the whole ladder at
        # full windows -- the starting rung alone would truncate a slower
        # frame between its header and its payload.
        self._max_keep = max(
            int(1.0 * self.fs),
            max(
                self._frame_samples(self.max_blocks, idx)
                for idx in range(len(table_for(self.phy)))
            ),
        )
        self._closed = False

        # Session-end state.  ``peer_closed`` is only set by a received EOT;
        # ``close_reason`` distinguishes a clean local or remote end from a
        # timeout or a capture failure that looked like a lost link.
        self.peer_closed = False
        self.local_closed = False
        self.close_reason = ""
        self.eot_received = 0
        self.eot_acks_received = 0
        self.eot_acknowledged = False
        self.last_eot_seq: int | None = None
        self.link_lost = False
        # Capture-death state the sender can see.  ``stats`` belongs to
        # whichever send() is running, so a receive-thread failure reports
        # through these instead of racing the sender's stats replacement.
        self._rx_dead = threading.Event()
        self.rx_error = ""

    @property
    def current_mcs(self) -> int:
        """The rung used by the most recent burst, or the starting rung."""
        return int(self.stats.mcs_used[-1]) if self.stats.mcs_used else self.mcs

    # -- lifecycle ---------------------------------------------------------
    def start(self) -> "SsbArq":
        if self._closed:
            raise SsbError("ARQ session is closed; create a new session")
        if self.local_closed or self.peer_closed:
            raise SsbError("ARQ session has ended; create a new session")
        if self._rx_thread is not None and self._rx_thread.is_alive():
            return self
        configure = getattr(self.front, "configure_cat", None)
        if configure is not None:
            configure()
        if self._stream is None:
            self._stream = self.front.open_stream()
            self._own_stream = True
        start = getattr(self._stream, "start", None)
        if start is not None:
            start()
        self._stop.clear()
        self._rx_dead.clear()
        self.rx_error = ""
        self.link_lost = False
        self._rx_thread = threading.Thread(
            target=self._rx_loop, name="ssb-arq-rx", daemon=True
        )
        self._rx_thread.start()
        return self

    def stop(self) -> None:
        self._stop.set()
        stream = self._stream
        if stream is not None:
            close = getattr(stream, "close", None)
            if self._own_stream and close is not None:
                close()
            else:
                pause = getattr(stream, "pause", None)
                if pause is not None:
                    pause()
        thread, self._rx_thread = self._rx_thread, None
        if thread is not None:
            thread.join(timeout=2.0)
        if self._own_stream and stream is not None:
            self._stream = None

    def teardown(self) -> None:
        """Stop the receiver and discard every queued or partially built window."""
        self._closed = True
        self.local_closed = True
        if not self.close_reason:
            self.close_reason = "teardown"
        self.stop()
        stream, self._stream = self._stream, None
        if stream is not None:
            close = getattr(stream, "close", None)
            if close is not None:
                try:
                    close()
                except Exception:
                    pass
        self._acks = queue.Queue()
        self._eot_acks = queue.Queue()
        self._inbox = queue.Queue()
        self._pending.clear()
        self._delivered.clear()
        self.duplicates = 0
        self.rx_messages = 0
        self.rx_bytes = 0
        self._seq = 0
        self._ack_air.clear()
        self.stats = SsbLinkStats()
        try:
            self.front.close()
        except Exception:
            pass

    def end_session(
        self, timeout: float | None = None, attempts: int = 2
    ) -> bool:
        """Announce a clean session end and wait for the peer's EOT-ACK.

        Returns ``True`` when the peer confirmed the end.  A missing ACK is
        reported through ``close_reason == "local-timeout"`` and does not
        pretend that the far end hung up.  This method does not tear the local
        session down; :meth:`close` does that afterwards.
        """
        if self.peer_closed:
            if not self.close_reason:
                self.close_reason = "remote"
            return True
        if self._closed:
            return False
        if self.local_closed:
            return self.eot_acknowledged
        self.local_closed = True
        if not self.close_reason:
            self.close_reason = "local"
        if self._stream is None:
            return False
        if self._rx_thread is None or not self._rx_thread.is_alive():
            return False

        with self._send_lock:
            if self.peer_closed:
                self.close_reason = "remote"
                return True
            seq = self._seq
            for _ in range(max(1, int(attempts))):
                if self.peer_closed:
                    # The peer's own EOT arrived while we were shaking hands;
                    # its EOT-ACK for ours will never come, but the session
                    # ended cleanly all the same.
                    self.close_reason = "remote"
                    return True
                with self._modem_lock:
                    tx = self.modem.build_eot(seq)
                    ack_probe = self.modem.build_eot(seq, ack=True)
                if timeout is None:
                    # The EOT and its acknowledgement are both real bursts.  A
                    # narrow profile can spend seconds on their repeated
                    # headers, so use the same airtime budget as a data ACK.
                    wait = max(
                        self.ack_timeout,
                        tx.size / float(self.fs)
                        + ack_probe.size / float(self.fs)
                        + self.turnaround_s
                        + self.chunk_s
                        + 0.4,
                    )
                else:
                    wait = max(0.05, float(timeout))
                self._transmit(tx)
                ack = self._wait_eot_ack(seq, wait)
                if ack is not None:
                    self.eot_acks_received += 1
                    self.eot_acknowledged = True
                    self.close_reason = "local"
                    return True
        if self.peer_closed:
            self.close_reason = "remote"
            return True
        self.close_reason = "local-timeout"
        return False

    def close(
        self,
        *,
        graceful: bool = True,
        timeout: float | None = None,
        attempts: int = 2,
    ) -> None:
        """End the session, preferably with an EOT/EOT-ACK exchange."""
        if graceful and not self._closed:
            try:
                self.end_session(timeout=timeout, attempts=attempts)
            except Exception:
                if not self.close_reason:
                    self.close_reason = "local-error"
        self.teardown()

    def __enter__(self) -> "SsbArq":
        return self.start()

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close()

    def receive(self, timeout: float | None = None) -> bytes | None:
        """Wait for one completely reassembled payload, or return None."""
        try:
            return self._inbox.get(timeout=timeout)
        except queue.Empty:
            return None

    # -- sending -----------------------------------------------------------
    def send(self, data: bytes, mcs: int | None = None) -> SsbLinkStats:
        """Send ``data`` with selective repeat; returns the transfer's stats."""
        with self._send_lock:
            st = self.stats = SsbLinkStats()
            if self.peer_closed:
                st.error = "peer ended the session"
                return st
            if self.local_closed or self._closed:
                st.error = "session is ending"
                return st
            bits = (
                np.unpackbits(np.frombuffer(bytes(data), dtype=np.uint8))
                if data
                else np.zeros(0, dtype=np.uint8)
            )
            st.total_bits = int(bits.size)
            table = table_for(self.phy)
            idx = self.mcs if mcs is None else int(mcs)
            idx = int(np.clip(idx, 0, len(table) - 1))
            seq = self._seq
            offset = 0

            while offset < bits.size:
                cap = chunk_bits(self.phy, idx)
                if cap <= 0:  # pragma: no cover - a geometry with no payload
                    st.error = "selected rung carries no payload"
                    return st
                n = min(self.max_blocks, int(np.ceil((bits.size - offset) / cap)))
                ranges = [
                    (offset + i * cap, min(offset + (i + 1) * cap, bits.size))
                    for i in range(n)
                ]
                remaining = list(range(n))
                attempts = 0

                while remaining:
                    if self.peer_closed:
                        st.error = "peer ended the session"
                        return st
                    if attempts >= self.max_attempts:
                        # Walk the robustness ladder down: ordinary rungs by
                        # index, and from the wide floor a hand-off to the
                        # deep r8 rung appended below it.  None = at the
                        # bottom of the ladder.
                        nxt = step_down(idx, self.phy) if self.adaptive else None
                        if nxt is not None:
                            idx = nxt
                            st.mcs_changes += 1
                            attempts = 0
                            cap = chunk_bits(self.phy, idx)
                            n = min(
                                self.max_blocks,
                                int(np.ceil((bits.size - offset) / cap)),
                            )
                            ranges = [
                                (offset + i * cap, min(offset + (i + 1) * cap, bits.size))
                                for i in range(n)
                            ]
                            # The rung change re-splits the window: block
                            # lengths at the new MCS do not line up with the
                            # blocks already ACKed, so the window goes out
                            # whole again at the slower rung.
                            remaining = list(range(n))
                            continue
                        st.error = (
                            f"no ACK for window at {offset} bits after "
                            f"{self.max_attempts} attempts"
                        )
                        return st
                    attempts += 1
                    payload = np.concatenate(
                        [bits[ranges[i][0] : ranges[i][1]] for i in remaining]
                    )
                    with self._modem_lock:
                        tx, _ = self.modem.build_bits(payload, idx, seq=seq)
                    st.frames += 1
                    st.mcs_used.append(idx)
                    self._transmit(tx)
                    st.airtime_s += tx.size / float(self.fs)
                    ack = self._wait_ack(seq, self._ack_wait(tx, idx))
                    if ack is None:
                        if self._rx_dead.is_set():
                            # No point retransmitting to a radio we can no
                            # longer hear; say why instead of burning the
                            # remaining attempts on a dead capture.
                            st.error = self.rx_error or "audio capture stopped"
                            return st
                        if self.peer_closed:
                            st.error = "peer ended the session"
                            return st
                        st.retransmissions += len(remaining)
                        continue
                    st.acks += 1
                    bitmap = int(ack.ack_bitmap)
                    still = [
                        block
                        for k, block in enumerate(remaining)
                        if not (bitmap >> k) & 1
                    ]
                    st.retransmissions += len(still)
                    remaining = still

                offset += n * cap
                seq = (seq + 1) & 0xFF
                if self.adaptive and st.acks:
                    if is_ladder_floor(idx, self.phy):
                        # The deep rung is the ladder bottom and the 4-bit
                        # suggestion field cannot describe it: climb one step
                        # per window decoded first try -- never on a marginal
                        # window and never skipping on the noise-loaded
                        # estimate.  Measured, ungated climbs wasted a third
                        # of the post-handoff frames at -8 dB.
                        nxt = step_up(idx, self.phy) if attempts == 1 else None
                        if nxt is not None:
                            idx = nxt
                            st.mcs_changes += 1
                    else:
                        suggested = int(np.clip(ack.mcs_sugg, 0, len(table) - 1))
                        if suggested > idx and idx + 1 < len(table):
                            idx += 1
                            st.mcs_changes += 1

            self._seq = seq
            st.bytes_sent = len(data)
            st.complete = True
            return st

    def _wait_ack(self, seq: int, timeout: float):
        deadline = time.monotonic() + max(0.05, float(timeout))
        while True:
            left = deadline - time.monotonic()
            if left <= 0 or self._rx_dead.is_set():
                return None
            try:
                # Poll short of ``left`` so the capture-death flag ends the
                # wait immediately instead of after the full ACK timeout.
                ack = self._acks.get(timeout=min(left, 0.1))
            except queue.Empty:
                continue
            if getattr(ack, "ftype", -1) == FT_ACK and getattr(ack, "seq", -1) == seq:
                return ack

    def _wait_eot_ack(self, seq: int, timeout: float):
        deadline = time.monotonic() + max(0.05, float(timeout))
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            try:
                ack = self._eot_acks.get(timeout=left)
            except queue.Empty:
                return None
            if (
                getattr(ack, "ftype", -1) == FT_EOT_ACK
                and getattr(ack, "seq", -1) == seq
            ):
                return ack

    def _ack_wait(self, tx: np.ndarray, idx: int) -> float:
        ack_s = self._ack_airtime(idx)
        return max(
            self.ack_timeout,
            tx.size / float(self.fs) + ack_s + self.turnaround_s + self.chunk_s + 0.4,
        )

    def _ack_airtime(self, idx: int) -> float:
        got = self._ack_air.get(idx)
        if got is None:
            probe = np.zeros(1, dtype=bool)
            with self._modem_lock:
                ack = self.modem.build_ack(0, probe, 0.0, data_mcs=idx)
            got = ack.size / float(self.fs)
            self._ack_air[idx] = got
        return got

    def _frame_samples(self, blocks: int, idx: int | None = None) -> int:
        idx = self.mcs if idx is None else int(idx)
        mode = mcs_at(idx, self.phy)
        header = self.phy.header_syms * header_repeat(mode, self.phy)
        symbols = (
            self.phy.preamble_syms
            + header
            + int(blocks)
            * self.phy.syms_per_block
            * max(1, mode.rep)
            * max(1, mode.block_mult)
        )
        return int(symbols * self.phy.sym_len)

    # -- transmit / receive ------------------------------------------------
    def _transmit(self, waveform: np.ndarray) -> None:
        """One burst, with the capture stream released for its whole duration."""
        with self._tx_lock:
            self._txing.set()
            stream = self._stream
            try:
                if stream is not None:
                    pause = getattr(stream, "pause", None)
                    if pause is not None:
                        pause()
                self.front.transmit(waveform)
            finally:
                time.sleep(self.turnaround_s)
                if stream is not None:
                    clear = getattr(stream, "clear", None)
                    if clear is not None:
                        clear()
                    resume = getattr(stream, "resume", None)
                    if resume is not None:
                        resume()
                self._txing.clear()

    def _rx_loop(self) -> None:
        buffer = np.zeros(0, dtype=complex)
        last_scan = 0.0
        while not self._stop.is_set():
            stream = self._stream
            if stream is None:  # pragma: no cover - start() always sets one
                time.sleep(0.05)
                continue
            try:
                raw = stream.read(self.chunk_s, timeout=0.5)
            except TimeoutError:
                continue
            except Exception as exc:
                if not self._stop.is_set():
                    self.rx_error = f"audio capture stopped: {exc}"
                    self.link_lost = True
                    self._rx_dead.set()
                    if not self.peer_closed and not self.local_closed:
                        self.close_reason = "link-lost"
                break
            if raw is None or np.size(raw) == 0:
                continue
            if self._txing.is_set():
                clear = getattr(stream, "clear", None)
                if clear is not None:
                    clear()
                continue
            z = downconvert(
                np.asarray(raw, dtype=float) * self.rx_gain,
                rate=self.rate,
                fs=self.fs,
                offset_hz=self.offset_hz,
            )
            buffer = np.concatenate([buffer, z]) if buffer.size else z
            if buffer.size < self._min_scan:
                continue
            now = time.monotonic()
            if now - last_scan < self.scan_s:
                continue
            last_scan = now
            with self._modem_lock:
                res = self.modem.receive(buffer)
            if res.header_ok:
                end = int(res.start_sample + res.samples)
                if end > buffer.size:
                    # The header arrived before the payload did.  Acknowledging
                    # now would report blocks that were never in the capture;
                    # keep the window and decode again when the rest lands.
                    if buffer.size > self._max_keep:
                        buffer = buffer[-self._max_keep :]
                    continue
                self._on_frame(res)
                if end > 0:
                    buffer = buffer[end:]
                else:
                    buffer = np.zeros(0, dtype=complex)
            elif buffer.size > self._max_keep:
                buffer = buffer[-self._max_keep :]

    def _on_frame(self, res) -> None:
        if res.ftype == FT_ACK:
            self._acks.put(res)
            return
        if res.ftype == FT_EOT:
            self._handle_eot(res)
            return
        if res.ftype == FT_EOT_ACK:
            self._eot_acks.put(res)
            return
        if res.ftype != FT_DATA:
            return
        if self.peer_closed:
            # The far station has already ended the session; a delayed data
            # window must not create a new message after that point.
            return
        self._handle_data(res)

    def _handle_eot(self, res) -> None:
        seq = int(res.seq)
        self.eot_received += 1
        self.last_eot_seq = seq
        self.peer_closed = True
        if not self.local_closed:
            self.close_reason = "remote"
        # An EOT ends the message stream, but already delivered payloads stay
        # in the inbox for the caller to drain.
        self._pending.clear()
        with self._modem_lock:
            ack = self.modem.build_eot(
                seq, ack=True, snr_db=float(getattr(res, "snr_db", 0.0))
            )
        self._transmit(ack)

    def _handle_data(self, res) -> None:
        seq = int(res.seq)
        delivered = self._delivered.get(seq)
        if delivered is not None and int(res.blocks) < delivered[1]:
            # A stale partial retransmission after the complete window was
            # delivered.  Tell the sender it is complete and do not reassemble
            # a fragment into a second, bogus message.
            self.duplicates += 1
            self._send_ack(res, np.ones(int(res.blocks), dtype=bool))
            return
        st = self._pending.get(seq)
        if st is None or int(res.mcs) != st.mcs:
            # A new window, or a retry after the sender changed rung: block
            # lengths differ, so earlier blocks cannot be added to this one.
            st = _Pending(
                total_blocks=int(res.blocks),
                total_bits=int(res.payload_bits),
                mcs=int(res.mcs),
                remaining=list(range(int(res.blocks))),
            )
            self._pending[seq] = st
            mapping = list(range(st.total_blocks))
        elif int(res.blocks) == st.total_blocks:
            # A full frame: either the first one or a retransmission after a
            # lost ACK.  Block k is the window's block k.  A full frame's
            # payload_bits describe the whole window, so a different size on
            # the same sequence means a failed send reused it for a new
            # message; start over rather than assemble to the old length.
            if int(res.payload_bits) != st.total_bits:
                st = _Pending(
                    total_blocks=int(res.blocks),
                    total_bits=int(res.payload_bits),
                    mcs=int(res.mcs),
                    remaining=list(range(int(res.blocks))),
                )
                self._pending[seq] = st
            mapping = list(range(st.total_blocks))
        elif int(res.blocks) == len(st.remaining):
            # The sender got the previous ACK and is sending only the missing
            # blocks, concatenated in the same order the receiver reported.
            mapping = list(st.remaining)
        else:
            # An unexpected shape: start this sequence over rather than write
            # blocks into the wrong positions.
            st = _Pending(
                total_blocks=int(res.blocks),
                total_bits=int(res.payload_bits),
                mcs=int(res.mcs),
                remaining=list(range(int(res.blocks))),
            )
            self._pending[seq] = st
            mapping = list(range(st.total_blocks))

        for k, ok in enumerate(res.blocks_ok):
            if ok and k < len(mapping) and k < len(res.block_bits):
                st.blocks[mapping[k]] = np.asarray(
                    res.block_bits[k], dtype=np.uint8
                ).copy()
        st.remaining = [i for i in range(st.total_blocks) if i not in st.blocks]

        self._send_ack(res, res.blocks_ok)

        if not st.remaining:
            payload = self._assemble(st)
            del self._pending[seq]
            if payload is not None:
                delivered = self._delivered.get(seq)
                if delivered is not None and payload == delivered[0]:
                    self.duplicates += 1
                else:
                    self._remember(seq, payload, st.total_blocks)
                    self._inbox.put(payload)
                    self.rx_messages += 1
                    self.rx_bytes += len(payload)

    def _send_ack(self, res, blocks_ok: np.ndarray) -> None:
        # Suggest inside this geometry's own ladder, not the 4-bit field's
        # ceiling: a short ladder's top rung is already the best the peer
        # could use.  Cap at the field's ceiling too -- masking would alias a
        # rung the field cannot express onto a low one (17 & 0x0F == 1),
        # while capping only ever understates the top rung's suggestion.
        suggestion = int(
            np.clip(
                best_mcs(res.snr_db, self.margin_db, self.phy),
                0,
                min(MCS_SUGG_MAX, len(table_for(self.phy)) - 1),
            )
        )
        # Build under the modem lock: the sender's build_bits and the RX
        # decode share this Modem, exactly as in _handle_eot.
        with self._modem_lock:
            ack = self.modem.build_ack(
                int(res.seq),
                blocks_ok,
                float(res.snr_db),
                suggestion,
                data_mcs=int(res.mcs),
            )
        self._transmit(ack)

    def _remember(self, seq: int, payload: bytes, total_blocks: int) -> None:
        self._delivered[seq] = (payload, int(total_blocks))
        self._delivered.move_to_end(seq)
        while len(self._delivered) > self._delivered_limit:
            self._delivered.popitem(last=False)

    def _assemble(self, st: _Pending) -> bytes | None:
        cap = chunk_bits(self.phy, st.mcs)
        parts: list[np.ndarray] = []
        left = int(st.total_bits)
        for i in range(st.total_blocks):
            block = st.blocks.get(i)
            if block is None:  # pragma: no cover - remaining would not be empty
                return None
            take = min(cap, max(0, left))
            parts.append(block[:take])
            left -= take
        bits = np.concatenate(parts) if parts else np.zeros(0, dtype=np.uint8)
        return np.packbits(bits[: st.total_bits]).tobytes()
