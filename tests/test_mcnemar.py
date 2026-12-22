"""Statistics for the pre-registered CIR field-flip criteria: exact McNemar
tails pinned against hand-computed binomial values, the pooled paired
non-inferiority interval pinned against hand-computed SEs, and the CLI
verdict strings (the thresholds are what gets executed, so they are pinned
too).  No scipy; math.comb / hand arithmetic only."""

import subprocess
import sys
from pathlib import Path

import pytest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))

from mcnemar import (  # noqa: E402
    Z95_ONE_SIDED,
    mcnemar,
    paired_non_inferiority,
    verdict_strings,
)


def test_no_discordant_pairs_is_no_information():
    assert mcnemar(0, 0) == (1.0, 1.0)


def test_hand_computed_tails():
    # b=8, c=2: P(X>=8 | n=10) = (45+10+1)/1024; P(X<=8) = 1 - 11/1024
    p_gain, p_loss = mcnemar(8, 2)
    assert p_gain == pytest.approx(56 / 1024)
    assert p_loss == pytest.approx(1013 / 1024)
    # b=12, c=4: P(X>=12 | n=16) = (1820+560+120+16+1)/65536 ~= 0.0384
    p_gain, _ = mcnemar(12, 4)
    assert p_gain == pytest.approx(2517 / 65536)
    assert p_gain < 0.05
    # b=3, c=12: P(X<=3 | n=15) = 576/32768 ~= 0.0176
    _, p_loss = mcnemar(3, 12)
    assert p_loss == pytest.approx(576 / 32768)
    assert p_loss < 0.05


def test_symmetry_at_even_split():
    p_gain, p_loss = mcnemar(5, 5)
    assert p_gain == pytest.approx(p_loss)
    assert p_gain == pytest.approx(638 / 1024)
    assert p_gain > 0.05


def test_paired_non_inferiority_hand_values():
    # b=10, c=6, n=100: p_d=0.04, SE=sqrt(16-0.16)/100=sqrt(15.84)/100
    p_d, se, lower, ni = paired_non_inferiority(10, 6, 100)
    assert p_d == pytest.approx(0.04)
    assert se == pytest.approx((15.84) ** 0.5 / 100)
    assert lower == pytest.approx(0.04 - Z95_ONE_SIDED * se)
    assert not ni  # CI far too wide at 16 discordants to bound 1pp
    # b=0, c=0, n=50: interval collapses to zero, non-inferior
    assert paired_non_inferiority(0, 0, 50) == (0.0, 0.0, 0.0, True)
    # clear harm: b=40, c=45, n=100 -> p_d=-0.05, SE=sqrt(84.75)/100
    p_d, se, lower, ni = paired_non_inferiority(40, 45, 100)
    assert p_d == pytest.approx(-0.05)
    assert se == pytest.approx((84.75) ** 0.5 / 100)
    assert lower == pytest.approx(-0.05 - Z95_ONE_SIDED * se)
    assert not ni
    # qualified NI: b=100, c=95, n=2000 -> p_d=0.0025, SE=sqrt(194.9875)/2000
    p_d, se, lower, ni = paired_non_inferiority(100, 95, 2000)
    assert p_d == pytest.approx(0.0025)
    assert se == pytest.approx((194.9875) ** 0.5 / 2000)
    assert lower >= -0.01
    assert ni


def test_non_inferiority_input_guards():
    with pytest.raises(ValueError):
        paired_non_inferiority(-1, 3, 100)
    with pytest.raises(ValueError):
        paired_non_inferiority(3, 4, 3)  # discordants exceed frames
    with pytest.raises(ValueError):
        paired_non_inferiority(0, 0, 0)


def test_verdict_strings_and_boundary_counts():
    # p_gain=0.0384: significant at alpha=0.05, NOT at alpha/2=0.025
    assert verdict_strings(12, 4) == "significant GAIN"
    assert verdict_strings(12, 4, looks=2) == "no significant loss detected"
    # harm flag at alpha=0.05; NOT at alpha/2=0.025 -- p_loss(4,12)=0.0384
    # sits between the two thresholds (b=3,c=12 has p_loss=0.0176 and stays
    # significant at both, so it is not a boundary case)
    assert verdict_strings(4, 12) == "significant LOSS -- harm flag"
    assert verdict_strings(4, 12, looks=2) == "no significant loss detected"
    assert verdict_strings(3, 12, looks=2) == "significant LOSS -- harm flag"
    # parity wording: weaker than non-inferiority, deliberately
    assert verdict_strings(5, 5) == "no significant loss detected"
    assert verdict_strings(0, 0) == "no significant loss detected"
    with pytest.raises(ValueError):
        verdict_strings(1, 1, looks=0)


def _run(*args):
    return subprocess.run(
        [sys.executable, str(TOOLS / "mcnemar.py"), *args],
        capture_output=True, text=True,
    )


def test_cli_verdicts_and_boundaries():
    out = _run("--cir-only", "12", "--off-only", "4", "--frames", "50")
    assert out.returncode == 0, out.stderr
    assert "significant GAIN" in out.stdout
    assert "NON-INFERIOR" in out.stdout or "NON-INFERIORITY" in out.stdout
    out = _run("--cir-only", "3", "--off-only", "12", "--frames", "50")
    assert "significant LOSS -- harm flag" in out.stdout
    assert "NON-INFERIORITY NOT ESTABLISHED" in out.stdout
    out = _run("--cir-only", "12", "--off-only", "4", "--frames", "50", "--looks", "2")
    assert "no significant loss detected" in out.stdout
    assert "alpha_eff=0.02500" in out.stdout
    out = _run("--cir-only", "0", "--off-only", "0")
    assert out.returncode == 0, out.stderr
    assert "no information" in out.stdout