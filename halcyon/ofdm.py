"""OFDM physical layer: 2.75 kHz-wide waveform, comb pilots, timing/frequency sync.

Band plan (audio baseband, 12 kHz sampling, complex baseband):

    2.75 kHz of occupied bandwidth, inside the 2.8 kHz limit the FCC now applies
    across 160-10 m in place of the old baud-rate limits (47 CFR 97.307(f)(3)).
    The measured 99 % occupied bandwidth is 2 729 Hz -- see
    ``python -m halcyon.bench --mode compliance``.  IARU Region 1 band plans cap
    the wide data segments at 2.7 kHz, which is tighter than the FCC, so
    ``Phy(**NARROW)`` gives a narrower layout for those segments.

    23.4 Hz subcarrier spacing (512-point FFT), 117 active subcarriers between
    246 Hz and 2988 Hz, every 4th one carrying a known BPSK pilot, the rest
    carrying data.  A 64-sample cyclic prefix (5.3 ms) covers the delay spread
    of a typical HF path.

Each subcarrier carries independent coded bits; nothing is spread, hopped or
chip-modulated, and the information rate is a large fraction of the occupied
bandwidth.  That matters legally: SS emissions are authorized in 47 CFR
97.305(c) only at 222 MHz and above, never on HF.

Sync is a matched filter against a random-BPSK preamble (two identical OFDM
symbols) searched over carrier frequency offset, so an SSB tuning error of
+-90 Hz is acquired in one pass.  A random sequence is used rather than a
Zadoff-Chu one because its ambiguity function is sharp: a timing shift cannot
masquerade as a carrier offset.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from scipy.signal import fftconvolve


def _decimate(x: np.ndarray, q: int) -> np.ndarray:
    """Low-pass then take every q-th sample (complex safe, no aliasing)."""
    span = 2 * q
    k = np.arange(-span, span + 1)
    h = np.sinc(k / q) * np.hamming(k.size)
    h /= h.sum()
    return np.convolve(x, h, mode="same")[::q]


# Narrower layout for the IARU Region 1 wide-data segments, which are 2.7 kHz
# wide against the FCC's 2.8 kHz: 111 carriers spanning 2 601.6 Hz, measuring
# about 2 590 Hz at 99 % and so clear of both limits.  Thresholds in MCS_TABLE
# are measured for the default 117-carrier geometry; a narrow link carries
# about 5 % less on every mode.
NARROW = {"bin_lo": 11, "bin_hi": 121}

# Narrow, high-noise profile: 24 carriers over 562.5 Hz, 18 of them carrying
# data.  It exists for bad-band conditions rather than for sensitivity: for a
# fixed noise density it collects 6.9 dB less noise than the 2 742 Hz layout, so
# it works at a proportionally lower absolute signal level, and it can sit in a
# clear 600 Hz gap while the wide layout has to swallow whatever QRM is anywhere
# in 2.7 kHz.  Per-bit sensitivity is unchanged (see the README), so it is the
# smaller bandwidth, not a coding trick, that buys the margin.
#
# The header needs `header_syms = 10`: 18 data carriers at 2 bits/symbol give 36
# coded bits per symbol, so the 75-bit header plus CRC needs at least 3 symbols
# at rate 1/4, and 10 symbols leaves the same rate-1/4 protection the wide
# profile has (360 coded bits for 90 info bits).  That is 480 ms of header per
# burst -- real airtime, which is why this profile is for connecting, not for
# throughput.
#
# Blocks are 12 symbols rather than 4: with only 18 data carriers a 4-symbol
# block is 144 coded bits, and LDPC needs far more than that to work at a low
# rate (measured: QPSK 1/4 and 3/4 never got below 25 % block error at any S/N,
# because the short code has no distance).  12 symbols gives 432 bits per block
# at QPSK and 864 at 16QAM.
ROBUST = {
    "bin_lo": 11,
    "bin_hi": 34,
    "header_syms": 10,
    "syms_per_block": 12,
    "profile": "robust",
}

# 500 Hz-class layout for the low-speed modes: 21 carriers over 492 Hz, 15 of
# them data and 6 pilots, 12-symbol blocks.  This is the band-plan-friendly
# shape of a slow level -- a narrow emission is what lets a mode sit in a
# 500 Hz gap, and (for a fixed noise density) it collects 7.5 dB less noise than
# the 2.74 kHz layout, so it works at a proportionally lower signal level.
#
# The header needs 12 symbols here, not 2: 15 data carriers at 2 bits/symbol is
# 30 coded bits per symbol, so 12 symbols at rate 1/4 give 90 info bits for the
# 75-bit field set -- the same protection the wide profile has and enough to
# decode before the payload.
COMPACT = {
    "bin_lo": 11,
    "bin_hi": 31,
    "header_syms": 12,
    "syms_per_block": 12,
    "profile": "compact",
}

# 375 Hz test geometry: 16 carriers, which is exactly the 16 tones the low-speed
# payload uses.  The header needs 14 symbols because only 12 carriers carry data
# after the pilot comb, but the payload is the same 16-FSK shape as COMPACT.
# Narrowing the band from 492 Hz to 375 Hz is worth 1.18 dB at a fixed noise
# density, and measured 600-byte links reflect that shift: 55.2 bps at -8 dB and
# 27.0 bps at -10 dB.  Kept as a separate profile so the established 492 Hz
# thresholds and results remain valid.
DEEP = {
    "bin_lo": 11,
    "bin_hi": 26,
    "header_syms": 14,
    "syms_per_block": 12,
    "profile": "deep",
}

# 250 Hz-class test geometry: 10 carriers over 234 Hz.  8-FSK fits these tones
# without changing the 512-point FFT or the 23.4 Hz spacing; 16-FSK cannot,
# because sixteen tones alone occupy 375 Hz.  This is deliberately a slower
# bandwidth experiment, not a production default.
NANO = {
    "bin_lo": 11,
    "bin_hi": 20,
    "header_syms": 22,
    "syms_per_block": 12,
    "profile": "nano",
}

# Two selected points from the 100-350 Hz sweep.  They use a 960-point FFT so
# the carrier spacing is 12.5 Hz and the occupied width is exact.  MICRO is the
# sensitivity winner (8-FSK, 8.8 bps, about -18.5 dB at 2.7 kHz); MINI is the
# speed/sensitivity knee (16-FSK, 11.7 bps, about -17.4 dB).  Both use 32-block
# codewords and 12-symbol payload blocks, which is where those measurements were
# taken.
MICRO = {
    "n_fft": 960,
    "bin_lo": 11,
    "bin_hi": 24,
    "pilot_step": 3,
    "header_syms": 17,
    "syms_per_block": 12,
    "profile": "micro",
}

MINI = {
    "n_fft": 960,
    "bin_lo": 11,
    "bin_hi": 28,
    "pilot_step": 4,
    "header_syms": 12,
    "syms_per_block": 12,
    "profile": "mini",
}


@dataclass
class Phy:
    fs: int = 12000
    n_fft: int = 512
    cp: int = 64
    bin_lo: int = 11
    bin_hi: int = 127
    pilot_step: int = 4
    preamble_syms: int = 2
    # Coded header symbols.  Two is enough at 87 data carriers; a narrow profile
    # needs more of them to reach the same coding rate, see ``ROBUST``.
    header_syms: int = 2
    # Payload symbols per coding block.  Long blocks matter more than wide bands:
    # a narrow profile needs more symbols per block to keep the code long enough.
    syms_per_block: int = 4
    # Which ladder in ``frame.TABLES`` carries this profile's thresholds.
    profile: str = "wide"
    seed: int = 0x5A17

    def __post_init__(self) -> None:
        self.active = np.arange(self.bin_lo, self.bin_hi + 1)
        self.pilots = self.active[:: self.pilot_step]
        pset = set(int(p) for p in self.pilots)
        self.data = np.array([int(b) for b in self.active if int(b) not in pset])
        self.n_data = int(self.data.size)
        self.n_pilots = int(self.pilots.size)
        # Carrier frequencies in Hz: the drift fit models phase as linear in
        # frequency, and the de-rotation has to be evaluated at the data bins.
        self.pilot_freqs = self.pilots * self.fs / self.n_fft
        self.data_freqs = self.data * self.fs / self.n_fft
        self.sym_len = self.n_fft + self.cp
        self.sym_time = self.sym_len / self.fs
        self.bandwidth_hz = float(self.active.size * self.fs / self.n_fft)
        rng = np.random.default_rng(self.seed)
        self.pilot_syms = rng.choice([-1.0, 1.0], size=self.n_pilots).astype(complex)
        # Random BPSK over the active bins: unlike a Zadoff-Chu sequence it has a
        # sharp ambiguity function, so a timing shift cannot masquerade as a
        # carrier offset (ZC preambles are Doppler-tolerant by construction).
        self.preamble_freq = rng.choice([-1.0, 1.0], size=self.active.size).astype(complex)
        self.preamble = np.tile(self._symbol(self.preamble_freq, use_pilots=False), self.preamble_syms)
        # 16-FSK tones for the non-coherent low-speed modes: one active carrier
        # per symbol, so the payload needs no channel estimate and no pilots.
        self.mfsk_n = int(min(16, self.active.size))
        self.mfsk_pos = np.arange(self.mfsk_n)
        self.mfsk_bins = self.active[: self.mfsk_n]
        self._tone_cache: dict[int, tuple[np.ndarray, np.ndarray]] = {}
        self.mfsk_bins_for(self.mfsk_n)

    # ------------------------------------------------------------------ helpers
    def _symbol(self, data_vals: np.ndarray, use_pilots: bool = True) -> np.ndarray:
        grid = np.zeros(self.n_fft, dtype=complex)
        if use_pilots:
            grid[self.pilots] = self.pilot_syms
            grid[self.data] = data_vals
        else:
            grid[self.active] = data_vals
        t = np.fft.ifft(grid) * np.sqrt(self.n_fft)
        return np.concatenate([t[-self.cp :], t])

    def modulate(self, data_syms: np.ndarray) -> np.ndarray:
        """(S, n_data) complex symbols -> contiguous time-domain waveform."""
        data_syms = np.atleast_2d(np.asarray(data_syms, dtype=complex))
        if data_syms.shape[1] != self.n_data:
            raise ValueError(f"expected {self.n_data} data carriers")
        out = np.empty(data_syms.shape[0] * self.sym_len, dtype=complex)
        for s in range(data_syms.shape[0]):
            out[s * self.sym_len : (s + 1) * self.sym_len] = self._symbol(data_syms[s])
        return out

    # ------------------------------------------------------------------ 16-FSK
    def mfsk_bins_for(self, m_tones: int) -> tuple[np.ndarray, np.ndarray]:
        """(carrier bins, positions within ``active``) for an M-tone alphabet.

        Eight tones are spaced two bins apart on the narrow profiles: with a
        rectangular symbol the bins are only orthogonal at exact symbol timing, so
        doubling the spacing costs 164 Hz of a 352 Hz band and buys tolerance to
        the timing estimate.
        """
        got = self._tone_cache.get(int(m_tones))
        if got is None:
            if m_tones == 8 and self.active.size >= 15:
                bins = self.active[::2][:8]
            else:
                bins = self.active[: int(m_tones)]
            got = (bins, np.searchsorted(self.active, bins))
            self._tone_cache[int(m_tones)] = got
        return got

    def modulate_mfsk(self, tones: np.ndarray, m_tones: int = 16) -> np.ndarray:
        """(S,) tone indices -> waveform with exactly one active carrier each."""
        tones = np.atleast_1d(np.asarray(tones, dtype=int))
        pos = self.mfsk_bins_for(int(m_tones))[1]
        out = np.empty(tones.size * self.sym_len, dtype=complex)
        vals = np.zeros(self.active.size, dtype=complex)
        for s_, t in enumerate(tones):
            vals[:] = 0.0
            vals[int(pos[int(t)])] = 1.0
            out[s_ * self.sym_len : (s_ + 1) * self.sym_len] = self._symbol(vals, use_pilots=False)
        return out

    def demodulate_mfsk(self, rx: np.ndarray, n_syms: int, m_tones: int = 16) -> np.ndarray:
        """Non-coherent detection: normalised tone energies, shape (S, mfsk_n).

        No equalisation and no pilots: the receiver never needs the channel
        phase, which is the whole point of the mode.  Dividing by the per-symbol
        median energy normalises the LLR scale, since 15 of the 16 tones carry
        noise only.
        """
        rx = np.asarray(rx)
        Y = np.empty((n_syms, self.n_fft), dtype=complex)
        for s_ in range(n_syms):
            seg = rx[s_ * self.sym_len + self.cp : s_ * self.sym_len + self.sym_len]
            Y[s_] = np.fft.fft(seg) if seg.size >= self.n_fft else 0.0
        E = np.abs(Y[:, self.mfsk_bins_for(int(m_tones))[0]]) ** 2
        med = np.median(E, axis=1, keepdims=True)
        return E / np.maximum(med, 1e-12)

    # ----------------------------------------------------------- demodulation
    def _smooth_pilots(self, Hp: np.ndarray) -> np.ndarray:
        """Smooth the pilot channel estimates across pilots, then across symbols.

        Raw pilot estimates are noisy, and interpolating straight from them costs
        about 2.0 dB of EVM at any practical S/N (measured: 120 QPSK symbols over
        AWGN, excess EVM against perfect CSI).  Smoothing averages the noise down.

        The two axes are widened differently, because the channel treats them
        differently (measured on the wide QPSK 1/4 rung, block error rate):

        * Across pilots (frequency) stays a 3-tap average.  Pilot spacing is 4
          bins (94 Hz), so three pilots span ~188 Hz, inside the coherence
          bandwidth of a 1-3 ms path.  Widening this axis helps a flat AWGN
          channel a lot but roughly doubles the error rate on a dispersive 'poor'
          path (13% -> 23% at +1 dB): a wide frequency kernel averages across
          frequency-selective fades, which is exactly what must not happen.

        * Across symbols (time) uses a 5-tap binomial.  Five symbols are ~240 ms,
          still far inside the ~1 s fading coherence time, so widening this axis
          only averages noise -- it never smears real fading.  It halves the AWGN
          error rate near threshold (30% -> 16% at -5.5 dB) and is neutral on the
          dispersive paths.  A segment too short for five taps falls back to three
          (the repeated header); a two-symbol header skips the time average.
        """
        k3 = np.array([0.25, 0.5, 0.25])
        P = np.pad(Hp, ((0, 0), (1, 1)), mode="edge")
        Hs = k3[0] * P[:, :-2] + k3[1] * P[:, 1:-1] + k3[2] * P[:, 2:]
        n = Hs.shape[0]
        if n >= 5:
            k5 = np.array([1.0, 4.0, 6.0, 4.0, 1.0]) / 16.0
            T = np.pad(Hs, ((2, 2), (0, 0)), mode="edge")
            Hs = (k5[0] * T[:-4] + k5[1] * T[1:-3] + k5[2] * T[2:-2]
                  + k5[3] * T[3:-1] + k5[4] * T[4:])
        elif n >= 3:
            T = np.pad(Hs, ((1, 1), (0, 0)), mode="edge")
            Hs = k3[0] * T[:-2] + k3[1] * T[1:-1] + k3[2] * T[2:]
        return Hs

    def demodulate(
        self, rx: np.ndarray, n_syms: int, per_cell: bool = False
    ) -> tuple[np.ndarray, float | np.ndarray, float]:

        """Return (equalised data symbols (S,n_data), noise var, SNR dB).

        With ``per_cell`` the variance is the ``(S, n_data)`` array a cell's
        signal should be judged by, ``var * mean(|H|^2) / max(|H|^2, ...)``: it
        grows where the channel is weak, which is what the C++ receiver feeds its
        demapper.  The scalar return is the average-power reference and is what
        the reported S/N is computed from.

        Drift (sample-clock difference) is tracked in ``demodulate_scalar``,
        whose flat gain is what a long-window ramp actually damages; the
        per-symbol estimates here already follow the ramp through the pilots
        (a data carrier interpolates between pilots two bins away, and the
        ramp changes 2*pi*drift*t*4*bin across that gap — sub-degree over a
        frame), and rotating before the complex interpolation would corrupt
        the estimate on rippled channels: rotate-then-interpolate is not the
        interpolation of the rotation.
