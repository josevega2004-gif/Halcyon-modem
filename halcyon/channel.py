"""Channel models: AWGN, Watterson-style HF fading, tuning offset, timing error.

Reference point for SNR: signal-to-noise ratio measured in the occupied
2.75 kHz passband (the FCC's 2.8 kHz HF limit), which is how HF operators quote S/N.  Because the simulated complex baseband is 12 kHz wide, noise
power is spread accordingly.
"""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np


def awgn(x: np.ndarray, snr_db: float, fs: float, bandwidth_hz: float, rng) -> np.ndarray:
    p = float(np.mean(np.abs(x) ** 2))
    noise_power = p * (fs / bandwidth_hz) / (10.0 ** (snr_db / 10.0))
    n = rng.standard_normal(x.size) + 1j * rng.standard_normal(x.size)
    return x + np.sqrt(noise_power / 2.0) * n


def fractional_delay(x: np.ndarray, delay: float) -> np.ndarray:
    """Delay by a (possibly fractional) number of samples using a phase ramp.

    The ramps are applied to a zero-padded copy of ``x`` so the shift is *linear*.
    A circular shift -- transforming the burst at its own length -- wraps the last
    samples of the frame onto its start: that hands the receiver a free cyclic
    prefix and destroys the tail of every fading capture, which is exactly the
    effect a fading measurement is supposed to isolate.  Samples shifted in at
    the front (a negative delay) or past the end come from and go to the zero
    padding, as a real delay line would.
    """
    if abs(delay) < 1e-9:
        return x
    x = np.asarray(x)
    n = x.size
    total = n + int(np.ceil(abs(delay))) + 2
    f = np.fft.fftfreq(total)
    shifted = np.fft.ifft(np.fft.fft(x, total) * np.exp(-2j * np.pi * f * delay))
    return shifted[:n]


def doppler_process(n: int, fs: float, doppler_hz: float, rng) -> np.ndarray:
    """Complex Gaussian fading process with a Gaussian Doppler spectrum."""
    if doppler_hz <= 0:
        return np.ones(n, dtype=complex)
    nfft = 1 << int(np.ceil(np.log2(max(2 * n, 1024))))
    white = rng.standard_normal(nfft) + 1j * rng.standard_normal(nfft)
    f = np.fft.fftfreq(nfft, 1.0 / fs)
    shape = np.exp(-0.5 * (f / doppler_hz) ** 2)
    g = np.fft.ifft(np.fft.fft(white) * np.sqrt(shape))[:n]
    return g / np.sqrt(np.mean(np.abs(g) ** 2))


# Polyphase table for ``drift_resample``: windowed-sinc interpolation kernels
# at ``_DRIFT_PHASES`` fractional offsets, ``_DRIFT_TAPS`` taps each.  Built
# once at import; 256x16 floats is nothing, and 1/256-sample phase
# quantisation puts the interpolation images far below the modem's operating
# thresholds.
_DRIFT_PHASES = 256
_DRIFT_TAPS = 16


def _drift_table() -> np.ndarray:
    u = np.arange(_DRIFT_TAPS) - _DRIFT_TAPS // 2            # tap centres
    phases = np.arange(_DRIFT_PHASES)[:, None] / _DRIFT_PHASES
    t = u[None, :] - phases                                   # distance to tap
    h = np.sinc(t) * np.hanning(_DRIFT_TAPS + 2)[None, 1:-1]  # windowed sinc
    h /= h.sum(axis=1, keepdims=True)
    return h.astype(np.float64)


_DRIFT_H = _drift_table()


