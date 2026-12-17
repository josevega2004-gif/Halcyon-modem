# Handoff: C++ receiver fails the high-order rungs

Status: **RESOLVED** — see the fix commit. Root cause: the acquisition
verification loop tried its +-3 Hz CFO trim in sweep order (-3 first) and
accepted the first offset that passed the header CRC.  The header, being
short, coded and repeated, decodes across the whole trim, so a zero-CFO
frame locked onto -3 Hz and `receive` derotated the payload by a phase ramp
that destroyed subcarrier orthogonality.  QPSK survived the leakage; 16QAM
7/8 and above did not.  The fix verifies at the lead's own offset first and
widens symmetrically.  Everything below is kept as the investigation record.

Status (was): **open, root cause unknown.** This document exists so the next person can
pick up without repeating the dead ends. Written after an investigation in which
several confident hypotheses turned out to be measurement errors; the "ruled out"
section is as important as the evidence.

## Symptom

`./cpp/build/halcyon-modem selftest` decodes **9 of 17** rungs. Interop fails 5
checks (`cpp/tests/interop.py`): C++ self-test, py->c++ mcs 9, py->c++ mcs 16,
awgn mcs 9 at 15 dB, awgn mcs 16 at 30 dB.

Failing rungs: 16QAM 7/8, 64QAM 2/3, 3/4, 5/6, 7/8, 256QAM 5/6, 8/9.
Passing: every QPSK rung and 16QAM 2/3 and 3/4 in the two-block shapes.

The split tracks **payload modulation** (bps >= 4) and, in the one-block selftest,
also block phase. It does **not** track block length.

Python decodes all of these frames correctly, including the exact frames C++
fails on (`Modem.receive` on the same waveform returns `ok=True`).

## Evidence (reproducible)

Frame: `modem.build(b"test de halcyon k", 9, seq=0)`, written as float32
interleaved I/Q. 8 symbols total: 2 preamble, 2 header, 4 payload.

1. **Header decodes.** C++ reports `header_ok: true`, `mcs 9`, `blocks 1`, `seq 0`
   on the frame it then fails to decode payload for. Header LDPC edge set in
   `cpp/data/wide.bin` is identical to `Modem.header_code()`.

2. **Window offsets agree.** C++ payload window is `p_off = 2304`, `n_syms = 4`
   (traced from `receive`). Python uses the same.

3. **Carrier maps agree.** `data_bins` / `pilot_bins` (built in
   `Modem::Impl::load` from `kBinLo=11`, `kBinHi=127`, `kPilotStep=4`) are
   element-for-element identical to `phy.data` and `phy.pilots`.

4. **Transmitter is clean.** The payload symbol matrix handed to
   `phy.modulate` has every carrier at magnitude 1.0 or 1.342. `modulate`
   round-trips it exactly (FFT of the symbol returns the input times 22.627).
   Python's `demodulate` returns those same symbols exactly.

5. **C++'s demodulated grid is incoherent.** With `Y_TRACE` on the payload call
   (4 symbols at `p_off=2304`), comparing C++'s `Y` at the data and pilot bins
   against Python's FFT of the identical window:

   | | Python | C++ |
   |---|---|---|
   | data-carrier magnitudes | 3 values: 10.12, 22.63, 30.36 | ~250 values, 5.76 to 48.12 |
   | pilot magnitudes | flat 22.63 | 13.05 to 28.62 |

   Python's are the transmitted signal. C++'s are not a rotation or a scaling of
   them (best-fit residual CFO is -0.2 Hz and still leaves 0.42 mean error).

   **Caveat, important:** a later `SEG_TRACE` of `buf[]` did not reproduce these
   numbers and did not match any offset in the input file. That trace is
   unreliable (it printed `buf` after a loop, with `n_syms` reported as 4 for a
   call site that should be 2). Do not trust it. Re-derive from `Y` if you
   instrument anything.

6. **CFO lead.** C++ reports `cfo_hz = -3.00` on this frame; Python reports
   0.0 Hz. Untested hypothesis: C++ rotates samples by -3 Hz where none is
   needed, which would scramble the grid. **Not demonstrated.**

## Ruled out (do not re-investigate)

- Carrier map, interleaver table, header LDPC code, header CRC — verified
  identical to Python.
- Interpolation method (`np.interp` vs a C++ spline) — the raw per-pilot
  estimates already disagree *before* any smoothing.
- `kHeaderSyms = 2` vs Python's `header_syms = 3`: they mean different things
  (header symbols per copy vs per repeat), and both sides behave consistently.
- Per-cell vs scalar payload variance: measured on 32 faded captures, scalar
  gives 124/192 blocks and per-cell gives 180/192. Per-cell is correct; do not
  "fix" it by switching back.
- Pilot-bin contamination: `|Y|` at all 30 pilot bins is exactly 22.627 (+/-1e-6).
- Acquisition: headers decode on these frames; this is past that stage.

## Measurement traps I fell into (avoid these)

1. **Do not normalise a symbol by its own peak to infer its constellation.**
   Doing so manufactured 0.707 and 0.316/0.949 "levels" from a clean symbol and
   produced two rounds of false "transmitter is mis-scaled" conclusions.
2. **Do not reconstruct window offsets by hand.** Use the offsets the receiver
   reports (add a trace inside `demodulate`, print `n_syms` and base offsets).
3. **Verify a trace before believing it:** take a known input value and confirm
   the trace prints it. The `SEG_TRACE` failure above would have been caught by
   printing `rx[base]` directly instead of `buf[0]`.

## What is already shipped and sound

`ce380a5` on `main`: header-arbitration acquisition. Header decoding went from
733/768 to 762/768 on a measured capture matrix (awgn/good/moderate/poor x
30/20/16 dB x 32 seeds x 0/30 Hz), blocks after a good header unchanged
(180/192). Not implicated in this bug — the failing frames decode their header.

## Suggested next step

In `Modem::Impl::demodulate` (`cpp/src/halcyon.cpp`, around the `Y` build and
`Hp` computation), print for one payload call:
`rx[base]` (a raw input sample), `buf[0]`, `buf[1]`, and `Y[data_bins[0]]`, for
`base = s*kSymLen + kCp`. Compare `rx[base]` against the input file at
`2304+64`. If `rx[base]` is wrong, the fault is upstream (CFO application, start
offset, capture). If `rx[base]` is right but `Y` is wrong, the fault is in
`fft()`. That single comparison splits the remaining space in two.
