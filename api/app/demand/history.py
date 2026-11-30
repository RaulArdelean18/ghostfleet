"""Synthetic request history: weeks of city demand, generated hour by hour.

Arrivals within an hour are a Poisson process whose rate follows the model's
demand intensity, scaled so a plain day has `trips_per_day` requests, then
perturbed by day-to-day noise, rainy days and one-off venue events. Curves are
hourly step functions, so an hourly piecewise-constant rate loses nothing.
Pure and network-free; scripts/simulate_demand.py writes it to MySQL.
"""
import random
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta
from typing import Iterator, Literal

from .model import DemandModel, TripSample

# Reference week for normalising the daily rate.
_REFERENCE_MONDAY = datetime(2026, 1, 5)


@dataclass(frozen=True)
class HistoryConfig:
    trips_per_day: float = 15000.0  # base rate, before noise/rain/events
    day_noise_sigma: float = 0.08  # lognormal sigma of the per-day multiplier
    rain_probability: float = 0.2
    rain_boost: tuple[float, float] = (1.15, 1.4)
    event_probability: float = 0.15  # per day
    event_share: tuple[float, float] = (0.01, 0.03)  # attendees / trips_per_day
    event_start_hours: tuple[int, int] = (18, 21)
    event_duration_h: int = 3


@dataclass(frozen=True)
class SimRequest:
    requested_at: datetime
    trip: TripSample
    source: Literal["organic", "event"]


@dataclass(frozen=True)
class SimEvent:
    hex_id: str
    starts_at: datetime
    ends_at: datetime
    attendees: int  # extra trips each way


@dataclass(frozen=True)
class SimDay:
    day: date
    demand_factor: float
    rain: bool
    events: list[SimEvent]
    requests: list[SimRequest]  # sorted; late-event departures may spill past midnight


class HistoryGenerator:
    def __init__(
        self,
        model: DemandModel,
        config: HistoryConfig = HistoryConfig(),
        rng: random.Random | None = None,
    ):
        if config.trips_per_day <= 0:
            raise ValueError("trips_per_day must be positive")
        self._model = model
        self._config = config
        self._rng = rng or random.Random()
        week = sum(
            model.demand_intensity(_REFERENCE_MONDAY + timedelta(hours=h)) for h in range(168)
        )
        if week <= 0:
            raise ValueError("model has zero demand intensity all week")
        self._mean_daily_intensity = week / 7

    def days(self, start: date, n_days: int) -> Iterator[SimDay]:
        for offset in range(n_days):
            yield self.day(start + timedelta(days=offset))

    def day(self, day: date) -> SimDay:
        cfg, rng = self._config, self._rng
        rain = rng.random() < cfg.rain_probability
        factor = rng.lognormvariate(0.0, cfg.day_noise_sigma)
        if rain:
            factor *= rng.uniform(*cfg.rain_boost)

        midnight = datetime.combine(day, time())
        scale = cfg.trips_per_day * factor / self._mean_daily_intensity
        requests = []
        for hour in range(24):
            hour_start = midnight + timedelta(hours=hour)
            rate = scale * self._model.demand_intensity(hour_start)
            for at in self._arrivals(hour_start, rate):
                requests.append(SimRequest(at, self._model.sample_hex_trip(at), "organic"))

        events = []
        if rng.random() < cfg.event_probability:
            event = self._event(midnight)
            events.append(event)
            requests.extend(self._event_requests(event))

        requests.sort(key=lambda r: r.requested_at)
        return SimDay(day, factor, rain, events, requests)

    def _arrivals(self, hour_start: datetime, rate_per_hour: float) -> list[datetime]:
        if rate_per_hour <= 0.0:
            return []
        arrivals = []
        t = self._rng.expovariate(rate_per_hour)
        while t < 1.0:
            arrivals.append(hour_start + timedelta(hours=t))
            t += self._rng.expovariate(rate_per_hour)
        return arrivals

    def _event(self, midnight: datetime) -> SimEvent:
        cfg, rng, model = self._config, self._rng, self._model
        venues = [h for h in model.hex_ids if model.score(h, "entertainment") > 0]
        if venues:
            hex_id = rng.choices(venues, [model.score(h, "entertainment") for h in venues])[0]
        else:
            hex_id = rng.choice(model.hex_ids)
        starts_at = midnight + timedelta(hours=rng.randint(*cfg.event_start_hours))
        attendees = max(1, round(cfg.trips_per_day * rng.uniform(*cfg.event_share)))
        return SimEvent(
            hex_id, starts_at, starts_at + timedelta(hours=cfg.event_duration_h), attendees
        )

    def _event_requests(self, event: SimEvent) -> list[SimRequest]:
        # Arrivals in the hour before the start, departures in the hour after the end.
        out = []
        for _ in range(event.attendees):
            at = event.starts_at - timedelta(seconds=self._rng.uniform(0, 3600))
            out.append(SimRequest(at, self._model.sample_trip_to(event.hex_id, at), "event"))
        for _ in range(event.attendees):
            at = event.ends_at + timedelta(seconds=self._rng.uniform(0, 3600))
            out.append(SimRequest(at, self._model.sample_trip_from(event.hex_id, at), "event"))
        return out
