"""Sound-card SSB front end: audio in, audio out, and PTT.

Halcyon's modem works in complex baseband at 12 kHz, occupying 246-2988 Hz.
An SSB transceiver carries that band as audio: :func:`upconvert` shifts the
one-sided baseband by an optional audio offset and takes the real part, and
:func:`downconvert` resamples the receiver's audio back to 12 kHz and recovers
the analytic signal with a Hilbert transform.  The radio's sideband setting
does the RF mapping; both ends must use the same sideband, and their dials must
agree within the modem's +/-90 Hz sync range.

This module deliberately keeps audio, PTT and the modem separate:

* :class:`SoundCard` is blocking mono playback/recording through ``sounddevice``.
* :class:`SerialPtt`, :class:`RigctldPtt` and :class:`VoxPtt` key the radio.
* :class:`SsbFrontEnd` keys, plays a burst, waits out the tail, and unkeys; it
  never keys while receiving.

The wide profile needs a 2.8 kHz audio passband.  On a rig with a 2.4 kHz
filter use ``--geometry compact`` (492 Hz) or ``--geometry robust`` (562 Hz);
``narrow`` is 2.6 kHz and suits a 2.7 kHz filter.  See ``docs/SSB.md``.

The ARQ layer lives in :mod:`halcyon.ssb_link`; ``halcyon-host --ssb`` uses it
as the host-mode data plane.  One :meth:`SsbFrontEnd.send` still puts one frame
on the air, and one :meth:`SsbFrontEnd.receive` decodes one captured frame.
"""

from __future__ import annotations

import argparse
import math
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from scipy.signal import hilbert, resample_poly

from .frame import MAX_BLOCKS, best_mcs_channel, table_for
from .modem import Modem
from .ofdm import COMPACT, DEEP, NANO, NARROW, ROBUST, Phy

FS = 12000
RATE = 48000
LEAD_S = 0.15
TAIL_S = 0.10

#: Geometry name -> ``Phy`` keyword arguments.  ``narrow`` keeps the wide
#: ladder's thresholds (its profile stays "wide"), because only the carrier
#: count changes; the other names carry their own measured ladders.
GEOMETRIES: dict[str, dict] = {
    "wide": {},
    "narrow": NARROW,
    "robust": ROBUST,
    "compact": COMPACT,
    "deep": DEEP,
    "nano": NANO,
}


class SsbError(RuntimeError):
    """A missing device, an unusable PTT setting, or a failed audio call."""


