"""Next-hour demand forecasting: hourly series per spatial unit and the
feature rows a model is trained on.

A *unit* is any grouping of hexes (a demand zone, a coarser H3 cell). Hours
are indexed from the first simulated midnight. Every feature for hour t uses
only what is known when hour t starts: counts up to t - 1, the calendar, the
day's rain forecast and scheduled events.
"""
from collections.abc import Iterable, Mapping
from datetime import date, datetime, timedelta

WEEK = 168

FEATURES = (
    "unit", "hour", "weekday", "weekend",
    "lag1", "lag2", "lag3", "lag24", "lag168", "lag336",
    "recent3", "hist_mean", "recent_vs_usual", "today_vs_usual",
    "rain", "event",
)
CATEGORICAL = ("unit",)

# Below this many weeks of history a feature is missing (None), not zero.
_MIN_HIST_WEEKS = 1


def hourly_series(
    counts: Iterable[tuple[str, int, int]],
    unit_of: Mapping[str, str],
    n_hours: int,
) -> dict[str, list[float]]:
    """(hex, hour index, count) rows -> per-unit hourly totals; hexes without a unit are dropped."""
    series = {u: [0.0] * n_hours for u in set(unit_of.values())}
    for hex_id, hour, n in counts:
        unit = unit_of.get(hex_id)
        if unit is not None and 0 <= hour < n_hours:
            series[unit][hour] += n
    return series


def history_mean(y: list[float], t: int) -> float | None:
    """Mean of the same hour-of-week over all earlier weeks."""
    past = [y[t - k * WEEK] for k in range(1, t // WEEK + 1)]
    return sum(past) / len(past) if len(past) >= _MIN_HIST_WEEKS else None


def feature_row(
    unit: str,
    y: list[float],
    t: int,
    start: datetime,
    rain_days: set[date],
    event_hours: set[int],
) -> dict:
    when = start + timedelta(hours=t)

    def lag(k):
        return y[t - k] if t - k >= 0 else None

    recent = [lag(k) for k in (1, 2, 3)]
    recent3 = sum(recent) / 3 if None not in recent else None
    usual = [history_mean(y, t - k) if t - k >= 0 else None for k in (1, 2, 3)]
    if recent3 is not None and None not in usual and sum(usual) > 0:
        recent_vs_usual = sum(recent) / sum(usual)
    else:
        recent_vs_usual = None
    # Whole-day level so far (rain, a busy day); needs a few hours to settle.
    midnight = t - when.hour
    today_vs_usual = None
    if when.hour >= 3:
        usual_today = [history_mean(y, s) for s in range(midnight, t)]
        if None not in usual_today and sum(usual_today) > 0:
            today_vs_usual = sum(y[midnight:t]) / sum(usual_today)
    return {
        "unit": unit,
        "hour": when.hour,
        "weekday": when.weekday(),
        "weekend": int(when.weekday() >= 5),
        "lag1": lag(1), "lag2": lag(2), "lag3": lag(3),
        "lag24": lag(24), "lag168": lag(WEEK), "lag336": lag(2 * WEEK),
        "recent3": recent3,
        "hist_mean": history_mean(y, t),
        "recent_vs_usual": recent_vs_usual,
        "today_vs_usual": today_vs_usual,
        "rain": int(when.date() in rain_days),
        "event": int(t in event_hours),
    }


def build_rows(
    series: Mapping[str, list[float]],
    hours: range,
    start: datetime,
    rain_days: set[date],
    event_hours: Mapping[str, set[int]],
) -> tuple[list[dict], list[float]]:
    """Feature rows and targets for every unit x hour in `hours`."""
    rows, targets = [], []
    for unit in sorted(series):
        y = series[unit]
        for t in hours:
            rows.append(feature_row(unit, y, t, start, rain_days, event_hours.get(unit, set())))
            targets.append(y[t])
    return rows, targets


def event_hours_by_unit(
    events: Iterable[tuple[str, datetime, datetime]],
    unit_of: Mapping[str, str],
    start: datetime,
) -> dict[str, set[int]]:
    """Hours touched by each scheduled event: arrivals the hour before, departures the hour after."""
    out: dict[str, set[int]] = {}
    for hex_id, starts_at, ends_at in events:
        unit = unit_of.get(hex_id)
        if unit is None:
            continue
        first = int((starts_at - start).total_seconds() // 3600) - 1
        last = int((ends_at - start).total_seconds() // 3600)
        out.setdefault(unit, set()).update(range(first, last + 1))
    return out


def wape(actual: list[float], predicted: list[float]) -> float:
    """Weighted absolute percentage error: sum |error| / sum actual."""
    total = sum(actual)
    if total <= 0:
        raise ValueError("WAPE is undefined when actual demand sums to zero")
    return sum(abs(a - p) for a, p in zip(actual, predicted, strict=True)) / total
