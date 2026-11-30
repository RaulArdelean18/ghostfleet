from datetime import date, datetime, timedelta

import pytest

from app.demand.profiles import HOURS_PER_WEEK, build_profiles, hour_of_week, occurrences

MONDAY = date(2026, 1, 5)


def weeks(n):
    return [MONDAY + timedelta(days=i) for i in range(7 * n)]


def test_hour_of_week_starts_monday_midnight_and_ends_sunday_23h():
    assert hour_of_week(datetime(2026, 1, 5, 0, 30)) == 0
    assert hour_of_week(datetime(2026, 1, 6, 8, 0)) == 32
    assert hour_of_week(datetime(2026, 1, 11, 23, 59)) == 167


def test_occurrences_count_days_per_weekday():
    # Two full weeks plus an extra Monday.
    occ = occurrences(weeks(2) + [MONDAY + timedelta(days=14)])
    assert len(occ) == HOURS_PER_WEEK
    assert occ[0] == occ[23] == 3  # Monday hours
    assert occ[24] == occ[167] == 2


def test_occurrences_ignore_duplicate_days():
    assert occurrences(weeks(1) + weeks(1)) == [1] * HOURS_PER_WEEK


def test_occurrences_need_every_weekday():
    with pytest.raises(ValueError, match="every weekday"):
        occurrences(weeks(1)[:6])


def test_profiles_average_counts_over_the_weeks():
    pickups = {("a", 8): 6, ("a", 32): 3}
    dropoffs = {("b", 8): 4}
    profiles = build_profiles(pickups, dropoffs, weeks(2))
    a, b = profiles["a"], profiles["b"]
    assert a.pickups[8] == 3.0
    assert a.pickups[32] == 1.5
    assert b.dropoffs[8] == 2.0
    assert a.weekly_pickups == 4.5


def test_profiles_are_dense_with_zeros_for_both_directions():
    profiles = build_profiles({("a", 0): 7}, {("b", 1): 7}, weeks(1))
    assert set(profiles) == {"a", "b"}
    for p in profiles.values():
        assert len(p.pickups) == len(p.dropoffs) == HOURS_PER_WEEK
    assert profiles["b"].pickups == (0.0,) * HOURS_PER_WEEK
    assert profiles["a"].dropoffs == (0.0,) * HOURS_PER_WEEK


def test_rejects_hours_outside_the_week():
    with pytest.raises(ValueError, match="out of range"):
        build_profiles({("a", 168): 1}, {}, weeks(1))
