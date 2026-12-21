# E11b: dispersion campaign — scope (planned, not started)

Scoped after the E11 measurements and the two advisor reviews (2026-12-20).
Nothing here is shipped; this is the work plan and the gates it must pass.

## Measured background (why this campaign exists)

1. **Healthy rungs under dispersion fail on the payload.** mcs7 at +8 dB (its
   own AWGN threshold) decodes 2/10 under the repo's "good" Watterson path,
   header 10/10, payload 2/10.  Root cause measured: per-cell chord
   interpolation of pilots across a 5.5-cycle phase ripple (68°/pilot → 8.2 %
   EVM) plus the 3-point-curvature noise estimator reading ripple as noise.
   A joint delay-dictionary (CIR) equaliser prototype reconstructs H to 0.4 %
   EVM noise-free and lifts the point 2/10 → 7/10 with AWGN untouched.
2. **Deep rungs under dispersion fail on the header.** r16 at −13 under the
   good path: header 4/20, and payload 0 blocks even on the frames whose
   header survived.  No payload-side change can reach them; the deep points
   of the fading survey (100 % FER moderate/poor) are header-bound.
3. **Channel-model fidelity caveat.** `Channel`'s p_in/p_out normalisation
   cancels the static *amplitude* ripple exactly for single-tone excitation
   (measured |H| = 1.0003 flat, phase preserved): the presets impart
   phase-only dispersion, while real Watterson paths notch amplitude too.

## Work items, in order

> **STATUS 2026-12-20 (E11b-0 executed, gate MISSED → re-scope triggered):**
> see "E11b-0 results" below.  Item 1's battery ran alongside and PASSED its
> adoption gate with the W=2 time-model variant on two seed families.
> Items 2–3 are closed at depth: the deep points are estimation-noise-bound,
> not equaliser-bound — no K-tap channel fit can pay for its estimation noise
> at −13 dB channel S/N (measured: sub-window fit error ≈1.4·|H| vs flat-gain
> pooling ≈0.1·|H|).  Deep header work must find a different lever.

