"""Weighted PCA by power iteration: a 2-D view of hex demand profiles.

Pure Python, sized for a few hundred hexes x a few hundred features. Each
iteration multiplies by X^T W X implicitly, so the d x d covariance is never built.
"""
import math
import random
from collections.abc import Sequence
from dataclasses import dataclass


@dataclass(frozen=True)
class PCA:
    components: list[list[float]]  # unit vectors, one per axis
    explained: list[float]  # share of total weighted variance per axis
    coords: list[list[float]]  # each row projected onto the components


def weighted_pca(
    rows: Sequence[Sequence[float]],
    weights: Sequence[float],
    n_components: int = 2,
    iterations: int = 300,
    tol: float = 1e-10,
    seed: int = 0,
) -> PCA:
    n = len(rows)
    if n == 0 or len(weights) != n:
        raise ValueError("need one weight per row and at least one row")
    total_w = float(sum(weights))
    if total_w <= 0:
        raise ValueError("weights must sum to a positive value")
    d = len(rows[0])
    mean = [sum(w * r[j] for r, w in zip(rows, weights)) / total_w for j in range(d)]
    centered = [[x - m for x, m in zip(r, mean)] for r in rows]
    total_var = sum(w * sum(x * x for x in r) for r, w in zip(centered, weights)) / total_w

    def cov_times(v):
        out = [0.0] * d
        for r, w in zip(centered, weights):
            s = w * sum(x * y for x, y in zip(r, v))
            if s:
                for j, x in enumerate(r):
                    out[j] += s * x
        return [x / total_w for x in out]

    rng = random.Random(seed)
    components, explained = [], []
    for _ in range(min(n_components, d)):
        v = _unit([rng.gauss(0, 1) for _ in range(d)])
        eigen = 0.0
        for _ in range(iterations):
            nxt = _orthogonalize(cov_times(v), components)
            norm = math.sqrt(sum(x * x for x in nxt))
            if norm == 0:
                break
            nxt = [x / norm for x in nxt]
            delta = sum((a - b) ** 2 for a, b in zip(nxt, v))
            v, eigen = nxt, norm
            if delta < tol:
                break
        # Deterministic sign: the largest loading is positive.
        if max(v, key=abs) < 0:
            v = [-x for x in v]
        components.append(v)
        explained.append(eigen / total_var if total_var > 0 else 0.0)

    coords = [[sum(x * c for x, c in zip(r, comp)) for comp in components] for r in centered]
    return PCA(components, explained, coords)


def _unit(v):
    norm = math.sqrt(sum(x * x for x in v))
    return [x / norm for x in v]


def _orthogonalize(v, basis):
    for b in basis:
        dot = sum(x * y for x, y in zip(v, b))
        v = [x - dot * y for x, y in zip(v, b)]
    return v
