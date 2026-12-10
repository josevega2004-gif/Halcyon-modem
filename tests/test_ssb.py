"""The SSB front end: audio conversion, keying order, PTT backends and CLI."""

from __future__ import annotations

import numpy as np
import pytest

from halcyon import ssb
from halcyon.modem import Modem
from halcyon.ofdm import COMPACT, Phy


# --------------------------------------------------------------------- geometry
def test_geometry_names_map_to_phys():
    assert ssb.geometry_phy("wide").profile == "wide"
    assert ssb.geometry_phy("compact").profile == "compact"
    narrow = ssb.geometry_phy("narrow")
    assert narrow.profile == "wide", "narrow shares the wide ladder"
    assert narrow.n_data == 83


def test_geometry_span_is_the_audio_band():
    phy = ssb.geometry_phy("wide")
    lo, hi = ssb.geometry_span(phy)
    assert 200 < lo < 300
    assert 2900 < hi < 3100
    lo2, hi2 = ssb.geometry_span(phy, 500.0)
    assert abs((hi2 - hi) - 500.0) < 1e-9


# ------------------------------------------------------------------------- DSP
def _tone(freq, seconds=0.5, fs=ssb.FS):
    t = np.arange(int(fs * seconds)) / fs
    return np.exp(2j * np.pi * freq * t)


def _peak_hz(audio, rate):
    spec = np.abs(np.fft.rfft(audio))
    freqs = np.fft.rfftfreq(audio.size, 1.0 / rate)
    return float(freqs[int(np.argmax(spec))])


def test_upconvert_places_a_tone_at_baseband():
    audio = ssb.upconvert(_tone(1000.0), rate=48000)
    assert abs(_peak_hz(audio, 48000) - 1000.0) < 5.0


def test_offset_moves_the_audio_band():
    audio = ssb.upconvert(_tone(1000.0), rate=48000, offset_hz=500.0)
    assert abs(_peak_hz(audio, 48000) - 1500.0) < 5.0


def test_downconvert_recovers_a_baseband_tone():
    rate = 48000
    t = np.arange(rate) / rate
    audio = np.cos(2 * np.pi * 1500.0 * t)
    z = ssb.downconvert(audio, rate=rate, fs=12000, offset_hz=500.0)
    spec = np.abs(np.fft.fft(z))
    freqs = np.fft.fftfreq(z.size, 1.0 / 12000)
    assert abs(float(freqs[int(np.argmax(spec))]) - 1000.0) < 5.0


def test_downconvert_tolerates_an_empty_capture():
    assert ssb.downconvert(np.zeros(0), rate=48000).size == 0


# --------------------------------------------------------------- frame roundtrip
def test_ssb_roundtrip_decodes_a_wide_frame():
    phy = Phy()
    modem = Modem(phy)
    data = b"ssb front end"
    tx, _ = modem.build(data, 4)
    audio = ssb.upconvert(tx, rate=48000, fs=phy.fs)
    rx = ssb.downconvert(audio, rate=48000, fs=phy.fs)
    res = modem.receive(rx)
    assert res.header_ok
    assert res.payload == data, (res.blocks_ok, res.snr_db)


def test_ssb_roundtrip_decodes_a_compact_frame():
    phy = Phy(**COMPACT)
    modem = Modem(phy)
    data = b"hi"
    tx, _ = modem.build(data, 2)
    audio = ssb.upconvert(tx, rate=48000, fs=phy.fs)
    rx = ssb.downconvert(audio, rate=48000, fs=phy.fs)
    res = modem.receive(rx)
    assert res.header_ok and res.payload == data


def test_selftest_reports_a_clean_roundtrip():
    res, sent = ssb.selftest(geometry="narrow", mcs=4)
    assert res.header_ok and res.payload == sent and np.all(res.blocks_ok)


# ------------------------------------------------------------------ keying order
class FakeAudio:
    def __init__(self, events):
        self.events = events

    def play(self, samples, rate):
        self.events.append(("play", float(np.max(np.abs(samples))), rate))

    def record(self, seconds, rate):
        self.events.append(("record", seconds, rate))
        return np.zeros(max(1, int(rate * seconds)), dtype=np.float32)


class FakePtt:
    def __init__(self, events, fail=False):
        self.events = events
        self.fail = fail

    def key(self, on):
        self.events.append(("ptt", bool(on)))
        if self.fail and on:
            raise ssb.SsbError("key failed")

    def close(self):
        pass


def _front(events, fail=False):
    cfg = ssb.SsbConfig(rate=48000, lead_s=0.2, tail_s=0.1, tx_gain=0.5)
    ptt = FakePtt(events, fail=fail)
    return ssb.SsbFrontEnd(cfg, audio=FakeAudio(events), ptt=ptt)


def test_front_end_keys_before_play_and_unkeys_after(monkeypatch):
    events = []
    slept = []
    monkeypatch.setattr(ssb.time, "sleep", lambda s: slept.append(s))
    front = _front(events)
    airtime = front.transmit(np.ones(1200, dtype=complex) * 0.1)
    assert [e[0] for e in events] == ["ptt", "play", "ptt"]
    assert events[0] == ("ptt", True)
    assert events[2] == ("ptt", False)
    assert slept == [0.2, 0.1]
    assert airtime > 0.0


