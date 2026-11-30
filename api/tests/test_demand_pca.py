import math
import random

import pytest

from app.demand.pca import weighted_pca


def test_finds_the_dominant_direction():
    rng = random.Random(1)
    # Spread mostly along (1, 1, 0), a little along (0, 0, 1).
    rows = []
    for _ in range(300):
        t, s = rng.gauss(0, 3), rng.gauss(0, 0.5)
        rows.append([t, t, s])
    pca = weighted_pca(rows, [1] * len(rows))
    c1, c2 = pca.components
    assert abs(c1[0]) == pytest.approx(1 / math.sqrt(2), abs=0.01)
    assert c1[0] == pytest.approx(c1[1], abs=0.01)
    assert abs(c2[2]) == pytest.approx(1, abs=0.01)
    assert pca.explained[0] > 0.95
    assert sum(pca.explained) == pytest.approx(1, abs=1e-6)


def test_components_are_orthonormal():
    rng = random.Random(2)
    rows = [[rng.random() for _ in range(6)] for _ in range(50)]
    c1, c2 = weighted_pca(rows, [rng.uniform(1, 3) for _ in rows]).components
    assert sum(x * x for x in c1) == pytest.approx(1)
    assert sum(x * y for x, y in zip(c1, c2)) == pytest.approx(0, abs=1e-6)


def test_weights_pull_the_axis_toward_heavy_rows():
    rows = [[1, 0], [-1, 0], [0, 1], [0, -1]]
    pca = weighted_pca(rows, [10, 10, 1, 1], n_components=1)
    assert abs(pca.components[0][0]) == pytest.approx(1, abs=1e-6)


def test_coords_are_centered_projections():
    rows = [[2.0, 0.0], [4.0, 0.0]]
    pca = weighted_pca(rows, [1, 1], n_components=1)
    assert sorted(x for (x,) in pca.coords) == pytest.approx([-1.0, 1.0])


def test_sign_is_deterministic():
    rng = random.Random(3)
    rows = [[rng.random() for _ in range(4)] for _ in range(30)]
    a = weighted_pca(rows, [1] * 30, seed=0).components
    b = weighted_pca(rows, [1] * 30, seed=99).components
    for u, v in zip(a, b):
        assert u == pytest.approx(v, abs=1e-3)


def test_rejects_bad_weights():
    with pytest.raises(ValueError):
        weighted_pca([[1.0]], [0])
