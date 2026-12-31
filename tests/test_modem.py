import numpy as np

from halcyon.channel import make_channel
from halcyon.frame import MCS_TABLE, block_sizes, chunk_bits
from halcyon.modem import Modem
from halcyon.ofdm import Phy

PHY = Phy()
MODEM = Modem(PHY)


def fast_channel(tx, snr_db=40.0, cfo=0.0, seed=1):
    return make_channel("awgn", snr_db, seed=seed, cfo_hz=cfo)(tx)


def test_phy_geometry():
    assert PHY.n_data == 87
    assert PHY.n_pilots == 30
    assert abs(PHY.sym_time - 576 / 12000) < 1e-12
    # 2.8 kHz is the FCC limit on 160-10 m; stay just inside it.
    assert 2700 < PHY.bandwidth_hz < 2800


def test_loopback_every_mcs():
    rng = np.random.default_rng(0)
    flat = rng.integers(0, 256, 400, dtype=np.uint8).tobytes()
    for idx in range(len(MCS_TABLE)):
        cap_bytes = chunk_bits(PHY, idx) // 8
        data = flat[: min(cap_bytes, 200)]
        tx, nb = MODEM.build(data, idx, seq=7)
        res = MODEM.receive(fast_channel(tx))
        assert res.header_ok, f"header failed at mcs {idx}"
        assert res.seq == 7
        assert np.all(res.blocks_ok), f"payload failed at mcs {idx}"
        assert res.payload == data, f"payload mismatch at mcs {idx}"


def test_acquires_carrier_offset():
    data = bytes(range(60))
    tx, _ = MODEM.build(data, 2, seq=1)
    for cfo in (-61.0, -12.0, 0.0, 33.0, 74.0):
        res = MODEM.receive(fast_channel(tx, snr_db=25.0, cfo=cfo))
        assert res.sync_ok
        assert abs(res.cfo_hz - cfo) < 6.0, (cfo, res.cfo_hz)
        assert res.header_ok and res.payload == data


def test_survives_timing_offset():
    data = b"timing"
    tx, _ = MODEM.build(data, 3, seq=2)
    shifted = np.concatenate([np.zeros(37, dtype=complex), tx, np.zeros(11, dtype=complex)])
    res = MODEM.receive(fast_channel(shifted, snr_db=30.0))
    assert res.header_ok and res.payload == data


def test_ack_roundtrip():
    ok = np.array([True, False, True, True, False, True])
    ack = MODEM.build_ack(seq=42, blocks_ok=ok, snr_db=7.4, mcs_sugg=5)
    res = MODEM.receive(fast_channel(ack, snr_db=20.0))
    assert res.header_ok and res.ftype == 1 and res.seq == 42
    assert res.blocks == 6
    assert res.ack_bitmap == 0b101101
    assert res.mcs_sugg == 5
    assert abs(res.snr_reported - 7.4) < 1.1
    assert res.snr_db > 15.0  # measured, ~20 dB channel


def test_garbage_is_rejected():
    rng = np.random.default_rng(5)
    noise = rng.standard_normal(9000) + 1j * rng.standard_normal(9000)
    res = MODEM.receive(noise * 0.1)
    assert not res.header_ok


def test_deep_r16_decodes_through_rescue():
    """r16 at -10.5 dB channel S/N sits below the production per-cell
    receiver's floor: the header dies on estimation noise there even though
    the payload's repetition would have carried it.  The deep-SNR rescue path
    (one coherent gain over the repeated header + correlation CFO resolved
    over the ALIAS family, then a scalar-G payload with a per-cell retry)
    must decode it end to end.  Seeds are fixed and measured; 9005 exercises
    the payload-only retry (the production header passes, the per-cell
    payload loses blocks)."""
    r16 = next(i for i, m in enumerate(MCS_TABLE) if "r16" in m.label)
    for seed in (9000, 9005):
        rng = np.random.default_rng(seed)
        cap = chunk_bits(PHY, r16)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, r16, seq=7)
        res = MODEM.receive(fast_channel(tx, snr_db=-10.5, seed=5000 + seed))
        assert res.header_ok, f"seed {seed}: header lost"
        assert res.payload == data, f"seed {seed}: payload mismatch"