- **E11b-0 — the repeated header as free channel sounding (first experiment).**
  The header repeats hr ∈ {1..64} times: at depth that is hr redundant pilot
  sets, so a CIR fit pooled over the whole header window gets hr× noise
  averaging exactly where single-symbol pilots are noise-dominated.  This is
  the candidate that connects the two failure mechanisms (ChatGPT's addition).
  *Pre-committed gate:* hr-combined pilot CIR lifts r16 @ −13 good-path header
  from 4/20 to ≥ 12/20.  If it misses, items 2–3 are re-scoped before any
  code moves.
- **Item 1 — CIR equalisation for the healthy MCS family.** Promote the E11
  prototype out of /tmp into a gated per-cell variant.  *Gate:* ≥ 20 pp at ≥ 2
  fading points on healthy rungs, ≤ 2 pp AWGN regression, C++ parity.
- **Item 2 — pilot-based header channel estimation under dispersion** (E11b-0
  becomes the header path).  *Gate:* the deep fading points move: r16 @ −13
  good ≥ 40 %, moderate/poor deep points ≥ +20 pp over the survey numbers.
- **Item 3 — noise estimation that does not read ripple** (replace/augment the
  3-point curvature estimator with a smooth/delay-domain residual).  *Gate:*
  LLR honesty check — reported SNR within ±1.5 dB of channel at fading points.
- **Item 4 — channel fidelity: the normalisation question.** Investigate
  p_in/p_out (restore amplitude notches, or document the convention and add a
  notched preset).  *Cost:* every historical fading-table number is invalidated
  if the convention changes — the 9-point survey must be re-measured.  AWGN
  tables are unaffected (single-tap preset → the scalar is 1 by construction).
- **Item 5 — joint header/payload channel-model evaluation + Python/C++
  parity ports** of whatever items 0–3 adopt.

## E11b-0 results (executed 2026-12-20)

**Gate: MISSED, paired n=60.** r16@−13 header decode: good 27/60 base =
27/60 pooled-CIR; moderate 8/60 = 8/60.  Gate needed ≥36/60.  Mechanism (not
a tuning failure): at −13 dB channel S/N the per-pilot SNR is ≈−13 dB, so a
24-tap fit over one 8-symbol sub-window (232 observations) carries ≈1.4·|H|
estimation error while the flat gain pooling the whole window (1856
observations, 1 parameter) carries ≈0.1·|H|.  Frequency selectivity cannot
pay for that noise cost; the deep points are estimation-noise-bound.

**hr curve (every header decode attempt logged, main loop + rescue):**
success peaks at the native hr=16 (1.54 s span; 26/184 good, 8/224 moderate)
and collapses at hr=32 (0/177, 0/180) — pooling past ~1.5 s smears against
the fading coherence time, confirming the sub-window design premise and
killing the E11-style full-window fit for a second, independent reason.

**Controls (all clean):** AWGN same-rung neutrality 60/60, 60/60, 30/30,
28/30 (identical base vs CIR); deep fading points unchanged (10/3, 4/0 both
stacks); channel normalisation untouched per review.

**Item-1 battery (healthy rungs × fading) — the surprise:** sub-window CIR
is a healthy-rung tool.  Static K=24: good-path wins (mcs7@+8 4→16/20,
16QAM-3/4@+12 0→12/20) but moderate regressions (15→8, 18→11, 8→2).  W sweep
(W∈{2,4,8,16}) showed sub-window size alone cannot fix moderate.  The
drift-aware fix — per-tap first-order time model h_k(t)=a_k+b_k·t, K=13
(26 parameters vs 232 observations) — recovers moderate at W=2:

| point (full decode /20)      | base | W8 timed | W2 timed |
|------------------------------|------|----------|----------|
| moderate mcs7@+8             | 3    | 4        | 5        |
| moderate mcs7@+10            | 15   | 10       | **16**   |
| moderate mcs7@+12            | 18   | 14       | **18**   |
| moderate 16QAM-3/4@+14       | 8    | 4        | 6 (amb.) |
| good mcs7@+8                 | 4    | 17       | **14**   |
| good 16QAM-3/4@+12           | 0    | 20       | **10**   |

Fresh seeds (rng 2000+s / channel 6000+s) confirmed: W2 never below base on
moderate (12 vs 13, 17 vs 17, 9 vs 9, 2 vs 1), +40 pp and +70 pp on the two
good points, AWGN neutral (40/40, 15/20 identical).  W8's moderate regression
reproduced (−4…−7 pp) → W8 blocked by the red line; **W2 timed passes the
item-1 adoption gate** (≥20 pp at ≥2 fading points, ≤2 pp AWGN).
Adaptive W (held-out-pilot selection per sub-window) is the optional
refinement that could recover W8's extra good-path gains.

**Port notes for any future C++ work:** (1) LLR scale conventions differ 13×
between the scalar (rescue) and per-cell paths — mixing them diverges the
rescue LDPC (measured: conv=False at 300 iters, mean|llr| 41 vs 1.4); (2) the
time-model normal equations must carry the sub-window symbol count (a missing
nw factor scaled the fit ~nw× — reported snr −40 dB, every point 0/20);
(3) pooled-fit residual variance needs the pooled dof correction,
S·P/(S·P−2K), not P/(P−K).

## Test matrix (for review)

| axis | values |
|---|---|
| stacks | Python + C++ (parity: same-IQ comparisons, E10 method) |
| presets | awgn, good, moderate, poor |
| rungs | mcs7 @ +8 (healthy), r16 @ −13, r32 @ −16.5, r64 @ −19 (deep), 4-block r16 @ −12 |
| frames | 60/point (survey scale); 200/point re-validation of any AWGN claim |

## Red lines (non-negotiable)

- The measured AWGN floors stand: r16 −13.0, r32 −16.0, **r64 −19.0** — no
  change may sacrifice the deep-AWGN capability to improve a channel
  condition (re-validate the 200-frame protocol at campaign end).
- The CIR equaliser stays optional/gated until it demonstrates at multiple
  operating points without harming AWGN.
- r128 rejected (airtime ≈ 37.6 s/frame); no frame-duration doubling for 3 dB.

## Deferred, decided

- **Stereo I/Q VAC:** deferred (both reviews agree).  The +3.01 dB mono fold
  is inherent to real-audio transport; stereo I/Q + polyphase + s16 measures
  −0.32 dB in-band with −17.6 dB residual — technically sound, zero
  over-the-air gain on real SSB/SDR mono bridges.  Revisit only when a
  reliable virtual-audio I/Q connection becomes an integration requirement.
- **E12 (mid-capture onset):** resolved — see results/thresholds_awgn.md.
