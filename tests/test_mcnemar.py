"""Exact McNemar tails for the pre-registered CIR field-flip criteria,
pinned against hand-computed binomial values (math.comb, no scipy)."""

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from mcnemar import mcnemar  # noqa: E402


def test_no_discordant_pairs_is_no_information():
    assert mcnemar(0, 0) == (1.0, 1.0)


def test_hand_computed_values():
    # b=8, c=2: P(X>=8 | n=10) = (45+10+1)/1024; P(X<=8) = 1 - 11/1024
    p_gain, p_loss = mcnemar(8, 2)
    assert p_gain == pytest.approx(56 / 1024)
    assert p_loss == pytest.approx(1013 / 1024)
    # b=12, c=4: P(X>=12 | n=16) = (1820+560+120+16+1)/65536 ~= 0.0384 -> significant gain
    p_gain, p_loss = mcnemar(12, 4)
    assert p_gain == pytest.approx(2517 / 65536)
    assert p_gain < 0.05
    # b=3, c=12: P(X<=3 | n=15) = 576/32768 ~= 0.0176 -> evidence of loss
    p_gain, p_loss = mcnemar(3, 12)
    assert p_loss == pytest.approx(576 / 32768)
    assert p_loss < 0.05
    assert p_gain > 0.99


def test_symmetry_at_even_split():
    # b=c=5: the two one-sided tails coincide (n even, X and n-X symmetric)
    p_gain, p_loss = mcnemar(5, 5)
    assert p_gain == pytest.approx(p_loss)
    assert p_gain == pytest.approx(638 / 1024)
    assert p_gain > 0.05  # parity, not significance


def test_rejects_negative_counts():
    with pytest.raises(ValueError):
        mcnemar(-1, 3)