def test_deepest_rungs_decode_at_their_thresholds():
    """r32 and r64 are the campaign's floor rungs: with the sub-window phase
    tracker their 200-frame crossings are -16 dB and -19 dB (r32 measured
    zero block errors at -14/-14.5 on the way down).  Both reach the decoder
    through the rescue path like every deep frame.  Seeds are the verified
    decodable pairs at each crossing (the crossings sit at ~5 % FER, so a
    specific seed can land on either side)."""
    r32 = next(i for i, m in enumerate(MCS_TABLE) if "r32" in m.label)
    r64 = next(i for i, m in enumerate(MCS_TABLE) if "r64" in m.label)
    for idx, snr, s in ((r32, -16.0, 0), (r64, -19.0, 1)):
        rng = np.random.default_rng(1000 + s)
        cap = chunk_bits(PHY, idx)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, idx, seq=s & 0xFF)
        res = MODEM.receive(fast_channel(tx, snr_db=snr, seed=5000 + s))
        assert res.header_ok, f"idx {idx} header at {snr} dB"
        assert res.payload == data, f"idx {idx} payload at {snr} dB"


def test_multistart_retry_finds_mid_capture_onset():
    """A frame arriving after a noise prefix defeats the earliest-peak rule:
    at the -18 dB operating level the prefix's noise correlations put ~900
    decimated lags above half the max and the decimated surface's own best sat
    on noise, so acquire locked sample 3 on 0/30 of the shifted-onset set.
    The measured retry (strongest full-rate peak first, then the earliest at
    half the max, every delivery still CRC-gated) recovered 29/30.  It ships
    gated by ``Modem.retry_on_miss`` (default ON for capability parity with
    the C++ receiver, whose candidate-verified acquisition covers the same
    scenario natively -- measured 30/30, ~0.6 s/frame, noise-window CPU 3.5 s
    inside the 4.7 s budget); this reference implementation costs 15.4 s on
    header-missed r64-length windows, so the flag is the Python-hosted
    opt-out.  See results/thresholds_awgn.md."""
    modem = Modem(PHY)
    rng = np.random.default_rng(7000)
    cap = chunk_bits(PHY, 18)
    data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
    tx, _ = MODEM.build(data, 18, seq=0)
    # the FA program's operating-level noise power (r64 signal x 10^1.8)
    pre = np.sqrt(14.5011 / 2) * (
        rng.standard_normal(5000) + 1j * rng.standard_normal(5000)
    )
    rx = np.concatenate([pre, tx])
    modem.retry_on_miss = False
    off = modem.receive(rx)
    assert not off.ok, "retry-off must not decode the shifted frame"
    assert abs(int(off.start_sample) - 5000) > 1000
    modem.retry_on_miss = True
    on = modem.receive(rx)
    assert on.ok and on.payload == data
    assert abs(int(on.start_sample) - 5000) <= 2


def test_acquire_holds_start_at_deep_snr():
    """Acquisition's fine stage used to take the global maximum over a wide
    window.  At -13 dB and deeper the true preamble peak sits at only
    0.55-1.0x the window maximum, so noise peaks inside the window dragged
    the estimate off the true start (9 of 24 frames at -14 dB locked onto
    noise +400..+1100 samples away) even when the coarse stage had it right.
    The earliest-peak-at-half-maximum rule holds the true start: within
    +-2 samples on every fixed seed at -13 dB."""
    r16 = next(i for i, m in enumerate(MCS_TABLE) if "r16" in m.label)
    for seed in range(9100, 9108):
        rng = np.random.default_rng(seed)
        cap = chunk_bits(PHY, r16)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, r16, seq=7)
        rx = fast_channel(tx, snr_db=-13.0, seed=5000 + seed)
        start, _ = PHY.acquire(rx)
        assert start is not None and abs(start) <= 2, f"seed {seed}: start {start}"


def test_rescue_never_fires_on_healthy_frames(monkeypatch):
    """The rescue path is a fallback, never the primary: a healthy frame must
    decode through the production loop without it ever being called."""
    import halcyon.modem as modem_mod

    calls = []
    orig = modem_mod.Modem._rescue_header

    def spy(self, rx, h_off):
        calls.append(1)
        return orig(self, rx, h_off)

    monkeypatch.setattr(modem_mod.Modem, "_rescue_header", spy)
    r16 = next(i for i, m in enumerate(MCS_TABLE) if "r16" in m.label)
    data = bytes(range(60))
    tx, _ = MODEM.build(data, r16, seq=3)
    res = MODEM.receive(fast_channel(tx, snr_db=5.0))
    assert res.header_ok and res.payload == data
    assert not calls


