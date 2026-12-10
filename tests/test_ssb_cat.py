"""Rigctld CAT setup for the SSB front end, without a radio or rigctld."""

from __future__ import annotations

from types import SimpleNamespace

import numpy as np
import pytest

from halcyon import ssb


class FakeRig:
    def __init__(self):
        self.connected = False
        self.opened = False
        self.closed = False
        self.freq = 0
        self.mode = "USB"
        self.passband = 2400
        self.ptt = False
        self.calls: list[tuple] = []

    def open(self):
        self.connected = True
        self.opened = True
        self.calls.append(("open",))
        return self

    def close(self):
        self.connected = False
        self.closed = True
        self.calls.append(("close",))

    def set_freq(self, hz):
        self.freq = int(hz)
        self.calls.append(("freq", int(hz)))

    def set_mode(self, mode, passband=0):
        self.mode = str(mode).upper()
        self.passband = int(passband)
        self.calls.append(("mode", self.mode, int(passband)))

    def get_mode(self):
        self.calls.append(("get_mode",))
        return self.mode, self.passband

    def set_ptt(self, on):
        self.ptt = bool(on)


class FakeAudio:
    def __init__(self, events):
        self.events = events

    def play(self, samples, rate):
        self.events.append("play")

    def record(self, seconds, rate):
        self.events.append("record")
        return np.zeros(max(1, int(rate * seconds)), dtype=np.float32)


class FakePtt:
    def __init__(self, events):
        self.events = events

    def key(self, on):
        self.events.append(("ptt", bool(on)))

    def close(self):
        pass


class FakeCat:
    def __init__(self, events):
        self.events = events
        self.closed = False

    def apply(self):
        self.events.append("cat")

    def close(self):
        self.closed = True
        self.events.append("cat-close")


class FailingCat:
    def apply(self):
        raise ssb.SsbError("rig refused the CAT command")

    def close(self):
        pass


def _front(events, cat):
    return ssb.SsbFrontEnd(
        ssb.SsbConfig(rate=48000, lead_s=0.0, tail_s=0.0),
        audio=FakeAudio(events),
        ptt=FakePtt(events),
        cat=cat,
    )


def test_cat_sets_frequency_sideband_and_filter_before_keying():
    rig = FakeRig()
    cat = ssb.RigctldCat(
        rig, frequency_hz=14_074_000, mode="usb", filter_hz=2700
    )
    cat.apply()
    assert rig.opened
    assert rig.freq == 14_074_000
    assert (rig.mode, rig.passband) == ("USB", 2700)
    assert [call[0] for call in rig.calls] == ["open", "freq", "mode"]


def test_filter_only_keeps_the_rigs_reported_mode():
    rig = FakeRig()
    rig.mode, rig.passband = "LSB", 2400
    ssb.RigctldCat(rig, filter_hz=1800, owns_rig=False).apply()
    assert (rig.mode, rig.passband) == ("LSB", 1800)
    assert ("get_mode",) in rig.calls


def test_cat_runs_once_before_the_first_ptt_and_not_again():
    events: list = []
    cat = FakeCat(events)
    front = _front(events, cat)
    front.transmit(np.ones(1200, dtype=complex) * 0.1)
    front.transmit(np.ones(1200, dtype=complex) * 0.1)
    assert events.count("cat") == 1
    assert events.index("cat") < events.index(("ptt", True))
    assert ("ptt", False) in events


def test_a_failed_cat_setup_never_keys_the_radio():
    events: list = []
    front = _front(events, FailingCat())
    with pytest.raises(ssb.SsbError, match="rig refused"):
        front.transmit(np.ones(1200, dtype=complex) * 0.1)
    assert events == [], "neither CAT nor PTT should run after the failure"


def test_cli_cat_options_are_applied_when_the_front_end_is_built(monkeypatch):
    rig = FakeRig()
    monkeypatch.setattr(ssb, "rigctld_client", lambda address: rig)
    args = SimpleNamespace(
        rate=48000,
        offset=0.0,
        lead=0.0,
        device_in=None,
        device_out=None,
        tail=0.0,
        tx_gain=0.5,
        rx_gain=1.0,
        in_device=None,
        out_device=None,
        ptt="none",
        serial_port=None,
        ptt_line="rts",
        invert=False,
        rigctld="127.0.0.1:4532",
        freq=7_074_000,
        sideband="lsb",
        filter=2400,
    )
    front = ssb._make_front_end(args)
    try:
        assert rig.opened
        assert rig.freq == 7_074_000
        assert (rig.mode, rig.passband) == ("LSB", 2400)
    finally:
        front.close()
    assert rig.closed
