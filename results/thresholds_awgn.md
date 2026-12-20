# Halcyon measured thresholds

Measured payload thresholds, `awgn` channel, block error rate <= 10 %.

Geometry bandwidth: **2742 Hz**.

| MCS | mode | info rate | bandwidth | channel S/N | Eb/N0 | receiver S/N |
|----:|------|----------:|----------:|------------:|------:|-------------:|
| 0 | QPSK 1/4 r4 | 227 bps | 2742 Hz | -6.0 dB | 4.8 dB | 9.7 dB |
| 1 | QPSK 1/8 L4 | 453 bps | 2742 Hz | -3.0 dB | 4.8 dB | 7.9 dB |
| 2 | QPSK 1/4 L2 | 906 bps | 2742 Hz | 0.0 dB | 4.8 dB | 5.5 dB |
| 3 | QPSK 1/3 | 1208 bps | 2742 Hz | 1.0 dB | 4.6 dB | 5.5 dB |
| 4 | QPSK 1/2 | 1812 bps | 2742 Hz | 3.0 dB | 4.8 dB | 5.8 dB |
| 5 | QPSK 3/4 | 2719 bps | 2742 Hz | 5.0 dB | 5.0 dB | 6.7 dB |
| 6 | QPSK 7/8 | 3172 bps | 2742 Hz | 7.0 dB | 6.4 dB | 8.1 dB |
| 7 | 16QAM 1/2 | 3625 bps | 2742 Hz | 8.0 dB | 6.8 dB | 8.8 dB |
| 8 | 16QAM 2/3 | 4833 bps | 2742 Hz | 10.0 dB | 7.5 dB | 10.5 dB |
| 9 | 16QAM 3/4 | 5438 bps | 2742 Hz | 12.0 dB | 9.0 dB | 12.3 dB |
| 10 | 16QAM 7/8 | 6344 bps | 2742 Hz | 13.0 dB | 9.4 dB | 13.4 dB |
| 11 | 64QAM 2/3 | 7250 bps | 2742 Hz | 16.0 dB | 11.8 dB | 16.2 dB |
| 12 | 64QAM 3/4 | 8156 bps | 2742 Hz | 17.0 dB | 12.3 dB | 17.0 dB |
| 13 | 64QAM 5/6 | 9062 bps | 2742 Hz | 18.0 dB | 12.8 dB | 17.9 dB |
| 14 | 64QAM 7/8 | 9516 bps | 2742 Hz | 20.0 dB | 14.6 dB | 20.1 dB |
| 15 | 256QAM 5/6 | 12083 bps | 2742 Hz | 24.0 dB | 17.6 dB | 24.1 dB |
| 16 | 256QAM 8/9 | 12889 bps | 2742 Hz | 25.0 dB | 18.3 dB | 25.1 dB |
| 17 | QPSK 1/4 r8 | 113 bps | 2742 Hz | -8.5 dB | 5.3 dB | -7.8 dB |
| 18 | QPSK 1/4 r16 | 57 bps | 2742 Hz | -13.0 dB | 3.8 dB | -12.8 dB |
| 19 | QPSK 1/4 r32 | 28 bps | 2742 Hz | -16.0 dB | 3.9 dB | -16.0 dB |
| 20 | QPSK 1/4 r64 | 14 bps | 2742 Hz | -19.0 dB | 3.9 dB | -19.8 dB |

