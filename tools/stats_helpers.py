"""Small statistics helpers for the ECHO-Net measurements (no third-party packages needed).

    from stats_helpers import wilson, bootstrap_ci
    lo, hi = wilson(k=47, n=50)                 # 95 % interval for a delivery ratio (47 of 50 alerts delivered)
    lo, hi = bootstrap_ci(delays_ms)            # 95 % interval for the median delay
"""
import math
import random
import statistics


def wilson(k, n, z=1.96):
    """Wilson score interval for a proportion k/n. Works for small n and for k = 0 or k = n."""
    if n == 0:
        return (0.0, 1.0)
    p = k / n
    denom = 1 + z * z / n
    centre = (p + z * z / (2 * n)) / denom
    half = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / denom
    return (max(0.0, centre - half), min(1.0, centre + half))


def bootstrap_ci(values, stat=statistics.median, iters=5000, alpha=0.05, seed=1):
    """Percentile bootstrap confidence interval of a statistic (default: the median)."""
    rng = random.Random(seed)
    vals = list(values)
    if not vals:
        return (float("nan"), float("nan"))
    stats = sorted(stat([rng.choice(vals) for _ in vals]) for _ in range(iters))
    return (stats[int(alpha / 2 * iters)], stats[int((1 - alpha / 2) * iters) - 1])


def percentile(values, q):
    """q in 0..100, nearest-rank method."""
    s = sorted(values)
    return s[min(len(s) - 1, max(0, math.ceil(q / 100 * len(s)) - 1))]


if __name__ == "__main__":
    print("Wilson 47/50      :", wilson(47, 50))
    print("Wilson 50/50      :", wilson(50, 50))
    print("bootstrap median  :", bootstrap_ci([12, 15, 14, 18, 30, 13, 16, 17, 14, 15]))
    print("p95               :", percentile(list(range(1, 101)), 95))
