from datetime import date, datetime

import pytest

from app.demand.forecast import (
    FEATURES, WEEK, build_rows, event_hours_by_unit, feature_row, history_mean,
    hourly_series, wape,
)

START = datetime(2026, 1, 5)  # a Monday


def test_hourly_series_sums_hexes_into_units():
    unit_of = {"h1": "z0", "h2": "z0", "h3": "z1"}
    counts = [("h1", 0, 2), ("h2", 0, 3), ("h3", 1, 4), ("h9", 0, 7), ("h1", 99, 1)]
    series = hourly_series(counts, unit_of, n_hours=3)
    assert series == {"z0": [5.0, 0.0, 0.0], "z1": [0.0, 4.0, 0.0]}


def test_history_mean_uses_only_earlier_weeks():
    y = [0.0] * (3 * WEEK)
    y[5], y[5 + WEEK], y[5 + 2 * WEEK] = 2, 4, 100
    assert history_mean(y, 5 + 2 * WEEK) == 3.0
    assert history_mean(y, 5) is None


def test_feature_row_lags_and_calendar():
    y = [float(t) for t in range(3 * WEEK)]
    t = 2 * WEEK + 30  # Tuesday 06:00 of week 3
    row = feature_row("z0", y, t, START, {date(2026, 1, 20)}, {t})
    assert set(row) == set(FEATURES)
    assert (row["hour"], row["weekday"], row["weekend"]) == (6, 1, 0)
    assert row["lag1"] == t - 1 and row["lag24"] == t - 24
    assert row["lag168"] == t - WEEK and row["lag336"] == t - 2 * WEEK
    assert row["recent3"] == t - 2
    assert row["rain"] == 1 and row["event"] == 1


def test_feature_row_never_sees_the_target_hour():
    y = [1.0] * (2 * WEEK)
    t = WEEK + 10
    y[t] = 1_000_000.0
    row = feature_row("z0", y, t, START, set(), set())
    assert 1_000_000.0 not in [v for v in row.values() if isinstance(v, float)]


def test_missing_history_is_none_not_zero():
    row = feature_row("z0", [3.0] * 10, 2, START, set(), set())
    assert row["lag3"] is None and row["lag168"] is None
    assert row["recent3"] is None and row["hist_mean"] is None


def test_recent_vs_usual_flags_a_busier_than_normal_day():
    y = [10.0] * (2 * WEEK)
    t = WEEK + 50
    for k in (1, 2, 3):
        y[t - k] = 20.0
    assert feature_row("z0", y, t, START, set(), set())["recent_vs_usual"] == pytest.approx(2.0)


def test_build_rows_covers_every_unit_and_hour():
    series = {"b": [1.0] * 400, "a": [2.0] * 400}
    rows, targets = build_rows(series, range(200, 203), START, set(), {})
    assert [r["unit"] for r in rows] == ["a"] * 3 + ["b"] * 3
    assert targets == [2.0] * 3 + [1.0] * 3


def test_event_hours_include_the_hour_before_and_after():
    events = [("h1", datetime(2026, 1, 5, 21), datetime(2026, 1, 6, 0))]
    hours = event_hours_by_unit(events, {"h1": "z0"}, START)
    assert hours == {"z0": {20, 21, 22, 23, 24}}


def test_wape():
    assert wape([10, 30], [12, 24]) == pytest.approx(8 / 40)
    with pytest.raises(ValueError):
        wape([0, 0], [1, 1])


def test_today_vs_usual_tracks_the_whole_day_so_far():
    y = [10.0] * (2 * WEEK)
    t = WEEK + 24 + 6  # Tuesday 06:00, week 2
    for s in range(WEEK + 24, t):
        y[s] = 15.0
    row = feature_row("z0", y, t, START, set(), set())
    assert row["today_vs_usual"] == pytest.approx(1.5)
    early = feature_row("z0", y, WEEK + 24 + 2, START, set(), set())
    assert early["today_vs_usual"] is None  # too few hours yet
