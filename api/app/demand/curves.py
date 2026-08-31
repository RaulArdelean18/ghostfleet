"""Hourly demand-profile curves per POI category - the tuning surface.

Each category has a `production` curve (trips departing from it) and an
`attraction` curve (trips arriving at it), as 24 hour->relative-weight values,
in weekday and weekend variants. Values are relative, not probabilities. The
demand model blends these by each hex's per-category POI score.
"""
from datetime import datetime

CATEGORIES = (
    "residential",
    "office",
    "entertainment",
    "school",
    "campus",
    "shopping",
    "transport_hub",
)

HOURS = 24


def _curve(base: float, peaks: dict[int, float]) -> list[float]:
    """24 hourly weights: `base` everywhere, overridden at the given hours."""
    hours = [float(base)] * HOURS
    for hour, weight in peaks.items():
        hours[hour] = float(weight)
    return hours


# Trips DEPARTING from each category's locations.
_PRODUCTION = {
    "weekday": {
        "residential": _curve(0.05, {
            5: 0.20, 6: 0.50, 7: 1.00, 8: 0.95, 9: 0.55, 10: 0.35, 11: 0.30,
            12: 0.30, 13: 0.30, 14: 0.30, 15: 0.35, 16: 0.45, 17: 0.60, 18: 0.65,
            19: 0.55, 20: 0.45, 21: 0.30, 22: 0.20, 23: 0.12,
        }),
        "office": _curve(0.02, {
            8: 0.10, 9: 0.10, 10: 0.10, 11: 0.12, 12: 0.30, 13: 0.30, 14: 0.15,
            15: 0.25, 16: 0.60, 17: 1.00, 18: 0.90, 19: 0.40, 20: 0.15,
        }),
        "entertainment": _curve(0.05, {
            11: 0.15, 12: 0.30, 13: 0.35, 14: 0.25, 15: 0.20, 16: 0.25, 17: 0.35,
            18: 0.50, 19: 0.70, 20: 0.85, 21: 1.00, 22: 0.90, 23: 0.70, 0: 0.40, 1: 0.20,
        }),
        "school": _curve(0.03, {
            7: 0.15, 8: 0.20, 12: 0.50, 13: 0.70, 14: 0.80, 15: 1.00, 16: 0.70,
            17: 0.35, 18: 0.20,
        }),
        "campus": _curve(0.05, {
            8: 0.15, 9: 0.20, 10: 0.30, 11: 0.35, 12: 0.60, 13: 0.70, 14: 0.65,
            15: 0.60, 16: 0.75, 17: 0.90, 18: 1.00, 19: 0.70, 20: 0.50, 21: 0.35, 22: 0.20,
        }),
        "shopping": _curve(0.05, {
            10: 0.30, 11: 0.45, 12: 0.60, 13: 0.65, 14: 0.60, 15: 0.60, 16: 0.70,
            17: 0.85, 18: 1.00, 19: 0.90, 20: 0.70, 21: 0.35,
        }),
        "transport_hub": _curve(0.15, {
            0: 0.08, 1: 0.05, 2: 0.05, 3: 0.05, 4: 0.08, 6: 0.40, 7: 0.60, 8: 0.60,
            9: 0.55, 16: 0.65, 17: 0.70, 18: 0.70, 19: 0.65, 20: 0.55, 21: 0.45, 22: 0.35,
        }),
    },
    "weekend": {
        "residential": _curve(0.05, {
            8: 0.20, 9: 0.40, 10: 0.60, 11: 0.70, 12: 0.70, 13: 0.60, 14: 0.55,
            15: 0.55, 16: 0.55, 17: 0.55, 18: 0.55, 19: 0.50, 20: 0.45, 21: 0.35,
            22: 0.30, 23: 0.20,
        }),
        "office": _curve(0.03, {}),
        "entertainment": _curve(0.05, {
            12: 0.35, 13: 0.40, 14: 0.35, 15: 0.30, 16: 0.35, 17: 0.45, 18: 0.60,
            19: 0.80, 20: 1.00, 21: 1.10, 22: 1.10, 23: 1.00, 0: 0.80, 1: 0.60, 2: 0.35, 3: 0.15,
        }),
        "school": _curve(0.02, {}),
        "campus": _curve(0.04, {
            10: 0.15, 11: 0.20, 12: 0.25, 13: 0.30, 14: 0.30, 15: 0.30, 16: 0.30,
            17: 0.30, 18: 0.30, 19: 0.25, 20: 0.20,
        }),
        "shopping": _curve(0.05, {
            10: 0.50, 11: 0.70, 12: 0.90, 13: 1.00, 14: 1.00, 15: 0.95, 16: 0.90,
            17: 0.85, 18: 0.80, 19: 0.65, 20: 0.40,
        }),
        "transport_hub": _curve(0.14, {
            0: 0.08, 1: 0.05, 2: 0.05, 3: 0.05, 4: 0.08, 7: 0.45, 8: 0.50, 9: 0.50,
            16: 0.55, 17: 0.60, 18: 0.60, 19: 0.55, 20: 0.45, 21: 0.40, 22: 0.30,
        }),
    },
}

