"""Synthetic ride-request demand model.

Given a timestamp, samples a realistic pickup (proportional to POI density,
shaped by the hourly per-category curves in `curves.py`) and a realistic
destination (gravity: attraction curve x distance decay). Pure and
network-free - it returns coordinates; snapping to a road node and feeding the
engine is the caller's job (a later simulation-runner slice).
"""
import math
import random
from dataclasses import dataclass
from datetime import datetime
from itertools import accumulate

from . import curves

LatLon = tuple[float, float]


@dataclass(frozen=True)
class TripSample:
    origin: LatLon
    origin_hex: str
    destination: LatLon
    destination_hex: str


class DemandModel:
    def __init__(
        self,
        hex_scores: dict[str, dict[str, int]],
        hex_points: dict[str, list[LatLon]],
        rng: random.Random | None = None,
        decay_m: float = 2500.0,
    ):
        """`hex_scores`: hex_id -> {category: score} (poi_hex_scores).
        `hex_points`: hex_id -> [(lat, lon)] of the POIs in it (poi_locations).
        `decay_m`: gravity distance-decay scale - a tuning knob.
        """
        unknown = {c for scores in hex_scores.values() for c in scores} - set(curves.CATEGORIES)
        if unknown:
            raise ValueError(f"hex_scores has categories with no demand curve: {sorted(unknown)}")

        self._rng = rng or random.Random()
        self._decay_m = decay_m

        # A hex needs both a score and at least one point to place a request at.
        self._hexes: list[str] = []
        self._scores: dict[str, dict[str, int]] = {}
        self._points: dict[str, list[LatLon]] = {}
        self._centroids: dict[str, LatLon] = {}
        for hex_id, scores in hex_scores.items():
            points = hex_points.get(hex_id)
            if not scores or not points:
                continue
            self._hexes.append(hex_id)
            self._scores[hex_id] = scores
            self._points[hex_id] = points
            self._centroids[hex_id] = (
                sum(lat for lat, _ in points) / len(points),
                sum(lon for _, lon in points) / len(points),
            )
        if not self._hexes:
            raise ValueError("no usable hexes: every hex is missing a score or points")

        # Score vectors aligned to curves.CATEGORIES, for the fast hex-level path.
        self._score_vecs = [
            [self._scores[h].get(c, 0) for c in curves.CATEGORIES] for h in self._hexes
        ]
        self._index = {h: i for i, h in enumerate(self._hexes)}
        self._decay_rows: dict[str, list[float]] = {}
        self._pickup_cache: tuple[tuple, list[float] | None] | None = None
        self._dest_cache_key: tuple | None = None
        self._dest_cache: dict[str, list[float] | None] = {}
        self._dest_attraction: list[float] = []

    @property
    def hex_ids(self) -> tuple[str, ...]:
        return tuple(self._hexes)

    def score(self, hex_id: str, category: str) -> int:
        return self._scores.get(hex_id, {}).get(category, 0)

    def sample_pickup(self, when: datetime) -> LatLon:
        weights = [self._blend(h, "production", when) for h in self._hexes]
        return self._point_in(self._weighted_hex(weights))

    def sample_destination(self, pickup: LatLon, when: datetime) -> LatLon:
        weights = []
        for hex_id in self._hexes:
            attraction = self._blend(hex_id, "attraction", when)
            if attraction <= 0.0:
                weights.append(0.0)
                continue
            distance_m = _haversine_m(pickup, self._centroids[hex_id])
            weights.append(attraction * math.exp(-distance_m / self._decay_m))
        return self._point_in(self._weighted_hex(weights), exclude=pickup)

    def sample_trip(self, when: datetime) -> tuple[LatLon, LatLon]:
        origin = self.sample_pickup(when)
        return origin, self.sample_destination(origin, when)

    # Hex-level path: decay from the origin hex centroid, weights cached per hour.

    def sample_hex_trip(self, when: datetime) -> TripSample:
        return self._trip_from(self._pickup_hex(when), when)

    def sample_trip_from(self, hex_id: str, when: datetime) -> TripSample:
        """A trip departing `hex_id` (e.g. leaving an event venue)."""
        return self._trip_from(hex_id, when)

    def sample_trip_to(self, hex_id: str, when: datetime) -> TripSample:
        """A trip arriving at `hex_id` (e.g. heading to an event venue)."""
        origin_hex = self._pickup_hex(when)
        origin = self._point_in(origin_hex)
        return TripSample(origin, origin_hex, self._point_in(hex_id, exclude=origin), hex_id)

    def demand_intensity(self, when: datetime) -> float:
        """Total production weight across the city - the runner scales its arrival rate by this."""
        return sum(self._blend(h, "production", when) for h in self._hexes)

    def _trip_from(self, origin_hex: str, when: datetime) -> TripSample:
        origin = self._point_in(origin_hex)
        dest_hex = self._destination_hex(origin_hex, when)
        return TripSample(origin, origin_hex, self._point_in(dest_hex, exclude=origin), dest_hex)

    def _pickup_hex(self, when: datetime) -> str:
        key = _profile_key("production", when)
        if self._pickup_cache is None or self._pickup_cache[0] != key:
            self._pickup_cache = (key, _cumulative(self._blend_all(key)))
        return self._pick(self._pickup_cache[1])

    def _destination_hex(self, origin_hex: str, when: datetime) -> str:
        key = _profile_key("attraction", when)
        if key != self._dest_cache_key:
            self._dest_cache_key, self._dest_cache = key, {}
            self._dest_attraction = self._blend_all(key)
        if origin_hex not in self._dest_cache:
            decay = self._decay_row(origin_hex)
            weights = [a * d for a, d in zip(self._dest_attraction, decay)]
            self._dest_cache[origin_hex] = _cumulative(weights)
        return self._pick(self._dest_cache[origin_hex])

    def _decay_row(self, origin_hex: str) -> list[float]:
        row = self._decay_rows.get(origin_hex)
        if row is None:
            origin = self._centroids[origin_hex]
            row = [
                math.exp(-_haversine_m(origin, self._centroids[h]) / self._decay_m)
                for h in self._hexes
            ]
            self._decay_rows[origin_hex] = row
        return row

    def _blend_all(self, key: tuple[float, ...]) -> list[float]:
        return [sum(s * p for s, p in zip(vec, key)) for vec in self._score_vecs]

    def _pick(self, cum: list[float] | None) -> str:
        if cum is None:
            return self._rng.choice(self._hexes)  # degenerate hour: fall back to uniform
        return self._rng.choices(self._hexes, cum_weights=cum, k=1)[0]

    def _blend(self, hex_id: str, kind: str, when: datetime) -> float:
        return sum(
            score * curves.profile(category, kind, when)
            for category, score in self._scores[hex_id].items()
        )

    def _weighted_hex(self, weights: list[float]) -> str:
        if sum(weights) <= 0.0:
            return self._rng.choice(self._hexes)  # degenerate hour: fall back to uniform
        return self._rng.choices(self._hexes, weights=weights, k=1)[0]

    def _point_in(self, hex_id: str, exclude: LatLon | None = None) -> LatLon:
        points = self._points[hex_id]
        if exclude is not None and len(points) > 1:
            points = [p for p in points if p != exclude]
        return self._rng.choice(points)


def _profile_key(kind: str, when: datetime) -> tuple[float, ...]:
    return tuple(curves.profile(c, kind, when) for c in curves.CATEGORIES)


def _cumulative(weights: list[float]) -> list[float] | None:
    cum = list(accumulate(weights))
    return cum if cum and cum[-1] > 0.0 else None


def _haversine_m(a: LatLon, b: LatLon) -> float:
    radius_m = 6371000.0
    lat1, lon1, lat2, lon2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    d_lat, d_lon = lat2 - lat1, lon2 - lon1
    h = math.sin(d_lat / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin(d_lon / 2) ** 2
    return 2 * radius_m * math.asin(math.sqrt(h))
