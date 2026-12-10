# Halcyon and modem73: a comparison

Two open-source data modems, built for different jobs. This note records what
each one is, how its numbers were produced, and where they can and cannot be
compared. It is a snapshot, not a benchmark: the Halcyon figures were measured
by this repository's code, and the modem73 figures are the ones its own
documentation and source publish. No modem73 code was run for this note.

| | Halcyon | modem73 |
|---|---|---|
| What it is | HF data modem with a per-frame adaptive PHY, an ARQ link layer and a PAT/VarAC host service | Software TNC with three modem families, KISS and a JSON control port |
| Version inspected | `0.1.1` (`halcyon/__init__.py`) | `2.5.0`, commit [`4232d6e`](https://github.com/RFnexus/modem73/tree/4232d6e94c088d1a2891aac1aa26502a64fd6f26) (2026-11-02) |
| Implementation | Python (modem, link, host, UI) plus a partial C++17 port of the wide PHY | C++17, single binary; some dependencies vendored under `deps/` |
| Licence | GPL-3.0-or-later (`LICENSE`) | Unlicense, public domain (`LICENSE`) |
| RF path | Complex baseband / IQ only (Hermes Lite 2, TCI); no sound-card front end | Sound card or TCP audio, any radio with 2 400 Hz of bandwidth |
| Evidence | AWGN and Watterson simulations; no on-air results | On-air use documented with photos; no published S/N tables in the repo |

## Physical layer

Halcyon is one OFDM geometry with narrower variants: 512-point FFT, 23.4 Hz
carrier spacing, 117 active carriers (87 data, 30 comb pilots), 48 ms symbols
and a 64-sample cyclic prefix at a 12 kHz complex baseband. A frame is a
two-symbol random-BPSK preamble, a QPSK rate-1/4 header and blocks of four
OFDM symbols; the header carries the MCS, block count, sequence number, ACK
bitmap and S/N report, so every frame describes itself (`halcyon/frame.py`).
The narrow profiles shrink the carrier count and, for the slowest modes, switch
the payload to non-coherent 16-FSK or 8-FSK (`halcyon/ofdm.py`,
`halcyon/mfsk.py`).

modem73's OFDM descends from [COFDMTV](https://github.com/aicodix/modem): 256
data tones plus 64 seed tones in 2 400 Hz, a Schmidl–Cox preamble, BPSK through
QAM4096, code rates 1/4–5/6, and 256–6 144-byte frames
([`phy/common.hh`](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/phy/common.hh),
[README](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/README.md)).
Its ROBUST family is a separate design: QPSK carriers at 75 Hz spacing with
20 ms symbols, 32 carriers in 2 400 Hz or 8 in 600 Hz, polar codes and chase
combining
([`phy/robust_modem.hh`](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/phy/robust_modem.hh)).
Its MFSK family uses 8, 16 or 32 tones at 250, 500 or 1 000 Hz with a K=7
convolutional code
([`phy/mfsk_modem.hh`](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/phy/mfsk_modem.hh)).

| | Halcyon | modem73 |
|---|---|---|
| Wide emission | 2 742 Hz carrier span, 2 729 Hz measured at 99 % (`results/compliance.md`) | 2 400 Hz nominal ([README](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/README.md)) |
| Subcarrier spacing | 23.4 Hz (512-point FFT) | 7.5 Hz (320 tones in 2 400 Hz); ROBUST 75 Hz |
| Symbol length | 48 ms + 5.3 ms CP | 133 ms + CP in OFDM; ROBUST 13.3 ms + 6.7 ms |
| Data carriers | 87 of 117 | 256 of 320 (OFDM); 32 or 8 (ROBUST) |
| Peak modulation | 256-QAM 8/9 | QAM4096 5/6 |
| FEC | LDPC, staircase parity, sum-product; experimental polar; one K=9 Viterbi rung | Polar with list decoding; K=7 Viterbi in MFSK |
| Fastest / slowest | 12 889 bps / 8.8 bps | >13 kbps / 99 bps (RDMN-150S) |

The peak-rate spectral efficiency is a derived figure, not a measurement in
either repository:

| | Peak rate | Bandwidth basis | bits/s/Hz |
|---|---:|---:|---:|
| Halcyon wide | 12 889 bps | 2 729 Hz measured 99 % | 4.7 |
| modem73 OFDM | >13 000 bps | 2 400 Hz nominal | >5.4 |

Halcyon's 4.7 b/s/Hz is stated in `results/compliance.md`; the modem73 column
divides its README's "over 13 kilobits per second" by 2 400 Hz. modem73 is
therefore about 15 % more spectrally efficient at the top, in an emission that
is 12 % narrower than Halcyon's measured 2 729 Hz, but the two figures use
different bandwidth bases (99 % occupied vs nominal), so treat the comparison
as indicative.

## Halcyon measured ladder (wide)

Block error ≤ 10 %, AWGN, channel S/N in the 2 742 Hz passband. Source:
`results/thresholds_awgn.md`, reproduced by
`python -m halcyon.bench --mode thresholds`. The measurement is the first 1 dB
grid point that meets the criterion over 6 frames × 6 blocks; rows carry about
±1 dB of run-to-run uncertainty.

| MCS | mode | info rate | channel S/N | Eb/N0 | receiver S/N |
|----:|------|----------:|------------:|------:|-------------:|
| 0 | QPSK 1/4 r4 | 227 bps | −3.0 dB | 7.8 dB | 8.1 dB |
| 1 | QPSK 1/8 L4 | 453 bps | −2.0 dB | 5.8 dB | 7.2 dB |
| 2 | QPSK 1/4 L2 | 906 bps | 0.0 dB | 4.8 dB | 5.9 dB |
| 3 | QPSK 1/3 | 1 208 bps | 2.0 dB | 5.6 dB | 5.8 dB |
| 4 | QPSK 1/2 | 1 812 bps | 2.6 dB | 4.4 dB | 5.8 dB |
| 5 | QPSK 3/4 | 2 719 bps | 5.7 dB | 5.7 dB | 7.1 dB |
| 6 | QPSK 7/8 | 3 172 bps | 7.0 dB | 6.4 dB | 8.1 dB |
| 7 | 16QAM 1/2 | 3 625 bps | 8.6 dB | 7.4 dB | 9.3 dB |
| 8 | 16QAM 2/3 | 4 833 bps | 10.3 dB | 7.8 dB | 10.9 dB |
| 9 | 16QAM 3/4 | 5 438 bps | 11.5 dB | 8.5 dB | 11.8 dB |
| 10 | 16QAM 7/8 | 6 344 bps | 13.7 dB | 10.1 dB | 14.0 dB |
| 11 | 64QAM 2/3 | 7 250 bps | 15.6 dB | 11.4 dB | 15.8 dB |
| 12 | 64QAM 3/4 | 8 156 bps | 17.4 dB | 12.7 dB | 17.5 dB |
| 13 | 64QAM 5/6 | 9 062 bps | 18.8 dB | 13.6 dB | 18.7 dB |
| 14 | 64QAM 7/8 | 9 516 bps | 19.6 dB | 14.2 dB | 19.7 dB |
| 15 | 256QAM 5/6 | 12 083 bps | 24.1 dB | 17.7 dB | 24.2 dB |
| 16 | 256QAM 8/9 | 12 889 bps | 25.0 dB | 18.3 dB | 25.1 dB |

## Halcyon measured ladder (narrow)

Each geometry was measured in its own passband; the last column converts to a
2 742 Hz reference at fixed noise density by
`10·log10(2742.1875 / B)`. Sources: `results/thresholds_awgn_robust.md`,
`results/thresholds_awgn_compact.md`, `results/thresholds_awgn_deep.md`,
`results/thresholds_awgn_nano.md`, aggregated in `results/mode_comparison.md`.
Mini and micro are bench/console profiles, not host fallbacks
(`halcyon/host.py`).

| Profile | Bandwidth | Mode | Speed | S/N (in band) | S/N (2 742 Hz ref.) |
|---|---:|---|---:|---:|---:|
| robust | 562 Hz | QPSK 1/3 | 250 bps | 2.0 dB | −4.9 dB |
| robust | 562 Hz | QPSK 3/4 | 562 bps | 5.5 dB | −1.4 dB |
| robust | 562 Hz | 16QAM 1/2 | 750 bps | 8.5 dB | +1.6 dB |
| compact | 492 Hz | 16FSK 1/4 r2 | 10 bps | −7.5 dB | −15.0 dB |
| compact | 492 Hz | 16FSK 1/4 | 21 bps | −6.0 dB | −13.5 dB |
| compact | 492 Hz | 16FSK 1/2 | 42 bps | −4.0 dB | −11.5 dB |
| compact | 492 Hz | 16FSK 3/4 | 62 bps | −2.5 dB | −10.0 dB |
| compact | 492 Hz | BPSK 1/4 L2 | 78 bps | +0.5 dB | −7.0 dB |
| compact | 492 Hz | 16FSK 1/2 V9 | 41 bps | −4.5 dB | −12.0 dB |
| deep | 375 Hz | 16FSK 1/4 | 21 bps | −5.0 dB | −13.6 dB |
| deep | 375 Hz | 16FSK 1/2 | 42 bps | −3.5 dB | −12.1 dB |
| deep | 375 Hz | 16FSK 3/4 | 62 bps | −1.5 dB | −10.1 dB |
| nano | 234 Hz | 8FSK 1/4 | 16 bps | −4.0 dB | −14.7 dB |
| nano | 234 Hz | 8FSK 1/2 | 31 bps | −2.0 dB | −12.7 dB |
| mini | 225 Hz | 16FSK 1/4 | 11.7 bps | — | −17.4 dB |
| micro | 175 Hz | 8FSK 1/4 | 8.8 bps | — | −18.5 dB |

## modem73 published rates (not measured here)

These are the rates modem73's README and control-port documentation publish for
each family. They are configuration capacities, not block-error thresholds; the
repository at this commit contains no measured S/N table, so no row can be
placed on Halcyon's axis without running modem73's own benches.

| Family | Modes | Rate | Bandwidth | Frame |
|---|---|---|---:|---|
| OFDM | BPSK … QAM4096, rates 1/4 … 5/6, short/normal/long | ~790 bps … >13 kbps | 2 400 Hz | 256–6 144 B |
| ROBUST (wide) | RDM-1200, RDM-800, RDM-600, RDM-300 | 1 150 / 780 / 585 / 296 bps | 2 400 Hz | 512 B |
| ROBUST (wide, short) | RDM-1200S, RDM-800S, RDM-600S, RDM-300S | 732 / 510 / 378 / 194 bps | 2 400 Hz | 172 B |
| ROBUST (narrow) | RDMN-300, RDMN-150 | 296 / 149 bps | 600 Hz | 512 B |
| ROBUST (narrow, short) | RDMN-300S, RDMN-150S | 197 / 99 bps | 600 Hz | 172 B |
| MFSK | MFSK-8, -16, -32, -32R | tens of bps; 8/16/32 tones, K=7 code | 250/500/1 000 Hz | 128 data symbols |

Sources: [README](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/README.md),
[CONTROL_PORT.md](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/CONTROL_PORT.md),
[`robust_modem.hh`](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/phy/robust_modem.hh),
[`mfsk_modem.hh`](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/phy/mfsk_modem.hh).
The ROBUST frame sizes are the 510 B / 170 B MTUs in the control-port table.

At the bottom of the scale the design intent differs. modem73's documented
floor is 99 bps in 600 Hz, plus MFSK as a weak-signal backup; it publishes no
negative-S/N threshold. Halcyon's 16-FSK and 8-FSK rungs are built to decode at
negative in-band S/N, down to −7.5 dB in 492 Hz and an equivalent −18.5 dB at
2.7 kHz, at 8.8–62 bps. How much absolute signal that saves cannot be compared
without a modem73 measurement on the same channel.

## Spectral compliance

Halcyon measures its emission rather than asserting it
(`python -m halcyon.bench --mode compliance`, `results/compliance.md`):

| Profile | Carriers | Data / pilots | Carrier span | 99 % occupied | FCC 2.8 kHz | IARU 2.7 kHz |
|---|---:|---:|---:|---:|---|---|
| default | 117 | 87 / 30 | 2 742 Hz | 2 729 Hz | pass | over |
| IARU R1 narrow | 111 | 83 / 28 | 2 602 Hz | 2 588 Hz | pass | pass |
| robust | 24 | 18 / 6 | 562 Hz | 608 Hz | pass | pass |
| compact | 21 | 15 / 6 | 492 Hz | 541 Hz | pass | pass |

modem73 states a 2 400 Hz requirement and does not publish an occupied-bandwidth
measurement in the repository, so its stated width fits both limits but its
measured 99 % width is unknown here. The 2 729 Hz Halcyon layout is 329 Hz wider
and needs the IARU narrow profile where 2.7 kHz is the cap.

## Link layer and framing

| | Halcyon | modem73 |
|---|---|---|
| Per-frame rate | MCS, block count and S/N in every header (`halcyon/frame.py`) | Mode fixed in configuration; RX auto-detects among families (`CONTROL_PORT.md`) |
| Retransmission | Selective repeat inside a burst, ACK bitmap, one-rung step-down (`halcyon/link.py`) | None found in the tree at this commit; KISS fragmentation only |
| Combining | Failed-burst LLRs kept and summed with the retransmission | Chase combining built into RDM-300/600 (`robust_modem.hh`) |
| Preamble | 2-symbol random BPSK, ±90 Hz CFO search | Schmidl–Cox; optional postamble anchor |
| Channel access | None; host is half-duplex but has no carrier sense | CSMA (sync/level), RANKED turn order, presence beacons |
| Measurement | Per-frame S/N estimate and MCS suggestion | Per-frame SNR/BER in `rx_frame_history` |

Halcyon's host service speaks the PAT/VarAC command set on 8300/8301, drives
rigs through `rigctld`, and has Hermes Lite 2 and TCI clients. modem73 exposes
KISS on 8001 and JSON on 8073, with Hamlib, rigctl, VOX, serial and CM108 PTT,
and ships an interface for Reticulum. In practice modem73 plugs into the
packet-radio ecosystem; Halcyon plugs into the Winlink/VarAC one.

The receiver-coordination difference matters operationally. Halcyon's header
identifies the MCS but not the geometry, and `geometry_for()` in
`halcyon/host.py` selects wide/compact/deep/nano from the requested bandwidth
and reported S/N, so both ends must agree on the profile family. modem73's
receiver decodes OFDM, ROBUST and MFSK simultaneously
([README](https://github.com/RFnexus/modem73/blob/4232d6e94c088d1a2891aac1aa26502a64fd6f26/README.md)),
so a station hears anything another station sends without mode coordination.

## End-to-end evidence

Halcyon ARQ goodput on AWGN, 4 000-byte messages, including preambles, ACKs and
0.2 s turnaround (`results/goodput_awgn.md`):

| S/N (2 742 Hz) | 0 dB | 5 dB | 10 dB | 15 dB | 20 dB | 25 dB | 30 dB |
|---|---:|---:|---:|---:|---:|---:|---:|
| goodput | 221 bps | 812 bps | 1 692 bps | 3 448 bps | 4 728 bps | 5 333 bps | 6 349 bps |
| mean MCS | 2.5 | 3.1 | 4.6 | 7.8 | 9.0 | 10.7 | 12.0 |
| retransmissions | 20.8 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 |

The same link on a moderate Watterson path (0.5–1 Hz Doppler, 1 ms delay, two
taps) delivers 33 bps at 22.0 dB with 0 % of messages complete
(`results/goodput_moderate.md`); the README reports 62 bps at 16 dB on the same
model and flags both figures as optimistic pending a re-run after the
fractional-delay fix. Fading is Halcyon's documented weak point.

modem73 publishes no equivalent goodput table. Its README documents on-air use
(UV-K6 with an AIOC, Xiegu X6100, IC-7300), a 10 W NVIS performance chart
(`docs/perf_10w_nvis.png`), and packaged releases for Linux, macOS, Windows,
Android and the browser. For Halcyon, all numbers above come from simulation;
nothing has been transmitted into an antenna.

## Where each is ahead

Halcyon:

* A self-describing frame and a measured adaptive ladder, with the bench
  commands and result files to reproduce every threshold.
* Deep negative-S/N modes in 175–492 Hz that modem73 does not attempt.
* A real ARQ layer with selective repeat and soft combining.
* A test suite, and a C++ wide-PHY port checked for wire compatibility.
* PAT/VarAC, rigctld, HL2 and TCI integration.

modem73:

* Usable today on a normal radio: sound-card audio, six PTT paths, KISS.
* Simultaneous decoding of all three families, with no mode agreement needed.
* Higher peak spectral efficiency in a narrower 2 400 Hz emission.
* CSMA and beacons, plus the packet/Reticulum ecosystem.
* On-air evidence and cross-platform packaging, including embedded and mobile.

## Caveats

* Halcyon's numbers are simulation-only. Its fading results are poor and its own
  README calls them optimistic; there is no audio front end, so it cannot yet
  drive an SSB rig.
* modem73 publishes modes and rates but not measured thresholds at this commit,
  so no row can be compared like-for-like with Halcyon's ladder; it also has no
  link-layer ARQ, leaving loss recovery to the application.
* Neither modem encrypts or authenticates traffic. Both fit the FCC 2.8 kHz
  limit in their default configurations, but band plans differ outside the US;
  check the regulator and the segment rules before transmitting.

## Reproducing

Halcyon, from the repository root:

```
python -m pytest -q
python -m halcyon.bench --mode thresholds
python -m halcyon.bench --mode compliance
python -m halcyon.bench --mode goodput --message-bytes 4000
```

modem73, at commit `4232d6e`:

```
git clone https://github.com/RFnexus/modem73
cd modem73 && make
./modem73 --headless --robust-mode RDM-600
```

The modem73 commands select a mode; they do not run a threshold sweep. A
like-for-like comparison would need both modems measured on the same channel
model at the same message size, which neither repository currently provides.
