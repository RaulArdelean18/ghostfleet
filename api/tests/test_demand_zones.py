import random

import pytest

from app.demand.zones import connect_components, cut, hex_features, ward_merges


def chain(n):
    """Neighbours of a 1-D strip of n cells."""
    return [{j for j in (i - 1, i + 1) if 0 <= j < n} for i in range(n)]


def test_two_distinct_groups_stay_apart_until_the_last_merge():
    # 0-1-2 look alike, 3-4-5 look alike, all in one strip.
    features = [[1, 0], [1, 0.1], [0.9, 0], [0, 1], [0.1, 1], [0, 0.9]]
    merges = ward_merges(features, [1] * 6, chain(6))
    assert len(merges) == 5
    assert cut(merges, 6, 2) == [0, 0, 0, 1, 1, 1]
    assert merges[-1].size == 6
    assert merges[-1].cost == max(m.cost for m in merges)


def test_only_adjacent_clusters_merge():
    # 0 and 2 are identical but not neighbours; 1 sits between them and differs.
    features = [[0.0], [10.0], [0.0]]
    merges = ward_merges(features, [1, 1, 1], chain(3))
    first = merges[0]
    assert {first.a, first.b} != {0, 2}
    assert 1 in (first.a, first.b)


def test_light_hexes_are_absorbed_before_heavy_ones_merge():
    # Same shape distance everywhere, but hex 1 carries almost no demand.
    features = [[0.0], [1.0], [2.0]]
    merges = ward_merges(features, [100, 1, 100], chain(3))
    assert merges[0].size == 2
    assert 1 in (merges[0].a, merges[0].b)


def test_ward_cost_formula():
    merges = ward_merges([[0.0, 0.0], [3.0, 4.0]], [2, 3], chain(2))
    (m,) = merges
    assert m.cost == pytest.approx(2 * 3 / 5 * 25)
    assert (m.a, m.b, m.merged) == (0, 1, 2)


def test_zero_weight_hexes_merge_for_free():
    merges = ward_merges([[0.0], [0.0], [5.0]], [0, 0, 4], chain(3))
    assert merges[0].cost == 0.0


def test_disconnected_components_never_merge():
    neighbors = [{1}, {0}, {3}, {2}]
    merges = ward_merges([[0.0], [1.0], [0.0], [1.0]], [1] * 4, neighbors)
    assert len(merges) == 2
    assert cut(merges, 4, 1) == [0, 0, 1, 1]  # can't go below two zones


def test_cut_labels_every_leaf_and_counts_zones():
    rng = random.Random(0)
    n = 40
    features = [[rng.random(), rng.random()] for _ in range(n)]
    merges = ward_merges(features, [rng.uniform(1, 5) for _ in range(n)], chain(n))
    for k in (1, 5, 17, 40):
        labels = cut(merges, n, k)
        assert len(labels) == n
        assert set(labels) == set(range(k))
    # On a strip, every zone must be a contiguous run.
    labels = cut(merges, n, 6)
    runs = [labels[0]] + [b for a, b in zip(labels, labels[1:]) if a != b]
    assert len(runs) == len(set(runs))


def test_rejects_asymmetric_neighbours():
    with pytest.raises(ValueError, match="symmetric"):
        ward_merges([[0.0], [1.0]], [1, 1], [{1}, set()])


def test_rejects_negative_weights():
    with pytest.raises(ValueError, match="non-negative"):
        ward_merges([[0.0], [1.0]], [1, -1], chain(2))


def test_hex_features_normalize_shape_and_scale_position():
    features, weights = hex_features([[2, 0]], [[1, 1]], [(10.0, -4.0)], spatial_weight=0.5)
    assert weights == [4]
    assert features == [[0.5, 0.0, 0.25, 0.25, 5.0, -2.0]]


def test_hex_features_handle_empty_hexes():
    features, weights = hex_features([[0, 0]], [[0, 0]], [(1.0, 1.0)], spatial_weight=1.0)
    assert weights == [0]
    assert features == [[0.0, 0.0, 0.0, 0.0, 1.0, 1.0]]


def test_connect_components_bridges_islands_to_the_nearest_cell():
    # 0-1 strip, plus island 2 near cell 1 and island 3 near cell 0.
    neighbors = [{1}, {0}, set(), set()]
    positions = [(0.0, 0.0), (1.0, 0.0), (1.5, 0.0), (-0.4, 0.0)]
    adj = connect_components(neighbors, positions)
    assert 1 in adj[2] and 2 in adj[1]
    assert 0 in adj[3] and 3 in adj[0]
    assert neighbors[2] == set()  # input untouched
    merges = ward_merges([[0.0]] * 4, [1] * 4, adj)
    assert len(merges) == 3  # fully connected now
