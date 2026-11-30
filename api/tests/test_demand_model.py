import random
from collections import Counter
from datetime import datetime

import pytest

from app.demand import curves
from app.demand.model import DemandModel, _haversine_m

# Dates with known weekdays (2026-01-01 is a Thursday).
TUE_0800 = datetime(2026, 1, 6, 8, 0)
TUE_1700 = datetime(2026, 1, 6, 17, 0)
TUE_1800 = datetime(2026, 1, 6, 18, 0)
TUE_0300 = datetime(2026, 1, 6, 3, 0)
FRI_2300 = datetime(2026, 1, 2, 23, 0)

# A toy city: 7 hexes ~1.1 km apart along a meridian, one dominant category each,
# with a residential base layer everywhere (like the real data - lots of homes,
# few stations).
LON = 23.60
_LAYOUT = [
    ("hex_residential", {"residential": 300}),
    ("hex_office", {"office": 120, "residential": 20}),
    ("hex_entertainment", {"entertainment": 80, "residential": 15}),
    ("hex_school", {"school": 15, "residential": 20}),
    ("hex_campus", {"campus": 40, "residential": 10}),
    ("hex_shopping", {"shopping": 10, "residential": 15}),
    ("hex_transport_hub", {"transport_hub": 3, "residential": 5}),
]


def build_city():
    scores, points = {}, {}
    for i, (hex_id, hex_scores) in enumerate(_LAYOUT):
        lat = 46.73 + i * 0.01
        scores[hex_id] = hex_scores
        points[hex_id] = [(lat, LON), (lat + 0.0005, LON), (lat, LON + 0.0005)]
    return scores, points


def model(decay_m=2500.0, seed=0):
    scores, points = build_city()
    return DemandModel(scores, points, rng=random.Random(seed), decay_m=decay_m)


def _which_hex(point):
    """Map a sampled point back to its hex by latitude band."""
    return _LAYOUT[round((point[0] - 46.73) / 0.01)][0]


def shares(samples):
    counts = Counter(_which_hex(p) for p in samples)
    n = len(samples)
    return {hex_id: counts.get(hex_id, 0) / n for hex_id in dict(_LAYOUT)}


# --- pickup ---------------------------------------------------------------

def test_morning_pickups_are_dominated_by_residential():
    m = model()
    s = shares([m.sample_pickup(TUE_0800) for _ in range(4000)])
    assert s["hex_residential"] > 0.55
    assert s["hex_residential"] == max(s.values())


def test_late_friday_pickups_shift_to_entertainment():
    m = model()
    s = shares([m.sample_pickup(FRI_2300) for _ in range(4000)])
    assert s["hex_entertainment"] > 0.45
    assert s["hex_entertainment"] == max(s.values())
    assert s["hex_school"] < 0.10


def test_pickup_share_is_proportional_to_score():
    # Two office-only hexes, 100 vs 200; at the office production peak the
    # bigger one should get ~2/3 of pickups.
    scores = {"a": {"office": 100}, "b": {"office": 200}}
    points = {"a": [(46.70, LON)], "b": [(46.80, LON)]}
    m = DemandModel(scores, points, rng=random.Random(1))
    picks = Counter(m.sample_pickup(TUE_1700) for _ in range(9000))
    assert picks[(46.80, LON)] / 9000 == pytest.approx(2 / 3, abs=0.03)


def test_demand_intensity_drops_overnight():
    m = model()
    assert m.demand_intensity(TUE_0300) < 0.2 * m.demand_intensity(TUE_0800)


# --- destination (gravity) ---------------------------------------------------

def test_morning_destinations_from_home_go_to_work_and_campus():
    m = model()
    origin = (46.73, LON)  # in hex_residential
    s = shares([m.sample_destination(origin, TUE_0800) for _ in range(4000)])
    assert s["hex_office"] > s["hex_residential"]
    assert s["hex_office"] + s["hex_campus"] + s["hex_school"] > 0.6


def test_evening_destinations_from_work_go_home():
    m = model()
    origin = (46.74, LON)  # in hex_office
    s = shares([m.sample_destination(origin, TUE_1800) for _ in range(4000)])
    assert s["hex_residential"] == max(s.values())
    assert s["hex_residential"] > 0.5