Rung 17 (r8) was measured in its own sweep against the same criterion
(6 frames x 6 blocks): the hr=8 header's convergence wall sat at -8.5 dB, just
below the payload floor, so the threshold was payload-limited and the header
never failed first. Under Watterson fading the rung reaches -6 dB (moderate)
and -5 dB (poor). Re-measured at 200 frames per point through the current
receiver (deep-SNR rescue path + earliest-peak acquisition):

    -7.0 dB   FER  0.0 %
    -7.5 dB   FER  0.0 %
    -8.0 dB   FER  2.5 %   (header 100 %)
    -8.5 dB   FER  6.5 %   (header 100 %)  <- crossing
    -9.0 dB   FER 10.0 %   (header 97.5 %, on the criterion's edge, not claimed)

The rescue path's coherent header gain holds the hr=8 header at 100 % through
-8.5 dB -- the old production convergence wall is gone -- so the threshold is
payload-limited and moves -8.0 -> -8.5. Reported S/N at the threshold: -7.8 dB
(median): at this depth the rescue estimator owns the frame and reads the
channel honestly; above the threshold the production per-cell estimator still
reads ~+13 dB.

Rung 0 (r4) was re-measured under the same protocol: 0 % block FER through
-5.0, 2.0 % at -5.5, 7.5 % at -6.0, 19.5 % at -6.5 -- the crossing moves
-5.0 -> -6.0. The header holds 100 % through -6.0 (rescue), so this floor is
payload-limited as well. Reported S/N at the threshold: +9.7 dB, still the
production per-cell estimator's noise inflation -- rate control never targets
repetition rungs from the estimate axis.

Rung 18 (r16) was measured under the stricter protocol the reviews demanded:
200 frames per point, through the integrated receiver including the deep-SNR
rescue path (`modem.py::_rescue_header`, which runs only after the ordinary
per-cell header loop has failed). Block FER against the 10 % crossing, before
and after the acquisition fine-stage fix:

    rescue path only (fine stage = global max):
    -10.5 dB   FER  9.0 %   (header 98.5 %, full payload 91.0 %)
    -11.0 dB   FER  6.5 %   (header 95.5 %, full payload 93.5 %)
    -11.5 dB   FER 12.0 %
    -12.0 dB   FER 21.5 %

    rescue path + earliest-peak fine stage (current):
    -11.5 dB   FER  2.5 %   (header 100.0 %, full payload 97.5 %)
    -12.0 dB   FER  6.0 %   (header 98.0 %, full payload 94.0 %)  <- crossing
    -12.5 dB   FER 14.0 %   (header 95.5 %, full payload 86.0 %)
    -13.0 dB   FER 28.0 %   (header 88.0 %, full payload 72.0 %)
    -13.5 dB   FER 42.0 %
    -14.0 dB   FER 67.5 %   (header 55.5 %, full payload 32.5 %)

Reported S/N at the crossing: -12.3 dB (median over the 37 decoded frames at
-12.0). The rescue path's scalar-G estimator reads the channel honestly; the
old per-cell number for this rung (16.7 at a -8.5 threshold) was that
estimator's noise inflation, which is why rate control never targets
repetition rungs from the estimate axis.

The floor then moved again with the sub-window phase tracker (see the
tracker section below).  200-frame re-measurement, same receiver plus the
tracker:

    -12.0 dB   FER  0.5 %
    -12.5 dB   FER  3.0 %
    -13.0 dB   FER  8.0 %   <- crossing
    -13.5 dB   FER 16.5 %
    -14.0 dB   FER 38.0 %

Reported S/N at the new crossing: -12.8 dB (median); Eb/N0 3.8 dB in the
2742 Hz band.  The 4-block r16 frame at -12 dB -- the shape the old "shared
limitation" paragraph below could not decode -- went from 67 % FER to 0 %
(30/30 frames), because the residual CFO drift across a ~12 s window is
exactly what the tracker fits and removes.

The acquisition fine stage used to take the global maximum over a window
[-3, +4] symbols around the coarse hit. At depth the true preamble peak sits
at only 0.55-1.0x the window maximum, so noise peaks inside the window dragged
correct coarse hits onto false starts (start recovery 17/15/10 at
-13/-14/-15 dB). The fine stage now takes the earliest peak at least half the
window maximum -- the rule its coarse stage already used -- which held the
true start 24/24 at all three depths, and end-to-end rescue then matched the
true-start genie bound at -13/-14. Below -12.5 the remaining wall is header
decoding at extreme depth: at -14 the genie (true start, true CFO) decodes
only ~55-88 % of headers depending on the frame sample, i.e. CFO-correlation
coherence and LDPC convergence, not acquisition, are what is left. The C++
receiver now carries the same rescue path and the same acquisition rule
(ported after this row was written).  Parity measured at the 1-block ladder
shape: r16 bench FER 4.0 % at -12 dB (100 frames) vs Python's 6.0 %;
identical payloads on single-frame interop at r16 -11.5 and -12 with +30 Hz
CFO, r32 -14 and r64 -18.  The multi-block limitation recorded here at the
time (the flat scalar gain cannot track residual CFO drift over a ~14 s
window) was later fixed by the sub-window phase tracker -- both stacks now
decode the 4-block r16 frame at -12 dB (Python 0 % FER over 30 frames; the
C++ bench's default 4-block shape went from 61 % to 2.5 % FER over 40).
The current parity evidence is the same-IQ comparison (E10) below.

Rungs 19/20 (r32, r64) close the sensitivity campaign. Both were screened at
60 frames under pre-committed rules (re-add only if <=10 % FER at the rule
point; screens: 0 % at -12.5 for r32, 5 % at -18 for r64), then measured at
200 frames per point through the rescue receiver:

    r32:  -12.5 dB  FER  0.0 %   (header 100 %, full payload 100 %)
          -13.0 dB  FER  0.0 %
          -13.5 dB  FER  0.0 %
          -14.0 dB  FER  0.0 %   (zero block errors over 200 frames)
          -14.5 dB  FER  1.5 %
          -15.0 dB  FER  5.0 %   <- crossing
          -15.5 dB  FER 12.5 %
          -16.0 dB  FER 23.5 %
    r64:  -17.0 dB  FER  2.0 %   (header 99.0 %, full payload 98.0 %)
          -17.5 dB  FER  3.5 %
          -18.0 dB  FER  7.0 %   (header 98.5 %, full payload 93.0 %)  <- crossing
          -18.5 dB  FER 10.5 %

Both rungs were then re-measured with the sub-window phase tracker, 200
frames per point:

    r32:  -14.0 dB  FER  0.0 %
          -14.5 dB  FER  0.0 %   (zero errors over 400 frames)
          -15.0 dB  FER  1.5 %
          -15.5 dB  FER  3.5 %
          -16.0 dB  FER  5.5 %   <- crossing
          -16.5 dB  FER 21.0 %
    r64:  -17.5 dB  FER  2.0 %
          -18.0 dB  FER  3.0 %
          -18.5 dB  FER  4.0 %
          -19.0 dB  FER  5.0 %   <- crossing
          -19.5 dB  FER 17.0 %

The doubling rule held to the bottom of the ladder: -8.5 -> -12.0 -> -15.0 ->
-18.0 dB before the tracker, and -8.5 -> -13.0 -> -16.0 -> -19.0 dB with it
(~3 dB per doubling of the same (696, 168) codeword, no new code).
Reported S/N at the crossings reads 0.0-0.8 dB below the channel S/N: at
these depths the scalar-G estimator's pilot residual is noise-dominated and
reads slightly low, which is conservative for link budgets. Airtime is the
cost: r32 frames run ~9.4 s and r64 ~18.8 s, so both are step-down rungs
reached only after repeated failures. The C++ rung table carries both (21/21
healthy round-trips), and the C++ receiver now carries the same rescue path:
single-frame deep interop at r32 -14 and r64 -18 returns the identical
payload, and the C++ bench reproduces the Python FER at the 1-block shape
(r32 0.0 % at -14, 60 frames).

## LDPC iteration probe (campaign phase 5): rejected with data

The remaining wall below -12.5 dB was attributed to "CFO-correlation
coherence and LDPC convergence".  The convergence half was probed directly:
r16, 60 frames per point, every LDPCCode.decode call instrumented (class,
iterations, converged) at max_iter 150 and 300.

- Production header (per-cell equaliser): 0/300 decodes converge at
  -13/-13.5/-14 -- the known production wall; the rescue path carries
  these depths, as designed.
- Rescue header (scalar-G LLR): 84-95 % of candidate decodes exhaust their
  iteration budget, but converged decodes finish at a median of 12-16
  iterations (p90 20-44, max 114).  Exhaustion is an LLR-quality failure
  (wrong alias candidate, or CFO coherence lost), not an iteration
  shortage: the decoder that can converge does so in a few tens of passes.
- Payload blocks: converged decodes top out at 72 iterations -- the 150
  cap never binds; the 32-70 % non-converged blocks are undecodable LLRs.
- max_iter 150 -> 300 moved FER by 1.6-1.7 pp (one frame in 60 at each
  point: 30.0->28.3, 48.3->46.7, 76.7->75.0) at 1.55-1.58x wall clock.
  The pre-committed adoption rule required >=5 pp at -13.5/-14 with
  <=1.5x time; both criteria fail, so the schedule stays at 150.

Conclusion: iteration budget is not the lever at the deep end.  The wall
is front-end LLR quality -- residual CFO coherence and the flat scalar
gain -- consistent with the genie bound (true start, true CFO, still only
~55-88 % of headers decode at -14).  A protograph redesign was explicitly
out of scope for this campaign; the same LLR-quality evidence says a
stronger code alone would not move the -12/-15/-18 floors either.

## Sub-window phase tracker (extension 2): per-symbol rejected, sub-window adopted

The multi-block limitation above had a single-frame sibling: even 1-block deep
frames pay for residual CFO drift across the ~14 s scalar-G window.  Two
trackers were prototyped and measured before either touched the tree.

**E8 -- per-symbol pilot phase tracker: REJECTED.**  Derotate each symbol by
the measured lag-1 pilot phase step.  At r16 -13 FER went 30 % -> 98 %: the
per-pilot phase estimate at this depth is noise-dominated (true residual drift
measured at ~0.2 Hz against a lag-1 phase step of ~0.07 rad), so the tracker
integrates uniform noise into a random frequency ramp that destroys the
coherent integration it was meant to protect.

**E9 -- sub-window slope fit: ADOPTED.**  Split the window into W = min(16,
n//8) sub-windows of >= 8 symbols, take one |H|-weighted flat gain per
sub-window, unwrap the pilot phases, fit a straight line through them
(least squares on time), and derotate every symbol by the fitted slope.
Garbage fits (|slope| beyond the pilot Nyquist limit) fall back to the flat
gain.  Every measured point improved:

    r16 -13.0   FER 30 % -> 10 %      r16 -13.5   48 % -> 18 %
    r16 -14.0   FER 77 % -> 47 %      4-block r16 -12   66.7 % -> 0 % (30/30)
    r32 -15.0   3.3 % -> 1.7 %        r64 -18.0   5.0 % -> 3.3 %
    r64 -18.5  11.7 % -> 3.3 %

The pre-committed adoption rule (>= 5 pp at >= 2 points) was cleared many
times over; cost ~1.2x wall clock on the rescue path.  Adopted in
`halcyon/ofdm.py::Phy.demodulate_scalar` (vectorized reshape gain averaging,
mathematically identical to the prototype) and ported to C++
`Impl::demodulate_scalar` (np.unwrap semantics, unweighted time centroid,
|H|-weighted slope, pilot-Nyquist clamp).  Both stacks pass the 21-case C++
selftest, the 5-case deep interop (including the 4-block r16 -12 shape) and
the full test suite.

## False-alarm program (post-advisor): PASS, all pre-committed criteria

Noise-only and wrong-signal inputs through the production receiver, criteria
committed before the runs:

- **Payload false deliveries: 0** in Python N=1000 and C++ N=1500 r64-length
  noise-only windows (expected <= 0.4 header hits by the 2^-16 CRC; the
  3/N bound covers deliveries), 0 in 40 wrong-rung signals, 0 in 30
  truncated frames.
- **Structural lock on noise: 100 % -- by design.**  The unverified-start
  fallback exists so a real frame is never missed; the CRCs are the gates,
  and no gate opened.
- **CPU: within budget.**  Python median 3.92 s per r64-length window vs the
  4.7 s budget; C++ median 4.23 s (mean/tail inflated by machine contention,
  noted honestly in the run log).
- **Real capture**: the twente-wide capture window behaves identically
  (N=200, zero deliveries).

One finding is recorded, not fixed: a frame shifted +5000 samples into a
noise prefix (mid-capture onset) is missed detection, not false delivery --
Python acquire anchored on prefix noise (start=3, no decode, 30/30 on its
seed set) while the C++ receiver found and decoded the true start
(start=5000, ok=True, same IQ file).  The stacks diverge here; a
candidate-list / multi-start acquire experiment is the follow-up.  The CRC
held in every case, so the failure mode is safe (missed, never forged).

## Fading survey (post-advisor): the AWGN floors are the ceiling

The advisors were right that AWGN-only numbers flatter a deep-SNR design.
60 frames per point through the repo's Watterson presets, each rung at its
new AWGN threshold:

    good  path (main + 2 ms / -6 dB echo, 0.1 Hz):
      r16 @ -13.0   FER 93.3 %      r32 @ -16.5   FER 100 %
      r64 @ -19.0   FER 100 %
    moderate path:  r16 / r32 / r64   FER 100 % / 100 % / 100 %
    poor path:      r16 / r32 / r64   FER 100 % / 100 % / 100 %
    Harness sanity at the same depths: AWGN r16 @ -13 = 9/10 ok (matches the
    sweep), good-path mcs7 @ +8 (its AWGN threshold) = 2/10 ok.

The -6 dB echo puts ~6 dB notches across the band; the scalar-G rescue is a
flat gain and cannot equalise dispersion, and the per-cell retry fires only
when scalar-G buys zero blocks.  Reading: the -13/-16/-19 dB floors are the
AWGN sensitivity limit, not operating points -- under multipath the deep rungs
need operating margin, and a dispersion-aware rescue (per-cell retry on any
partial block, or per-cell-then-compare) is the flagged follow-up, not a
shipped change.

## Same-IQ parity (E10) and the bench-harness caveat

The C++ and Python benches disagreed at r64 -19 (C++ 12.7 % FER over 150
frames vs Python 5.0 % over 200) despite identical noise conventions
(p * (fs/bandwidth) / 10^(snr/10), sigma = sqrt(noise/2) per real dimension,
verified side by side).  E10 settles it: 40 identical IQ frames generated by
the Python harness and fed to both receivers at r64 -19:

    Python 37/40 ok, C++ 37/40 ok, ZERO frame-level mismatches -- both stacks
    fail on the same 3 frames.

Same-IQ comparison is the gold-standard parity evidence: the receivers agree
frame for frame, and the bench gap is harness sampling variance (the C++ bench
reuses one payload pattern with its own mt19937 stream; Python draws fresh
random payloads per frame).  The same-IQ decode rate (92.5 %) matches the
Python sweep (95 %), not the C++ bench's own-distribution number.

## Sound-card / VAC path: integration check, not a precision bench

The deskHPSDR null-sink loopback (vac mode, `halcyon.ssb` upconvert/downconvert
through pw-play/parec at 48 kHz) was re-run against the new floors.  Findings,
in order of confidence:

- **The integration itself works**: clean 6-block r16 frames play and record
  through the null sink and decode 2/2 with 6/6 blocks (reported S/N 44.6).
  Multi-block deep shapes survive the real audio chain end to end.
- **The audio path costs ~3 dB of depth, measured**: `upconvert` takes the real
  part after the offset shift -- lossless for the one-sided *signal* (one-sided
  noise-only round trip: 0.01 dB in-band gain) but it folds the negative-frequency
  half of any two-sided noise onto the positive side (two-sided noise-only round
  trip: **+3.01 dB** in-band gain, exactly 10*log10(2)).  The baseband simulation
  adds noise in-band only, so the same S/N argument is ~3 dB harder after the
  audio round trip.  Measured crossovers: DSP bypass (resample round trip, no
  card, sweep-convention noise) r16 between -10 and -11 (3/3, 3/3, 1/3 at
  -8/-10/-11); the full card path between -11 and -12 (harness convention);
  simulation floor -13.0.  The residual beyond the 3.01 dB fold is resampler
  spectral shaping, not further decomposed.
- **Real captures mixed through this path do not validate the deep floors**:
  the twente-wide capture at r16 -8 (harness convention) went 0/4, consistent
  with the fold plus whatever in-band components the capture carries.  The path
  is kept as an integration check; threshold-grade measurements stay in the
  baseband simulation, which models the modem's own domain.  A proper polyphase
  48k<->12k chain (harness, or `halcyon.ssb` -- which the FSK link uses and is
  verified on its own axis) is the flagged fix, not done here.

## Fading payload root cause + the CIR prototype (E11): measured, not adopted

The fading survey above measured deep rungs at their thresholds; a healthy-rung
probe showed the failure flips sides under dispersion.  mcs7 at +8 dB (its own
AWGN threshold) under the repo's "good" preset decodes 2/10 -- and the split is
header 10/10, payload 2/10: the *payload* dies, the opposite of the deep rungs
(header 4/20, payload 0 blocks even when the header survived, so deep fading
failure is header-bound and no payload-side change can reach it).

Root cause, measured: the per-cell equaliser interpolates pilot H real/imag
(`np.interp` chords).  A 2 ms echo rotates phase 5.5 full cycles across the
2742 Hz band -- 68 deg between adjacent pilots (94 Hz spacing) -- so a chord
midpoint is ~17 deg off in phase and 0.83x in amplitude (equalised-symbol EVM
vs ground truth: 8.2 %).  The 3-point-curvature noise estimator then reads the
ripple as noise, inflating variance and collapsing the LLRs.  A second finding
for the record: `Channel`'s p_in/p_out normalisation cancels the static
*amplitude* ripple exactly for single-tone excitation (measured |H| = 1.0003
flat, phase preserved) -- the repo presets impart phase-only dispersion, while
real Watterson paths notch amplitude too.  Changing that would invalidate every
historical fading table, so it is flagged, not touched.

The CIR prototype fits the 30 pilots per frame jointly (the echo is quasi-static
across a frame) to a delay dictionary -- 16 taps on a 1/(2B) grid, 0..2.7 ms --
and evaluates the fitted delay model at every data carrier, so it interpolates
the way a real multipath channel does instead of by chord.  Noise-free
reconstruction EVM: 0.4 % (vs 8.2 % chord).  Two traps it walked into, both
measured: the dictionary is ill-conditioned (cond 8e10), so the fit must be
joint across symbols to keep pilot-noise amplification down; and the pooled
residual needs the P/(P-K) dof correction *multiplied* -- the first version
divided, reporting +8 dB as +22 dB (confident wrong LLRs, 0/10).

Results (repo "good" preset, 10-20 frames/point):

    mcs7 @ +8 good:    2/10 -> 7/10        mcs7 @ +8 AWGN: 10/10 -> 10/10
    r16 @ -13 good:    3/20 -> 3/20        r16 @ -13 AWGN: 18/20 -> 18/20
    r16 @ -13 moderate: 0/20 -> 0/20       r32 @ -16.5 good/moderate: 0/20 -> 0/20

Pre-committed adoption rule: >=7/10 on good-fading mcs7 AND >=20 pp at >=2 deep
fading points AND <=2 pp AWGN regression.  First and third met; the deep
criterion is structurally unreachable for an equaliser change (header-bound,
measured above) -- 0 pp everywhere.  Rule not met: NOT adopted.  The prototype
lives in /tmp/pre/e11_cir_equalize.py; adopting it would need the header side
under dispersion (open), a C++ port and full regression.

## Mid-capture onset retry (E12): 0/30 -> 29/30, gated off pending CPU budget

The shifted-onset finding from the false-alarm program, root-caused: a frame
arriving 5000 samples into a noise prefix at the -18 dB operating level puts
914 decimated lags above half the coarse max, with noise peaks up to 0.87x the
max in the first 150 samples, and the decimated surface's own global best sat
on noise (lag 552).  The earliest-peak rule then locked sample 3 (0/30 of the
shifted set decoded), while the C++ receiver's dense full-rate architecture
found the true start on the same IQ.

A full-rate scan ranks the truth first on that capture (peak = 1.000x max, zero
lags above it) -- but the earliest rule still prefers prefix noise there (lag 7),
so neither density nor threshold alone fixes it.  The measured design is a
strength-ordered bounded retry: `Phy.dense_retry_candidates` returns the
strongest full-rate peak then the earliest lag at half the max (>= 1 symbol
apart, kmax = 2), and `Modem.receive` retries the header at each candidate
after a miss.  The first attempt is always the ordinary acquire answer, so
healthy and normal-deep frames pay nothing; every delivery stays CRC-gated.

Measured:

- shifted-onset set (r16 frame + 5000-sample prefix at operating level):
  **29/30 delivered, start within 2 samples of truth on 29/30** (was 0/30).
- AWGN r16 @ -13: 18/20, unchanged.  Truncated frames: 0 deliveries, and the
  retry never fires (their headers are intact).  Wrong-rung inputs are
  structurally unaffected (header decodes -> no retry).
- False-alarm recheck (100 noise-only r64-length windows): header 0,
  **deliveries 0** -- integrity intact -- but CPU median **15.39 s** (max
  17.63 s) vs the pre-committed 4.7 s noise-window budget (old median 3.92 s).
  That is 82 % of r64 airtime: still real-time on the worst-case window, but
  the 25 %-waste budget is broken.

Disposition, resolved by measurement: the C++ receiver needs **no port** --
its candidate-verified acquisition (strongest-first `top_`, each verified with
a per-cell header decode at acquire time) already covers mid-capture onset
natively.  Measured on the Python generator's 30-frame shifted set: C++
**30/30 delivered, start within 2 samples on all 30, ~0.6 s/frame internal**;
noise-only r64 windows: **3.5 s median internal, inside the 4.7 s budget**
(rx JSON `ms` field, 5 windows, zero header/deliveries).  E12 was therefore
a C++→Python parity fix, not the reverse.  Python's default flipped to ON for
capability parity (`Modem.retry_on_miss = True`; the flag is the opt-out for
Python-hosted deployments, whose reference-implementation cost on header-missed
windows is the 15.4 s median above).  A same-IQ parity test (ASCII payload,
seed 7000) now pins both stacks decoding one shifted capture in
tests/test_cpp_data_path.py.
