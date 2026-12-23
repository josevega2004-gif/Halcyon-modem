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
demodulate window; ties within 2% prefer W8.  (That prototype rule was later
superseded: the SHIPPING rule is the strict one -- W8 only when its held-out
error is strictly lower, ties to W2 -- see Tie-rule sensitivity below.)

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
**Adaptive W2/W8 is the adoption candidate**; W2-timed alone was then
called the simpler fallback (fair share of the W8t good-path gain: ~50–82%
by point — 57%/74% on fresh seeds, 82%/50% on first seeds; the earlier
"~85%" summary was wrong).

> **Correction (family-4 three-arm, superseding):** W2-timed-only is **NOT
> a safe fallback**.  Forced W2 loses −25/200 at moderate@+10 and −30/200
> at mod_fast@+10 against the plain reference (148→123, 124→94).  The
> "W2t is graceful" verdict above rested on n=20 runs, where a −2.5-frame
> effect is invisible — it could not have seen a −12.5pp loss.  Do not
> cite W2t as a low-risk option anywhere.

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
   decoded (flat gain, huge margin), only fading exposed it.  Plus a direct
   solver unit test in the selftest (deterministic 26×26 fading-like system,
   known solution, |x−x0|<1e-8): reintroducing the pass-by-value bug flips
   it to FAIL while every rung still round-trips 21/21 -- confirming clean
   channels mask the bug and the unit test is the cheap guard.

   Timing re-checked after review flagged the suspicious "CIR faster than
   plain" single run (3.17 s vs 2.46 s on a 4.7 s noise window): repeated
   runs give 2.38–2.41 s plain vs 2.41–2.46 s with --cir -- the single-run
   spread was scheduler variance, not a CIR speedup.  Detections are
   identical: noise-only windows produce the same no-detection JSON either
   way; the shifted-onset capture decodes with --cir to the same
   start/mcs/seq at the same wall time (0.88–0.92 s), iters=1 both.  Only
   the REPORTED snr_db differs (120.0 flat-gain ceiling vs 34.85 honest
   CIR-pooled) -- expected, not a behaviour change.  No W2t fallback needed.
