# Halcyon measured thresholds

Measured payload thresholds, `awgn` channel, block error rate <= 10 %.

Geometry bandwidth: **2742 Hz**.

| MCS | mode | info rate | bandwidth | channel S/N | Eb/N0 | receiver S/N |
|----:|------|----------:|----------:|------------:|------:|-------------:|
| 0 | QPSK 1/4 r4 | 227 bps | 2742 Hz | -5.0 dB | 5.8 dB | 11.8 dB |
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
| 17 | QPSK 1/4 r8 | 113 bps | 2742 Hz | -8.0 dB | 5.8 dB | 15.0 dB |
| 18 | QPSK 1/4 r16 | 57 bps | 2742 Hz | -11.0 dB | 5.8 dB | -11.4 dB |

Rung 17 was measured in its own sweep against the same criterion (6 frames x 6
blocks): the hr=8 header's convergence wall sits at -8.5 dB, just below the
payload floor, so the threshold is payload-limited and the header never fails
first. Under Watterson fading the rung reaches -6 dB (moderate) and -5 dB (poor).

Rung 18 (r16) was measured under the stricter protocol the reviews demanded:
200 frames per point, through the integrated receiver including the deep-SNR
rescue path (`modem.py::_rescue_header`, which runs only after the ordinary
per-cell header loop has failed). Block FER against the 10 % crossing:

    -10.5 dB   FER  9.0 %   (header 98.5 %, full payload 91.0 %)
    -11.0 dB   FER  6.5 %   (header 95.5 %, full payload 93.5 %)  <- crossing
    -11.5 dB   FER 12.0 %
    -12.0 dB   FER 21.5 %

Reported S/N at the crossing: -11.4 dB (median over the 39 decoded frames at
-11.0). The rescue path's scalar-G estimator reads the channel honestly; the
old per-cell number for this rung (16.7 at a -8.5 threshold) was that
estimator's noise inflation, which is why rate control never targets
repetition rungs from the estimate axis.

The remaining wall is start acquisition, not CFO or coding: every frame lost
at -11.5/-12 loses its header acquisition, and every rescued frame decodes its
payload completely. Genie runs (true start, true CFO) decode the r16 header
23/24 at -13 dB and 19/24 at -14 dB, where `acquire`'s start is correct only
19/24 and 15/24 times -- up to ~2-3 dB more sits below this floor behind a
better start detector. The C++ port has not yet gained the rescue path, so its
deep-SNR capability trails this row until it is ported.
