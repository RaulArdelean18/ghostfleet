"""Synthetic ride-request demand model.

Given a timestamp, samples a realistic pickup (proportional to POI density,
shaped by the hourly per-category curves in `curves.py`) and a realistic
destination (gravity: attraction curve x distance decay). Pure and
network-free - it returns coordinates; snapping to a road node and feeding the
engine is the caller's job (a later simulation-runner slice).
"""
import math
import random
from datetime import datetime

from . import curves

LatLon = tuple[float, float]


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

    def demand_intensity(self, when: datetime) -> float:
        """Total production weight across the city - the runner scales its arrival rate by this."""
        return sum(self._blend(h, "production", when) for h in self._hexes)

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


def _haversine_m(a: LatLon, b: LatLon) -> float:
    radius_m = 6371000.0
    lat1, lon1, lat2, lon2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    d_lat, d_lon = lat2 - lat1, lon2 - lon1
    h = math.sin(d_lat / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin(d_lon / 2) ** 2
    return 2 * radius_m * math.asin(math.sqrt(h))
