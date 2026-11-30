"""Weekly demand profiles per hex: the clustering input.

A profile is 168 values, one per hour of the week (0 = Monday 00:00), each the
mean number of requests in that hour across the history. Pickups and dropoffs
are kept apart: homes send trips out in the morning, offices take them in.
"""
from collections.abc import Iterable, Mapping
from dataclasses import dataclass
from datetime import date, datetime

HOURS_PER_WEEK = 168

# (hex_id, hour_of_week) -> request count over the whole history.
Counts = Mapping[tuple[str, int], int]


@dataclass(frozen=True)
class HexProfile:
    pickups: tuple[float, ...]
    dropoffs: tuple[float, ...]

    @property
    def weekly_pickups(self) -> float:
        return sum(self.pickups)


def hour_of_week(when: datetime) -> int:
    return when.weekday() * 24 + when.hour


def occurrences(days: Iterable[date]) -> list[int]:
    """How many times each hour of the week occurs in the given days."""
    per_weekday = [0] * 7
    for day in set(days):
        per_weekday[day.weekday()] += 1
    if 0 in per_weekday:
        raise ValueError("history must cover every weekday at least once")
    return [per_weekday[h // 24] for h in range(HOURS_PER_WEEK)]


def build_profiles(
    pickups: Counts, dropoffs: Counts, days: Iterable[date]
) -> dict[str, HexProfile]:
    """Dense profiles for every hex seen as an origin or destination."""
    occ = occurrences(days)
    for counts in (pickups, dropoffs):
        bad = [how for _, how in counts if not 0 <= how < HOURS_PER_WEEK]
        if bad:
            raise ValueError(f"hour_of_week out of range: {sorted(set(bad))[:5]}")

    hexes = {h for h, _ in pickups} | {h for h, _ in dropoffs}
    return {
        hex_id: HexProfile(
            pickups=tuple(pickups.get((hex_id, h), 0) / occ[h] for h in range(HOURS_PER_WEEK)),
            dropoffs=tuple(dropoffs.get((hex_id, h), 0) / occ[h] for h in range(HOURS_PER_WEEK)),
        )
        for hex_id in sorted(hexes)
    }
