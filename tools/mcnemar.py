"""Paired statistics for the pre-registered CIR field-flip criteria in
results/e11b_dispersion_campaign.md.

A field capture is decoded twice on the same samples (CIR on, CIR off); each
frame lands in one of four cells and only the DISCORDANT cells carry
information:

    b = frames CIR decoded and off missed   (CIR-only wins)
    c = frames off decoded and CIR missed   (CIR-only losses)

Two distinct procedures live here, and the difference matters:

1. PER-CAPTURE McNEMAR (harm flag).  Under the null of equal performance,
   discordant pairs are Binomial(b+c, 1/2).  Exact one-sided tails:

       p_gain = P(X >= b)     p_loss = P(X <= b)

   A "parity" verdict here means NO SIGNIFICANT LOSS DETECTED -- which is
   weaker than non-inferiority: at ~50 frames per capture with few
   discordant pairs the test has little power against a modest loss.
   Multiple-looks guard: a single-capture significance claim uses
   alpha / K where K is the number of captures in the series (six captures
   at one-sided alpha=0.05 would otherwise give ~26% chance of at least
   one false "significant loss" under equal performance).

2. POOLED PAIRED NET-BENEFIT GATE (the actual flip gate).  Over all
   frames of the series, the paired difference in hit rates
   p_d = (b - c) / n with SE = sqrt((b + c) - (b - c)^2 / n) / n gets a
   one-sided 95% confidence interval; the gate holds when the lower bound
   is >= -margin (margin: 1 pp, pre-registered).  This is deliberately
   NOT called non-inferiority: pooled over a heterogeneous series it lets
   large good-path gains offset a small moderate-path loss -- a declared
   net-benefit trade.  For moderate-path protection, stratify by baseline
   decode-rate bands and check each slice (this function takes any
   (b, c, n)).  The per-capture McNemar only flags harm.

A gain claim needs the effect on at least TWO captures, or one capture at
the alpha/K-adjusted threshold.  A series that ends without a qualifying
gain keeps the default opt-in -- absence of detected harm is not evidence
of benefit.
"""

from math import comb, sqrt

# One-sided 95% normal quantile (the pooled CI is normal-approx; the
# per-capture tails are exact).
Z95_ONE_SIDED = 1.6448536269514722


def mcnemar(b: int, c: int) -> tuple[float, float]:
    """Exact one-sided tails for paired discordant counts (b, c).

    Returns (p_gain, p_loss) as defined in the module docstring.  With no
    discordant pairs (b + c == 0) both are 1.0: the data carry no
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


def paired_non_inferiority(
    b: int, c: int, n: int, margin: float = 0.01
) -> tuple[float, float, float, bool]:
    """Pooled paired non-inferiority over n frames (the flip gate).

    p_d = (b - c)/n is the paired difference in hit rates; the one-sided
    95% lower bound is p_d - z*SE with SE = sqrt((b+c) - (b-c)^2/n)/n.
    Non-inferior when the bound is >= -margin (margin default 1 pp).
    Returns (p_d, se, lower_bound, non_inferior).  With b + c == 0 the
    interval collapses to p_d (SE = 0).
    """
    if b < 0 or c < 0:
        raise ValueError("discordant counts must be non-negative")
    if n <= 0:
        raise ValueError("n must be positive")
    if b + c > n:
        raise ValueError("discordant pairs cannot exceed frames")
    p_d = (b - c) / n
    se = sqrt(max((b + c) - (b - c) ** 2 / n, 0.0)) / n
    lower = p_d - Z95_ONE_SIDED * se
    return p_d, se, lower, lower >= -margin


def verdict_strings(b: int, c: int, alpha: float = 0.05, looks: int = 1) -> str:
    """Per-capture harm-flag verdict at the alpha/K-adjusted threshold."""
    if looks < 1:
        raise ValueError("looks must be >= 1")
    alpha_eff = alpha / looks
    p_gain, p_loss = mcnemar(b, c)
    if p_gain <= alpha_eff:
        return "significant GAIN"
    if p_loss <= alpha_eff:
        return "significant LOSS -- harm flag"
    return "no significant loss detected"


def main() -> int:
    import argparse

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cir-only", type=int, required=True,
                    help="b: frames the CIR setting decoded and off missed")
    ap.add_argument("--off-only", type=int, required=True,
                    help="c: frames off decoded and CIR missed")
    ap.add_argument("--frames", type=int, default=None,
                    help="n: frames behind the pooled non-inferiority CI "
                         "(defaults to b+c)")
    ap.add_argument("--margin", type=float, default=0.01,
                    help="non-inferiority margin (default 0.01 = 1 pp)")
    ap.add_argument("--alpha", type=float, default=0.05)
    ap.add_argument("--looks", type=int, default=1,
                    help="captures in the series; single-capture "
                         "significance uses alpha/looks")
    a = ap.parse_args()
    n = a.frames if a.frames is not None else a.cir_only + a.off_only
    p_gain, p_loss = mcnemar(a.cir_only, a.off_only)
    alpha_eff = a.alpha / max(a.looks, 1)
    print(f"discordant: b={a.cir_only} c={a.off_only}  frames n={n}  "
          f"alpha_eff={alpha_eff:.5f} (alpha/looks)")
    print(f"per-capture McNemar (harm flag): p_gain={p_gain:.6f}  p_loss={p_loss:.6f}")
    print(f"verdict: {verdict_strings(a.cir_only, a.off_only, a.alpha, a.looks)}")
    if n <= 0:
        print("no frames reported -- pooled non-inferiority carries no "
              "information (pre-registration: such captures are excluded "
              "and reported separately)")
        return 0
    p_d, se, lower, ni = paired_non_inferiority(a.cir_only, a.off_only, n, a.margin)
    print(f"pooled paired diff: p_d={p_d:+.6f}  SE={se:.6f}  "
          f"one-sided 95% lower={lower:+.6f}  margin={a.margin}")
    if ni:
        print(f"verdict: NON-INFERIOR at {a.margin:.0%} margin")
    else:
        print("verdict: NON-INFERIORITY NOT ESTABLISHED -- flip gate FAILED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())