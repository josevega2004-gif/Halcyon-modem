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
success peaks at the native hr=16 (1.54 s span; 26/184 good, 8/224 moderate).
The hr=32 zeros (0/177, 0/180) are a **mechanical artifact, not coherence
smear** — correction after review: `_rescue_header` tries every hr in the MCS
table descending, so on an r16 frame the hr=32/64 windows extend past the
transmitted 16-copy header into payload/noise and are CRC-doomed by
construction.  What survives: convergence occurs only at the hr matching the
transmitted geometry (by definition), and the sub-window design premise
stands on the healthy-rung results below.  A clean smear test beyond native hr
would need a synthetic hr=32 transmission with varied pooling spans — recorded
as optional, not run.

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

### Refinement: adaptive W2/W8 selection (executed 2026-12-20, review-gated)

W4-timed was measured first (cheapest test per review): **identical to W8 at
every battery point** — the healthy-rung payload windows are 4 symbols, so
min(4,4)=min(8,4)=4 and the two strategies are the same single fit.  It
therefore fails the pre-committed criteria (moderate below base, as W8).
The bounded refinement then ran: held-out-pilot selection (22 train / 7 held
out, every 4th pilot) between the W2 and W8 time-model strategies, per
demodulate window; ties within 2% prefer W8.

**Controls (the review's two additions, experiment-local presets):**

| control | base | W2t | W8t | adapt |
|---|---|---|---|---|
| flat_dop (1 tap, fd 1 Hz, no spread) @+12 | 16 | 16 | **9** | 16 |
| mod_fast (moderate geometry, fd ×1.5 = 1.5 Hz) @+10 | 12 | 13 | **4** | 13 |
| mod_fast @+12 | 16 | 16 | **6** | 16 |

W8-timed fails on Doppler alone — no delay spread needed — while W2/adaptive
degrade gracefully past the preset envelope.  The linear-in-time model's
validity range is comfortable at W=2 (0.38 s… 0.096 s sub-windows) and the
failure mode beyond it is parity-with-base, not catastrophe.

**Fresh seeds (rng 2000+s / ch 6000+s), adaptive vs base:**

| point (full /20) | base | adapt | (W2t / W8t for reference) |
|---|---|---|---|
| moderate mcs7@+8 | 1 | 2 | 2 / 0 |
| moderate mcs7@+10 | 13 | 12 | 12 / 9 |
| moderate mcs7@+12 | 17 | 17 | 17 / 11 |
| moderate 16QAM-3/4@+14 | 9 | 9 | 9 / 2 |
| good mcs7@+8 | 0 | **14** | 8 / 14 |
| good 16QAM-3/4@+12 | 0 | **18** | 14 / 19 |

Pre-committed criteria verdict: moderate not below base within the W2t
worst-case tolerance (−1 at one point) ✓; good-path gains ≥75% of W8t
(100% and 95%) ✓; AWGN identical (40/40, 40/40, 15/15 at r64@−19) ✓; deep
gate point unchanged (1=1) ✓; mod_fast control −2 (graceful) ✓.
**Adaptive W2/W8 is the adoption candidate**; W2-timed alone is the simpler
fallback if the selection machinery is judged not worth porting (fair share
of the W8t good-path gain: ~50–82% by point — 57%/74% on fresh seeds,
82%/50% on first seeds; the earlier "~85%" summary was wrong).

### Tie-rule sensitivity (review: "ties → W8 defaults to the riskier fit")

Three rules measured on 9 points × 20 frames (incl. both Doppler controls):
t8 (current, tie→W8 within 2%), t2 (strict: W8 only when its held-out error
is lower), m9 (W8 only when 10% lower).  Ties are rare — 0–3 windows per 20
frames even at high SNR — so the risk barely materialises.  t2 ≡ t8 at every
point (good 16/16, 20/20, 20/20; moderate identical; controls identical);
m9 sacrifices good-path gain (16 vs 20 at 16QAM-3/4@+12) with no safety
benefit beyond t2.  **t2 ships** (implemented in Python as the gate rule).
Selection behaves correctly everywhere: moderate/controls pick W2 in 18–20
of 20 windows, good-path picks W8 in 17–19 of 20.

### Staging plan (green-lit 2026-12-20, default does NOT flip until stage 4)

1. **Python per-cell path behind a flag, default off** — DONE: `Phy.cir_equalize`
   + `Modem.cir_equalize = False`, dispatch at the three per-cell call sites,
   test pinning the measured gain (mcs7@+8 good: 4/20 off vs 16/20 on) and
   AWGN neutrality on the pinned threshold frame.
2. **C++ parity** — DONE: `Impl::cir_demodulate` (exact mirror, dispatched
   at the top of `Impl::demodulate` so all four call sites follow the flag),
   `DecodeConfig::cir_equalize` (default off) + `--cir` CLI.  Regression net:
   the selftest now round-trips every rung twice (plain + CIR: 21/21 + 21/21)
   and `test_cir_parity_same_capture` decodes one Python-made capture that the
   reference equaliser misses with BOTH stacks.  Port bug found en route by
   that net: the complex solver took its result vector by value, silently
   returning the original rhs as the "solution" — clean-channel rungs still
   decoded (flat gain, huge margin), only fading exposed it.  Timing on a
   4.7 s noise-only window: 3.17 s plain vs 2.46 s with --cir, inside budget
   with margin; no W2t fallback needed.
3. **200-frame threshold revalidation on a THIRD seed family** (the fresh
   seeds influenced the rule design; rng 3000+s / ch 7000+s is the real
   confirmation), with the r64 −19.0 floor and the controls as pass/fail:
   AWGN, flat_dop, mod_fast at +10 and +12, and the deep gate points.

   **Results (200 frames/point, family-3 seeds, full decode):**

   | point | base | CIR on | rule | verdict |
   |---|---|---|---|---|
   | good 16QAM-1/2 @ +8 | 18/200 | **155/200** | gain | PASS |
   | good 16QAM-3/4 @ +12 | 0/200 | **157/200** | gain | PASS |
   | moderate 16QAM-1/2 @ +10 | 146/200 | 144/200 | report | −2 (see below) |
   | flat_dop @ +8 (control) | 75/200 | 79/200 | ≥ base−2 | PASS |
   | mod_fast @ +10 (control) | 118/200 | 121/200 | ≥ base−2 | PASS |
   | AWGN r64 @ −19.0 (RED LINE) | 183/200 | 183/200 | == | PASS |
   | AWGN r32 @ −16.0 (deep) | 182/200 | 182/200 | == | PASS |
   | AWGN r16 @ −13.0 (deep) | 190/200 | 190/200 | == | PASS |

   **7/8 gates pass; all three AWGN points exactly neutral; the r64 −19.0
   floor unmoved.**  The one miss is the report-only moderate@+10 point:
   146→144 = −1pp, inside paired-binomial noise (≈±4 at that discordance
   count) and direction-consistent with the first families' −1/−2 at the
   same point — the held-out selection occasionally picks W8 where W2 would
   have been fine, because the strict rule only sends EXACT ties to the
   smaller window.  Options if that ever matters: (i) accept (the cost is
   1pp at one moderate point against +68/+78pp at two good-path points),
   (ii) a selection-margin rule (m9 at 10% was already rejected — it
   sacrifices good-path gain), (iii) W2t-only (halves the good-path gain).
   Left to the default-flip decision; moderate was not a stage-3 gate.
4. **Real-capture validation, then the default decision.**  Caveat recorded
   per review: the VAC fixtures come from mono SSB bridges — if they are
   loopback recordings rather than real fading-path captures they validate
   plumbing, not the channel model; check each fixture for measurable
   multipath/Doppler first and say so in the docs if none has it.

   **Fixture audit (stage 4, executed):** none of the available real
   recordings can validate the equaliser on a real channel, and the audit
   says precisely why:

   - `ddk2-4583.wav` (NA5B WebSDR, DC -> Pinneberg, 4583 kHz) is a real
     over-the-air capture, but of an F1B RTTY emission, not a Halcyon
     waveform.  Its one quantitative channel fact is the manifest's own:
     the 447.5 Hz tone separation held to +/-0.2 Hz over 13.7 s, i.e. path
     Doppler drift below ~0.4 Hz on that path -- under the fd=1.0 Hz
     flat_dop control scale.  Delay spread is NOT measurable from a single
     narrowband emission at the modem's 0.18 ms/tap resolution: the
     emission's own autocorrelation width (~1/447 Hz ~ 2 ms) dominates,
     and the STFT window short enough to see ms-scale beating has worse
     frequency resolution than the tone separation.
   - The DDK9 run captures and the FT8 WebSDR wavs are burst/multi-tone
     content: broadband centroid movement there tracks keying and tone
     changes, not Doppler (measured centroids move 120-1500 Hz across
     takes -- content, not channel).  No Halcyon content in any of them.
   - The twente-wide capture used for the E12 noise-floor runs was a
     transient fetch (real noise + interference, zero Halcyon deliveries,
     CRC-gated as designed); the file is no longer on disk.

   **Verdict:** real-channel validation of the CIR equaliser stays OPEN and
   needs a new capture -- a Halcyon transmission recorded on a separate
   real receiver.  The sound-card/audio-harness path validates plumbing
   only (already kept as an integration check in thresholds_awgn.md), and
   the Watterson presets remain the only dispersion evidence.  The default
   flip decision therefore rests on stages 1-3 plus this audit; if a
   coordinated TX/RX capture is ever made, re-run this battery on it before
   any default change.

Cost check owed before the C++ commit: adaptive = two held-out fits + final
fit per window; C++ noise-window timing must stay inside the 4.7 s budget
(3.5 s median baseline).  If the margin gets tight, W2t (no selection
machinery) is the fallback.

**Port notes for any future C++ work:** (1) LLR scale conventions differ 13×
between the scalar (rescue) and per-cell paths — mixing them diverges the
rescue LDPC (measured: conv=False at 300 iters, mean|llr| 41 vs 1.4); (2) the
time-model normal equations must carry the sub-window symbol count (a missing
nw factor scaled the fit ~nw× — reported snr −40 dB, every point 0/20);
(3) pooled-fit residual variance needs the pooled dof correction,
S·P/(S·P−2K), not P/(P−K).  Items (1)–(3) are regression tests for the port
(review note).  (4) Validation on recorded real-path captures would inform
more than another preset round (review note) — the VAC fixtures under
1UHSDR/mchf-eclipse are the ready source.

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
