# Halcyon modem — adaptive CIR equalisation and CRC arbitration

*A plain-language summary of the E11b campaign. Everything below was
measured; the full evidence, pre-committed criteria, and negative results
are in `results/e11b_dispersion_campaign.md`, with batteries reproducible
from the scripts named there.*

## What Halcyon is

Halcyon is a narrow-band HF data modem (Python reference implementation
plus a C++ port) designed for unattended operation over real ionospheric
channels: multipath with moving echoes, Doppler, and fading that varies
frame to frame. It transmits in rungs from very deep (64-fold repetition,
works at about −19 dB SNR) up to 16-QAM, with LDPC coding and per-block
CRC-16 acceptance.

## The problem E11b attacked

The standard receiver equalises each subcarrier's channel estimate by
interpolating ("chord" interpolation) between pilot measurements. On fast-
fading channels the channel rotates *during* a frame, and interpolation
cannot track that rotation. The E11b idea: fit a small channel impulse
response model — 13 delay-domain taps, each with a linear time model —
and equalise with the fitted model instead.

## What the measurements showed

Tested on four independent simulated channel families (200 frames per
point, fixed seeds, every number reproducible):

- **Good channels: huge gains.** Full-frame decode goes from ~4–8% to
  ~78% (+136…+157 percentage points). The time model tracks echo rotation
  that interpolation cannot.
- **AWGN: exactly neutral.** Frame-for-frame identical at every operating
  point, including the deep red line (64-fold repetition at −19.0 dB).
  Nothing is given up when there is nothing to fix.
- **Fading channels: a small real loss.** Pooling 800 frames per point
  across families, always-on CIR lost 1.9 points at moderate fading
  (p = 0.034, statistically real) and 1.75 at fast fading. A three-arm
  decomposition attributed it to the time model itself, not the selection
  machinery.

Two fixes were tried and one worked:

1. **A better selection criterion (tried, rejected by measurement).** The
   built-in criterion picked windows by pilot-prediction error; inspection
   showed it tested frequency interpolation, not the temporal prediction
   where the model is fragile. Replacing it with a symbol-holdout
   criterion made things strictly worse (it always preferred the shortest
   window, losing both the fading protection and the good-path gains).
   The recorded lesson: no prediction-error proxy on pilot cells can rank
   "use CIR" against "use the interpolator", because the parametric fit
   always wins an MSE comparison even where it loses the payload.
2. **CRC arbitration (adopted as the design).** Stop predicting which
   equaliser decodes better — try both and let the decoder decide.

## The arbitration design

- The normal receiver runs first. **If it decodes, CIR never runs** — a
  successful decode can never be made worse.
- If blocks still fail, one CIR attempt runs on the same signal window,
  accepted **per block** only where that block's CRC-16 passes.
- The result is the **union** of both paths.

Measured over the same four families:

| | normal receiver | + arbitration |
|---|---|---|
| good channels | 16–21 / 200 | **154–162 / 200** |
| moderate fading | 146–148 / 200 | **152–154 / 200** |
| fast fading | 118–129 / 200 | **127–134 / 200** |
| AWGN (all points) | — | **bit-identical** |

The fading loss is not mitigated — it is **excluded by construction**
(zero frames lost in every family, confirmed by paired counts), and the
union actually *adds* 2–4.5 points at the fading points.

## Safety properties (all measured or bounded)

- **False accepts:** an accepted wrong payload requires the LDPC decoder
  to converge to a valid *wrong* codeword **and** for the block CRC-16 to
  pass. Measured: **zero false accepts** in 1,769 real fading-regime CIR
  attempts (where 2 wrong-codeword convergences occurred — CRC caught
  both, as it caught the reference path's one) plus 120,000 synthetic
  noise blocks (zero wrong convergences in the deep-noise regime failing
  blocks occupy). Derived per-attempt false-accept bound at the fading
  points: ~2×10⁻⁸ to 5×10⁻⁸ — one expected event per ~5–16 years for an
  unattended receiver at 10⁴ failed blocks/day. These are bounds with
  stated assumptions, not measured probabilities; the adoption gate
  independently requires zero false accepts on real captures.
- **Timing:** healthy frames pay nothing. Deep-signal windows: median
  1.43 s vs 1.68 s without (CIR LLRs converge the LDPC earlier), max
  2.21 s against a 4.7 s budget. Pure-noise windows: CIR is never
  invoked (verified by instrumentation), so unattended timing is
  unchanged by construction.
- **ARQ interaction:** when blocks fail both paths, the stored soft
  priors for retransmission combining remain the normal path's; the
  combining path itself is tested with arbitration on.

## Status

- The feature ships **off by default** (`Modem.cir_rescue`; also available
  as always-on `--cir` for analysis). Pre-committed adoption gates passed
  on all four families before the default question was even discussed.
- The final adoption decision waits on a **field-capture series** (paired
  Halcyon TX/RX hardware, coordinated): the gate is now "no loss by
  construction on real captures, zero false accepts, timing inside budget,
  and a measured gain on at least one real capture" — parity on real
  channels keeps it opt-in; a gain flips the default.
- The C++ port is deliberately held until the field series reports: field
  captures are offline files the Python path decodes, the port is the
  expensive part, and a past porting bug argues for porting once, after
  adoption is decided.

*Contact: the campaign doc `results/e11b_dispersion_campaign.md` contains
every table, criterion, amendment, and negative result behind this
summary.*