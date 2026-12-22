"""Paired (McNemar-style) exact test for the pre-registered CIR field-flip
criteria in results/e11b_dispersion_campaign.md.

A field capture is decoded twice on the same samples (CIR on, CIR off) and
every frame lands in one of four cells; only the DISCORDANT cells carry
information:

    b = frames CIR decoded and off missed   (CIR-only wins)
    c = frames off decoded and CIR missed   (CIR-only losses)

Under the null that the two settings are equally good, discordant pairs are
Binomial(b+c, 1/2).  Exact one-sided tail probabilities -- no asymptotic
approximation, no dependency -- so the pre-registered criteria are decided by
tested code rather than by hand:

    p_gain = P(X >= b)   a significant GAIN needs p_gain <= alpha
    p_loss = P(X <= b)   evidence CIR is WORSE when p_loss <= alpha

Non-inferiority (no significant loss beyond gain) holds when p_loss > alpha.
Per the pre-registered criteria a gain claim needs a McNemar-significant
capture among at least two qualifying captures; a series that ends in
parity keeps the default opt-in (absence of harm is not evidence of
benefit).  Captures where both settings decode nothing are excluded and
reported separately -- they carry no discordant information by definition.
"""

from math import comb


def mcnemar(b: int, c: int) -> tuple[float, float]:
    """Exact one-sided tails for paired discordant counts (b, c).

    Returns (p_gain, p_loss) as defined in the module docstring.  With no
    discordant pairs (b + c == 0) both are 1.0: the capture carries no
    information in either direction.
    """
    if b < 0 or c < 0:
        raise ValueError("discordant counts must be non-negative")
    n = b + c
    if n == 0:
        return 1.0, 1.0
    half = 2.0**n
    p_gain = sum(comb(n, k) for k in range(b, n + 1)) / half
    p_loss = sum(comb(n, k) for k in range(0, b + 1)) / half
    return p_gain, p_loss


def main() -> int:
    import argparse

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cir-only", type=int, required=True,
                    help="b: frames the CIR setting decoded and off missed")
    ap.add_argument("--off-only", type=int, required=True,
                    help="c: frames off decoded and CIR missed")
    ap.add_argument("--alpha", type=float, default=0.05)
    a = ap.parse_args()
    p_gain, p_loss = mcnemar(a.cir_only, a.off_only)
    print(f"discordant: b={a.cir_only} c={a.off_only}  n={a.cir_only + a.off_only}")
    print(f"p_gain={p_gain:.6f}  p_loss={p_loss:.6f}  alpha={a.alpha}")
    if p_gain <= a.alpha:
        print("verdict: significant GAIN for CIR at this alpha")
    elif p_loss <= a.alpha:
        print("verdict: significant LOSS for CIR -- non-inferiority FAILED")
    else:
        print("verdict: parity at this alpha (stays opt-in per pre-registration)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())