def test_distance_decay_localises_destinations():
    origin = (46.73, LON)
    m_near, m_far = model(decay_m=150), model(decay_m=1e7)
    near = shares([m_near.sample_destination(origin, TUE_0800) for _ in range(3000)])
    far = shares([m_far.sample_destination(origin, TUE_0800) for _ in range(3000)])
    # Tight decay: destinations barely leave the origin hex.
    assert near["hex_residential"] > 0.9
    # No decay: pure attraction weight wins, morning => offices.
    assert far["hex_office"] == max(far.values())
    assert far["hex_residential"] < 0.2


# --- hex-level (cached) path ---------------------------------------------------

def test_hex_trips_match_the_point_level_distributions():
    m = model()
    morning = [m.sample_hex_trip(TUE_0800) for _ in range(4000)]
    pickups = Counter(t.origin_hex for t in morning)
    assert pickups["hex_residential"] / 4000 > 0.55
    # Cache must refresh when the hour changes.
    late = Counter(m.sample_hex_trip(FRI_2300).origin_hex for _ in range(4000))
    assert late["hex_entertainment"] == max(late.values())


def test_hex_trip_points_belong_to_their_hexes():
    m = model()
    _, points = build_city()
    for _ in range(300):
        t = m.sample_hex_trip(TUE_1800)
        assert t.origin in points[t.origin_hex]
        assert t.destination in points[t.destination_hex]
        assert t.origin != t.destination


def test_trips_to_and_from_a_venue_are_pinned_to_it():
    m = model()
    assert {m.sample_trip_to("hex_campus", TUE_0800).destination_hex for _ in range(50)} == {
        "hex_campus"
    }
    assert {m.sample_trip_from("hex_campus", TUE_0800).origin_hex for _ in range(50)} == {
        "hex_campus"
    }


# --- construction / guards --------------------------------------------------

def test_rejects_categories_without_a_curve():
    with pytest.raises(ValueError, match="no demand curve"):
        DemandModel({"h": {"bogus": 1}}, {"h": [(46.7, 23.6)]})


def test_rejects_a_city_with_no_usable_hexes():
    with pytest.raises(ValueError, match="no usable hexes"):
        DemandModel({"h": {"office": 1}}, {})  # score but no points


def test_hexes_without_points_are_dropped():
    m = DemandModel(
        {"h1": {"office": 1}, "h2": {"office": 1}},
        {"h1": [(46.7, 23.6)]},
        rng=random.Random(0),
    )
    assert {m.sample_pickup(TUE_1700) for _ in range(50)} == {(46.7, 23.6)}


def test_sampling_is_deterministic_for_a_fixed_seed():
    m1, m2 = model(seed=7), model(seed=7)
    trips_a = [m1.sample_trip(TUE_0800) for _ in range(100)]
    trips_b = [m2.sample_trip(TUE_0800) for _ in range(100)]
    assert trips_a == trips_b
    assert len({t[0] for t in trips_a}) > 1  # genuinely varying, not a constant


def test_haversine_matches_known_distance():
    # 0.01 deg of latitude ~ 1.11 km.
    assert _haversine_m((46.73, 23.6), (46.74, 23.6)) == pytest.approx(1113, abs=5)


# --- curves ---------------------------------------------------------------

def test_office_production_is_near_zero_before_dawn():
    assert curves.profile("office", "production", TUE_0300) < 0.05


def test_school_production_is_near_zero_on_weekends():
    sunday = datetime(2026, 1, 4, 9, 0)
    assert sunday.weekday() == 6
    assert curves.profile("school", "production", sunday) < 0.05


def test_friday_evening_uses_weekend_nightlife_curve():
    fri_22 = datetime(2026, 1, 2, 22, 0)
    sat_22 = datetime(2026, 1, 3, 22, 0)
    fri_14 = datetime(2026, 1, 2, 14, 0)
    sat_14 = datetime(2026, 1, 3, 14, 0)
    assert fri_22.weekday() == 4 and sat_22.weekday() == 5
    # Friday night == Saturday night for entertainment...
    assert curves.profile("entertainment", "production", fri_22) == curves.profile(
        "entertainment", "production", sat_22
    )
    # ...but Friday afternoon is still a weekday.
    assert curves.profile("entertainment", "production", fri_14) != curves.profile(
        "entertainment", "production", sat_14
    )
    # The Friday rule is entertainment-only.
    assert curves.profile("office", "production", datetime(2026, 1, 2, 18, 0)) > 0.5
