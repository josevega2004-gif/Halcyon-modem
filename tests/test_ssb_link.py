"""Selective-repeat ARQ over the SSB front end, without a sound card."""

from __future__ import annotations

import time

import numpy as np
import pytest

from halcyon import ssb
from halcyon.frame import FT_EOT, FT_EOT_ACK, chunk_bits
from halcyon.modem import Modem
from halcyon.ofdm import Phy
from halcyon.ssb_link import SsbArq


class FakeAudio:
    def __init__(self):
        self.played = []

    def play(self, samples, rate):
        self.played.append((np.asarray(samples, dtype=np.float32).copy(), int(rate)))

    def record(self, seconds, rate):
        return np.zeros(max(1, int(seconds * rate)), dtype=np.float32)


class FakeFront(ssb.SsbFrontEnd):
    def __init__(self, phy: Phy):
        self.audio = FakeAudio()
        super().__init__(
            ssb.SsbConfig(rate=48000),
            audio=self.audio,
            ptt=ssb.NullPtt(),
            modem=Modem(phy),
        )


class FakeStream:
    """A preloaded capture: each read returns the next chunk, then times out."""

    def __init__(self, chunks=()):
        self.chunks = list(chunks)
        self.pos = 0
        self.paused = False
        self.closed = False

    def start(self):
        pass

    def read(self, seconds, timeout=None):
        if self.paused or self.pos >= len(self.chunks):
            time.sleep(0.002)
            raise TimeoutError
        chunk = self.chunks[self.pos]
        self.pos += 1
        return chunk

    def pause(self):
        self.paused = True

    def resume(self):
        self.paused = False

    def clear(self):
        # Drop audio already captured but not yet read; keep the future.
        self.chunks = self.chunks[self.pos :]
        self.pos = 0

    def close(self):
        self.closed = True


class SimArq(SsbArq):
    """A sender whose peer decodes each burst and answers with a planned ACK.

    ``plan`` is one entry per transmission: a boolean mask, or ``None`` to drop
    the ACK (the lost-ACK case).  This exercises the sender's selective-repeat
    mapping without audio or threads.
    """

    def __init__(self, front, plan, **kw):
        super().__init__(front, stream=FakeStream(), turnaround_s=0.0, **kw)
        self.peer = Modem(front.modem.phy)
        self.plan = list(plan)
        self.sent = []

    def _ack_wait(self, tx, idx):
        return 0.05

    def _transmit(self, waveform):
        self.sent.append(np.asarray(waveform).copy())
        res = self.peer.receive(waveform)
        mask = self.plan.pop(0) if self.plan else np.ones(res.blocks, dtype=bool)
        if mask is None:
            return
        mask = np.asarray(mask, dtype=bool)
        if mask.size != res.blocks:
            mask = np.ones(res.blocks, dtype=bool)
        ack = self.peer.build_ack(res.seq, mask, res.snr_db, data_mcs=res.mcs)
        self._acks.put(self.peer.receive(ack))


class HandshakeArq(SsbArq):
    """A sender whose simulated peer answers EOT with EOT-ACK."""

    def __init__(self, front, answer=True, answers=None, **kw):
        super().__init__(front, stream=FakeStream(), turnaround_s=0.0, **kw)
        self.peer = Modem(front.modem.phy)
        self.sent = []
        self.answer = answer
        self.answers = list(answers) if answers is not None else None

    def _transmit(self, waveform):
        self.sent.append(np.asarray(waveform).copy())
        res = self.peer.receive(waveform)
        answer = self.answer
        if self.answers is not None:
            answer = self.answers.pop(0) if self.answers else False
        if answer and res.ftype == FT_EOT:
            ack = self.peer.build_eot(res.seq, ack=True)
            self._eot_acks.put(self.peer.receive(ack))


def _ack_from(front: FakeFront, phy: Phy):
    audio, rate = front.audio.played[-1]
    baseband = ssb.downconvert(audio, rate=rate, fs=phy.fs)
    return Modem(phy).receive(baseband)