def test_transmit_unkeys_if_playback_fails():
    class Boom(FakeAudio):
        def play(self, samples, rate):
            raise ssb.SsbError("device gone")

    events = []
    front = ssb.SsbFrontEnd(
        ssb.SsbConfig(rate=48000),
        audio=Boom(events),
        ptt=FakePtt(events),
    )
    with pytest.raises(ssb.SsbError):
        front.transmit(np.ones(1200, dtype=complex) * 0.1)
    assert events[-1] == ("ptt", False)


def test_transmit_never_keys_when_conversion_fails(monkeypatch):
    events = []
    front = ssb.SsbFrontEnd(ssb.SsbConfig(rate=48000), audio=FakeAudio(events),
                            ptt=FakePtt(events))

    def boom(_waveform):
        raise ssb.SsbError("conversion failed")

    monkeypatch.setattr(front, "audio_for", boom)
    with pytest.raises(ssb.SsbError):
        front.transmit(np.zeros(10, dtype=complex))
    assert events == [], "PTT must not move if the burst cannot be converted"


def test_audio_for_normalises_to_tx_gain():
    events = []
    front = ssb.SsbFrontEnd(
        ssb.SsbConfig(rate=48000, tx_gain=0.5),
        audio=FakeAudio(events),
        ptt=FakePtt(events),
    )
    audio = front.audio_for(np.ones(1000, dtype=complex) * 3.0)
    assert np.max(np.abs(audio)) <= 0.5 + 1e-6


def test_capture_returns_complex_baseband():
    events = []
    front = ssb.SsbFrontEnd(ssb.SsbConfig(rate=48000), audio=FakeAudio(events),
                            ptt=FakePtt(events))
    z = front.capture(0.1)
    assert z.dtype == complex
    assert z.size == pytest.approx(1200, abs=2)


# ----------------------------------------------------------------------- PTT
class FakeSerial:
    def __init__(self):
        self.rts = None
        self.dtr = None
        self.closed = False

    def close(self):
        self.closed = True


def test_serial_ptt_uses_the_requested_line():
    ser = FakeSerial()
    ptt = ssb.SerialPtt("/dev/null", line="both", ser=ser)
    assert ser.rts is False and ser.dtr is False  # idle: line deasserted
    ptt.key(True)
    assert ser.rts is True and ser.dtr is True
    ptt.close()
    assert ser.closed and ser.rts is False


def test_serial_ptt_can_invert_the_level():
    ser = FakeSerial()
    ptt = ssb.SerialPtt("/dev/null", line="rts", invert=True, ser=ser)
    ptt.key(True)
    assert ser.rts is False  # active-low keying
    ptt.key(False)
    assert ser.rts is True


def test_ptt_factory_requires_a_serial_port():
    with pytest.raises(ssb.SsbError):
        ssb.make_ptt("serial")


def test_ptt_factory_builds_none_and_vox():
    assert isinstance(ssb.make_ptt("none"), ssb.NullPtt)
    assert isinstance(ssb.make_ptt("vox"), ssb.VoxPtt)


class FakeRig:
    def __init__(self):
        self.connected = True
        self.ptt = None
        self.closed = False
        self.opened = False

    def open(self):
        self.opened = True
        self.connected = True

    def set_ptt(self, on):
        self.ptt = bool(on)

    def close(self):
        self.closed = True


def test_rigctld_ptt_keys_and_unkeys():
    rig = FakeRig()
    ptt = ssb.RigctldPtt(rig=rig)
    ptt.key(True)
    assert rig.ptt is True
    ptt.close()
    assert rig.ptt is False and rig.closed


def test_rigctld_ptt_opens_a_closed_session():
    rig = FakeRig()
    rig.connected = False
    ssb.RigctldPtt(rig=rig).key(True)
    assert rig.opened and rig.ptt is True


# ------------------------------------------------------------------- WAV / CLI
def test_wav_roundtrip(tmp_path):
    audio = np.linspace(-0.5, 0.5, 4800, dtype=np.float32)
    path = tmp_path / "tone.wav"
    ssb.write_wav(path, audio, 48000)
    rate, back = ssb.read_wav(path)
    assert rate == 48000
    assert back.size == audio.size
    assert np.max(np.abs(back - audio)) < 1.5e-4


def test_cli_decodes_a_wav_capture(tmp_path, capsys):
    phy = ssb.geometry_phy("wide")
    modem = Modem(phy)
    payload = b"wav loopback"
    tx, _ = modem.build(payload, 4)
    path = tmp_path / "tx.wav"
    ssb.write_wav(path, ssb.upconvert(tx, rate=48000, fs=phy.fs), 48000)
    rc = ssb.main(["--rx-wav", str(path), "--mcs", "4", "--geometry", "wide"])
    out = capsys.readouterr().out
    assert rc == 0
    assert out.strip() == payload.decode()


def test_cli_selftest_exits_clean():
    assert ssb.main(["--selftest", "--geometry", "compact", "--mcs", "2"]) == 0


def test_cli_says_when_there_is_nothing_to_do(capsys):
    rc = ssb.main([])
    assert rc == 2
    assert "nothing to do" in capsys.readouterr().err
