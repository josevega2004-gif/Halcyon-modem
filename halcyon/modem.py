"""The modem: bits -> waveform and waveform -> bits, all in one place.

One object owns the PHY, the code caches and the interleaver, so a transmitter
and a receiver in the same process share exactly the same tables.
"""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np

from .bits import bits_to_bytes, bytes_to_bits, crc16
from .frame import (
    FT_ACK,
    FT_DATA,
    FT_EOT,
    FT_EOT_ACK,
    HEADER_INFO_BITS,
    HEADER_PAYLOAD_BITS,
    MAX_BLOCKS,
    MAX_PAYLOAD_BITS,
    MCS_TABLE,
    SYMS_PER_BLOCK,
    block_sizes,
    header_info,
    header_repeat,
    code_to_snr,
    mcs,
    snr_to_code,
    table_for,
    unpack_header,
)
from .ldpc import code_for
from .ofdm import Phy


@dataclass
class RxResult:
    """Everything the link layer and the operator might want to know."""

    payload: bytes = b""
    blocks_ok: np.ndarray = field(default_factory=lambda: np.zeros(0, dtype=bool))
    block_bits: list[np.ndarray] = field(default_factory=list)
    payload_bits: int = 0
    mcs: int = 0
    blocks: int = 0
    ftype: int = -1
    seq: int = -1
    ack_bitmap: int = 0
    snr_reported: float = -99.0
    mcs_sugg: int = -1
    snr_db: float = -99.0
    header_ok: bool = False
    cfo_hz: float = 0.0
    sync_ok: bool = False
    header_iterations: int = 0
    # Where the acquired frame sits in the capture.  A continuous receiver
    # needs to drop exactly the frame it decoded and keep the rest, instead of
    # re-scanning (and re-decoding) the same preamble on the next chunk.
    start_sample: int = -1
    samples: int = 0
    # Per-block LLRs from the last receive, so the link layer can sum a
    # retransmission onto the first attempt instead of starting cold.
    block_llrs: object = None
    # The noise-variance reference each stored block LLR was scaled by (the
    # winning equaliser path's var: per-cell mean, scalar-G var, CIR mean, or
    # the MFSK demap scale).  Soft combining converts a prior from its stored
    # units to the current attempt's units with this: measured on the moderate
    # path at 16 dB, the scalar-G rescue's variance reference is ~8x the
    # per-cell mean and its |LLR|s ~25x smaller (the flat gain also shrinks the
    # symbols), so an unconverted scalar-G prior contributes almost nothing to
    # a per-cell attempt, and an unconverted per-cell prior swamps a scalar-G
    # attempt 25:1.
    block_llr_var: object = None

    @property
    def ok(self) -> bool:
        return bool(self.header_ok and np.all(self.blocks_ok))


