"""Spatially-constrained Ward clustering: merge neighbouring hexes into zones.

Each hex is a point in profile space (its weekly demand shape) carrying a
weight (its weekly request volume). Ward's rule merges, at every step, the
pair of *adjacent* clusters whose union adds the least within-cluster variance:

    cost(a, b) = w_a * w_b / (w_a + w_b) * |c_a - c_b|^2

With requests as weights this is Ward on individual requests, so quiet hexes
are absorbed cheaply and busy hexes with distinct shapes stay apart. A scaled
position term keeps zones compact: otherwise every block-of-flats hex in the
city looks alike and ends up in one sprawling zone.
Cluster ids follow the scipy linkage convention: leaves are 0..n-1, the i-th
merge creates id n + i.
"""
import heapq
import math
from collections.abc import Sequence
from dataclasses import dataclass

Point = tuple[float, float]  # planar km


@dataclass(frozen=True)
class Merge:
    a: int
    b: int
    merged: int
    cost: float  # increase in total within-cluster variance
    size: int  # leaves in the merged cluster


def hex_features(
    pickups: Sequence[Sequence[float]],
    dropoffs: Sequence[Sequence[float]],
    positions: Sequence[Point],
    spatial_weight: float,
) -> tuple[list[list[float]], list[float]]:
    """-> (features, weights): normalized pickup+dropoff shape plus scaled position,
    weighted by total weekly requests."""
    features, weights = [], []
    for p, d, (x, y) in zip(pickups, dropoffs, positions, strict=True):
        profile = list(p) + list(d)
        total = sum(profile)
        shape = [v / total for v in profile] if total > 0 else [0.0] * len(profile)
        features.append(shape + [spatial_weight * x, spatial_weight * y])
        weights.append(total)
    return features, weights


def connect_components(neighbors: Sequence[set[int]], positions: Sequence[Point]) -> list[set[int]]:
    """Copy of `neighbors` with each island bridged to its nearest outside cell."""
    adj = [set(s) for s in neighbors]
    while True:
        components = _components(adj)
        if len(components) <= 1:
            return adj
        island = min(components, key=len)
        _, a, b = min(
            (math.dist(positions[a], positions[b]), a, b)
            for a in island
            for b in range(len(adj))
            if b not in island
        )
        adj[a].add(b)
        adj[b].add(a)


def ward_merges(
    features: Sequence[Sequence[float]],
    weights: Sequence[float],
    neighbors: Sequence[set[int]],
) -> list[Merge]:
    """Full merge history; stops early only if the adjacency graph is disconnected."""
    n = len(features)
    if not (len(weights) == len(neighbors) == n):
        raise ValueError("features, weights and neighbors must have the same length")
    if any(w < 0 for w in weights):
        raise ValueError("weights must be non-negative")
    for i, adj in enumerate(neighbors):
        if any(not 0 <= j < n or j == i or i not in neighbors[j] for j in adj):
            raise ValueError(f"neighbors must be symmetric, in range and loop-free (hex {i})")

    centroid = {i: list(map(float, features[i])) for i in range(n)}
    weight = {i: float(weights[i]) for i in range(n)}
    size = {i: 1 for i in range(n)}
    adjacency = {i: set(neighbors[i]) for i in range(n)}

    heap = []
    for a in range(n):
        for b in adjacency[a]:
            if a < b:
                heapq.heappush(heap, (_cost(centroid, weight, a, b), a, b))

    merges = []
    next_id = n
    while heap:
        cost, a, b = heapq.heappop(heap)
        if a not in centroid or b not in centroid:
            continue  # stale pair: one side was already merged away
        new = next_id
        next_id += 1
        wa, wb = weight[a], weight[b]
        total = wa + wb
        if total > 0:
            centroid[new] = [(wa * x + wb * y) / total for x, y in zip(centroid[a], centroid[b])]
        else:
            centroid[new] = [(x + y) / 2 for x, y in zip(centroid[a], centroid[b])]
        weight[new] = total
        size[new] = size[a] + size[b]
        adjacency[new] = (adjacency[a] | adjacency[b]) - {a, b}
        for side in (a, b):
            del centroid[side], weight[side], adjacency[side]
        for other in adjacency[new]:
            adjacency[other] -= {a, b}
            adjacency[other].add(new)
            heapq.heappush(heap, (_cost(centroid, weight, new, other), new, other))
        merges.append(Merge(a, b, new, cost, size[new]))
    return merges


def cut(merges: Sequence[Merge], n: int, n_zones: int) -> list[int]:
    """Zone label per leaf after merging down to `n_zones` (or as far as merges allow).

    Labels are 0..k-1, numbered by first appearance in leaf order.
    """
    if n_zones < 1:
        raise ValueError("n_zones must be at least 1")
    parent = list(range(n + len(merges)))

    def root(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for m in merges[: max(0, n - n_zones)]:
        parent[m.a] = m.merged
        parent[m.b] = m.merged

    labels, seen = [], {}
    for leaf in range(n):
        labels.append(seen.setdefault(root(leaf), len(seen)))
    return labels


def _components(adj: Sequence[set[int]]) -> list[set[int]]:
    seen: set[int] = set()
    out = []
    for start in range(len(adj)):
        if start in seen:
            continue
        comp, stack = set(), [start]
        while stack:
            x = stack.pop()
            if x not in comp:
                comp.add(x)
                stack.extend(adj[x] - comp)
        seen |= comp
        out.append(comp)
    return out


def _cost(centroid, weight, a, b) -> float:
    wa, wb = weight[a], weight[b]
    if wa + wb == 0:
        return 0.0
    sq = sum((x - y) ** 2 for x, y in zip(centroid[a], centroid[b]))
    return wa * wb / (wa + wb) * sq