def test_narrow_profile_loopback():
    """The high-noise profile must frame, sync and decode on its own ladder."""
    from halcyon.frame import ROBUST_TABLE
    from halcyon.ofdm import ROBUST

    phy = Phy(**ROBUST)
    modem = Modem(phy)
    assert phy.n_data == 18
    assert 500 < phy.bandwidth_hz < 600
    assert phy.header_syms == 10
    for idx in range(len(ROBUST_TABLE)):
        cap = chunk_bits(phy, idx) // 8
        data = bytes(range(min(2 * cap, 24)))
        tx, _ = modem.build(data, idx, seq=5)
        res = modem.receive(fast_channel(tx))
        assert res.header_ok, f"narrow header failed at mode {idx}"
        assert res.payload == data, f"narrow payload failed at mode {idx}"


def test_nano_234_hz_loopback():
    """The 250 Hz-class geometry must frame and decode its 8-FSK payload."""
    from halcyon.frame import NANO_TABLE
    from halcyon.ofdm import NANO

    phy = Phy(**NANO)
    modem = Modem(phy)
    assert 200.0 < phy.bandwidth_hz < 250.0
    data = bytes(range(min(chunk_bits(phy, 1) // 8, 24)))
    tx, _ = modem.build(data, 1, seq=12)
    res = modem.receive(fast_channel(tx, snr_db=40.0, seed=7))
    assert res.header_ok
    assert res.seq == 12
    assert res.payload == data
    assert len(NANO_TABLE) == 2


def test_selected_micro_and_mini_loopback():
    """The two selected sweep geometries must frame, sync and decode."""
    from halcyon.frame import MICRO_TABLE, MINI_TABLE
    from halcyon.ofdm import MICRO, MINI

    for cfg, table, seq in ((MICRO, MICRO_TABLE, 13), (MINI, MINI_TABLE, 14)):
        phy = Phy(**cfg)
        modem = Modem(phy)
        assert phy.bandwidth_hz in (175.0, 225.0)
        data = bytes(range(min(chunk_bits(phy, 0) // 8, 24)))
        tx, _ = modem.build(data, 0, seq=seq)
        res = modem.receive(fast_channel(tx, snr_db=40.0, seed=8))
        assert res.header_ok
        assert res.seq == seq
        assert res.payload == data
        assert len(table) == 1


def test_deep_375_hz_loopback():
    """The 375 Hz test geometry must frame and decode its 16-FSK payload."""
    from halcyon.frame import DEEP_TABLE
    from halcyon.ofdm import DEEP

    phy = Phy(**DEEP)
    modem = Modem(phy)
    assert phy.bandwidth_hz == 375.0
    data = bytes(range(min(chunk_bits(phy, 1) // 8, 24)))
    tx, _ = modem.build(data, 1, seq=11)
    res = modem.receive(fast_channel(tx, snr_db=40.0, seed=6))
    assert res.header_ok
    assert res.seq == 11
    assert res.payload == data
    assert len(DEEP_TABLE) == 3


def test_compact_convolutional_rung_loopback():
    """The Viterbi rung must frame, sync and decode through the real chain."""
    from halcyon.frame import COMPACT_TABLE, block_sizes, chunk_bits
    from halcyon.ofdm import COMPACT

    phy = Phy(**COMPACT)
    modem = Modem(phy)
    idx = next(i for i, m in enumerate(COMPACT_TABLE) if m.codec == "conv9")
    n, k = block_sizes(phy, idx)
    assert n == 576
    assert k == 280
    assert chunk_bits(phy, idx) == k - 16
    data = bytes(range(chunk_bits(phy, idx) // 8))
    tx, blocks = modem.build(data, idx, seq=9)
    res = modem.receive(fast_channel(tx, snr_db=40.0, seed=4))
    assert res.header_ok
    assert res.seq == 9
    assert blocks == 1 and res.blocks_ok.all()
    assert res.payload == data


def test_narrow_profile_geometry_and_rate():
    """Narrow modes must actually be slower and narrower than the wide ones."""
    from halcyon.frame import MCS_TABLE, ROBUST_TABLE, chunk_bits
    from halcyon.ofdm import ROBUST

    narrow = Phy(**ROBUST)
    assert narrow.bandwidth_hz < PHY.bandwidth_hz / 4
    # Slowest narrow mode still carries a usable payload per block.
    assert chunk_bits(narrow, 0) // 8 >= 8
    assert ROBUST_TABLE[0].rate <= 1 / 3 + 1e-9
    # Narrower must mean slower: even the fastest narrow mode is far below the
    # wide profile's slowest.
    from halcyon.bench import info_rate_bps

    # Compare with the wide profile's slowest mode at equal coding effort.  The
    # repeated wide modes below it are a different trade: they spend the full band
    # and 8x the airtime to buy sensitivity, which the narrow profile does not do.
    widest_slow = min(
        info_rate_bps(PHY, i)
        for i, m in enumerate(MCS_TABLE)
        if m.rep == 1 and m.block_mult == 1
    )
    assert info_rate_bps(narrow, len(ROBUST_TABLE) - 1) < widest_slow


def test_channel_estimator_cost():
    """Pilot interpolation should stay within 1 dB of perfect channel knowledge.

    Linear interpolation from raw pilots costs about 2 dB of EVM; the smoothing
    in ``Phy._smooth_pilots`` -- 3 taps across pilots, 5 across adjacent
    symbols -- should hold it near 0.4 dB at this S/N.  Without the smoothing
    this test reads ~2.1 dB.
    """
    rng = np.random.default_rng(3)
    qpsk = np.array([1 + 1j, 1 - 1j, -1 + 1j, -1 - 1j]) / np.sqrt(2)
    syms = rng.choice(qpsk, size=(120, PHY.n_data))
    tx = PHY.modulate(syms)
    noise_var = 10 ** (-15 / 10)  # 15 dB per-carrier S/N
    noise = (rng.standard_normal(tx.size) + 1j * rng.standard_normal(tx.size)) * np.sqrt(
        noise_var / 2
    )
    X, _, _ = PHY.demodulate(tx + noise, syms.shape[0])
    excess = 10 * np.log10(float(np.mean(np.abs(X - syms) ** 2)) / noise_var)
    assert excess < 1.0, f"pilot interpolation costs {excess:.2f} dB"


def test_mcs_geometry():
    for idx, m in enumerate(MCS_TABLE):
        n, k = block_sizes(PHY, idx)
        assert n % (PHY.n_data * m.bps) == 0
        assert k % 8 == 0 and 0 < k < n


def test_soft_combining_sums_prior_llrs():
    """receive(prior=...) must expose and accept the per-block LLRs."""
    import numpy as np

    from halcyon.bench import burst_channel
    from halcyon.frame import chunk_bits
    from halcyon.modem import Modem
    from halcyon.ofdm import COMPACT, Phy

    phy = Phy(**COMPACT)
    modem = Modem(phy)
    data = bytes(range(chunk_bits(phy, 0) // 8))
    tx, blocks = modem.build(data, 0, seq=1)
    rx = burst_channel("awgn", 6.0, seed=3, bandwidth_hz=phy.bandwidth_hz)(tx)

    first = modem.receive(rx)
    assert first.block_llrs is not None and len(first.block_llrs) == blocks

    # Adding zero-mean prior LLRs must not change the decode.
    zeros = [np.zeros_like(x) for x in first.block_llrs]
    again = modem.receive(rx, prior=zeros)
    assert again.blocks_ok.all()
    assert again.payload == data


def test_a_header_claiming_more_blocks_than_the_format_allows_is_refused(monkeypatch):
    """`blocks` is a 6-bit field, so a sender could claim 63; the format allows
    12, and decoding against a claim no sender may make is work for nothing."""
    from halcyon import modem as modem_module
    from halcyon.frame import MAX_BLOCKS
    from halcyon.modem import Modem
    from halcyon.ofdm import Phy

    m = Modem(Phy())
    tx, _ = m.build(b"cq de halcyon", 4, seq=1)
    real = modem_module.unpack_header
    monkeypatch.setattr(
        modem_module,
        "unpack_header",
        lambda bits: {**real(bits), "blocks": MAX_BLOCKS + 1},
    )
    assert not m.receive(tx).header_ok


def test_cir_equalize_gate_good_path():
    """Gated adaptive CIR equaliser (E11b item 1, results/
    e11b_dispersion_campaign.md): behind ``Modem.cir_equalize``, default off.
    Measured on the good path (20 frames, seeds 1000+s / 5000+s): full decode
    mcs7@+8 is 4/20 with the flag off and 16/20 on.  The pinned AWGN
    threshold frame must decode identically either way (neutrality)."""
    idx = 7
    off = on = 0
    for s in range(20):
        rng = np.random.default_rng(1000 + s)
        cap = chunk_bits(PHY, idx)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, idx, seq=s & 0xFF)
        rx = make_channel("good", 8.0, seed=5000 + s,
                          bandwidth_hz=PHY.bandwidth_hz)(tx)
        MODEM.cir_equalize = False
        rb = MODEM.receive(rx)
        MODEM.cir_equalize = True
        rc = MODEM.receive(rx)
        off += bool(rb.ok and rb.payload == data)
        on += bool(rc.ok and rc.payload == data)
    MODEM.cir_equalize = False
    assert off <= 8, off  # measured 4
    assert on >= 12, on  # measured 16
    assert on > off
    # AWGN neutrality on the pinned r32@-16.0 threshold frame
    rng = np.random.default_rng(1000)
    cap = chunk_bits(PHY, 19)
    data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
    tx, _ = MODEM.build(data, 19, seq=0)
    rx = make_channel("awgn", -16.0, seed=5000,
                      bandwidth_hz=PHY.bandwidth_hz)(tx)
    MODEM.cir_equalize = False
    rb = MODEM.receive(rx)
    MODEM.cir_equalize = True
    rc = MODEM.receive(rx)
    MODEM.cir_equalize = False
    assert rb.ok and rc.ok
    assert rb.payload == rc.payload == data


def test_cir_rescue_arbitration():
    """Frame-level CRC arbitration (results/e11b_dispersion_campaign.md):
    ``Modem.cir_rescue`` runs the adaptive CIR equaliser only for blocks
    still failing after the reference decode (per-cell, then scalar-G) and
    accepts a CIR block only where its CRC-16 passes.  By construction a
    passing reference decode is never lost -- the success set is the union
    of the paths -- and frames the reference decodes never touch CIR at
    all, so they must be bit-identical."""
    assert MODEM.cir_rescue is False  # shipped default OFF
    idx = 7
    good_base = good_arb = good_cir = 0
    for s in range(20):
        rng = np.random.default_rng(1000 + s)
        cap = chunk_bits(PHY, idx)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, idx, seq=s & 0xFF)
        rx = make_channel("good", 8.0, seed=5000 + s,
                          bandwidth_hz=PHY.bandwidth_hz)(tx)
        MODEM.cir_equalize = False
        MODEM.cir_rescue = False
        rb = MODEM.receive(rx)
        MODEM.cir_equalize = True
        rc = MODEM.receive(rx)
        MODEM.cir_equalize = False
        MODEM.cir_rescue = True
        ra = MODEM.receive(rx)
        MODEM.cir_rescue = False
        good_base += bool(rb.ok and rb.payload == data)
        good_cir += bool(rc.ok and rc.payload == data)
        good_arb += bool(ra.ok and ra.payload == data)
    # union semantics: arbitration never loses a base frame and keeps the
    # good-path CIR gain (measured on these seeds: base 4, CIR 16)
    assert good_base <= good_arb
    assert good_cir <= good_arb
    assert good_arb >= 12
    # moderate frames the reference decodes must be bit-identical under
    # arbitration (CIR never runs on them)
    ident = n_b = 0
    for s in range(8):
        rng = np.random.default_rng(1000 + s)
        cap = chunk_bits(PHY, idx)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, idx, seq=s & 0xFF)
        rx = make_channel("moderate", 10.0, seed=5000 + s,
                          bandwidth_hz=PHY.bandwidth_hz)(tx)
        MODEM.cir_equalize = False
        MODEM.cir_rescue = False
        rb = MODEM.receive(rx)
        MODEM.cir_rescue = True
        ra = MODEM.receive(rx)
        MODEM.cir_rescue = False
        if rb.ok and rb.payload == data:
            n_b += 1
            ident += int(ra.ok and ra.payload == data)
    assert n_b >= 4  # most reference decodes survive to the union
    assert ident == n_b
    # AWGN neutrality on the pinned r32@-16.0 threshold frame
    rng = np.random.default_rng(1000)
    cap = chunk_bits(PHY, 19)
    data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
    tx, _ = MODEM.build(data, 19, seq=0)
    rx = make_channel("awgn", -16.0, seed=5000,
                      bandwidth_hz=PHY.bandwidth_hz)(tx)
    MODEM.cir_rescue = False
    rb = MODEM.receive(rx)
    MODEM.cir_rescue = True
    ra = MODEM.receive(rx)
    MODEM.cir_rescue = False
    assert rb.ok and ra.ok
    assert rb.payload == ra.payload == data


def test_cir_rescue_arq_combining_failure_path():
    """ARQ prior + multi-copy combining under arbitration (advisor round 6):
    on a copy-1 frame where the attempts fail, the stored per-block LLRs
    must match the reference (cir_rescue=False) behaviour for every block
    that fails in both arms -- CIR LLRs only enter the prior where a block
    was actually accepted from the CIR path.  And two-copy combining must
    still decode with arbitration on; the single-shot batteries never
    exercise this path.  Measured at AWGN mcs7@+5.0, seeds 20000+s:
    single-shot 0/12, two-copy combining 12/12 with arbitration off and
    on."""
    for s in range(6):
        rng = np.random.default_rng(20000 + s)
        cap = chunk_bits(PHY, 7)
        data = rng.integers(0, 256, cap // 8, dtype=np.uint8).tobytes()
        tx, _ = MODEM.build(data, 7, seq=s & 0xFF)
        ch = make_channel("awgn", 5.0, seed=21000 + s,
                          bandwidth_hz=PHY.bandwidth_hz)
        rx1, rx2 = ch(tx), ch(tx)
        MODEM.cir_rescue = False
        r_off = MODEM.receive(rx1)
        MODEM.cir_rescue = True
        r_arb = MODEM.receive(rx1)
        assert not (r_off.ok and r_off.payload == data)
        assert not (r_arb.ok and r_arb.payload == data)
        # blocks failing in BOTH arms keep the reference LLR as the prior
        for b in range(len(r_off.block_llrs)):
            if not r_off.blocks_ok[b] and not r_arb.blocks_ok[b]:
                assert np.array_equal(r_off.block_llrs[b],
                                      r_arb.block_llrs[b])
        # two-copy combining decodes with arbitration on
        r2 = MODEM.receive(rx2, prior=r_arb.block_llrs)
        MODEM.cir_rescue = False
        assert r2.ok and r2.payload == data


def test_arq_prior_carries_its_variance_units():
    """Soft-combining converts a prior between equaliser paths' LLR scales.

    The per-cell and scalar-G paths do not agree on the noise-variance
    reference (measured ~8x apart on the moderate path), so a stored prior
    must be converted into the current attempt's units.  Same-capture double
    receives pin the arithmetic: with the stored reference the prior adds at
    face value; with a deliberately wrong stored reference it is converted by
    the variance ratio.
    """
    rng = np.random.default_rng(3)
    data = rng.integers(0, 256, chunk_bits(PHY, 2) // 8, dtype=np.uint8).tobytes()
    tx, _ = MODEM.build(data, 2, seq=1)
    # Comfortably above the rung threshold so every attempt takes the same
    # (per-cell) path -- the point here is the prior arithmetic, not decode
    # outcomes.  (Adding a prior can legitimately flip a failing frame to the
    # scalar-G fallback, which changes the variance reference; that is the
    # behaviour under test in the link, not in this unit test.)
    cap = make_channel("awgn", 8.0, seed=9)(tx)
    r1 = MODEM.receive(cap)
    assert r1.header_ok and r1.block_llrs is not None
    assert r1.block_llr_var is not None
    assert np.all(r1.blocks_ok)
    vs = [float(v) for v in r1.block_llr_var]
    assert all(np.isfinite(vs) and v > 0 for v in vs)

    # Same stored reference: the prior adds at face value (factor 1).
    r2 = MODEM.receive(cap, prior=r1.block_llrs, prior_var=r1.block_llr_var)
    assert r2.header_ok
    for b, (a, c) in enumerate(zip(r2.block_llrs, r1.block_llrs)):
        np.testing.assert_allclose(a, c + c, rtol=1e-9)

    # Stored reference 16x too large (prior claims more noise than it saw):
    # LLR ~ 1/var, so the conversion shrinks it... and 16x too small grows it.
    r3 = MODEM.receive(cap, prior=r1.block_llrs, prior_var=[16.0 * v for v in vs])
    r4 = MODEM.receive(cap, prior=r1.block_llrs, prior_var=[v / 16.0 for v in vs])
    for b, c in enumerate(r1.block_llrs):
        np.testing.assert_allclose(r3.block_llrs[b], c + 16.0 * c, rtol=1e-9)
        np.testing.assert_allclose(r4.block_llrs[b], c + c / 16.0, rtol=1e-9)

    # No prior_var at all (older callers): face value, unchanged behaviour.
    r5 = MODEM.receive(cap, prior=r1.block_llrs)
    for b, (a, c) in enumerate(zip(r5.block_llrs, r1.block_llrs)):
        np.testing.assert_allclose(a, c + c, rtol=1e-9)