# ------------------------------------------------------------------ sender
def test_send_retransmits_only_missing_blocks():
    phy = Phy()
    front = FakeFront(phy)
    data = bytes(range(80))  # two blocks at MCS 4
    arq = SimArq(
        front,
        plan=[np.array([True, False]), np.array([True])],
        adaptive=False,
        max_blocks=2,
    )
    stats = arq.send(data)
    assert stats.complete
    assert len(arq.sent) == 2
    assert stats.retransmissions == 1
    first = arq.peer.receive(arq.sent[0])
    second = arq.peer.receive(arq.sent[1])
    assert first.blocks == 2
    assert second.blocks == 1, "only the missing block goes again"
    assert second.payload_bits == len(data) * 8 - chunk_bits(phy, 4)


def test_lost_ack_resends_the_whole_window():
    phy = Phy()
    front = FakeFront(phy)
    arq = SimArq(
        front,
        plan=[None, np.ones(2, dtype=bool)],
        adaptive=False,
        max_blocks=2,
    )
    stats = arq.send(bytes(range(80)))
    assert stats.complete
    assert len(arq.sent) == 2
    assert arq.peer.receive(arq.sent[1]).blocks == 2


def test_send_reports_failure_when_no_ack_ever_arrives():
    phy = Phy()
    front = FakeFront(phy)
    arq = SimArq(
        front,
        plan=[None, None, None],
        adaptive=False,
        max_attempts=2,
        max_blocks=2,
    )
    stats = arq.send(bytes(range(80)))
    assert not stats.complete
    assert "no ACK" in stats.error
    assert len(arq.sent) == 2


# ---------------------------------------------------------------- receiver
def test_rx_result_samples_measures_the_frame_from_its_start():
    phy = Phy()
    modem = Modem(phy)
    data = bytes(range(40))
    tx, _ = modem.build(data, 4)
    pad = 311
    res = modem.receive(np.concatenate([np.zeros(pad, dtype=complex), tx]))
    assert res.header_ok
    assert res.start_sample > 0
    # samples is a length, so start + samples is the end of the burst.  An
    # absolute end stored here would double-count the acquisition offset and
    # make the continuous receiver discard the following frame.
    assert abs(res.start_sample + res.samples - (pad + tx.size)) <= 2
    assert abs(res.samples - tx.size) <= 2
    assert res.payload == data


def test_receiver_acks_a_full_frame_and_delivers_it():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    data = bytes(range(80))
    tx, _ = Modem(phy).build(data, 4)
    res = Modem(phy).receive(tx)
    arq._handle_data(res)
    assert arq.receive(timeout=0.1) == data
    ack = _ack_from(front, phy)
    assert ack.ftype == 1
    assert ack.seq == res.seq
    assert ack.ack_bitmap == 0b11


def test_receiver_maps_a_selective_retransmission_back_to_its_block():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    data = bytes(range(80))
    tx, _ = Modem(phy).build(data, 4)
    res = Modem(phy).receive(tx)
    # First look: block 0 decoded, block 1 did not.
    res.blocks_ok[1] = False
    res.block_bits[1] = np.zeros(0, dtype=np.uint8)
    arq._handle_data(res)
    assert arq.receive(timeout=0.01) is None
    ack = _ack_from(front, phy)
    assert ack.ack_bitmap == 0b01

    # The sender retransmits only block 1, in the order the ACK implied.
    cap = chunk_bits(phy, 4)
    bits = np.unpackbits(np.frombuffer(data, dtype=np.uint8))
    missing = bits[cap : 2 * cap]
    tx2, _ = Modem(phy).build_bits(missing, 4, seq=res.seq)
    res2 = Modem(phy).receive(tx2)
    assert res2.blocks == 1
    arq._handle_data(res2)
    assert arq.receive(timeout=0.1) == data