3. **200-frame threshold revalidation on a THIRD seed family** (the fresh
   seeds influenced the rule design; rng 3000+s / ch 7000+s is the real
   confirmation), with the r64 −19.0 floor and the controls as pass/fail:
   AWGN, flat_dop, mod_fast at +10 and +12, and the deep gate points.

   **Results (200 frames/point, family-3 seeds, full decode):**

   | point | base | CIR on | rule | verdict |
   |---|---|---|---|---|
   | good 16QAM-1/2 @ +8 | 18/200 | **155/200** | gain | PASS |
   | good 16QAM-3/4 @ +12 | 0/200 | **157/200** | gain | PASS |
   | moderate 16QAM-1/2 @ +10 | 146/200 | 144/200 | ≥ base−10 (pre-set) | PASS |
   | flat_dop @ +8 (control) | 75/200 | 79/200 | ≥ base−2 | PASS |
   | mod_fast @ +10 (control) | 118/200 | 121/200 | ≥ base−2 | PASS |
   | AWGN r64 @ −19.0 (RED LINE) | 183/200 | 183/200 | == | PASS |
   | AWGN r32 @ −16.0 (deep) | 182/200 | 182/200 | == | PASS |
   | AWGN r16 @ −13.0 (deep) | 190/200 | 190/200 | == | PASS |

   **8/8 pass; all three AWGN points exactly neutral; the r64 −19.0 floor
   unmoved.**  Reclassification note (advisor-reviewed): the moderate@+10
   point (146→144, −2/200 = −1pp) was initially tallied as a miss under an
   over-strict absolute −1/200 reading; the pre-committed tolerance is
   −1 per 20 frames ≈ −10 per 200, which −2 passes comfortably, and it is
   also inside paired-binomial noise (≈±4 at that discordance count).  It
   is recorded here as a PASS against the pre-set rule, not as a loosened
   one.  (Update: the blemish was later probed -- margin screen and
   variance probe, both below; neither produced a measurable fix, and the
   family-4 run showed a −8 under BOTH variance rules.  The numbers here
   stand as the training-residual rule's record.)  The recurring −1/−2 direction across
   three seed families at this point was probed with a selection-margin
   screen (advisor action item):
   W8 required to win its held-out comparison by 1% or 3% instead of the
   strict rule, 200 frames, family-3 seeds -- good 155/154/153, moderate
   144/144/144 for strict/1%/3%.  The margin changes NOTHING at moderate:
   W8's held-out wins there are decisive, not marginal, so no margin-family
   correction recovers the −2 -- and the margins only cost good-path gain.
   (Scope note per review: this exonerates the margin family, not selection
   criteria in general; the variance-calibration probe below tests the
   miscalibration hypothesis directly.)  **Margin rule rejected by
   measurement; the strict rule ships.**
   Options if it ever matters: (i) accept (the cost
   is 1pp at one moderate point against +68/+78pp at two good-path points),
   (ii) a selection-margin rule, (iii) W2t-only (halves the good-path gain).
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

### Variance-calibration probe (advisor hypothesis, ADOPTED -- measured effect within noise)

Hypothesis (advisor): if W8's held-out wins at moderate are decisive yet W8
decodes worse there, the LLR scale may be miscalibrated -- variance from the
training residual understates the error a data cell sees while the fit
drifts.

Probe: replace the variance with the held-out prediction MSE at the selected
window (the error an unseen pilot cell sees -- estimation noise included,
no dof fudge needed since those cells were never fitted).  Measured effect
(200 frames): family-3 moderate@+10 144 -> 146; family-4 moderate@+10
140 -> 140; family-4 mod_fast@+10 117 -> 118.  The average effect is about
+1 frame in 200 -- **indistinguishable from zero**.  What the data support:
the rule is harmless (AWGN exactly neutral, good paths unchanged) and more
principled (out-of-sample error beats an in-sample residual that the fit
chases).  What they do NOT support: any claim that it "closed" the
moderate gap or that the dips were a variance artifact -- family 4 shows
−8 under BOTH rules.  Adopted anyway in both stacks on the harmless-and-
better-calibrated grounds (S < 4 windows keep the training residual with
the pooled 2K dof correction -- no held-out estimate exists there).

Full 8-point revalidation, 200 frames/point, family-3 seeds, CIR on:

| point | base | hv-on |
|---|---|---|
| good 16QAM-1/2 @ +8 | 18/200 | 154/200 |
| good 16QAM-3/4 @ +12 | 0/200 | **158/200** |
| moderate 16QAM-1/2 @ +10 | 146/200 | **146/200 (== base)** |
| flat_dop @ +8 | 75/200 | 79/200 |
| mod_fast @ +10 | 118/200 | 121/200 |
| AWGN r64 @ −19.0 (RED LINE) | 183/200 | 183/200 == |
| AWGN r32 @ −16.0 | 182/200 | 182/200 == |
| AWGN r16 @ −13.0 | 190/200 | 190/200 == |

**8/8 pass on family 3; every AWGN point exactly neutral; the moderate
blemish closed ON FAMILY 3.**  The gate test's pinned numbers still hold
(16/20 at the good-path point); the cross-stack parity test and the C++
selftest (21/21 rungs + CIR) pass on the new variance source.

### Fourth seed family (the run the memo waited for): 7/8, and the dip is not the variance change

Family 3 had both tuned AND revalidated the variance probe, so the claim
needed a family it never saw: rng 4000+s / ch 9000+s, base and CIR-on both
measured (200 frames/point):

| point | base | hv-on | rule | verdict |
|---|---|---|---|---|
| good 16QAM-1/2 @ +8 | 16/200 | 156/200 | gain | PASS |
| good 16QAM-3/4 @ +12 | 0/200 | 151/200 | gain | PASS |
| moderate 16QAM-1/2 @ +10 | 148/200 | 140/200 | ≥ base−10 | PASS (−8) |
| flat_dop @ +8 | 80/200 | 79/200 | ≥ base−2 | PASS (−1) |
| mod_fast @ +10 | 124/200 | 118/200 | ≥ base−2 | **FAIL (−6)** |
| AWGN r64 @ −19.0 (RED LINE) | 176/200 | 176/200 | == | PASS |
| AWGN r32 @ −16.0 | 189/200 | 189/200 | == | PASS |
| AWGN r16 @ −13.0 | 188/200 | 188/200 | == | PASS |

**Attribution run (the question that matters):** the two dips were
re-measured with the PRE-adoption variance rule (pooled training residual
+ 2K dof, selection unchanged) on the same family-4 seeds:

| point | base | trainvar-on | hv-on |
|---|---|---|---|
| mod_fast @ +10 | 124/200 | 117/200 | 118/200 |
| moderate @ +10 | 148/200 | 140/200 | 140/200 |

The dip is in BOTH variance rules -- it is seed-realization-specific to
family 4, not caused by the holdout-variance adoption (hv is if anything
+1 on mod_fast).  Reading across the four families: the good-path gains
are stable everywhere (+136..+157pp), the AWGN neutrality is exact in all
four, but the moderate/fast-Doppler points carry a realization-dependent
wobble of a few pp (moderate: +2/−2/0/−8; mod_fast: +3/−6), and my stage-3
control rule (≥ base−2) is tighter than that wobble -- it was set before
anyone had seen family-4-scale noise.  What family 4 does NOT support is
the strong form of the family-3 claim: "the moderate blemish is gone"
holds on family 3 only; on family 4 there is a −8 under both rules.  What
it DOES support: the red line, the neutrality, the gains, and that the
holdout-variance change is not the source of any observed dip.

The verdict on the pre-committed rules is 7/8 with the mod_fast control
FAIL stated as-is -- the rule was pre-committed, the attribution run says
the cause is not the adoption, and the advisor decides what the control
wobble means for the flip criteria.  Default remains OFF.

### Pooled paired statistics and the three-arm decomposition (both runs done)

Per-frame results for moderate@+10 and mod_fast@+10 across ALL FOUR
families (200 frames each, n=800 per point, deterministic re-runs
reproducing the historical counts), fed to tools/mcnemar.py:

| point | b (CIR-only) | c (off-only) | net | exact p_loss | CI95 lower | 1pp gate |
|---|---|---|---|---|---|---|
| moderate@+10 | 22 | 37 | −15/800 (−1.9pp) | **0.0337** | −0.0345 | FAILED |
| mod_fast@+10 | 27 | 41 | −14/800 (−1.75pp) | 0.0571 | −0.0344 | FAILED |

So the pooled check does see the small loss the per-family rules argued
about: moderate is a statistically real −1.9pp (p=0.034 one-sided),
mod_fast a borderline −1.75pp (p=0.057), and BOTH fail the −1pp pooled
CI gate.  The suspicion that a small real loss exists at moderate is
CONFIRMED by the pooled paired data.

Three-arm family-4 decomposition (base / W2t-forced / adaptive, 200 frames):

| point | base | W2t-forced | adaptive | W2t-vs-base (b/c) | adaptive-vs-base (b/c) |
|---|---|---|---|---|---|
| moderate@+10 | 148 | **123 (−25)** | 140 (−8) | 6/31 | 5/13 |
| mod_fast@+10 | 124 | **94 (−30)** | 118 (−6) | 6/36 | 6/12 |

The cause is the TIME MODEL, not the selector: forcing the time model at
W2 loses 25–30 frames against the plain per-cell reference, and the
per-window W8 selection already claws back most of it — selection
recovers 17 of 25 frames and 24 of 30 — but not all.  The selector is doing its job on its own
criterion (held-out pilot prediction error) and the time model genuinely
predicts held-out pilots better -- yet payload decodes worse at these
points, which says the held-out-pilot criterion is an imperfect proxy for
payload-cell performance on fast-fading realisations.  Open design
question for the advisor (NOT executed): the natural remedy is a third
selection candidate -- the plain per-cell chord reference itself, scored
on the same held-out error, so CIR is used only where it beats the
reference.  Whether that fixes the wobble depends on whether the
held-out criterion ranks the reference correctly at these points, which
the current data cannot tell; it would need its own revalidation cycle.

**Geometry check (advisor hypothesis, confirmed by inspection):** the
production holdout removes pilot SUBCARRIERS (`arange(3, P, 4)` on the
pilot index) while keeping all symbols -- and every symbol carries the
same pilot bins (`active[::4]`, no time shift).  The criterion therefore
scores frequency-domain interpolation at OBSERVED times; the temporal
axis -- where a per-tap linear time model is fragile on fast fading --
is never tested.  The proxy can't see the failure mode.  Cheap fix under
test: hold out WHOLE SYMBOLS (leave-one-symbol-out within the window) so
the criterion scores temporal prediction.

**Symbol-holdout experiment (advisor round 4, NEGATIVE — kept as such):**
strict within-window LOO degenerates at W=2 (a one-symbol fit cannot
identify the slope: the beta column vanishes, the fit is flat, and the
W2-vs-W8 comparison is biased), so the implementation holds out every
4th SYMBOL frame-level (same 3/4 pattern at symbol granularity; training
symbols tile contiguously into w-windows, windows span the gaps) and
scores temporal prediction.  Two implementation notes kept for the
record: the mcs7 payload demod window is only ~6–8 symbols (an early
S≥8 gate silently skipped it and measured forced-W2 by accident), and
the gate is S≥4 (the first frame size with a held-out symbol).

Result (200f/point, families 4 and 3; production baseline in parens):

| family | point | sym (2-cand) | sym3 (+chord ref) | production |
|---|---|---|---|---|
| f4 | moderate@+10 | 123 (140) | 123 | 140 |
| f4 | mod_fast@+10 | 94 (118) | 94 | 118 |
| f4 | good@+8 | 112 (~155) | 112 | ~155 |
| f3 | moderate@+10 | 137 (146) | 137 | 146 |
| f3 | mod_fast@+10 | 100 (121) | 100 | 121 |
| f3 | good@+8 | 111 (~155) | 111 | ~155 |

Symprobe on family 4 (30 frames/point): the symbol-holdout criterion
picks W2 in **90 of 90** payload demod calls (W8: 0; the reference won
once at moderate).  Short-span fits systematically beat full-span fits on
temporal-prediction MSE — short interpolation has small model error —
even on good channels where the full-span model is decisively better for
payload.  So sym ≡ forced-W2 exactly (123/94/112 are the three-arm
W2t-forced numbers), and sym3 ≡ sym because the chord reference NEVER
wins an MSE comparison: the parametric fit averages noise across symbols
while chord interpolation is per-cell noisy, so ref_error loses even
where the time model loses payload.  The five-family revalidation was
not run: a rule that is strictly worse at all six measured points does
not get revalidated.

**Lesson for any future criterion work:** no MSE proxy on pilot cells can
rank CIR-vs-reference, because the reference's per-cell noise is
structurally above the parametric fit's model error, whatever the axis.
The criterion that would work must be tied to payload quality
(e.g. decision-directed LLR reliability), which is heavier machinery;
the alternative is accepting the current rule with its measured small
loss (−1.9pp/−1.75pp pooled at the fading points) — the feature stays
opt-in and the field series will price the trade.  Prototype and probe:
/tmp/pre/e11b0_symhold.py, /tmp/pre/e11b0_symprobe.py.

Both runs' inputs are in /tmp/pre/e11b0_pooled_pairs.{py,log,json} and
/tmp/pre/e11b0_three_arm.{py,log}; the pooled counts above are the
artefact-of-record for the memo.

### Frame-level CRC arbitration (advisor round 5) — GATE PASSED, all criteria

The advisor replaced the criterion-search direction with arbitration:
stop predicting which equaliser decodes better — try both and let the
decoder decide.  Implementation (Python, `2b04eab`): `Modem.cir_rescue`
(default OFF).  The reference payload decode runs first (per-cell, then
the existing scalar-G fallback); blocks still failing get one adaptive-CIR
attempt on the same window, accepted **per block** (per-block CRC-16 is
the gate; the ARQ prior is swapped to the accepted path's LLRs).
By construction: a passing reference decode is never lost (the moderate
−1.9pp pooled loss of always-on CIR is excluded, not mitigated), the
success set is the union of both paths, and healthy frames pay nothing.
Ordering is reference-first (CIR never runs on frames the reference
passes).  Unit test pins all three guarantees plus default-OFF
(`test_cir_rescue_arbitration`).

**Pre-committed expectations (advisor, stated before the run) and verdict:**

| criterion | expected | measured | verdict |
|---|---|---|---|
| moderate@+10 & mod_fast@+10, 4 families, paired CI lower | ≥ −0.5 pp | **+0.06…+1.63 pp, c=0 at every point** (arb never loses a frame) | PASS |
| good-path gains vs CIR-alone | within ~95% | f4: arb 156 = CIR-alone 156 (100%); f1–f3 arb 162/162/154 | PASS |
| AWGN exactly neutral | exact | r20@−19 176=176, r19@−16 189=189, r18@−13 188=188 — per-frame identical, 0 bogus | PASS |
| r64@−19.0 red line | unchanged | identical (above) | PASS |

Full battery (200f/point, four families):

| family | moderate@+10 base→arb | mod_fast@+10 base→arb | good@+8 base→arb |
|---|---|---|---|
| f1 | 148→153 (b=5 c=0) | 125→131 (b=6 c=0) | 21→162 (b=141) |
| f2 | 148→152 (b=4 c=0) | 129→134 (b=5 c=0) | 16→162 (b=146) |
| f3 | 146→154 (b=8 c=0) | 118→127 (b=9 c=0) | 18→154 (b=136) |
| f4 | 148→153 (b=5 c=0) | 124→129 (b=5 c=0) | 16→156 (b=140) |

Arbitration is not merely parity-plus-no-loss at the fading points — the
union adds +2.0…+4.5pp there (frames the reference fails and CIR decodes),
so it dominates always-on CIR at every measured point.

**Costs quantified (advisor's list):**
- *Compute*: 0.39–0.72 s/frame at mcs7 (good path pays the 2× decode,
  ~0.7 s vs ~0.35; fading points ~0.4–0.5).  Noise windows: r20@−19.0
  median 1.43 s (arb) vs 1.68 s (base) — arb is FASTER at the median
  because CIR LLRs converge the LDPC earlier on frames it rescues —
  max 2.21 s, inside the 4.7 s budget.  Moderate: median identical
  (0.21 s), max 0.89 s on failing frames.  **Pure-noise windows** (the
  unattended-receiver case, no valid frame): timing is unchanged by
  construction — a spy count on signal-free buffers shows the header is
  never acquired and the CIR equaliser is never called (0 calls over
  repeated 200k-sample noise windows); the r20@−19.0 numbers above are a
  signal-bearing window and say nothing about the pure-noise case.
- *False accepts* (advisor round 6, claim tightened): the real argument is
  **analytical**.  An accept needs the LDPC decoder to converge to a valid
  codeword on noise AND the block CRC-16 to pass; convergence on noise is
  already rare, so the effective false-accept rate sits far below the
  2^-16 CRC factor alone.  The second attempt roughly doubles the exposure
  per failed block.  The empirical 0/150 deep-noise frames (r20@−22,
  both arms) and 0 across the three neutrality points are consistent with
  this but are NOT evidence at the 2^-16 level -- at that rate no feasible
  run could exhibit a false accept.  The observable at a useful rate is
  the LDPC convergence itself on noise-only blocks.

  **Wrong-codeword convergence count (COMPLETE, 120,000 blocks):** noise
  LLRs through the mcs7 payload code (n=1392, rate 1/2, production
  max_iter=150).  Convention: each block transmits a RANDOM information
  word (not all-zero); "correct" below means converging to the
  transmitted codeword.  The synthetic blocks carry no embedded CRC, so
  the CRC-pass column is VACUOUS by construction (random info passes the
  check at probability ~2^-16 per draw regardless of decoder behaviour)
  and is shown only to record that no surprise occurred; the CRC factor
  in the bound stays analytical:

  | Eb/N0 (dB) | blocks | correct | WRONG-codeword | CRC passes |
  |---|---|---|---|---|
  | −3.0 | 20,000 | 0 | **0** | 0 |
  | −2.0 | 20,000 | 0 | **0** | 0 |
  | 0.0 | 20,000 | 2 | 0 | 0 |
  | 0.5 | 20,000 | 365 | 4 | 0 |
  | 1.0 | 20,000 | 5,591 | 47 | 0 |
  | 1.5 | 20,000 | 15,879 | 69 | 0 |

  **Regime relevance (measured, not assumed):** production payload LLRs
  from genuinely failing blocks (moderate@+10 and mod_fast@+10, f4) have
  implied Eb/N0 ≈ −3.2 dB (median |LLR| 0.97, implied σ² 2.07 vs the
  textbook 2.09 at that point — the synthetic generator's scale matches
  the real distribution to ~1%); 72 real captures contained zero
  converged-but-CRC-fail blocks.  The wrong-codeword events above live
  ABOVE threshold, where production blocks decode correctly anyway; the
  regime arbitration actually feeds (failing blocks, ≈−3 dB) produced
  **0 wrong convergences in 40,000 blocks** → rule-of-three bound
  7.5×10⁻⁵ per block-attempt there.

  **False-accept bound (per attempt):** P(wrong convergence) × P(CRC pass
  | wrong codeword).  The second factor is taken analytically at 2⁻¹⁶ ≈
  1.5×10⁻⁵ — an ASSUMPTION (wrong-codeword convergences passing the block
  CRC are plausibly independent of each other, but it is an assumption).
  It is also CONSERVATIVE: CRC-16 detects every short burst and low-weight
  error pattern with certainty, so wrong codewords that differ from the
  transmitted one by few bits cannot pass at all — only higher-weight
  patterns can, and they are the less likely wrong codewords.  Bounds:
  - operating regime (−3 dB): 7.5×10⁻⁵ × 1.5×10⁻⁵ ≈ **1.1×10⁻⁹ per
    attempt**.  The per-day figure is a FUNCTION of the failed-block rate
    F (which scales with the header false-alarm rate on a busy band):
    ≈1.1×10⁻⁹·F per day — at F=10³/day one expected event per ~2,500
    years; F=10⁴/day per ~250 years; F=10⁵/day per ~25 years.
  - pessimistic threshold envelope (worst level, 1.5 dB, Poisson-95% rate
    bound 4.2×10⁻³): 6.4×10⁻⁸ per attempt → at the same block rate,
    ≈6.4×10⁻⁴/day ≈ one per ~4 years — and that level is irrelevant in
    practice because above-threshold blocks decode, they are not fed to
    arbitration.

  "CRC-16 alone suffices" rests on this bound, not on the 0/150 deep-noise
  result.  A same-seed repeat with per-event iteration logging
  (/tmp/pre/e11b0_ldpc_noise_count.py, started 2026-12-22 16:55, seeds
  700000+level·1000+chunk) COMPLETED 2026-12-22 ~21:00 as a determinism
  check (not an independent replication; blocks not pooled): all 120
  wrong-codeword events reproduced exactly (4/47/69 by level), 0 CRC
  passes, identical final table.  Event detail: iteration counts 10–126
  (median 27 of 150) — normal convergence depth, not early exits.

  **Fading-regime count (COMPLETE — non-zero; this is the operative
  fading evidence):** 4 families × [400 moderate@+10 + 400 mod_fast@+10
  + 200 good@+8], cir_rescue on, per-block ground truth, spy validated
  (positive control passed; decomposition identity exact: 658 converged
  + 1111 not = 1769; good-point frame counts reproduce the arbitration
  battery exactly, 162/162/154/156):

  | path | decodes N | converged | wrong (CRC-rejected) | accepted | false accepts |
  |---|---|---|---|---|---|
  | CIR attempts | 1,769 | 658 | **2** | 656 | **0** |
  | reference | 5,763 | 2,225 | 1 | — | 0 |

  The mechanism the external reviewer predicted is REAL: 2 confident
  wrong codewords from failed-reference blocks — and CRC-16 caught both,
  as it caught the reference path's one event (3/3 wrong convergences
  rejected across both paths; zero accepted).

  **Per-event detail (rerun with event logging, 2026-12-22 ~22:40;
  aggregates identical to the first run — events reproduce exactly):**

  | path | family/point/seed | iters (of 150) | implied Eb/N0 |
  |---|---|---|---|
  | CIR | f2 good@+8, seed 2102 | 25 | +3.01 dB |
  | CIR | f4 good@+8, seed 4132 | 21 | +1.08 dB |
  | ref | f4 good@+8, seed 4134 | 118 | +2.14 dB |

  All three sit ABOVE the decoder threshold (implied post-equalisation
  Eb/N0 +1…+3 dB, LLR scale consistent with the point) at normal
  convergence depth (21–118 iterations; none are early exits or iteration
  outliers) — the confident-wrong-codeword mechanism exactly, occurring
  at the strong testing point where CIR attempts are most numerous
  (moderate/mod_fast contributed no events).  The positive control is
  identifiable in the event dump by its empty family context and iters=1
  (an early event-dump filter mislabelled it as real; corrected reading
  noted for the record).  Raw: /tmp/pre/e11b0_fading_events.json,
  /tmp/pre/e11b0_fading_events.log.

  **Restated bound (non-zero events — the rule of three does NOT apply):**
  wrong-convergence rate at the fading points 2/1769 = 1.13×10⁻³
  (Poisson-95% upper bound 6.30/1769 = 3.6×10⁻³).  Per-attempt false
  accept = P(wrong convergence) × P(CRC pass | wrong codeword), the second
  factor analytical at 2⁻¹⁶ ≈ 1.5×10⁻⁵ (independence assumed; conservative
  for low-weight patterns).  Bounds: point estimate 1.7×10⁻⁸ per attempt;
  Poisson-95% 5.4×10⁻⁸ per attempt.  At 10⁴ failed blocks/day that is one
  expected false accept per ~16 years (point) to ~5 years (bound) — an
  UNRELIABLE-precision figure by design: zero false accepts were observed
  in 1,769 fading attempts and 120,000 synthetic blocks, and the bound is
  derived, not measured.  The deep-noise regime keeps its stronger figure
  (0/40,000 → 7.5×10⁻⁵ → ~1.1×10⁻⁹ per attempt); the fading figure is the
  one that governs the field gate, and Amendment 2(b) requires zero false
  accepts in the field series regardless of these bounds.
- *Multi-block*: per-block arbitration (retains the most gain; per-block
  CRCs already exist).
- *ARQ priors on failures* (advisor round 6): when both attempts fail,
  the stored per-block LLRs remain the reference path's (CIR LLRs enter
  the prior only where a block was actually accepted from the CIR path).
  Pinned by `test_cir_rescue_arq_combining_failure_path`: at AWGN
  mcs7@+5.0 (single-shot 0/12, two-copy combining 12/12 with arbitration
  off and on), blocks failing in both arms carry identical priors across
  arms, and two-copy combining decodes with arbitration on -- the
  multi-copy path the single-shot batteries never exercise.

**Effect on the flip decision — Amendment 2 (2026-12-22, advisor round 6):**
the pooled-gain gate was designed around a loss that arbitration removes
by construction, so it is replaced.  Under arbitration the flip gate is:

(a) **no loss by construction** — verified by paired counts on the field
captures (c=0, i.e. no capture frame the reference decodes is lost);
(b) **zero false accepts** in the field series, backed by the analytical
bound above (convergence-on-noise × CRC factor);
(c) **timing inside budget** on both pure-noise and signal-bearing
windows;
(d) **a measured gain on at least one real capture**.

Parity on real channels still means opt-in; a measured gain means flip.

**Port decision (advisor round 6): HOLD** the C++ port until the field
series is under way.  Field captures are offline files and the Python
path decodes them, so the port blocks nothing; the port is the expensive
part and the field series is what says whether the feature is worth
adopting; and the CIR solver pass-by-value bug showed ports carry real
risk — port once, after adoption is called.  The Python default stays OFF
until the field series reports.  Battery logs:
/tmp/pre/e11b0_arbitration.{py,log}, /tmp/pre/e11b0_arb_deep.py,
/tmp/pre/e11b0_arb_timing.log, /tmp/pre/e11b0_ldpc_noise_count.py.

### Field-capture plan and pre-agreed default-flip criteria

One capture is one channel realization, so the plan is a SERIES, not a
single take (advisor-reviewed):

- **Series:** >=6 captures across times of day and bands (fast- and
  slow-varying path regimes), same TX waveform, received on a remote
  receiver near the TX path (public WebSDR/KiwiSDR whose audio bandwidth
  fits 2.7 kHz; its sample-clock and CFO mismatch vs the TX is itself a
  useful stress test the presets do not model).
- **Paired comparison:** decode every capture with CIR on AND off on the
  same samples (the flag is per-receive in both stacks).
- **Resolution floor:** every capture is decoded at >= 50 frames per
  setting.  At 20 frames one frame is 5pp -- below what a per-capture
  rule can resolve -- so small captures are not admissible evidence.
- **Pre-agreed pass criteria for the default flip** (fixed before the
  field results, so the results decide it without further argument):
  1. Flip gate -- NET BENEFIT across the series, with per-capture harm
     flagged.  The numeric gate: over all frames of the series, the paired
     difference in hit rates (CIR-on minus CIR-off) must have a one-sided
     95% confidence-interval lower bound >= -1 pp.  This is deliberately
     NOT called non-inferiority: a pooled check over a heterogeneous series
     lets large good-path gains offset a small moderate-path loss, and
     +70pp on good paths against -1pp on moderate is a declared, favorable
     trade -- say so openly rather than dressing it as non-inferiority.
     If moderate-path protection is ever wanted, stratify the check by
     baseline decode-rate bands (tools/mcnemar.py takes any (b, c, n)
     slice).  Per-capture McNemar is a HARM FLAG, not the gate: its
     "parity" verdict means only "no significant loss detected", which at
     ~50 frames per capture has little power against a modest loss.
     The counts, the interval, and the decision procedure are implemented
     and pinned in tools/mcnemar.py, so the criteria are decided by tested
     code, not by hand.
  2. Gain present: >= +10pp on at least TWO captures, or on one capture
     whose paired gain is significant at alpha/K, K = the number of
     captures in the series.  Six one-sided looks at alpha=0.05 give about
     a 26% chance of at least one false significance claim under equal
     performance -- the same inflation guards the per-capture harm flags.
     One good-path capture alone could be chance at n=50-200.
  3. Stage-3 red lines unchanged (AWGN neutrality at 200f, r64 −19.0).
  4. **Pre-registered counting rules:** a capture where BOTH settings decode
     nothing carries no information -- excluded from the pooled test and
     reported separately (it says the capture is off the link budget, not
     that CIR is safe).  A capture where only one setting decodes anything
     counts fully in its direction.
  5. **Parity outcome:** if the series shows parity (no significant loss,
     no qualifying gain), the default STAYS OPT-IN.  Absence of harm is not
     evidence of benefit, and the feature exists for the good-path gain;
     flipping on parity would spend the model-mismatch risk budget for
     nothing.

**Amendment 1 (2026-12-22, this review round) -- the control gate.**  The
stage-3 per-point control rule ("on >= base - 2" at 200 frames) was
mis-specified: the unpaired noise on a count difference at n=200 is about
+/--9, so a -2 tolerance cannot distinguish a real loss from wobble
(family 4's mod_fast -6 is inside that band).  The family-4 FAIL stands on
record under the rule as written.  AMENDED, effective for future runs only:
the control gate is a PAIRED, POOLED test across >= 2 seed families
(McNemar-style discordant counts, harm-flag semantics at alpha/K, pooled
CI as in criterion 1) -- not a per-point percentage tolerance at n=200.
  Model-mismatch risk the advisor flagged (sample-clock offset, residual
  CFO, AGC action, filter ripple, impulsive noise) is exactly what a
  separate-receiver series exercises; a time-varying per-tap fit may
  absorb some of it or be thrown by it, and only the field series can
  tell which.

Until that series passes, the default stays OFF in both stacks and the
equaliser ships as an opt-in capability (`Modem.cir_equalize = True`,
`--cir`).

### External-review field-qualification protocol (2026-12-22)

An external reviewer endorsed the arbitration design and the port hold,
with a field-capture acceptance protocol to record alongside Amendment 2:

| test | required result |
|---|---|
| normal-path successful blocks | never displaced by CIR |
| normal-path successful frames | no regression |
| failed normal-path blocks | CIR may add CRC-valid blocks |
| false accepts | zero observed; report exposure + confidence bound |
| AWGN-like captures | no unexplained changes |
| fading/dispersion captures | at least one reproducible gain |
| timing | within the 4.7 s budget |
| ARQ combining | no corruption of normal-path soft priors |
| repeatability | same result on repeated offline runs |

Plus two reviewer qualifications, both recorded:

1. **The guarantee is about the arbitration logic, not the whole
   receiver.**  Real-capture qualification must additionally verify
   alignment, block identity, CRC handling, and state isolation between
   the two paths.  Field runs must record separately: wrong LDPC
   convergences, CRC failures/passes, independently payload-verified
   accepts, duplicate/mismatched block identities, and any acceptance
   difference between paths.  The false-accept bound stays a stated
   bound with assumptions, never a "measured field probability".
2. **Paired-capture reporting:** the normal receiver and the arbitration
   receiver process the *exact same recorded samples*, identical config
   and decoder settings, reporting block-level AND full-frame outcomes
   (frame-level rates alone can hide partial recovery or block-identity
   bugs).

**Mixed-outcome ARQ combining test — structural analysis.**  The reviewer
asked for a test where the reference accepts some blocks, CIR rescues a
subset, the sender retransmits the rest, and combining finishes the frame.
Measured: **every current rung carries exactly one block per frame**
(probed across rungs 7–15 via `build()`; the format allows up to 12 but no
rung populates more).  With a single block per frame a mixed per-block
outcome is *unreachable*: either the reference passes (CIR never runs) or
the one block fails both attempts and the prior path is exactly the
already-pinned failure case (`test_cir_rescue_arq_combining_failure_path`,
which exercises two-copy combining with arbitration on).  Per-block
arbitration is therefore future-proofing for multi-block rungs; when one
exists, the mixed-outcome test becomes load-bearing and this note says so.

**Reviewer decision recorded:** `cir_rescue` stays off by default; the
always-on `--cir` analysis mode stays; paired hardware field-capture
series runs before any port; adoption then port, with Python/C++ parity
on the same capture corpus required before production enablement; the r64
sensitivity baseline is preserved as a release regression test; the
E11b simulation results above stand as the acceptance baseline and are
not retuned after field results arrive.

### snr_db consumer audit (pre-flip precondition)

The two equaliser paths report different `snr_db` scales (the flat-gain
path clips at the +120 dB ceiling on very clean captures; the CIR path
reports the honest pooled estimate -- 120.0 vs 34.85 on the same capture),
so every consumer was checked before any default flip:

- `halcyon/link.py` and `halcyon/ssb_link.py` call `best_mcs(res.snr_db,
  ...)` for rung suggestion -- the ONLY behavioural consumers.  With CIR on,
  suggestions come from the honest scale and turn more conservative; note
  `best_mcs` already treats reported S/N as estimator-biased (it skips
  repetition rungs for exactly that reason).  `MCS.snr_min` thresholds are
  measured against the PLAIN path's estimator, so a default flip must
  either re-anchor those thresholds on the CIR scale or have CIR report a
  blended value -- listed as a flip precondition, not done now (CIR is
  opt-in, so today's consumers never see the other scale).
- `halcyon/ui.py`, `halcyon/host.py`, `halcyon/bench.py`: display and
  logging only.
- C++: no behavioural consumer -- `snr_db` surfaces only in the CLI JSON
  and selftest print, plus the internal rescue fallback chain.
- The +120 ceiling itself: a plain-path reading at the ceiling is a clipped
  estimate (variance floored), recorded here so nobody reads 120.0 as a
  measurement.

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