def drift_resample(x: np.ndarray, drift_ppm: float) -> np.ndarray:
    """Time-scale a signal by (1 + ppm*1e-6) and return the receiver's view.

    A real HF link's transmitter and receiver clock from different crystals,
    typically tens of ppm apart on USB sound sticks.  The receiver sampling a
    burst whose transmitter ran ``drift_ppm`` fast sees it stretched to
    ``(1 + ppm*1e-6)`` times its length: over a 4.7 s frame that is ~2.3
    samples of accumulated slip at 50 ppm, plus a phase rotation across the
    band that grows over the burst -- a slow CFO ramp the fixed ``cfo_hz``
    term does not model.

    Implemented as windowed-sinc interpolation (the exact operation for a
    bandlimited signal), vectorised through the polyphase table above.  Only
    the signal is rescaled: the noise added afterwards lives on the receiver's
    clock, which is what actually happens.
    """
    if abs(drift_ppm) < 1e-9:
        return x
    x = np.asarray(x, dtype=complex)
    s = 1.0 + float(drift_ppm) * 1e-6
    n_out = int(np.floor(x.size * s))
    pos = np.arange(n_out) / s                    # tx-sample position per rx sample
    pad = _DRIFT_TAPS
    xp = np.concatenate([np.zeros(pad, complex), x, np.zeros(pad + 2, complex)])
    i0 = np.floor(pos).astype(np.int64)
    frac = pos - i0
    idx = (np.floor(frac * _DRIFT_PHASES).astype(np.int64)) % _DRIFT_PHASES
    base = i0 + pad
    # y[m] = sum_k x[base-? +k] h_phase[k]: gather the tap window per sample.
    taps = _DRIFT_H[idx]                          # (n_out, taps)
    windows = np.stack(
        [xp[base + k - _DRIFT_TAPS // 2] for k in range(_DRIFT_TAPS)], axis=1
    )
    return (windows * taps).sum(axis=1)


@dataclass
class Channel:
    """Composite HF channel: fading -> offset -> timing -> clock drift -> noise."""

    snr_db: float
    fs: float = 12000.0
    bandwidth_hz: float = 2742.1875  # 117 active carriers at 23.4375 Hz
    cfo_hz: float = 0.0
    timing: float = 0.0
    # (delay in ms, relative gain in dB, doppler spread in Hz)
    taps: tuple[tuple[float, float, float], ...] = ((0.0, 0.0, 0.0),)
    seed: int = 0
    # Scale of the Doppler process.  ``doppler_process`` builds a Gaussian
    # spectrum, whose frequency axis has a sigma of ~0.42 of the value passed
    # to it, so a tap labelled 1 Hz was measured to fade at about 0.42 Hz.
    # 1/0.42 restores the label; 1.0 reproduces every number measured before
    # this was documented, which is what the README tables were taken on.
    doppler_scale: float = 1.0
    # Receiver clock error in parts per million: the receiver's sound card
    # samples the burst (1 + drift_ppm*1e-6) times longer than the transmitter
    # made it.  Real USB sound sticks differ by tens of ppm; over a 4.7 s
    # frame 50 ppm is ~2.8 samples of accumulated timing slip (0.6 samples/s)
    # plus a phase rotation that grows with both time and carrier frequency
    # (each carrier
    # sees an apparent offset of ~drift_ppm*1e-6*f_c Hz).  Applied to the
    # signal only; the noise added after it is born on the receiver's clock.
    drift_ppm: float = 0.0

    def __post_init__(self) -> None:
        self.rng = np.random.default_rng(self.seed)

    def __call__(self, x: np.ndarray) -> np.ndarray:
        x = np.asarray(x, dtype=complex)
        y = np.zeros(x.size, dtype=complex)
        for delay_ms, gain_db, fd in self.taps:
            g = 10.0 ** (gain_db / 20.0) * doppler_process(
                x.size, self.fs, fd * self.doppler_scale, self.rng
            )
            # ``fractional_delay`` takes a delay in *samples* (fs is per second),
            # so ms -> samples is delay_ms * fs / 1000.  A 1 ms tap is thus 12
            # samples (60 deg across 2.7 kHz), not 144: the impulse-response
            # probe pins this at 12.
            y += g * fractional_delay(x, delay_ms * 1e-3 * self.fs)
        p_in = float(np.mean(np.abs(x) ** 2))
        p_out = float(np.mean(np.abs(y) ** 2))
        if p_out > 0:
            y *= np.sqrt(p_in / p_out)
        if abs(self.timing) > 1e-9:
            y = fractional_delay(y, self.timing)
        if self.cfo_hz:
            n = np.arange(y.size)
            y = y * np.exp(2j * np.pi * self.cfo_hz * n / self.fs)
        if abs(self.drift_ppm) > 1e-9:
            y = drift_resample(y, self.drift_ppm)
        return awgn(y, self.snr_db, self.fs, self.bandwidth_hz, self.rng)


# Watterson presets: (CCIR-style) good / moderate / poor HF paths.
PRESETS: dict[str, tuple[tuple[float, float, float], ...]] = {
    "awgn": ((0.0, 0.0, 0.0),),
    "good": ((0.0, 0.0, 0.1), (2.0, -6.0, 0.1)),
    "moderate": ((0.0, 0.0, 0.5), (1.0, -3.0, 1.0)),
    "poor": ((0.0, 0.0, 1.0), (2.0, -3.0, 2.0), (4.0, -6.0, 1.0)),
}


def make_channel(kind: str, snr_db: float, seed: int = 0, **kw) -> Channel:
    return Channel(snr_db=snr_db, taps=PRESETS[kind], seed=seed, **kw)