# ------------------------------------------------------------- receive thread
def test_receive_thread_decodes_and_acks_a_frame():
    phy = Phy()
    front = FakeFront(phy)
    data = bytes(range(60))
    tx, _ = Modem(phy).build(data, 4)
    audio = ssb.upconvert(tx, rate=48000, fs=phy.fs)
    # One read, so the thread sees the whole burst regardless of scheduling;
    # chunk-boundary accumulation is exercised by the SsbArq receive path
    # itself and by the direct reassembly tests above.
    arq = SsbArq(
        front,
        stream=FakeStream([audio]),
        chunk_s=0.05,
        scan_s=0.0,
        turnaround_s=0.0,
    )
    arq.start()
    try:
        assert arq.receive(timeout=5.0) == data
    finally:
        arq.stop()
    ack = _ack_from(front, phy)
    assert ack.ftype == 1
    assert ack.ack_bitmap == 0b11


def test_a_repeated_window_is_acked_but_delivered_only_once():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    data = bytes(range(80))
    tx, _ = Modem(phy).build(data, 4)
    res = Modem(phy).receive(tx)
    arq._handle_data(res)
    assert arq.receive(timeout=0.1) == data

    arq._handle_data(res)  # the sender missed the ACK and repeated the frame
    assert arq.receive(timeout=0.01) is None
    assert arq.rx_messages == 1
    assert arq.duplicates == 1
    assert _ack_from(front, phy).ack_bitmap == 0b11


def test_same_sequence_with_a_new_payload_is_not_suppressed():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    first = bytes(range(80))
    second = bytes(range(80, 160))
    tx1, _ = Modem(phy).build(first, 4)
    res1 = Modem(phy).receive(tx1)
    arq._handle_data(res1)
    assert arq.receive(timeout=0.1) == first

    tx2, _ = Modem(phy).build(second, 4, seq=res1.seq)
    arq._handle_data(Modem(phy).receive(tx2))
    assert arq.receive(timeout=0.1) == second
    assert arq.duplicates == 0
    assert arq.rx_messages == 2


def test_a_stale_partial_after_delivery_is_acknowledged_not_reassembled():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    data = bytes(range(80))
    tx, _ = Modem(phy).build(data, 4)
    res = Modem(phy).receive(tx)
    arq._handle_data(res)
    assert arq.receive(timeout=0.1) == data

    cap = chunk_bits(phy, 4)
    bits = np.unpackbits(np.frombuffer(data, dtype=np.uint8))
    tx2, _ = Modem(phy).build_bits(bits[cap : 2 * cap], 4, seq=res.seq)
    stale = Modem(phy).receive(tx2)
    assert stale.blocks == 1
    arq._handle_data(stale)
    assert arq.receive(timeout=0.01) is None
    assert arq.duplicates == 1
    assert _ack_from(front, phy).ack_bitmap == 0b1


def test_receiver_acknowledges_eot_and_marks_a_remote_end():
    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    eot = Modem(phy).receive(Modem(phy).build_eot(seq=9))
    assert eot.header_ok
    assert eot.ftype == FT_EOT
    arq._on_frame(eot)

    assert arq.peer_closed
    assert arq.close_reason == "remote"
    assert arq.eot_received == 1
    ack = _ack_from(front, phy)
    assert ack.ftype == FT_EOT_ACK
    assert ack.seq == 9

    # Data arriving after an intentional end must not create a new message.
    tx, _ = Modem(phy).build(bytes(range(20)), 4)
    arq._on_frame(Modem(phy).receive(tx))
    assert arq.receive(timeout=0.01) is None


def test_end_session_returns_true_only_after_eot_ack():
    phy = Phy()
    front = FakeFront(phy)
    arq = HandshakeArq(front)
    arq.start()
    try:
        assert arq.end_session(timeout=0.1, attempts=1)
        assert arq.eot_acknowledged
        assert arq.eot_acks_received == 1
        assert arq.local_closed
        assert not arq.peer_closed
        assert arq.close_reason == "local"
    finally:
        arq.teardown()


def test_end_session_retries_when_the_eot_ack_is_lost():
    phy = Phy()
    front = FakeFront(phy)
    arq = HandshakeArq(front, answers=[False, True])
    arq.start()
    try:
        assert arq.end_session(timeout=0.05, attempts=2)
        assert len(arq.sent) == 2
        assert arq.eot_acks_received == 1
        assert arq.close_reason == "local"
    finally:
        arq.teardown()


