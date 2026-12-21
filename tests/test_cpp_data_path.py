"""The C++ modem must find its rate table wherever it is run from.

halcyon-modem used to open cpp/data/wide.bin relative to the working directory,
so a clone build run from cpp/ and an installed /usr/bin/halcyon-modem both
failed at startup.  These tests invoke the binary from a directory that holds
no tables at all.
"""

import os
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
CPP = ROOT / "cpp"
BIN = CPP / "build" / "halcyon-modem"
DATA = CPP / "data" / "wide.bin"


def _build() -> None:
    """Compile the core, or skip on a machine with no toolchain."""
    if shutil.which("make") is None or shutil.which("g++") is None:
        pytest.skip("no make/g++ here, cannot exercise the C++ binary")
    built = subprocess.run(["make", "-s", "-C", str(CPP)], capture_output=True, text=True)
    assert built.returncode == 0, built.stderr
    assert BIN.is_file(), "make reported success but produced no binary"


def _run(*args: str, cwd: Path, env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    _build()
    return subprocess.run(
        [str(BIN), *args], cwd=str(cwd), capture_output=True, text=True, env=dict(os.environ, **(env or {}))
    )


def test_selftest_from_a_foreign_directory(tmp_path: Path) -> None:
    out = _run("selftest", cwd=tmp_path)
    assert out.returncode == 0, out.stderr
    assert "21/21" in out.stdout


def test_deep_rescue_interop(tmp_path: Path) -> None:
    """The C++ receiver must reach the same deep floors as Python: frames
    below the production convergence wall are decoded by the rescue path on
    both stacks.  Python builds and verifies each capture, writes the IQ
    (interleaved float32), and C++ must return the identical payload."""
    import json

    import numpy as np

    from halcyon.channel import make_channel
    from halcyon.frame import MCS_TABLE, chunk_bits
    from halcyon.modem import Modem
    from halcyon.ofdm import Phy

    phy = Phy()
    modem = Modem(phy)
    idx_of = {m.label: i for i, m in enumerate(MCS_TABLE)}
    cases = [
        # (label, channel S/N, seed, CFO Hz, blocks) -- every seed verified to
        # decode in Python at measurement time; the rescue path is
        # deterministic.
        ("QPSK 1/4 r16", -11.5, 0, 0.0, 1),   # near the measured r16 floor
        ("QPSK 1/4 r16", -12.0, 1, 30.0, 1),  # at the threshold, CFO for the
                                              # rescue family to resolve
        ("QPSK 1/4 r32", -14.0, 0, 0.0, 1),   # r32's zero-error zone
        ("QPSK 1/4 r64", -18.0, 0, 0.0, 1),   # r64 deep point (threshold -19.0 with the phase tracker)
        ("QPSK 1/4 r16", -12.0, 0, 0.0, 4),   # multi-block deep frame (r16 threshold -13.0): the
                                              # long-window scalar-G case the
                                              # sub-window phase fit fixed
                                              # (4-block r16 at -12: 67% -> 0%)
    ]
    for label, snr, seed, cfo, blocks in cases:
        idx = idx_of[label]
        rng = np.random.default_rng(1000 + seed)
        cap = chunk_bits(phy, idx) * blocks
        data = (b"halcyon-deep-interop " * ((cap // 8) // 23 + 1))[: cap // 8]
        tx, _ = modem.build(data, idx, seq=3)
        rx = make_channel("awgn", snr, seed=5000 + seed, cfo_hz=cfo,
                          bandwidth_hz=phy.bandwidth_hz)(tx)
        py = modem.receive(rx)
        assert py.ok and py.payload == data, f"python lost {label} at {snr} dB"
        iq = tmp_path / f"deep_{idx}_{seed}.f32"
        np.asarray(rx, np.complex64).tofile(iq)
        out = _run("rx", "--in", str(iq), cwd=tmp_path)
        assert out.returncode == 0, out.stdout
        j = json.loads(out.stdout)
        assert j["ok"] and j["header_ok"], (label, snr, j)
        assert j["mcs"] == idx and j["seq"] == 3
        assert j["text"] == data.decode()


def test_shifted_onset_parity(tmp_path: Path) -> None:
    """A frame arriving 5000 samples into operating-level noise: the C++
    receiver's candidate-verified acquisition finds the true start natively
    (measured 30/30 on the random-data set, ~0.6 s/frame), and the Python
    reference with its measured retry decodes the same IQ (29/30 on that
    set).  Both stacks must return the identical payload from one capture."""
    import json

    import numpy as np

    from halcyon.frame import chunk_bits
    from halcyon.modem import Modem
    from halcyon.ofdm import Phy

    phy = Phy()
    modem = Modem(phy)
    cap = chunk_bits(phy, 18)
    data = (b"halcyon-shift-onset parity" * 2)[: cap // 8]
    rng = np.random.default_rng(7000)
    tx, _ = modem.build(data, 18, seq=0)
    # the FA program's operating-level noise power (r64 signal x 10^1.8)
    pre = np.sqrt(14.5011 / 2) * (
        rng.standard_normal(5000) + 1j * rng.standard_normal(5000)
    )
    rx = np.concatenate([pre, tx])
    py = modem.receive(rx)
    assert py.ok and py.payload == data, "python lost the shifted frame"
    assert abs(int(py.start_sample) - 5000) <= 2
    iq = tmp_path / "shifted.f32"
    np.asarray(rx, np.complex64).tofile(iq)
    out = _run("rx", "--in", str(iq), cwd=tmp_path)
    assert out.returncode == 0, out.stdout
    j = json.loads(out.stdout)
    assert j["ok"] and j["header_ok"], j
    assert abs(int(j["start"]) - 5000) <= 2
    assert j["mcs"] == 18 and j["seq"] == 0
    assert j["text"] == data.decode()


def test_cir_parity_same_capture(tmp_path: Path) -> None:
    """E11b item 1 cross-stack parity: a good-path frame the reference
    per-cell equaliser misses but the adaptive time-model CIR equaliser
    decodes (seeds 1000+s / 5000+s, mcs7@+8 good) must give the identical
    payload from BOTH stacks -- the Python receive with cir_equalize on,
    and the C++ binary with --cir on the same capture.  This is also the
    port's regression net on dispersive fades: the three measured port
    bugs (missing nw factor, var conventions, pooled dof) each wreck the
    LLR scale and lose the frame."""
    import json

    import numpy as np

    from halcyon.channel import make_channel
    from halcyon.frame import chunk_bits
    from halcyon.modem import Modem
    from halcyon.ofdm import Phy

    phy = Phy()
    modem = Modem(phy)
    idx = 7
    cap = chunk_bits(phy, idx)
    pick = None
    for s in range(20):
        data = (b"halcyon-cir parity 12345" * 4)[: cap // 8]
        tx, _ = modem.build(data, idx, seq=s & 0xFF)
        rx = make_channel("good", 8.0, seed=5000 + s, bandwidth_hz=phy.bandwidth_hz)(tx)
        modem.cir_equalize = False
        rb = modem.receive(rx)
        modem.cir_equalize = True
        rc = modem.receive(rx)
        modem.cir_equalize = False
        off_hit = bool(rb.ok and rb.payload == data)
        on_hit = bool(rc.ok and rc.payload == data)
        if not off_hit and on_hit:
            pick = (s, data, rx)
            break
    assert pick is not None, "no frame where the CIR gate flips a miss to a hit"
    s, data, rx = pick
    iq = tmp_path / "cir.f32"
    np.asarray(rx, np.complex64).tofile(iq)
    out = _run("rx", "--in", str(iq), "--cir", cwd=tmp_path)
    assert out.returncode == 0, out.stdout
    j = json.loads(out.stdout)
    assert j["ok"] and j["header_ok"], j
    assert j["mcs"] == idx and j["seq"] == s & 0xFF
    assert j["text"] == data.decode()


def test_rungs_from_a_foreign_directory(tmp_path: Path) -> None:
    out = _run("rungs", cwd=tmp_path)
    assert out.returncode == 0, out.stderr
    assert "QPSK" in out.stdout


def test_data_flag_is_honoured(tmp_path: Path) -> None:
    out = _run("rungs", "--data", str(DATA), cwd=tmp_path)
    assert out.returncode == 0, out.stderr


def test_data_environment_variable_is_honoured(tmp_path: Path) -> None:
    out = _run("rungs", cwd=tmp_path, env={"HALCYON_DATA": str(DATA)})
    assert out.returncode == 0, out.stderr


def test_missing_table_says_how_to_fix_it(tmp_path: Path) -> None:
    out = _run("rungs", "--data", str(tmp_path / "absent.bin"), cwd=tmp_path)
    assert out.returncode != 0
    assert "--data" in out.stderr and "HALCYON_DATA" in out.stderr