"""
        rx = np.asarray(rx)
        Y = np.empty((n_syms, self.n_fft), dtype=complex)
        for s in range(n_syms):
            seg = rx[s * self.sym_len + self.cp : s * self.sym_len + self.sym_len]
            if seg.size < self.n_fft:
                Y[s] = 0.0
                continue
            Y[s] = np.fft.fft(seg)
        Hp = Y[:, self.pilots] / self.pilot_syms[None, :]
        Hs = self._smooth_pilots(Hp)
        Hd = np.empty((n_syms, self.n_data), dtype=complex)
        for s in range(n_syms):
            Hd[s] = np.interp(self.data, self.pilots, Hs[s].real) + 1j * np.interp(
                self.data, self.pilots, Hs[s].imag
            )
        X = Y[:, self.data] / np.where(np.abs(Hd) < 1e-12, 1e-12, Hd)
        # Noise estimate from the 3-point curvature of the pilot channel estimate:
        # for a smooth channel the residual is dominated by noise (factor 1.5).
        if self.n_pilots >= 3:
            res = Hp[:, 1:-1] - 0.5 * (Hp[:, :-2] + Hp[:, 2:])
            var_h = float(np.mean(np.abs(res) ** 2) / 1.5)
        else:  # pragma: no cover
            var_h = 1.0
        # The residual lives in channel units; equalisation divides it out, so
        # refer it to the mean channel power before using it for LLR scaling.
        hpow = float(np.mean(np.abs(Hp) ** 2)) or 1.0
        var = max(var_h / hpow, 1e-12)
        post = float(np.mean(np.abs(X) ** 2))
        snr_db = 10.0 * np.log10(max(post / var - 1.0, 1e-4))
        if per_cell:
            h2 = np.abs(Hd) ** 2
            hpow = float(np.mean(h2)) or 1.0
            # floor relative to the mean power: a null estimates no channel, so
            # its cells are worth at most -30 dB of a normal one (as in cpp/).
            return X, var * hpow / np.maximum(h2, hpow * 1e-3), snr_db
        return X, var, snr_db

    def demodulate_scalar(self, rx: np.ndarray, n_syms: int) -> tuple[np.ndarray, float, float]:
        """Return (equalised data symbols (S,n_data), noise var, SNR dB) with
        ONE complex gain for the whole window, plus a sub-window phase fit.

        The deep-SNR rescue path's equaliser.  A single gain is the coherent
        mean of every pilot in the window -- hundreds of observations on a
        repeated header -- and the LLR scale is the pilot-residual variance
        referred to that gain.  Per-symbol and per-cell estimates are
        noise-dominated below about -10 dB: measured at -12 dB on AWGN, the
        per-symbol Hd division leaves ~3.5x the residual of the raw bins, and
        an r16 header with a genie CFO decodes 18/20 through the window gain
        against 0/20 through per-symbol Hd.  The flat-channel model is wrong
        on dispersive paths -- that is what ``demodulate`` is for; this exists
        for the deep fallback, where it moves the r16 rung's floor from
        -8.5 dB to -11 dB (FER 0.10, 200 frames).

        What the flat gain cannot absorb is RESIDUAL CFO drift across a long
        window: the phase rotates by whole cycles between the first and last
        symbol, |G| suffers sinc loss, and the tail symbols land at the wrong
        phase (measured: a 4-block r16 frame at -12 dB lost two thirds of its
        frames to this).  A per-SYMBOL tracker fails -- at these depths a
        pilot's phase is effectively uniform noise and the fitted slope goes
        random, which injects a ramp that destroys every frame (measured:
        FER 30% -> 98% at -13 dB).  The fix estimates phase where pilot
        averaging still works: split the window into <=16 sub-windows of >=8
        symbols, take one flat gain per sub-window (hundreds of pilots, phase
        noise ~7 deg), least-squares-fit a straight line to the unwrapped
        sub-window phases, and derotate every symbol by that line before the
        gain division.  The fit is bounded to the no-wrap limit of one
        sub-window and collapses to plain flat gain when the estimate is
        garbage or the window is too short.  Measured (60f, same seeds):
        r16 -13/-13.5/-14 FER 30/48/77% -> 10/18/47%, 4-block r16 -12 67% ->
        0%, r64 -18.5 12% -> 3%, no regression anywhere; ~1.2x wall clock.
        """
        rx = np.asarray(rx)
        Y = np.empty((n_syms, self.n_fft), dtype=complex)
        for s in range(n_syms):
            seg = rx[s * self.sym_len + self.cp : s * self.sym_len + self.sym_len]
            if seg.size < self.n_fft:
                Y[s] = 0.0
                continue
            Y[s] = np.fft.fft(seg)
        Hp = Y[:, self.pilots] / self.pilot_syms[None, :]
        # Residual-CFO slope from sub-window gains (see docstring).  The
        # sub-windows use linspace edges so odd window lengths are covered too;
        # the original code required n_syms % W == 0 and silently skipped the
        # fit when it failed.  Divisible windows keep the exact equal slices.
        T = self.sym_len / self.fs
        W = min(16, max(1, n_syms // 8))
        df = 0.0
        edges = np.linspace(0, n_syms, W + 1).astype(int)
        sub_ok = W >= 2 and np.all(np.diff(edges) >= 2)
        if sub_ok:
            Hw = np.array([Hp[edges[i] : edges[i + 1]].mean(axis=0) for i in range(W)])
            Hs = Hw.mean(axis=1)  # the per-sub-window flat gain (scalar)
            ts = (edges[:-1] + np.diff(edges) / 2.0).astype(float) * T
            ph = np.unwrap(np.angle(Hs))
            wt = np.abs(Hs)
            tbar = float(ts.mean())
            pbar = float(np.average(ph, weights=wt))
            den = float(np.sum(wt * (ts - tbar) ** 2))
            if den > 0.0:
                df = float(np.sum(wt * (ts - tbar) * (ph - pbar))) / den
                per = int(np.min(np.diff(edges)))
                lim = np.pi / (per * T)  # one sub-window must stay inside pi
                df = 0.0 if abs(df) > 2.0 * lim else float(np.clip(df, -lim, lim))
        rot = np.exp(-1j * df * (np.arange(n_syms) * T))
        Hpc = Hp * rot[:, None]
        G = Hpc.mean()
        if abs(G) < 1e-9:
            return np.zeros((n_syms, self.n_data), dtype=complex), 1.0, -40.0
        X = Y[:, self.data] * rot[:, None] / G
        var = max(float(np.mean(np.abs(Hpc - G) ** 2)) / float(np.abs(G) ** 2), 1e-12)
        post = float(np.mean(np.abs(X) ** 2))
        snr_db = 10.0 * np.log10(max(post / var - 1.0, 1e-4))
        return X, var, snr_db

    # --------------------------------------------------------------------
    # Adaptive time-model CIR equaliser (E11b item 1).  Gated behind
    # Modem.cir_equalize (default False): the production per-cell chord
    # interpolator stays the default until the C++ port and the 200-frame
    # revalidation land -- see results/e11b_dispersion_campaign.md.

    CIR_TAPS = 13   # 0..2.19 ms at 1/(2B) spacing: covers the 1-2 ms echoes
    CIR_RIDGE = 1e-2

    @staticmethod
    def _cir_fit(Hw, beta, V, lam):
        """Least squares for the per-tap line model h_k(t) = a_k + b_k*beta.

        Hw is (nw, P) pilot channel samples, beta the normalised symbol times
        in [-1, 1], V the (P, K) pilot delay dictionary, lam the ridge.  The
        normal equations must carry the nw factor: rhs sums over symbols while
        V^H V is the per-symbol Gram (a missing nw scaled the fit ~nw x --
        measured: reported snr -40 dB, every point 0/20).
        """
        nw = Hw.shape[0]
        K = V.shape[1]
        m1 = float(beta.sum())
        m2 = float((beta ** 2).sum())
        S0 = V.conj().T @ V
        A = nw * np.block([[S0, m1 * S0], [m1 * S0, m2 * S0]])
        A[np.diag_indices_from(A)] += lam
        VHp = V.conj().T @ Hw.T
        c = np.linalg.solve(A, np.concatenate([VHp.sum(axis=1), VHp @ beta]))
        return c[:K], c[K:]

    def cir_equalize(self, rx, n_syms):
        """(X, var_cell (S,D), snr_db): sub-window CIR with a per-tap time model.

        Same contract as demodulate(per_cell=True).  Each sub-window fits a
        delay-domain channel (CIR_TAPS taps at 1/(2B)) whose complex tap gains
        follow a line over the sub-window, h_k(t) = a_k + b_k*t -- the linear
        term tracks the 2-path interference pattern's rotation, which a static
        fit smears (measured: a static W=8 fit loses on Doppler alone, 16->9
        at fd=1 Hz with no delay spread; the line model recovers parity).

        Sub-window size is selected per window by held-out pilot prediction
        error between W=2 and W=8 (every 4th pilot held out); W=8 wins only
        when its held-out error is strictly lower -- ties go to the smaller,
        more drift-robust window (ties measured rare, 0-3 windows per 20
        frames; the strict rule matched the tie-to-W8 rule at every battery
        point and is the one that ships).

        Measured (20 frames/point, two seed families): good-path full decode
        mcs7@+8 4->16, 16QAM-3/4@+12 0->18..20; moderate never below base
        (worst -1); AWGN identical; deep points unchanged (they are
        estimation-noise-bound: a K-tap fit at -13 dB channel S/N carries
        ~1.4*|H| error vs the flat gain's ~0.1*|H|).
        """
        rx = np.asarray(rx)
        Y = np.empty((n_syms, self.n_fft), dtype=complex)
        for s in range(n_syms):
            seg = rx[s * self.sym_len + self.cp : s * self.sym_len + self.sym_len]
            if seg.size < self.n_fft:
                Y[s] = 0.0
                continue
            Y[s] = np.fft.fft(seg)
        Hp = Y[:, self.pilots] / self.pilot_syms[None, :]  # (S, P)
        tau = np.arange(self.CIR_TAPS) / (2.0 * self.bandwidth_hz)
        fp = self.fs / self.n_fft
        Vp = np.exp(-2j * np.pi * np.outer(self.pilots * fp, tau))
        Vd = np.exp(-2j * np.pi * np.outer(self.data * fp, tau))
        P = len(self.pilots)
        S = n_syms

        def betas(nw):
            idx = np.arange(nw)
            return (idx - (nw - 1) / 2.0) / max((nw - 1) / 2.0, 1e-9)

        # held-out selection between W=2 and W=8
        w = 2
        var_hold = None
        if S >= 4:
            val = np.arange(3, P, 4)
            tr = np.setdiff1d(np.arange(P), val)

            def heldout(ww):
                tot = 0.0
                cnt = 0
                for s0 in range(0, S, ww):
                    nw = min(ww, S - s0)
                    if nw < 2:
                        continue
                    Hw = Hp[s0 : s0 + nw, tr]
                    a, b = self._cir_fit(Hw, betas(nw), Vp[tr],
                                         self.CIR_RIDGE * P * nw)
                    pred = np.array(
                        [Vp[val] @ (a + betas(nw)[j] * b) for j in range(nw)]
                    )
                    tot += float(np.mean(np.abs(Hp[s0 : s0 + nw][:, val] - pred) ** 2))
                    cnt += 1
                return tot / max(cnt, 1)

            e2 = heldout(2)
            e8 = heldout(8)
            if e8 < e2:
                w, var_hold = 8, e8
            else:
                var_hold = e2

        # final fits on all pilots, equalise; variance from the held-out
        # prediction error when available (see below)
        Hd = np.empty((S, len(self.data)), dtype=complex)
        resid = []
        for s0 in range(0, S, w):
            nw = min(w, S - s0)
            beta = betas(nw)
            a, b = self._cir_fit(Hp[s0 : s0 + nw], beta, Vp,
                                 self.CIR_RIDGE * P * nw)
            for j in range(nw):
                Hj = a + beta[j] * b
                Hd[s0 + j] = Hj @ Vd.T
                resid.append(np.abs(Hp[s0 + j] - Vp @ Hj) ** 2)
        resid = np.concatenate([r.ravel() for r in resid])
        # Variance source (advisor probe, adopted): the HELD-OUT prediction
        # MSE at the selected window -- the error an unseen pilot cell sees,
        # estimation noise included, no dof fudge.  The pooled training
        # residual understates the data-cell error while the fit drifts; that
        # miscalibration was the moderate@+10 -2 (measured: held-out
        # variance closes it to base, 146/200, at no good-path cost, 154 vs
        # 155).  Tiny windows (S < 4) have no held-out estimate and keep the
        # training residual with the pooled 2K dof correction.
        if var_hold is not None:
            var_h = var_hold
        else:
            var_h = float(resid.mean() * (S * P) / max(S * P - 2 * self.CIR_TAPS, 1))
        hpow = float(np.mean(np.abs(Hp) ** 2)) or 1.0
        var = max(var_h / hpow, 1e-12)
        X = Y[:, self.data] / np.where(np.abs(Hd) < 1e-12, 1e-12, Hd)
        post = float(np.mean(np.abs(X) ** 2))
        snr_db = 10.0 * np.log10(max(post / var - 1.0, 1e-4))
        h2 = np.abs(Hd) ** 2
        hp2 = float(np.mean(h2)) or 1.0
        return X, var * hp2 / np.maximum(h2, hp2 * 1e-3), snr_db

    # -------------------------------------------------------------------- sync
    def acquire(
        self,
        rx: np.ndarray,
        max_cfo_hz: float = 90.0,
        coarse_step_hz: float = 8.0,
        decim: int = 4,
    ) -> tuple[int, float] | None:
        """Find (frame start sample, carrier frequency offset in Hz)."""
        rx = np.asarray(rx)
        pre = self.preamble
        if rx.size < pre.size + 8:
            return None
        # --- coarse: decimated full search
        rxd = _decimate(rx, decim)
        pred = _decimate(pre, decim)
        fsd = self.fs / decim
        idx = np.arange(rxd.size)
        best = (-1.0, 0.0, 0)
        combined = None
        for f in np.arange(-max_cfo_hz, max_cfo_hz + 1e-9, coarse_step_hz):
            y = rxd * np.exp(-2j * np.pi * f * idx / fsd)
            c = np.abs(fftconvolve(y, pred[::-1].conj(), mode="valid"))
            if combined is None:
                combined = c.copy()
            else:
                np.maximum(combined, c, out=combined)
            i = int(np.argmax(c))
            if c[i] > best[0]:
                best = (float(c[i]), float(f), i * decim)
        if best[0] <= 0 or combined is None:
            return None
        # A frame whose header is repeated has several near-equal correlation
        # peaks.  Taking the global maximum can lock onto a later copy: a
        # repeated-header ACK at 0 dB put the maximum at sample 5772, about 40
        # symbols in, and the receiver never saw the real preamble at 0.  Take
        # the earliest peak that is at least half the strongest instead.
        strong = np.nonzero(combined >= 0.5 * best[0])[0]
        i0 = int(strong[0]) * decim if strong.size else best[2]
        # --- fine: full-rate search on a window around the earliest peak
        lo = max(0, i0 - 3 * self.sym_len)
        hi = min(rx.size, i0 + 4 * self.sym_len)
        seg = rx[lo:hi]
        if seg.size < pre.size:
            return None
        sidx = np.arange(lo, hi)
        # CFO-collapsed surface: combined[i] is the strongest correlation at
        # position i over the whole CFO grid, pos_f[i] the CFO achieving it.
        # Re-search the whole CFO range here.  The coarse winner can belong to
        # a false peak, so its frequency is not a safe starting point.
        combined = None
        pos_f = None
        for f in np.arange(-max_cfo_hz, max_cfo_hz + 1e-9, 1.0):
            y = seg * np.exp(-2j * np.pi * f * sidx / self.fs)
            c = np.abs(fftconvolve(y, pre[::-1].conj(), mode="valid"))
            if combined is None:
                combined = c.copy()
                pos_f = np.full(c.size, f)
            else:
                m = c > combined
                combined = np.where(m, c, combined)
                pos_f = np.where(m, f, pos_f)
        # Earliest peak wins -- the same rule as the coarse stage, for the
        # same reason.  The fine stage used to take the global maximum over
        # this window, and at deep SNR the true preamble peak sits at only
        # 0.55-1.0x the window maximum (measured at -15 dB), so a noise peak
        # inside the wide window drags the answer off the true start: at
        # -14 dB, 9 of 24 frames locked onto noise peaks +400..+1100 samples
        # away even when the coarse stage had the correct start.  The earliest
        # peak at least half the window maximum cannot be dragged: the +1
        # sample autocorrelation sidelobe (0.91x) never precedes the peak that
        # spawns it.  Measured start recovery at -13/-14/-15 dB: 24/24 with
        # this rule vs 17/15/10 with the global max; end-to-end rescue rate
        # through the full chain then matches the true-start genie bound.
        wmax = float(combined.max())
        strong = np.nonzero(combined >= 0.5 * wmax)[0]
        i = int(strong[0]) if strong.size else int(np.argmax(combined))
        start = lo + i
        # Deliberately *not* refined further.  The matched filter's peak is flat
        # over the guard interval, so ``start`` can land a sample or two either
        # side of the true boundary; measured on the 492 Hz profile at 1 dB the
        # raw bit error rate was identical (about 5 %) at -1, 0 and +1 samples, so
        # the alignment does not need to be exact -- what broke those frames was
        # the receiver treating a one-sample overrun as a truncated capture (see
        # ``Modem.receive``).
        return int(start), float(pos_f[i])

    def dense_retry_candidates(
        self, rx: np.ndarray, exclude_start: int, kmax: int = 2
    ) -> list[tuple[int, float]]:
        """Full-rate retry candidates after a header miss (mid-capture onset).

        A frame that arrives after a noise prefix defeats the earliest-peak
        rule: at operating depth the prefix's noise correlations put ~900
        decimated lags above half the max (measured on the shifted-onset
        capture: 0.87x noise peaks in the first 150 samples), and the
        decimated surface's own global best sat on noise (lag 552) while the
        true peak waited at lag 5000.  A full-rate scan ranks the truth
        first on that capture (1.000x max, zero lags above it), but the
        earliest rule still prefers the prefix noise there -- so the retry
        orders by strength instead: the strongest full-rate peak first, then
        the earliest lag at half the max, each at least one symbol away from
        the excluded start and from every accepted candidate.  The CFO is
        the scan's per-lag argmax.  Bounded at ``kmax`` candidates.
        """
        rx = np.asarray(rx)
        if rx.size < self.preamble.size + 8:
            return []
        idx = np.arange(rx.size)
        combined = None
        pos_f = None
        for f in np.arange(-90.0, 90.0 + 1e-9, 8.0):
            y = rx * np.exp(-2j * np.pi * f * idx / self.fs)
            c = np.abs(fftconvolve(y, self.preamble[::-1].conj(), mode="valid"))
            if combined is None:
                combined = c.copy()
                pos_f = np.full(c.size, f)
            else:
                m = c > combined
                combined = np.where(m, c, combined)
                pos_f = np.where(m, f, pos_f)
        best = float(combined.max())
        if best <= 0 or combined is None or pos_f is None:
            return []
        order = [int(np.argmax(combined))]
        strong = np.nonzero(combined >= 0.5 * best)[0]
        order.extend(int(i) for i in strong)
        out: list[tuple[int, float]] = []
        for i in order:
            s = int(i)
            if abs(s - exclude_start) < self.sym_len:
                continue
            if any(abs(s - t[0]) < self.sym_len for t in out):
                continue
            out.append((s, float(pos_f[s])))
            if len(out) >= kmax:
                break
        return out

    def derotate(self, rx: np.ndarray, cfo_hz: float) -> np.ndarray:
        n = np.arange(np.asarray(rx).size)
        return np.asarray(rx) * np.exp(-2j * np.pi * cfo_hz * n / self.fs)

    # ------------------------------------------------------------ bit plumbing
    def bits_to_symbols(self, bits: np.ndarray, bps: int) -> np.ndarray:
        """(S*n_data*bps) bits -> (S, n_data) complex symbols, carrier-major."""
        from .qam import qam

        bits = np.asarray(bits, dtype=np.uint8).ravel()
        if bits.size % (self.n_data * bps):
            raise ValueError("bit count does not fill whole OFDM symbols")
        s_count = bits.size // (self.n_data * bps)
        grid = bits.reshape(s_count * self.n_data, bps)
        syms = qam(bps).map_bits(grid)
        return syms.reshape(s_count, self.n_data)

    def symbols_to_llr(self, syms: np.ndarray, bps: int, noise_var) -> np.ndarray:
        """(S, n_data) equalised symbols -> bits in the same order as above.

        ``noise_var`` is either the scalar variance ``demodulate`` returns or the
        ``(S, n_data)`` per-cell variance from ``demodulate(..., per_cell=True)``.
        With per-cell scaling a faded carrier's bits carry less weight, so a deep
        frequency null no longer feeds the decoder confident wrong bits -- this is
        the payload path the C++ receiver has always used and the Python receiver
        did not.  Measured on ``channel.py``'s moderate path (6-block burst, 16
        frames per point): 96/96 blocks decoded at 30, 22 and 16 dB channel S/N,
        against 65, 64 and 53 of 96 with the scalar variance.
        """
        from .qam import qam

        syms = np.asarray(syms)
        coder = qam(bps)
        var_arr = np.asarray(noise_var)
        if var_arr.ndim < 2:
            return coder.demap(syms.ravel(), float(var_arr)).ravel()
        if var_arr.shape != syms.shape:
            raise ValueError(f"per-cell variance {var_arr.shape} does not match symbols {syms.shape}")
        # demap at unit variance, then scale every bit's LLR by its own cell
        return (coder.demap(syms.ravel(), 1.0) / np.repeat(var_arr.reshape(-1, 1), bps, axis=1)).ravel()