class Modem:
    # The iteration cap, measured: raising it from 40 to 150 cut block FER at
    # every point measured on both profiles (COMPACT r2 at -8 dB: 0.23 -> 0.17
    # over 5 seeds x 36 blocks; wide QPSK 1/4 r4 at -5 dB: 0.17 -> 0.10) and
    # regressed nothing.  The cap only binds on frames that were going to fail
    # anyway: a converged codeword exits early, so easy frames pay nothing.
    def __init__(self, phy: Phy | None = None, max_iter: int = 150):
        self.phy = phy or Phy()
        self.max_iter = max_iter
        # Mid-capture-onset retry (Phy.dense_retry_candidates): recovers 29/30
        # frames that arrive after a noise prefix (0/30 without), zero
        # delivery-integrity changes, and healthy frames never pay (the retry
        # only fires after a header miss).  Default ON for capability parity
        # with the C++ receiver, whose candidate-verified acquisition covers
        # the same scenario natively -- measured 30/30 on the shifted set at
        # ~0.6 s/frame, and 3.5 s median on noise-only r64 windows, inside
        # the 4.7 s budget.  This reference implementation is slower on
        # header-missed windows (15.4 s median, numpy), so a Python-hosted
        # deployment that cannot afford that sets the flag False.
        self.retry_on_miss = True
        # Gated adaptive time-model CIR equaliser (E11b item 1, results/
        # e11b_dispersion_campaign.md): sub-window delay-domain fits with a
        # per-tap line model, held-out-selected between W=2 and W=8.  Measured
        # on healthy rungs under the good path (full decode /20, two seed
        # families): mcs7@+8 4->16, 16QAM-3/4@+12 0->18..20; moderate never
        # below base (worst -1); AWGN identical; deep points unchanged.  OFF
        # by default: the production chord interpolator stays until the C++
        # port and the 200-frame revalidation land, then the default is a
        # deployment decision.
        self.cir_equalize = False
        # Last-resort CIR arbitration (advisor round 5 design): when the
        # reference payload decode leaves blocks failing, run the adaptive CIR
        # equaliser on the same window and accept it per block -- only where
        # the block's CRC-16 passes and the earlier attempts failed.  The
        # reference runs first and its passing blocks are never touched, so a
        # successful reference decode can never be lost to CIR (the moderate
        # -1.9pp pooled loss of always-on CIR is excluded by construction);
        # the success set is the union of the paths.  Extra false-accept
        # exposure is one CRC-16 gate per already-failing block per window
        # (~2^-16).  OFF by default pending the four-family battery
        # (pre-committed: paired CI lower >= -0.5pp at moderate/mod_fast,
        # good-path gains within ~95% of current, AWGN exactly neutral,
        # r64@-19 red line unchanged) plus timing on noise windows.
        self.cir_rescue = False
        n_h = self.phy.header_syms * self.phy.n_data * 2
        self.header_n = n_h
        self.header_k = n_h // 4
        if self.header_k < HEADER_INFO_BITS:  # pragma: no cover
            raise RuntimeError("header code too small")
        self._interleavers: dict[tuple[int, int], np.ndarray] = {}
        # LLR scale for the non-coherent 16-FSK modes.  The tones are normalised
        # by their per-symbol median energy, so this is a dimensionless constant;
        # 2.0 measured best of 1/2/4 on the compact profile.
        self.mfsk_scale = 2.0

    # ------------------------------------------------------------------ helpers
    def block_code(self, mcs_idx: int):
        """The block code, or ``None`` for an uncoded (CRC-only) rung."""
        n, k = block_sizes(self.phy, mcs_idx)
        mode = mcs(mcs_idx, self.phy)
        if mode.uncoded:
            return None
        if mode.codec.startswith("conv"):
            from .conv import ConvolutionalBlockCodec

            return ConvolutionalBlockCodec(
                int(mode.codec[4:]), n // max(1, mode.rep)
            )
        return code_for(n // max(1, mode.rep), k)

    def header_code(self):
        return code_for(self.header_n, self.header_k)

    def interleaver(self, blocks: int, n: int) -> np.ndarray:
        key = (blocks, n)
        perm = self._interleavers.get(key)
        if perm is None:
            rng = np.random.default_rng(blocks * 100003 + n)
            perm = rng.permutation(blocks * n)
            self._interleavers[key] = perm
        return perm

    # ----------------------------------------------------------------- transmit
    def _header_symbols(self, info: np.ndarray) -> np.ndarray:
        code = self.header_code()
        info = np.asarray(info, dtype=np.uint8).ravel()
        if info.size > code.k:  # pragma: no cover
            raise ValueError("header fields do not fit the header code")
        padded = np.zeros(code.k, dtype=np.uint8)
        padded[: info.size] = info
        cw = code.encode(padded)[0]
        return self.phy.bits_to_symbols(cw, 2)

    def build(self, payload: bytes, mcs_idx: int, **kw) -> tuple[np.ndarray, int]:
        """Frame a byte payload; returns (waveform, number_of_blocks)."""
        return self.build_bits(bytes_to_bits(payload), mcs_idx, **kw)

    def build_bits(
        self,
        bits: np.ndarray,
        mcs_idx: int,
        seq: int = 0,
        ftype: int = FT_DATA,
        ack_bitmap: int = 0,
        snr_code: int = 0,
        mcs_sugg: int = 0,
    ) -> tuple[np.ndarray, int]:
        """Frame an arbitrary bit payload; returns (waveform, number_of_blocks)."""
        bits = np.asarray(bits, dtype=np.uint8).ravel()
        if bits.size > MAX_PAYLOAD_BITS:
            raise ValueError(f"payload too large ({bits.size} > {MAX_PAYLOAD_BITS} bits)")
        n, k = block_sizes(self.phy, mcs_idx)
        cap = k - 16
        _codec = mcs(mcs_idx, self.phy).codec
        if _codec.startswith("conv"):
            constraint = int(_codec[4:])
            per_copy = n // max(1, mcs(mcs_idx, self.phy).rep)
            if 2 * (k + constraint - 1) > per_copy:
                raise ValueError("convolutional rung geometry does not fit the block")
        blocks = max(1, int(np.ceil(bits.size / cap))) if bits.size else 0
        if blocks > MAX_BLOCKS:
            raise ValueError(f"payload needs {blocks} blocks, max is {MAX_BLOCKS}")
        blocks_n = blocks

        info = np.zeros((max(blocks, 1), k), dtype=np.uint8)
        for b in range(blocks):
            part = bits[b * cap : (b + 1) * cap]
            info[b, : part.size] = part
            info[b, cap :] = crc16(info[b, :cap])
        if blocks:
            rep = max(1, mcs(mcs_idx, self.phy).rep)
            code = self.block_code(mcs_idx)
            if code is None:
                # Uncoded rung: the info bits (payload + CRC-16) are transmitted
                # as they stand.  Nothing to encode and nothing to repair.
                cw = info[:blocks].astype(np.uint8)
            else:
                cw = code.encode(info[:blocks]).astype(np.uint8)
            if rep > 1:
                cw = np.tile(cw, (1, rep))
            flat = cw.reshape(-1)
            flat = flat[self.interleaver(blocks, n)]
            _mode = mcs(mcs_idx, self.phy)
            if _mode.kind == "mfsk":
                from .mfsk import mfsk as _mfsk

                tones_n = 1 << int(_mode.tone_bits)
                pay_wave = self.phy.modulate_mfsk(_mfsk(tones_n).map_bits(flat), tones_n)
            else:
                pay_wave = self.phy.modulate(self.phy.bits_to_symbols(flat, _mode.bps))
        else:
            pay_wave = np.zeros(0, dtype=complex)

        hdr = header_info(
            version=2,
            ftype=ftype,
            mcs=mcs_idx,
            blocks=blocks_n,
            payload_bits=int(bits.size),
            seq=seq & 0xFF,
            ack_bitmap=ack_bitmap & 0xFFF,
            snr_code=snr_code & 0x1F,
            mcs_sugg=mcs_sugg & 0x0F,
        )
        hdr_syms = self._header_symbols(hdr)
        hdr_wave = self.phy.modulate(hdr_syms)
        # The header sets the frame's floor, not the payload: measured, frames with a
        # strengthened payload walled at ~0 dB because the header was still sent
        # once.  It must be repeated by the frame's whole span -- repetition *and*
        # block length -- and the receiver tries each factor until the CRC passes,
        # since it cannot know either before decoding the header.
        _m = mcs(mcs_idx, self.phy)
        hdr_rep = header_repeat(_m, self.phy)
        if hdr_rep > 1:
            hdr_wave = np.tile(hdr_wave, hdr_rep)
        pre = self.phy.preamble
        waveform = np.concatenate([pre, hdr_wave, pay_wave])
        return waveform, blocks_n

    def build_ack(
        self,
        seq: int,
        blocks_ok: np.ndarray,
        snr_db: float,
        mcs_sugg: int = 0,
        data_mcs: int = 0,
    ) -> np.ndarray:
        bitmap = 0
        for i, ok in enumerate(blocks_ok[:MAX_BLOCKS]):
            if ok:
                bitmap |= 1 << i
        hdr = header_info(
            version=2,
            ftype=FT_ACK,
            mcs=0,
            blocks=int(len(blocks_ok)),
            payload_bits=0,
            seq=seq & 0xFF,
            ack_bitmap=bitmap,
            snr_code=snr_to_code(snr_db),
            mcs_sugg=mcs_sugg & 0x0F,
        )
        hdr_syms = self._header_symbols(hdr)
        hdr_wave = self.phy.modulate(hdr_syms)
        # An ACK has no payload whose repetition can protect its header, so it
        # used to go out with one copy even when the data frame's header was
        # repeated four times.  At -2 dB the data blocks decoded on every
        # attempt but the ACK header was lost 8/8, and the link discarded good
        # data until it gave up.  Match the ACK header to the data rung's own
        # header protection; the receiver already tries 1/2/4/8 copies.
        # Narrow profiles already carry 10-12 header symbols, but the ACK still
        # has no payload repetition behind it: one and two copies both measured
        # 0/2 ACK headers at -4 dB on the compact profile while data headers
        # decoded.  Four copies is the control-frame floor there; wide high-rate
        # frames keep their single copy.
        min_rep = 4 if int(getattr(self.phy, "header_syms", 2)) >= 4 else 1
        rep = max(min_rep, header_repeat(mcs(data_mcs, self.phy), self.phy))
        if rep > 1:
            hdr_wave = np.tile(hdr_wave, rep)
        return np.concatenate([self.phy.preamble, hdr_wave])

    # -------------------------------------------------------------------- receive
    def build_eot(
        self, seq: int = 0, ack: bool = False, snr_db: float = 0.0
    ) -> np.ndarray:
        """Build a header-only end-of-session control frame.

        ``ack=False`` is the sender's EOT announcement; ``ack=True`` is the
        peer's EOT-ACK.  Both fit in the existing header, so a receiver that
        does not know the new type simply sees a header-only frame.
        """
        hdr = header_info(
            version=2,
            ftype=FT_EOT_ACK if ack else FT_EOT,
            mcs=0,
            blocks=0,
            payload_bits=0,
            seq=seq & 0xFF,
            ack_bitmap=0,
            snr_code=snr_to_code(snr_db),
            mcs_sugg=0,
        )
        hdr_wave = self.phy.modulate(self._header_symbols(hdr))
        # As with an ACK, a control frame has no payload whose repetition can
        # protect its header.  Narrow profiles need the extra copies.
        min_rep = 4 if int(getattr(self.phy, "header_syms", 2)) >= 4 else 1
        if min_rep > 1:
            hdr_wave = np.tile(hdr_wave, min_rep)
        return np.concatenate([self.phy.preamble, hdr_wave])

    def _demod_cell(self, rx, n_syms):
        """Per-cell equalisation with the CIR variant behind the gate.

        Returns the same (X, var, snr) contract as demodulate(per_cell=True);
        the gated path is Phy.cir_equalize (per-cell variance, same units).
        """
        if self.cir_equalize:
            return self.phy.cir_equalize(rx, n_syms)
        return self.phy.demodulate(rx, n_syms, per_cell=True)

    def _rescue_header(
        self, rx: np.ndarray, h_off: int
    ) -> tuple[dict, float, float, int] | None:
        """Last-resort header decode for a frame the main loop could not read.

        Returns ``(header, delta_hz, snr_db, hr)`` or ``None``.  ``rx`` arrives
        derotated by the acquisition CFO, so ``delta_hz`` is the *residual*
        offset to apply on top of it.

        The main loop's per-cell header equaliser is noise-dominated below
        about -10 dB: with two header symbols per copy there is not enough
        pilot structure per cell, and at the deep rungs the header is lost
        even though the payload's repetition would have carried it.  Two
        changes fix the deep case, both measured on 200-frame AWGN sweeps:

        * ONE coherent gain (``demodulate_scalar``) for the whole window --
          hundreds of pilot observations instead of one per cell;
        * CFO from a multi-lag correlation over the header period, resolved
          on an ALIAS/128 grid with parabolic interpolation, then ranked over
          the ALIAS ambiguity family by combined-LLR energy.

        Only called once the main loop has failed, so healthy frames never pay
        for it, and every acceptance is CRC-gated (a false header costs ~2^-16
        per attempt and the payload's block CRCs backstop it).
        """
        phy = self.phy
        sym_len = phy.sym_len
        hs = phy.header_syms
        per = hs * sym_len
        alias = phy.fs / per
        code = self.header_code()
        hdr_bits = HEADER_PAYLOAD_BITS + 16
        # Deep repeats first: the frames that reach this path are the deep
        # ones.  Candidates come from the table, so a re-added deep rung is
        # covered automatically.
        reps = sorted({header_repeat(m, phy) for m in table_for(phy)}, reverse=True)
        for hr in reps:
            span = hs * hr * sym_len
            if h_off + span > rx.size:
                if h_off + span - rx.size > 4 * sym_len:
                    continue
                rx = np.pad(rx, (0, h_off + span - rx.size))
            seg = rx[h_off : h_off + span]
            if hr == 1:
                # A single copy has no periodicity to correlate against; the
                # scalar gain alone is the deep-SNR upgrade here.
                cands = [0.0]
            else:
                # C_k = E[s_i conj(s_{i+k*PER})] rotates by exp(-2j pi f k PER/fs)
                # under a residual offset f: correlate over a +-ALIAS/2 grid.
                # The correlation is start-invariant within the header (window
                # shifts cancel in the lag products), so no rescan is needed.
                kk = np.arange(1, hr)
                Ck = np.array(
                    [
                        np.sum(seg[: span - k * per] * np.conj(seg[k * per :]))
                        for k in kk
                    ]
                )
                step = alias / 128.0
                Rs = np.arange(-alias / 2.0, alias / 2.0 + step, step)
                R = np.abs(
                    np.array(
                        [
                            np.sum(Ck * np.exp(2j * np.pi * f * kk * per / phy.fs))
                            for f in Rs
                        ]
                    )
                )
                i = int(R.argmax())
                delta0 = float(Rs[i])
                if 0 < i < R.size - 1:
                    y0, y1, y2 = float(R[i - 1]), float(R[i]), float(R[i + 1])
                    den = y0 - 2.0 * y1 + y2
                    if den != 0.0:
                        delta0 += -0.5 * (y2 - y0) / den * step
                # The lag-phase cannot tell f from f + m*ALIAS: score the whole
                # family by combined-LLR energy and decode the top few.
                scored = []
                n_off = np.arange(h_off, h_off + span)
                for m in range(-9, 10):
                    d = delta0 + m * alias
                    segd = seg * np.exp(-2j * np.pi * d * n_off / phy.fs)
                    X, var, _ = phy.demodulate_scalar(segd, hs * hr)
                    llr = phy.symbols_to_llr(X, 2, var)
                    e = float(np.mean(np.abs(llr.reshape(hr, -1).sum(axis=0))))
                    scored.append((e, d))
                scored.sort(key=lambda t: t[0], reverse=True)
                cands = [d for _, d in scored[:3]]
            for d in cands:
                rxd = phy.derotate(rx, d)
                X, var, snr = phy.demodulate_scalar(rxd[h_off : h_off + span], hs * hr)
                llr = phy.symbols_to_llr(X, 2, var)
                if hr > 1:
                    llr = llr.reshape(hr, llr.size // hr).sum(axis=0)
                bits_h, conv, _ = code.decode(llr, max_iter=max(self.max_iter, 60))
                if not conv:
                    continue
                body = bits_h[:hdr_bits]
                if not np.array_equal(
                    crc16(body[:HEADER_PAYLOAD_BITS].copy()), body[HEADER_PAYLOAD_BITS:]
                ):
                    continue
                cand = unpack_header(body[:HEADER_PAYLOAD_BITS])
                if (
                    cand["version"] != 2
                    or cand["mcs"] >= len(table_for(phy))
                    or cand["blocks"] > MAX_BLOCKS
                ):
                    continue
                return cand, d, snr, hr
        return None

    def receive(
        self,
        rx: np.ndarray,
        prior: list | None = None,
        prior_var: list | None = None,
        _acq: tuple[int, float] | None = None,
    ) -> RxResult:
        rx = np.asarray(rx, dtype=complex)
        rx0 = rx  # the retry below must see the raw capture, not the derotation
        res = RxResult()
        # ``_acq`` carries an externally supplied (start, cfo) for the bounded
        # mid-capture-onset retry below.  Internal only.
        acq = _acq if _acq is not None else self.phy.acquire(rx)
        if acq is None:
            return res
        start, cfo = acq
        res.cfo_hz = cfo
        res.sync_ok = True
        res.start_sample = int(start)
        rx = self.phy.derotate(rx, cfo)
        sym_len = self.phy.sym_len
        h_off = start + self.phy.preamble_syms * sym_len
        hs = self.phy.header_syms
        hdr_bits = HEADER_PAYLOAD_BITS + 16
        # A frame acquired a sample or two late overruns the capture by exactly
        # that much at the end, and this used to abandon the whole burst for it --
        # deterministically, at every seed: start +1, +2 and +3 measured 0/6
        # blocks where start 0 and -1 measured 6/6, with the *same* 5 % raw bit
        # error rate and the same noise estimate.  Nothing in the waveform was
        # wrong; the receiver refused frames it could have decoded.  Padding the
        # tail costs nothing, and a couple of samples of guard-interval slack are
        # harmless (see ``Ofdm.acquire``).
        if h_off + hs * sym_len > rx.size:
            rx = np.pad(rx, (0, h_off + hs * sym_len - rx.size))
        # The sender repeats the header by the payload's repetition factor, and the
        # receiver cannot know that factor before it has decoded the header.  Try
        # each one in turn and let the header CRC settle it; ascending order means
        # ordinary single-copy frames pay for one attempt only.
        #
        # A doubled preamble was implemented and measured as an escape from the
        # -4 dB sync wall and dropped: a repeated preamble makes the correlation
        # peak ambiguous among its copies, and at -4 dB acquisition locked on the
        # wrong one more often than with the short preamble (100 % header loss
        # against 25 %, 4 frames).
        hdr = None
        for hr in (1, 2, 4, 8, 16):
            span = hs * hr * sym_len
            if h_off + span > rx.size:
                if h_off + span - rx.size > 4 * sym_len:
                    break
                rx = np.pad(rx, (0, h_off + span - rx.size))
            # per_cell for the header as for the payload: the header sits on the
            # same carriers, so a fade that nulls them must not reach the decoder
            # as confident wrong bits.  On channel.py's moderate path a 6-block
            # burst that lost its header decoded zero blocks, so this was the
            # limiting path on fading, not the payload.
            Xh, var_h, snr_h = self._demod_cell(rx[h_off : h_off + span], hs * hr)
            llr_h = self.phy.symbols_to_llr(Xh, 2, var_h)
            if hr > 1:
                llr_h = llr_h.reshape(hr, llr_h.size // hr).sum(axis=0)
            bits_h, conv, iters = self.header_code().decode(
                llr_h, max_iter=max(self.max_iter, 60)
            )
            res.header_iterations = iters
            if not conv:
                continue
            body = bits_h[:hdr_bits]
            if not np.array_equal(
                crc16(body[:HEADER_PAYLOAD_BITS].copy()), body[HEADER_PAYLOAD_BITS:]
            ):
                continue
            cand = unpack_header(body[:HEADER_PAYLOAD_BITS])
            # `blocks` is a 6-bit field, so a sender could claim up to 63 while
            # the format allows MAX_BLOCKS; decoding against a claim no sender is
            # allowed to make is work spent on a frame that cannot be genuine.
            if (
                cand["version"] != 2
                or cand["mcs"] >= len(table_for(self.phy))
                or cand["blocks"] > MAX_BLOCKS
            ):
                continue
            hdr = cand
            break
        # Deep-SNR fallback: the per-cell loop above is the right equaliser
        # everywhere the channel supports it; below the rungs' floors the
        # header dies on estimation noise, not on the code.  Rescue runs only
        # here, so ordinary frames never pay for it.
        rescued = False
        if hdr is None:
            resc = self._rescue_header(rx, h_off)
            if resc is not None:
                hdr, delta, snr_h, hr = resc
                rescued = True
                rx = self.phy.derotate(rx, delta)
                res.cfo_hz += delta
        if hdr is None and _acq is None and self.retry_on_miss:
            # Mid-capture onset retry: the first attempt above is always the
            # ordinary acquire answer, so healthy and normal-deep frames never
            # pay; only a missed header does.  The strongest full-rate peak is
            # tried first, then the earliest at half the max (see
            # ``Phy.dense_retry_candidates``).  Every delivery is still
            # CRC-gated -- the retry can only turn misses into decodes.
            for cand in self.phy.dense_retry_candidates(rx0, int(start)):
                res2 = self.receive(rx0, prior, prior_var, _acq=cand)
                if res2.header_ok:
                    return res2
        if hdr is None:
            return res
        res.header_ok = True
        res.ftype = hdr["ftype"]
        res.mcs = hdr["mcs"]
        res.blocks = hdr["blocks"]
        res.payload_bits = hdr["payload_bits"]
        res.seq = hdr["seq"]
        res.ack_bitmap = hdr["ack_bitmap"]
        res.snr_reported = code_to_snr(hdr["snr_code"])
        res.mcs_sugg = hdr["mcs_sugg"]
        res.snr_db = snr_h
        if hdr["ftype"] == FT_ACK or res.blocks == 0:
            res.blocks_ok = np.zeros(0, dtype=bool)
            # samples is a count from start_sample, not an absolute end offset;
            # the caller drops exactly the frame it just decoded.
            res.samples = int(h_off - start + hs * hr * sym_len)
            return res

        blocks = res.blocks
        _m = mcs(res.mcs, self.phy)
        rep = max(1, _m.rep)
        # Payload starts after every copy of the header, however many the sender
        # used -- the factor comes from the decoded MCS, not from how we got here.
        p_off = h_off + hs * header_repeat(_m, self.phy) * sym_len
        block_mult = max(1, mcs(res.mcs, self.phy).block_mult)
        n_syms = blocks * self.phy.syms_per_block * rep * block_mult
        need = p_off + n_syms * sym_len
        if need > rx.size:
            # Only a genuinely truncated capture is fatal; a late acquisition is
            # not -- it overruns by the offset and decodes once the tail is padded.
            if need - rx.size > sym_len:
                res.blocks_ok = np.zeros(blocks, dtype=bool)
                res.block_bits = [np.zeros(0, dtype=np.uint8) for _ in range(blocks)]
                res.samples = int(need - start)
                return res
            rx = np.pad(rx, (0, need - rx.size))
        res.samples = int(p_off - start + n_syms * sym_len)
        _mode = mcs(res.mcs, self.phy)
        if _mode.kind == "mfsk":
            from .frame import header_power_db
            from .mfsk import mfsk as _mfsk, snr_from_tones

            tones_n = 1 << int(_mode.tone_bits)
            E = self.phy.demodulate_mfsk(
                rx[p_off : p_off + n_syms * sym_len], n_syms, tones_n
            )
            llr = _mfsk(tones_n).demap(E, self.mfsk_scale).ravel()
            # The header estimate is the *header's* S/N, and the QPSK header puts
            # power on every data carrier where a tone puts it on one: measured
            # 10-14 dB high on these profiles.  The payload's own tone energies
            # give the S/N the data actually saw.
            res.snr_db = snr_from_tones(E, tones_n) + header_power_db(
                self.phy, _mode, blocks
            )
        n, k = block_sizes(self.phy, res.mcs)
        perm = self.interleaver(blocks, n)
        code = self.block_code(res.mcs)
        cap = k - 16

        def _decode(llr: np.ndarray, var_ref: float):
            """De-permute, combine repetitions and the ARQ prior, decode, CRC.

            ``var_ref`` is the noise-variance reference this attempt's LLRs
            were scaled by (per-cell mean, scalar-G var, CIR mean, or the MFSK
            demap scale).  A stored ARQ prior was scaled by its own attempt's
            reference, and the equaliser paths do not agree on it (see
            ``RxResult.block_llr_var``), so the prior is converted into this
            attempt's units before it is added.
            """
            flat = np.empty_like(llr)
            flat[perm] = llr  # undo the transmitter-side permutation
            info = flat.reshape(blocks, n)
            if rep > 1:
                info = info.reshape(blocks, rep, n // rep).sum(axis=1)
            if prior is not None:
                # Soft combining: add the stored LLRs from earlier attempts of
                # the same block. Independent noise looks, so each
                # retransmission adds about 3 dB of Eb/N0 -- that is how
                # airtime buys sensitivity when the rate itself is not allowed
                # to fall any further.  The prior is first converted from its
                # stored variance reference to this attempt's: LLR ~ 1/var, so
                # the conversion is the variance ratio, clamped so one wildly
                # wrong estimate can neither erase the prior nor let it
                # dominate the sum.
                for b_ in range(min(len(prior), info.shape[0])):
                    p_ = prior[b_]
                    if p_ is not None and getattr(p_, 'size', 0) == info.shape[1]:
                        f = 1.0
                        if prior_var is not None and b_ < len(prior_var):
                            pv = prior_var[b_]
                            if (
                                pv is not None
                                and pv > 0.0
                                and np.isfinite(pv)
                                and var_ref > 0.0
                                and np.isfinite(var_ref)
                            ):
                                f = float(np.clip(pv / var_ref, 1.0 / 16.0, 16.0))
                        info[b_] = info[b_] + p_ * f
            ok = np.zeros(blocks, dtype=bool)
            parts: list[np.ndarray] = []
            for b in range(blocks):
                if code is None:
                    bits_b = (info[b] < 0).astype(np.uint8)
                else:
                    bits_b, _, _ = code.decode(info[b], max_iter=self.max_iter)
                chunk = bits_b[:cap]
                crc_bits = bits_b[cap:k]  # CRC-16 sits at the end of the info part
                if np.array_equal(crc16(chunk.copy()), crc_bits):
                    ok[b] = True
                    parts.append(chunk)
                else:
                    parts.append(np.zeros(0, dtype=np.uint8))
            return info, ok, parts

        if _mode.kind != "mfsk":
            if rescued:
                # Deep-SNR fallback equaliser: ONE coherent gain over the whole
                # window (see ``_rescue_header``).  If the flat model buys no
                # block the path is dispersive rather than deep -- retry the
                # production per-cell equaliser at the rescued CFO and keep
                # whichever path decoded more (measured on channel.py's
                # moderate/poor paths: per-cell recovers what scalar cannot).
                X, var, snr = self.phy.demodulate_scalar(
                    rx[p_off : p_off + n_syms * sym_len], n_syms
                )
                info, ok, parts = _decode(
                    self.phy.symbols_to_llr(X, _mode.bps, var), float(var)
                )
                blk_var = float(var)
                if not ok.any():
                    X, var, snr = self._demod_cell(
                        rx[p_off : p_off + n_syms * sym_len], n_syms
                    )
                    info2, ok2, parts2 = _decode(
                        self.phy.symbols_to_llr(X, _mode.bps, var),
                        float(np.mean(var)),
                    )
                    if ok2.sum() > ok.sum():
                        info, ok, parts = info2, ok2, parts2
                        blk_var = float(np.mean(var))
                res.snr_db = snr if np.isfinite(snr) else res.snr_db
                blk_vars = [blk_var] * blocks
            else:
                # per_cell: judge each cell by its own |H|^2, so a faded carrier
                # does not reach the decoder as a confident wrong bit (as in cpp/).
                X, var, snr = self._demod_cell(
                    rx[p_off : p_off + n_syms * sym_len], n_syms
                )
                res.snr_db = snr if np.isfinite(snr) else snr_h
                info, ok, parts = _decode(
                    self.phy.symbols_to_llr(X, _mode.bps, var), float(np.mean(var))
                )
                blk_var = float(np.mean(var))
                blk_vars = [blk_var] * blocks
                if ok.sum() < blocks:
                    # The header decoded but blocks are missing: at these depths
                    # the per-cell payload equaliser is noise-dominated even when
                    # the header's repetition carried it.  A partial burst is a
                    # lost frame downstream (the payload comes up short), so
                    # take one scalar-G look at the same CFO before writing it
                    # off -- the same fallback the header rescue uses, CRC-gated
                    # per block, kept only if it decodes more.
                    X2, var2, snr2 = self.phy.demodulate_scalar(
                        rx[p_off : p_off + n_syms * sym_len], n_syms
                    )
                    info2, ok2, parts2 = _decode(
                        self.phy.symbols_to_llr(X2, _mode.bps, var2), float(var2)
                    )
                    if ok2.sum() > ok.sum():
                        info, ok, parts = info2, ok2, parts2
                        blk_var = float(var2)
                        blk_vars = [blk_var] * blocks
                        res.snr_db = snr2 if np.isfinite(snr2) else res.snr_db
                if self.cir_rescue and ok.sum() < blocks:
                    # Arbitration attempt (see __init__): CIR last, per block.
                    X3, var3, snr3 = self.phy.cir_equalize(
                        rx[p_off : p_off + n_syms * sym_len], n_syms
                    )
                    info3, ok3, parts3 = _decode(
                        self.phy.symbols_to_llr(X3, _mode.bps, var3),
                        float(np.mean(var3)),
                    )
                    for b_ in range(blocks):
                        if ok3[b_] and not ok[b_]:
                            ok[b_] = True
                            parts[b_] = parts3[b_]
                            # the ARQ prior must come from the accepted path
                            info[b_] = info3[b_]
                            blk_vars[b_] = float(np.mean(var3))
        else:
            info, ok, parts = _decode(llr, float(self.mfsk_scale))
            blk_vars = [float(self.mfsk_scale)] * blocks
        res.block_llrs = [info[b_].copy() for b_ in range(info.shape[0])]
        res.block_llr_var = blk_vars
        res.blocks_ok = ok
        res.block_bits = parts
        if parts and any(ok):
            allbits = np.concatenate([p for p, o in zip(parts, ok) if o])
            if res.payload_bits:
                allbits = allbits[: res.payload_bits]
            res.payload = bits_to_bytes(allbits) if allbits.size else b""
        return res
