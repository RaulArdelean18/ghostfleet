import random
from collections import Counter
from datetime import date, datetime, timedelta

import pytest

from app.demand.history import HistoryConfig, HistoryGenerator
from app.demand.model import DemandModel

MONDAY = date(2026, 1, 5)
SATURDAY = date(2026, 1, 10)

# Toy city: one dominant category per hex plus a residential base layer.
_LAYOUT = [
    ("hex_residential", {"residential": 300}),
    ("hex_office", {"office": 120, "residential": 20}),
    ("hex_entertainment", {"entertainment": 80, "residential": 15}),
    ("hex_school", {"school": 15, "residential": 20}),
    ("hex_campus", {"campus": 40, "residential": 10}),
]

# Turns off every source of randomness except the Poisson arrivals.
QUIET = dict(day_noise_sigma=0.0, rain_probability=0.0, event_probability=0.0)


def build_model(seed=0):
    scores, points = {}, {}
    for i, (hex_id, hex_scores) in enumerate(_LAYOUT):
        lat = 46.73 + i * 0.01
        scores[hex_id] = hex_scores
        points[hex_id] = [(lat, 23.60), (lat + 0.0005, 23.60), (lat, 23.6005)]
    return DemandModel(scores, points, rng=random.Random(seed)), points


def generator(seed=0, **config):
    model, points = build_model(seed)
    gen = HistoryGenerator(model, HistoryConfig(**config), rng=random.Random(seed + 1))
    return gen, points


def test_quiet_week_averages_the_configured_daily_volume():
    gen, _ = generator(trips_per_day=2000, **QUIET)
    counts = [len(d.requests) for d in gen.days(MONDAY, 7)]
    assert sum(counts) / 7 == pytest.approx(2000, rel=0.05)


def test_requests_are_sorted_and_stay_inside_their_day():
    gen, _ = generator(trips_per_day=1000, **QUIET)
    sim_day = gen.day(MONDAY)
    times = [r.requested_at for r in sim_day.requests]
    assert times == sorted(times)
    midnight = datetime(2026, 1, 5)
    assert all(midnight <= t < midnight + timedelta(days=1) for t in times)
    assert {r.source for r in sim_day.requests} == {"organic"}


def test_weekday_has_a_morning_peak_and_a_quiet_night():
    gen, _ = generator(trips_per_day=3000, **QUIET)
    by_hour = Counter(r.requested_at.hour for r in gen.day(MONDAY).requests)
    assert by_hour[8] > 5 * by_hour[3]


def test_office_gets_weekday_morning_arrivals_but_not_on_saturday():
    gen, _ = generator(trips_per_day=4000, **QUIET)

    def office_arrivals_at_8(day):
        return sum(
            1 for r in gen.day(day).requests
            if r.requested_at.hour == 8 and r.trip.destination_hex == "hex_office"
        )

    assert office_arrivals_at_8(MONDAY) > 3 * office_arrivals_at_8(SATURDAY)


def test_trip_points_belong_to_their_hexes():
    gen, points = generator(trips_per_day=500, **QUIET)
    for r in gen.day(MONDAY).requests:
        assert r.trip.origin in points[r.trip.origin_hex]
        assert r.trip.destination in points[r.trip.destination_hex]


def test_same_seed_reproduces_the_same_history():
    a, _ = generator(seed=3, trips_per_day=500)
    b, _ = generator(seed=3, trips_per_day=500)
    days_a, days_b = list(a.days(MONDAY, 3)), list(b.days(MONDAY, 3))
    assert days_a == days_b
    c, _ = generator(seed=4, trips_per_day=500)
    assert list(c.days(MONDAY, 3)) != days_a


def test_rain_boosts_the_day():
    dry, _ = generator(trips_per_day=2000, **QUIET)
    wet, _ = generator(trips_per_day=2000, **{**QUIET, "rain_probability": 1.0})
    wet_day = wet.day(MONDAY)
    assert wet_day.rain
    assert 1.15 <= wet_day.demand_factor <= 1.4
    assert len(wet_day.requests) > len(dry.day(MONDAY).requests)


def test_event_adds_arrivals_before_and_departures_after_at_the_venue():
    gen, _ = generator(trips_per_day=2000, **{**QUIET, "event_probability": 1.0})
    sim_day = gen.day(MONDAY)
    (event,) = sim_day.events
    assert event.hex_id == "hex_entertainment"  # the only hex with venues
    assert event.ends_at - event.starts_at == timedelta(hours=3)
    assert 20 <= event.attendees <= 60

    extra = [r for r in sim_day.requests if r.source == "event"]
    assert len(extra) == 2 * event.attendees
    arrivals = [r for r in extra if r.requested_at < event.starts_at]
    departures = [r for r in extra if r.requested_at >= event.ends_at]
    assert len(arrivals) == len(departures) == event.attendees
    assert all(r.trip.destination_hex == event.hex_id for r in arrivals)
    assert all(r.trip.origin_hex == event.hex_id for r in departures)
    assert all(r.requested_at >= event.starts_at - timedelta(hours=1) for r in arrivals)
    assert all(r.requested_at < event.ends_at + timedelta(hours=1) for r in departures)


def test_rejects_non_positive_volume():
    model, _ = build_model()
    with pytest.raises(ValueError, match="trips_per_day"):
        HistoryGenerator(model, HistoryConfig(trips_per_day=0))