def test_end_session_timeout_is_not_reported_as_a_remote_end():
    phy = Phy()
    front = FakeFront(phy)
    arq = HandshakeArq(front, answer=False)
    arq.start()
    try:
        assert not arq.end_session(timeout=0.01, attempts=1)
        assert not arq.eot_acknowledged
        assert not arq.peer_closed
        assert arq.close_reason == "local-timeout"
    finally:
        arq.teardown()


def test_close_does_the_eot_handshake_before_teardown():
    phy = Phy()
    front = FakeFront(phy)
    arq = HandshakeArq(front)
    arq.start()
    stream = arq._stream
    arq.close(timeout=0.1, attempts=1)
    assert arq.eot_acknowledged
    assert arq.close_reason == "local"
    assert arq._closed
    assert arq._rx_thread is None
    assert stream.closed


def test_capture_failure_sets_link_lost_and_not_peer_closed():
    class BrokenStream(FakeStream):
        def read(self, seconds, timeout=None):
            raise OSError("capture device disappeared")

    phy = Phy()
    front = FakeFront(phy)
    arq = SsbArq(front, stream=BrokenStream(), turnaround_s=0.0)
    arq.start()
    try:
        deadline = time.time() + 1.0
        while not arq.link_lost and time.time() < deadline:
            time.sleep(0.005)
        assert arq.link_lost
        assert not arq.peer_closed
        assert arq.close_reason == "link-lost"
    finally:
        arq.teardown()


def test_teardown_drains_state_and_closes_the_capture_stream():
    phy = Phy()
    front = FakeFront(phy)
    stream = FakeStream()
    arq = SsbArq(front, stream=stream, turnaround_s=0.0)
    arq.start()
    arq._pending[0] = object()
    arq._inbox.put(b"queued")
    arq.duplicates = 3
    arq.teardown()

    assert arq.receive(timeout=0.01) is None
    assert arq._pending == {}
    assert arq.duplicates == 0
    assert arq._rx_thread is None
    assert stream.closed
    with pytest.raises(ssb.SsbError, match="closed"):
        arq.start()
    arq.teardown()  # idempotent


def test_dead_capture_fails_the_send_instead_of_burning_attempts():
    """A yanked sound card must stop the sender at once with its real cause,
    not a final "no ACK" after every attempt on a radio it cannot hear."""
    phy = Phy()
    front = FakeFront(phy)
    arq = SimArq(
        front,
        plan=[None, None, None],
        adaptive=False,
        max_attempts=3,
        max_blocks=2,
    )
    arq.rx_error = "audio capture stopped: boom"
    arq._rx_dead.set()
    started = time.monotonic()
    stats = arq.send(bytes(range(80)))
    assert not stats.complete
    assert "capture stopped" in stats.error
    assert len(arq.sent) == 1, "no retransmission after the capture died"
    assert time.monotonic() - started < 1.0


def test_reused_sequence_with_a_new_window_size_starts_fresh():
    """A failed send does not advance the sequence, so a retry can meet a
    stale pending window with the same sequence, MCS and block count but a
    different payload size.  The new frame's size must win, not the old
    window's."""
    phy = Phy()
    front = FakeFront(phy)
    front.cfg.lead_s = front.cfg.tail_s = 0.0
    arq = SsbArq(front, stream=FakeStream(), turnaround_s=0.0)
    peer = Modem(phy)
    block_bytes = chunk_bits(phy, 4) // 8
    a = bytes(range(2 * block_bytes))
    b = bytes((i * 7) % 256 for i in range(block_bytes + 1))

    tx_a, blocks_a = peer.build(a, 4, seq=5)
    assert blocks_a == 2
    res_a = peer.receive(tx_a)
    res_a.blocks_ok = np.array([True, False])
    arq._handle_data(res_a)
    assert arq.receive(timeout=0.05) is None, "a partial window is not a message"

    tx_b, blocks_b = peer.build(b, 4, seq=5)
    assert blocks_b == 2
    res_b = peer.receive(tx_b)
    arq._handle_data(res_b)
    assert arq.receive(timeout=0.2) == b