# --------------------------------------------------------------------- SSB DSP
def _resample(x: np.ndarray, rate_in: float, rate_out: float) -> np.ndarray:
    if int(rate_in) == int(rate_out):
        return np.asarray(x)
    a, b = int(rate_in), int(rate_out)
    g = math.gcd(a, b)
    return resample_poly(np.asarray(x), b // g, a // g)


def upconvert(
    baseband: np.ndarray,
    rate: int = RATE,
    fs: int = FS,
    offset_hz: float = 0.0,
) -> np.ndarray:
    """Complex 12 kHz baseband -> real audio at ``rate``.

    The baseband is one-sided (carriers start at 246 Hz), so taking the real
    part after the offset shift produces a clean audio signal: there is no
    negative-frequency image to fold back into the passband.  A positive
    ``offset_hz`` moves the audio band up; zero is the normal setting, because
    the radio's tuning, not an audio offset, decides the RF frequency.
    """
    x = np.asarray(baseband, dtype=complex).ravel()
    if x.size == 0:
        return np.zeros(0, dtype=np.float32)
    if offset_hz:
        n = np.arange(x.size)
        x = x * np.exp(2j * np.pi * float(offset_hz) * n / float(fs))
    audio = _resample(x.real, fs, rate)
    return np.asarray(audio, dtype=np.float32)


def downconvert(
    audio: np.ndarray,
    rate: int = RATE,
    fs: int = FS,
    offset_hz: float = 0.0,
) -> np.ndarray:
    """Real receiver audio at ``rate`` -> complex 12 kHz baseband.

    The mean is removed first: a sound card's DC offset would otherwise sit at
    bin zero, outside the active carriers but inside the noise estimate.  The
    analytic signal comes from a Hilbert transform after the anti-alias
    resample, so the modem sees the same one-sided spectrum it transmits.
    """
    a = np.asarray(audio, dtype=np.float64).ravel()
    if a.size == 0:
        return np.zeros(0, dtype=complex)
    a = a - float(np.mean(a))
    a = _resample(a, rate, fs)
    z = hilbert(a)
    if offset_hz:
        n = np.arange(z.size)
        z = z * np.exp(-2j * np.pi * float(offset_hz) * n / float(fs))
    return z


def geometry_phy(name: str) -> Phy:
    """Build the ``Phy`` for a geometry name from :data:`GEOMETRIES`."""
    try:
        params = GEOMETRIES[str(name)]
    except KeyError as exc:
        choices = ", ".join(sorted(GEOMETRIES))
        raise SsbError(f"unknown geometry {name!r}; choose one of {choices}") from exc
    return Phy(**params)


def geometry_span(phy: Phy, offset_hz: float = 0.0) -> tuple[float, float]:
    """The audio band the geometry occupies, edges included.

    A carrier's centre is one FFT bin, but its modulation is not: the band
    reaches half a bin below the first carrier and half a bin above the last.
    Using the edges is what makes the ``--passband`` warning honest about the
    outermost carriers a filter would clip.
    """
    half = 0.5 * phy.fs / phy.n_fft
    lo = (float(phy.bin_lo) * phy.fs / phy.n_fft) - half + float(offset_hz)
    hi = (float(phy.bin_hi) * phy.fs / phy.n_fft) + half + float(offset_hz)
    return lo, hi


# ------------------------------------------------------------------- sound card
class SoundCard:
    """Blocking mono sound-card I/O.

    ``sounddevice`` is imported on first use so the rest of Halcyon works on a
    machine with no audio stack and no PortAudio.  That also keeps the test
    suite headless: tests inject a fake audio object instead.
    """

    def __init__(self, in_device=None, out_device=None):
        self.in_device = in_device
        self.out_device = out_device

    @staticmethod
    def _sd():
        try:
            import sounddevice as sd
        except ImportError as exc:  # pragma: no cover - depends on the host
            raise SsbError(
                "sounddevice is not installed; install the ssb extra "
                "(pip install 'halcyon-modem[ssb]') or the distribution's "
                "python3-sounddevice package"
            ) from exc
        return sd

    def play(self, samples: np.ndarray, rate: int) -> None:
        sd = self._sd()
        audio = np.asarray(samples, dtype=np.float32).ravel()
        try:
            sd.play(audio, int(rate), device=self.out_device, blocking=True)
        except Exception as exc:  # PortAudio errors are not one exception type
            raise SsbError(f"sound-card playback failed: {exc}") from exc

    def record(self, seconds: float, rate: int) -> np.ndarray:
        sd = self._sd()
        n = max(1, int(round(float(seconds) * int(rate))))
        try:
            rec = sd.rec(
                n,
                samplerate=int(rate),
                channels=1,
                dtype="float32",
                device=self.in_device,
            )
            sd.wait()
        except Exception as exc:
            raise SsbError(f"sound-card capture failed: {exc}") from exc
        return np.asarray(rec, dtype=np.float32).reshape(-1)


class SoundCardStream:
    """Continuous mono capture as a ring of chunks.

    ``SoundCard.record`` closes the device between windows, which leaves gaps a
    preamble can fall into.  The ARQ receiver keeps one ``InputStream`` open and
    reads from it in the thread that decodes; ``pause`` releases the stream
    while the radio transmits, because the same half-duplex card carries both
    directions.
    """

    def __init__(self, device=None, rate: int = RATE, blocksize: int = 0):
        self.device = device
        self.rate = int(rate)
        self.blocksize = int(blocksize)
        self._stream = None
        self._chunks: deque[np.ndarray] = deque()
        self._samples = 0
        self._paused = False
        self._closed = False
        self._lock = threading.Lock()
        self._cond = threading.Condition(self._lock)

    def start(self) -> "SoundCardStream":
        if self._stream is not None:
            return self
        sd = SoundCard._sd()
        try:
            self._stream = sd.InputStream(
                samplerate=self.rate,
                channels=1,
                dtype="float32",
                device=self.device,
                blocksize=self.blocksize,
                callback=self._callback,
            )
            self._stream.start()
        except Exception as exc:  # PortAudio has no single error type
            raise SsbError(f"cannot open the input stream: {exc}") from exc
        return self

    def _callback(self, indata, frames, time_info, status) -> None:
        with self._cond:
            self._chunks.append(np.asarray(indata[:, 0], dtype=np.float32).copy())
            self._samples += int(frames)
            self._cond.notify_all()

    def read(self, seconds: float, timeout: float | None = None) -> np.ndarray:
        """Return ``seconds`` of audio, waiting up to ``timeout`` for it.

        Raises ``TimeoutError`` when the stream is paused or the wait expires;
        the receive loop treats both as "try again", not as an error.
        """
        need = max(1, int(round(float(seconds) * self.rate)))
        deadline = None if timeout is None else time.monotonic() + float(timeout)
        with self._cond:
            while self._samples < need:
                if self._closed:
                    raise SsbError("input stream closed")
                if self._paused:
                    raise TimeoutError
                now = time.monotonic()
                if deadline is not None and now >= deadline:
                    raise TimeoutError
                wait = 0.05 if deadline is None else min(0.05, max(0.0, deadline - now))
                self._cond.wait(wait)
            out: list[np.ndarray] = []
            got = 0
            while got < need:
                chunk = self._chunks.popleft()
                take = chunk[: need - got]
                out.append(take)
                got += take.size
                if take.size < chunk.size:
                    self._chunks.appendleft(chunk[take.size :])
            self._samples -= need
            return np.concatenate(out) if out else np.zeros(0, dtype=np.float32)

    def pause(self) -> None:
        with self._cond:
            self._paused = True
            self._cond.notify_all()

    def resume(self) -> None:
        with self._cond:
            self._paused = False
            self._cond.notify_all()

    def clear(self) -> None:
        with self._cond:
            self._chunks.clear()
            self._samples = 0

    def close(self) -> None:
        with self._cond:
            self._closed = True
            self._cond.notify_all()
        stream, self._stream = self._stream, None
        if stream is not None:
            try:
                stream.stop()
                stream.close()
            except Exception:
                pass


def list_devices() -> list[dict]:
    """The PortAudio device list, with indices for ``--device-in/out``."""
    try:
        import sounddevice as sd
    except ImportError as exc:  # pragma: no cover - depends on the host
        raise SsbError("sounddevice is not installed") from exc
    return [dict(d) for d in sd.query_devices()]


# -------------------------------------------------------------------------- PTT
class Ptt:
    """The keying interface: ``key(True)`` transmits, ``key(False)`` receives."""

    def key(self, on: bool) -> None:  # pragma: no cover - interface
        raise NotImplementedError

    def close(self) -> None:
        pass


class NullPtt(Ptt):
    """Key nothing.  For speaker/mic tests and for a radio keyed elsewhere."""

    def __init__(self) -> None:
        self.on = False

    def key(self, on: bool) -> None:
        self.on = bool(on)


class VoxPtt(NullPtt):
    """No hardware keying: the radio's VOX does it from the burst's audio.

    The front end still applies the lead and tail delays, so ``--lead`` and
    ``--tail`` are how a VOX station is made to key reliably.
    """


class SerialPtt(Ptt):
    """Key PTT on a serial port's RTS and/or DTR line.

    This covers the AIOC, Digirig and similar interfaces.  ``invert`` swaps
    the asserted level for interfaces wired the other way round.  ``ser`` is
    an injection point for tests; normally the serial port is opened here.
    """

    def __init__(
        self,
        port: str,
        line: str = "rts",
        invert: bool = False,
        baud: int = 9600,
        ser=None,
    ):
        if line not in ("rts", "dtr", "both"):
            raise SsbError(f"unknown PTT line {line!r}; choose rts, dtr or both")
        if ser is None:
            try:
                import serial
            except ImportError as exc:  # pragma: no cover - depends on the host
                raise SsbError(
                    "pyserial is not installed; install the ssb extra "
                    "(pip install 'halcyon-modem[ssb]') or python3-serial"
                ) from exc
            try:
                ser = serial.Serial(port, int(baud), timeout=0)
            except Exception as exc:
                raise SsbError(f"cannot open serial port {port}: {exc}") from exc
        self._ser = ser
        self._line = line
        self._invert = bool(invert)
        self.on = False
        self.key(False)

    def key(self, on: bool) -> None:
        level = bool(on) ^ self._invert
        try:
            if self._line in ("rts", "both"):
                self._ser.rts = level
            if self._line in ("dtr", "both"):
                self._ser.dtr = level
        except Exception as exc:  # a yanked USB adapter, usually
            raise SsbError(f"serial PTT failed: {exc}") from exc
        self.on = bool(on)

    def close(self) -> None:
        try:
            self.key(False)
        except SsbError:
            pass
        try:
            self._ser.close()
        except Exception:
            pass


class RigctldPtt(Ptt):
    """Key PTT through an existing ``rigctld`` session.

    Halcyon's CAT panel already speaks rigctld, so this reuses it rather than
    linking Hamlib into the process.  ``rig`` is an injection point for tests.
    """

    def __init__(self, host: str = "127.0.0.1", port: int = 4532, rig=None):
        if rig is None:
            from .cat import Rigctld

            rig = Rigctld(host, int(port))
        self._rig = rig
        self.on = False

    def key(self, on: bool) -> None:
        try:
            if not self._rig.connected:
                self._rig.open()
            self._rig.set_ptt(bool(on))
        except Exception as exc:
            raise SsbError(f"rigctld PTT failed: {exc}") from exc
        self.on = bool(on)

    def close(self) -> None:
        try:
            if self._rig.connected:
                self._rig.set_ptt(False)
        except Exception:
            pass
        self._rig.close()


def rigctld_client(address: str = "127.0.0.1:4532"):
    """Create one rigctld client from a HOST:PORT address."""
    from .cat import Rigctld

    host, _, port = str(address).partition(":")
    try:
        port_n = int(port or 4532)
    except ValueError as exc:
        raise SsbError(f"rigctld address {address!r} is not HOST:PORT") from exc
    return Rigctld(host or "127.0.0.1", port_n)


def make_ptt(
    kind: str = "none",
    *,
    serial_port: str | None = None,
    ptt_line: str = "rts",
    invert: bool = False,
    rigctld: str = "127.0.0.1:4532",
    rig=None,
) -> Ptt:
    """Build the requested PTT backend, with a clear error when it cannot.

    ``rig`` lets CAT setup and PTT share one rigctld session.  When it is
    omitted for ``kind="rigctld"``, one is opened from ``rigctld``.
    """
    name = (kind or "none").lower()
    if name == "none":
        return NullPtt()
    if name == "vox":
        return VoxPtt()
    if name == "serial":
        if not serial_port:
            raise SsbError("serial PTT needs --serial-port /dev/ttyUSB0")
        return SerialPtt(serial_port, line=ptt_line, invert=invert)
    if name == "rigctld":
        return RigctldPtt(rig=rig or rigctld_client(rigctld))
    raise SsbError(f"unknown PTT backend {kind!r}; choose none, vox, serial or rigctld")


class RigctldCat:
    """Apply frequency, sideband and filter through rigctld before keying.

    The session is opened lazily so an offline check (``--selftest`` or
    ``--tx-wav``) does not need a running rigctld.  When PTT is also rigctld,
    the caller passes the same client and ``owns_rig=False`` so closing the PTT
    backend closes the session exactly once.
    """

    def __init__(
        self,
        rig,
        *,
        frequency_hz: float | None = None,
        mode: str | None = None,
        filter_hz: int | None = None,
        owns_rig: bool = True,
    ):
        self.rig = rig
        self.frequency_hz = None if frequency_hz is None else float(frequency_hz)
        self.mode = str(mode).upper() if mode else None
        self.filter_hz = None if filter_hz is None else int(filter_hz)
        self._owns_rig = bool(owns_rig)
        if self.frequency_hz is not None and self.frequency_hz <= 0:
            raise SsbError("CAT frequency must be positive")
        if self.filter_hz is not None and self.filter_hz < 0:
            raise SsbError("CAT filter width cannot be negative")
        if self.mode is not None and self.mode not in ("USB", "LSB"):
            raise SsbError("CAT sideband must be USB or LSB")

    def apply(self) -> None:
        if self.frequency_hz is None and self.mode is None and self.filter_hz is None:
            return
        try:
            if not self.rig.connected:
                self.rig.open()
            if self.frequency_hz is not None:
                self.rig.set_freq(self.frequency_hz)
            if self.mode is not None or self.filter_hz is not None:
                mode = self.mode
                if mode is None:
                    got = self.rig.get_mode()
                    mode = (got[0] if got else "") or getattr(self.rig, "mode", "")
                    if not mode:
                        raise SsbError(
                            "--filter needs --sideband because the rig reported no mode"
                        )
                self.rig.set_mode(mode, self.filter_hz or 0)
        except SsbError:
            raise
        except Exception as exc:
            raise SsbError(f"CAT setup failed: {exc}") from exc

    def close(self) -> None:
        if self._owns_rig and self.rig is not None:
            try:
                self.rig.close()
            except Exception:
                pass


# ---------------------------------------------------------------------- front end
@dataclass
class SsbConfig:
    rate: int = RATE
    fs: int = FS
    offset_hz: float = 0.0
    lead_s: float = LEAD_S
    tail_s: float = TAIL_S
    tx_gain: float = 0.5
    rx_gain: float = 1.0
    in_device: object = None
    out_device: object = None

    def __post_init__(self) -> None:
        self.rate = int(self.rate)
        self.fs = int(self.fs)
        if self.rate < 8000:
            raise SsbError(f"sound-card rate {self.rate} Hz is too low")
        if self.fs <= 0:
            raise SsbError("baseband rate must be positive")
        if self.lead_s < 0 or self.tail_s < 0:
            raise SsbError("lead and tail delays cannot be negative")
        self.offset_hz = float(self.offset_hz)
        self.lead_s = float(self.lead_s)
        self.tail_s = float(self.tail_s)
        self.tx_gain = min(1.0, max(0.0, float(self.tx_gain)))
        self.rx_gain = max(0.0, float(self.rx_gain))


class SsbFrontEnd:
    """Key, play, unkey -- and the reverse for receive.

    ``audio`` and ``ptt`` are injectable so the whole keying sequence can be
    tested without a sound card or a radio.
    """

    def __init__(
        self,
        config: SsbConfig | None = None,
        audio=None,
        ptt: Ptt | None = None,
        modem: Modem | None = None,
        sleep=None,
        cat=None,
    ):
        self.cfg = config or SsbConfig()
        self.audio = audio or SoundCard(self.cfg.in_device, self.cfg.out_device)
        self.ptt = ptt or NullPtt()
        self.modem = modem
        self._sleep = sleep or time.sleep
        self.cat = cat
        self._cat_ready = False

    def configure_cat(self) -> None:
        """Set the rig up once, before the first key or capture."""
        if self.cat is not None and not self._cat_ready:
            self.cat.apply()
            self._cat_ready = True

    def audio_for(self, waveform: np.ndarray) -> np.ndarray:
        """Scale a baseband burst to the configured TX level, at the card rate."""
        audio = upconvert(waveform, self.cfg.rate, self.cfg.fs, self.cfg.offset_hz)
        peak = float(np.max(np.abs(audio))) if audio.size else 0.0
        if peak <= 0.0:
            return audio
        return (audio / peak * self.cfg.tx_gain).astype(np.float32)

    def transmit(self, waveform: np.ndarray) -> float:
        """Send one burst; returns its audio airtime in seconds.

        Conversion and level setting happen before the key line moves, so a
        bad device or an empty burst never keys the transmitter.
        """
        audio = self.audio_for(waveform)
        self.configure_cat()
        self.ptt.key(True)
        try:
            self._sleep(max(0.0, self.cfg.lead_s))
            self.audio.play(audio, self.cfg.rate)
            self._sleep(max(0.0, self.cfg.tail_s))
        finally:
            # A failed playback must never leave the radio keyed.
            self.ptt.key(False)
        return audio.size / float(self.cfg.rate)

    def capture(self, seconds: float) -> np.ndarray:
        """Record for ``seconds`` and return complex 12 kHz baseband."""
        self.configure_cat()
        raw = np.asarray(self.audio.record(seconds, self.cfg.rate), dtype=float)
        return downconvert(
            raw * self.cfg.rx_gain,
            rate=self.cfg.rate,
            fs=self.cfg.fs,
            offset_hz=self.cfg.offset_hz,
        )

    def send(self, payload: bytes, mcs: int, phy: Phy | None = None) -> tuple[float, int]:
        """Build one frame and put it on the air."""
        modem = self.modem or Modem(phy or Phy())
        waveform, blocks = modem.build(bytes(payload), int(mcs))
        return self.transmit(waveform), blocks

    def receive(self, seconds: float, phy: Phy | None = None):
        """Capture one window and try to decode a frame in it."""
        modem = self.modem or Modem(phy or Phy())
        return modem.receive(self.capture(seconds))

    def open_stream(self) -> SoundCardStream:
        """Open continuous capture for an ARQ receiver."""
        return SoundCardStream(self.cfg.in_device, self.cfg.rate)

    def close(self) -> None:
        if self.cat is not None:
            self.cat.close()
        self.ptt.close()


# ------------------------------------------------------------------------- WAV I/O
def read_wav(path: str | Path) -> tuple[int, np.ndarray]:
    """Read a mono WAV as float64 in [-1, 1] and its sample rate."""
    from scipy.io import wavfile

    try:
        rate, data = wavfile.read(str(path))
    except Exception as exc:
        raise SsbError(f"cannot read {path}: {exc}") from exc
    a = np.asarray(data)
    if a.ndim > 1:
        a = a.mean(axis=1)
    if a.dtype == np.uint8:
        a = (a.astype(np.float64) - 128.0) / 128.0
    elif a.dtype.kind == "i":
        a = a.astype(np.float64) / float(np.iinfo(a.dtype).max)
    elif a.dtype.kind == "u":
        info = np.iinfo(a.dtype)
        half = float(info.max) / 2.0
        a = (a.astype(np.float64) - half) / half
    else:
        a = a.astype(np.float64)
    return int(rate), a


def write_wav(path: str | Path, audio: np.ndarray, rate: int) -> None:
    """Write mono 16-bit PCM, clipping rather than wrapping."""
    from scipy.io import wavfile

    a = np.clip(np.asarray(audio, dtype=float).ravel(), -1.0, 1.0)
    wavfile.write(str(path), int(rate), (a * 32767.0).astype(np.int16))


# ---------------------------------------------------------------------- selftest
def selftest(
    geometry: str = "wide",
    mcs: int | None = None,
    rate: int = RATE,
    offset_hz: float = 0.0,
    payload: bytes = b"test de halcyon k",
):
    """Round-trip a frame through the SSB conversion with no radio attached."""
    phy = geometry_phy(geometry)
    modem = Modem(phy)
    idx = min(4, len(table_for(phy)) - 1) if mcs is None else int(mcs)
    sent = bytes(payload)
    try:
        waveform, blocks = modem.build(sent, idx)
    except ValueError:
        # A narrow ladder's blocks are short: the wide profile's test phrase can
        # need more than MAX_BLOCKS there.  Fall back to a phrase that fits so
        # --selftest still proves the audio chain on every geometry.
        sent = b"test"
        waveform, blocks = modem.build(sent, idx)
    audio = upconvert(waveform, rate=rate, fs=phy.fs, offset_hz=offset_hz)
    back = downconvert(audio, rate=rate, fs=phy.fs, offset_hz=offset_hz)
    return modem.receive(back), sent


# --------------------------------------------------------------------------- CLI
def parse_device(value):
    """A PortAudio device given as an index in text, or a name."""
    if value is None or value == "":
        return None
    text = str(value)
    try:
        return int(text)
    except ValueError:
        return text


def _passband(value: str) -> tuple[float, float]:
    low, _, high = value.partition(",")
    try:
        lo, hi = float(low), float(high)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("passband must be LOW,HIGH in Hz") from exc
    if lo >= hi:
        raise argparse.ArgumentTypeError("passband low edge must be below the high edge")
    return lo, hi


def _choose_mcs(args, phy: Phy) -> int:
    table = table_for(phy)
    if args.mcs is not None:
        idx = int(args.mcs)
    elif args.snr is not None:
        idx = best_mcs_channel(float(args.snr), 3.0, phy)
    else:
        idx = min(4, len(table) - 1)
    if not 0 <= idx < len(table):
        raise SystemExit(
            f"halcyon-ssb: MCS {idx} is outside the {phy.profile} ladder "
            f"(0..{len(table) - 1})"
        )
    return idx


def _make_front_end(args, modem: Modem | None = None) -> SsbFrontEnd:
    cfg = SsbConfig(
        rate=args.rate,
        offset_hz=args.offset,
        lead_s=args.lead,
        tail_s=args.tail,
        tx_gain=args.tx_gain,
        rx_gain=args.rx_gain,
        in_device=parse_device(args.device_in),
        out_device=parse_device(args.device_out),
    )
    want_cat = any(
        getattr(args, name, None) is not None for name in ("freq", "sideband", "filter")
    )
    rig = None
    if want_cat or args.ptt == "rigctld":
        rig = rigctld_client(args.rigctld)
    ptt = make_ptt(
        args.ptt,
        serial_port=args.serial_port,
        ptt_line=args.ptt_line,
        invert=args.invert,
        rigctld=args.rigctld,
        rig=rig,
    )
    cat = None
    if want_cat:
        cat = RigctldCat(
            rig,
            frequency_hz=getattr(args, "freq", None),
            mode=getattr(args, "sideband", None),
            filter_hz=getattr(args, "filter", None),
            owns_rig=args.ptt != "rigctld",
        )
    front = SsbFrontEnd(cfg, ptt=ptt, modem=modem, cat=cat)
    try:
        if cat is not None:
            front.configure_cat()
    except Exception:
        front.close()
        raise
    return front


def _print_result(res, phy: Phy, verbose: bool) -> int:
    if not res.header_ok:
        print("halcyon-ssb: no frame decoded", file=sys.stderr)
        return 1
    table = table_for(phy)
    label = table[res.mcs].label if 0 <= res.mcs < len(table) else "?"
    good = int(np.sum(res.blocks_ok)) if res.blocks_ok.size else 0
    if verbose:
        print(
            f"decoded {len(res.payload or b'')} B, MCS {res.mcs} {label}, "
            f"blocks {good}/{res.blocks}, S/N {res.snr_db:+.1f} dB, "
            f"CFO {res.cfo_hz:+.1f} Hz",
            file=sys.stderr,
        )
    data = bytes(res.payload or b"")
    if not data:
        print("halcyon-ssb: frame had no payload", file=sys.stderr)
        return 1
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        text = data.hex()
    print(text)
    return 0 if good == res.blocks else 1


def _run_arq(args, phy: Phy, idx: int) -> int:
    """Send or receive one ARQ message, with the continuous receiver running."""
    from .ssb_link import SsbArq

    data = None
    if args.arq_send is not None:
        data = args.arq_send.encode("utf-8")
    elif args.arq_file:
        try:
            data = Path(args.arq_file).read_bytes()
        except OSError as exc:
            print(f"halcyon-ssb: cannot read {args.arq_file}: {exc}", file=sys.stderr)
            return 2
    if data is None and args.arq_receive is None:
        print("halcyon-ssb: no ARQ action", file=sys.stderr)
        return 2

    front = None
    arq = None
    graceful = False
    try:
        front = _make_front_end(args)
        arq = SsbArq(
            front,
            phy=phy,
            mcs=idx,
            max_blocks=args.blocks,
            ack_timeout=args.ack_timeout,
            max_attempts=args.max_attempts,
        )
        arq.start()
        if data is not None:
            stats = arq.send(data)
            detail = (
                f"ARQ {'complete' if stats.complete else 'FAILED'}: "
                f"{stats.bytes_sent} B, {stats.frames} frames, "
                f"{stats.retransmissions} block retransmissions, {stats.acks} ACKs, "
                f"mean MCS {stats.mean_mcs:.1f}"
            )
            if stats.error:
                detail += f" ({stats.error})"
            print(detail, file=sys.stderr)
            graceful = stats.complete
            return 0 if stats.complete else 1

        payload = arq.receive(args.arq_receive)
        if payload is None:
            print("halcyon-ssb: no complete message", file=sys.stderr)
            return 1
        try:
            print(payload.decode("utf-8"))
        except UnicodeDecodeError:
            print(payload.hex())
        graceful = True
        return 0
    except SsbError as exc:
        print(f"halcyon-ssb: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130
    finally:
        if arq is not None:
            arq.close(graceful=graceful)
        elif front is not None:
            front.close()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        prog="halcyon-ssb",
        description="Sound-card SSB front end for the Halcyon modem",
    )
    ap.add_argument("--list-devices", action="store_true", help="list sound cards and exit")
    ap.add_argument("--selftest", action="store_true", help="round-trip a frame without a radio")
    ap.add_argument("--device-in", metavar="DEV", help="input device name or index")
    ap.add_argument("--device-out", metavar="DEV", help="output device name or index")
    ap.add_argument("--rate", type=int, default=RATE, help="sound-card sample rate (default 48000)")
    ap.add_argument(
        "--offset",
        type=float,
        default=0.0,
        help="shift the audio band up by this many Hz (default 0)",
    )
    ap.add_argument(
        "--geometry",
        choices=sorted(GEOMETRIES),
        default="wide",
        help="wide needs 2.8 kHz of audio; compact/robust fit a 2.4 kHz filter",
    )
    ap.add_argument("--mcs", type=int, help="rung index for this geometry")
    ap.add_argument("--snr", type=float, help="pick the fastest MCS with 3 dB margin at this S/N")
    ap.add_argument(
        "--freq", "--frequency", type=float, metavar="HZ",
        help="set rig frequency through rigctld before keying or receiving",
    )
    ap.add_argument(
        "--sideband", choices=("usb", "lsb"),
        help="set rig sideband through rigctld before keying or receiving",
    )
    ap.add_argument(
        "--filter", type=int, metavar="HZ",
        help="set rig filter width through rigctld before keying or receiving",
    )
    payload = ap.add_mutually_exclusive_group()
    payload.add_argument("--send", metavar="TEXT", help="transmit this UTF-8 text once")
    payload.add_argument("--file", metavar="PATH", help="transmit this file's bytes")
    ap.add_argument("--receive", type=float, metavar="SECONDS", help="capture and decode for this long")
    arq = ap.add_mutually_exclusive_group()
    arq.add_argument("--arq-send", metavar="TEXT", help="send TEXT with selective-repeat ARQ")
    arq.add_argument("--arq-file", metavar="PATH", help="send a file with selective-repeat ARQ")
    ap.add_argument(
        "--arq-receive",
        type=float,
        metavar="SECONDS",
        help="run the continuous receiver and wait up to SECONDS for one complete message",
    )
    ap.add_argument("--ack-timeout", type=float, default=3.0, help="minimum ACK wait per burst")
    ap.add_argument("--max-attempts", type=int, default=8, help="attempts per ARQ window")
    ap.add_argument("--blocks", type=int, default=MAX_BLOCKS, help="blocks per ARQ window (max 12)")
    ap.add_argument("--rx-wav", metavar="PATH", help="decode a WAV capture instead of the sound card")
    ap.add_argument("--tx-wav", metavar="PATH", help="write the TX audio to a WAV instead of playing it")
    ap.add_argument("--repeat", type=int, default=1, help="transmissions of the payload (default 1)")
    ap.add_argument("--gap", type=float, default=0.5, help="seconds between repeated transmissions")
    ap.add_argument(
        "--ptt",
        choices=("none", "vox", "serial", "rigctld"),
        default="none",
        help="how to key the radio (default none)",
    )
    ap.add_argument("--serial-port", help="serial device for --ptt serial")
    ap.add_argument("--ptt-line", choices=("rts", "dtr", "both"), default="rts")
    ap.add_argument("--invert", action="store_true", help="invert the serial PTT level")
    ap.add_argument("--rigctld", default="127.0.0.1:4532", metavar="HOST:PORT")
    ap.add_argument("--lead", type=float, default=LEAD_S, help="seconds after keying before audio")
    ap.add_argument("--tail", type=float, default=TAIL_S, help="seconds after audio before unkeying")
    ap.add_argument("--tx-gain", type=float, default=0.5, help="TX peak level, 0..1")
    ap.add_argument("--rx-gain", type=float, default=1.0, help="input gain before demodulation")
    ap.add_argument("--passband", type=_passband, metavar="LOW,HIGH", help="warn if the audio band does not fit")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args(argv)

    if args.list_devices:
        try:
            devices = list_devices()
        except SsbError as exc:
            print(f"halcyon-ssb: {exc}", file=sys.stderr)
            return 2
        for i, dev in enumerate(devices):
            print(
                f"{i:3d}  in {int(dev.get('max_input_channels', 0)):2d}  "
                f"out {int(dev.get('max_output_channels', 0)):2d}  "
                f"{float(dev.get('default_samplerate', 0)):.0f} Hz  {dev.get('name', '?')}"
            )
        return 0

    try:
        phy = geometry_phy(args.geometry)
    except SsbError as exc:
        print(f"halcyon-ssb: {exc}", file=sys.stderr)
        return 2
    idx = _choose_mcs(args, phy)
    modem = Modem(phy)
    span_lo, span_hi = geometry_span(phy, args.offset)
    if span_lo < 0 or span_hi >= phy.fs / 2.0:
        print(
            f"halcyon-ssb: offset {args.offset:+.0f} Hz puts {span_lo:.0f}-{span_hi:.0f} Hz "
            f"outside the 0-{phy.fs // 2} Hz baseband range",
            file=sys.stderr,
        )
        return 2

    if args.passband:
        lo, hi = geometry_span(phy, args.offset)
        if lo < args.passband[0] or hi > args.passband[1]:
            print(
                f"halcyon-ssb: warning: {phy.profile} occupies {lo:.0f}-{hi:.0f} Hz "
                f"but the passband is {args.passband[0]:.0f}-{args.passband[1]:.0f} Hz; "
                "the filter will clip edge carriers (try --geometry narrow or compact)",
                file=sys.stderr,
            )

    if args.selftest:
        try:
            res, sent = selftest(
                geometry=args.geometry, mcs=idx, rate=args.rate, offset_hz=args.offset
            )
        except SsbError as exc:
            print(f"halcyon-ssb: {exc}", file=sys.stderr)
            return 2
        ok = bool(res.header_ok and res.payload == sent and np.all(res.blocks_ok))
        print(
            f"selftest {'ok' if ok else 'FAILED'}: {phy.profile} MCS {idx} "
            f"({table_for(phy)[idx].label}), {len(sent)} B, "
            f"blocks {int(np.sum(res.blocks_ok))}/{res.blocks}"
        )
        return 0 if ok else 1

    if args.arq_send is not None or args.arq_file or args.arq_receive is not None:
        return _run_arq(args, phy, idx)

    data = None
    if args.send is not None:
        data = args.send.encode("utf-8")
    elif args.file:
        try:
            data = Path(args.file).read_bytes()
        except OSError as exc:
            print(f"halcyon-ssb: cannot read {args.file}: {exc}", file=sys.stderr)
            return 2

    if data is None and args.receive is None and not args.rx_wav:
        print(
            "halcyon-ssb: nothing to do; use --send/--file, --receive, --rx-wav, "
            "--selftest or --list-devices",
            file=sys.stderr,
        )
        return 2

    front = None
    try:
        if data is not None:
            waveform, blocks = modem.build(data, idx)
            if args.tx_wav:
                audio = SsbFrontEnd(SsbConfig(rate=args.rate, offset_hz=args.offset,
                                              tx_gain=args.tx_gain)).audio_for(waveform)
                write_wav(args.tx_wav, audio, args.rate)
                if args.verbose:
                    print(
                        f"wrote {args.tx_wav}: {len(data)} B, MCS {idx} "
                        f"({table_for(phy)[idx].label}), {audio.size / args.rate:.2f} s",
                        file=sys.stderr,
                    )
            else:
                front = _make_front_end(args, modem)
                for i in range(max(1, args.repeat)):
                    airtime = front.transmit(waveform)
                    if args.verbose:
                        print(
                            f"sent {len(data)} B, MCS {idx} ({table_for(phy)[idx].label}), "
                            f"{blocks} block(s), {airtime:.2f} s",
                            file=sys.stderr,
                        )
                    if i + 1 < max(1, args.repeat):
                        time.sleep(max(0.0, args.gap))

        if args.rx_wav:
            rate, audio = read_wav(args.rx_wav)
            baseband = downconvert(
                audio * args.rx_gain,
                rate=rate,
                fs=phy.fs,
                offset_hz=args.offset,
            )
            return _print_result(modem.receive(baseband), phy, args.verbose)
        if args.receive is not None:
            if front is None:
                front = _make_front_end(args, modem)
            return _print_result(front.receive(args.receive, phy=phy), phy, args.verbose)
        return 0
    except SsbError as exc:
        print(f"halcyon-ssb: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130
    finally:
        if front is not None:
            front.close()


if __name__ == "__main__":
    raise SystemExit(main())