# Trips ARRIVING at each category's locations - roughly the time-mirror.
_ATTRACTION = {
    "weekday": {
        "residential": _curve(0.06, {
            11: 0.30, 12: 0.40, 13: 0.45, 14: 0.40, 15: 0.50, 16: 0.70, 17: 1.00,
            18: 1.00, 19: 0.85, 20: 0.65, 21: 0.50, 22: 0.40, 23: 0.30, 0: 0.20, 1: 0.12,
        }),
        "office": _curve(0.03, {
            6: 0.15, 7: 0.70, 8: 1.00, 9: 0.70, 10: 0.30, 11: 0.20, 12: 0.15,
            13: 0.25, 14: 0.20, 15: 0.12, 16: 0.08,
        }),
        "entertainment": _curve(0.05, {
            11: 0.30, 12: 0.70, 13: 0.80, 14: 0.50, 15: 0.30, 16: 0.30, 17: 0.45,
            18: 0.70, 19: 0.90, 20: 1.00, 21: 0.95, 22: 0.70, 23: 0.45, 0: 0.20,
        }),
        "school": _curve(0.03, {
            6: 0.20, 7: 1.00, 8: 0.80, 9: 0.15, 11: 0.20, 12: 0.50, 13: 0.55, 14: 0.15,
        }),
        "campus": _curve(0.05, {
            7: 0.20, 8: 0.70, 9: 0.90, 10: 1.00, 11: 0.85, 12: 0.70, 13: 0.60,
            14: 0.55, 15: 0.45, 16: 0.40, 17: 0.35, 18: 0.30, 19: 0.25,
        }),
        "shopping": _curve(0.04, {
            9: 0.20, 10: 0.40, 11: 0.55, 12: 0.70, 13: 0.70, 14: 0.65, 15: 0.70,
            16: 0.80, 17: 0.90, 18: 1.00, 19: 0.80, 20: 0.50, 21: 0.25,
        }),
        "transport_hub": _curve(0.15, {
            5: 0.40, 6: 0.60, 7: 0.60, 8: 0.55, 15: 0.60, 16: 0.65, 17: 0.65,
            18: 0.60, 19: 0.55, 20: 0.50, 21: 0.40, 0: 0.08, 1: 0.05, 2: 0.05, 3: 0.05,
        }),
    },
    "weekend": {
        "residential": _curve(0.06, {
            10: 0.40, 11: 0.50, 12: 0.60, 13: 0.60, 14: 0.55, 15: 0.55, 16: 0.60,
            17: 0.65, 18: 0.70, 19: 0.70, 20: 0.65, 21: 0.55, 22: 0.45, 23: 0.35, 0: 0.25, 1: 0.18,
        }),
        "office": _curve(0.03, {}),
        "entertainment": _curve(0.05, {
            11: 0.35, 12: 0.70, 13: 0.85, 14: 0.70, 15: 0.50, 16: 0.45, 17: 0.55,
            18: 0.80, 19: 1.00, 20: 1.10, 21: 1.10, 22: 1.00, 23: 0.80, 0: 0.55, 1: 0.30, 2: 0.15,
        }),
        "school": _curve(0.02, {}),
        "campus": _curve(0.04, {
            9: 0.20, 10: 0.30, 11: 0.35, 12: 0.35, 13: 0.30, 14: 0.30, 15: 0.30,
            16: 0.28, 17: 0.25, 18: 0.22,
        }),
        "shopping": _curve(0.04, {
            9: 0.30, 10: 0.60, 11: 0.85, 12: 1.00, 13: 1.05, 14: 1.00, 15: 0.95,
            16: 0.85, 17: 0.75, 18: 0.60, 19: 0.40,
        }),
        "transport_hub": _curve(0.14, {
            5: 0.40, 6: 0.55, 7: 0.55, 8: 0.50, 15: 0.55, 16: 0.60, 17: 0.60,
            18: 0.55, 19: 0.50, 20: 0.45, 21: 0.35, 0: 0.08, 1: 0.05, 2: 0.05, 3: 0.05,
        }),
    },
}


def _use_weekend(category: str, dt: datetime) -> bool:
    weekday = dt.weekday()  # Mon=0 .. Sun=6
    if weekday >= 5:
        return True
    # Friday night already belongs to the weekend for nightlife.
    return category == "entertainment" and weekday == 4 and dt.hour >= 18


def profile(category: str, kind: str, dt: datetime) -> float:
    """Relative demand weight for `category` at `dt`. `kind` is 'production' or 'attraction'."""
    table = {"production": _PRODUCTION, "attraction": _ATTRACTION}[kind]
    variant = "weekend" if _use_weekend(category, dt) else "weekday"
    return table[variant][category][dt.hour]
