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
| 18 | QPSK 1/4 r16 | 57 bps | 2742 Hz | -12.0 dB | 4.8 dB | -12.3 dB |
| 19 | QPSK 1/4 r32 | 28 bps | 2742 Hz | -15.0 dB | 4.9 dB | -15.3 dB |
| 20 | QPSK 1/4 r64 | 14 bps | 2742 Hz | -18.0 dB | 4.9 dB | -18.7 dB |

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
CFO, r32 -14 and r64 -18.  Shared limitation, both stacks: multi-block deep
frames (the C++ bench's default 4-block shape) degrade badly, because the
flat scalar gain cannot track residual CFO drift over a ~14 s window -- the
ladder's thresholds are 1-block measurements.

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

The doubling rule held to the bottom of the ladder: -8.5 -> -12.0 -> -15.0 ->
-18.0 dB, ~3 dB per doubling of the same (696, 168) codeword, no new code.
Reported S/N at the crossings reads 0.3-0.7 dB below the channel S/N: at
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
