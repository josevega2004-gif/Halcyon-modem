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
