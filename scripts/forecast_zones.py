#!/usr/bin/env python3
"""Evaluate next-hour pickup forecasts per spatial unit and write the figures
and tables for docs/demand-forecast.md.

Units: the Ward demand zones (hex_zones) against fixed H3 res-7 and res-8
cells. Methods: two seasonal baselines and a LightGBM model. Week 1 only
feeds lags, weeks 2-4 train, weeks 5-6 are held out.
`python scripts/forecast_zones.py [--out docs/media]`.
"""
import argparse
import sys
from collections import defaultdict
from datetime import datetime, timedelta
from pathlib import Path

import h3
import lightgbm as lgb
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cluster_zones import ROOT, connect  # noqa: E402
from plot_zones import STYLE  # noqa: E402
from app.demand import curves  # noqa: E402
from app.demand.forecast import (  # noqa: E402
    CATEGORICAL, FEATURES, WEEK, build_rows, event_hours_by_unit, hourly_series, wape,
)
from app.demand.history import HistoryConfig  # noqa: E402

ORACLE = "Oracle (true expected rate)"
REFERENCE_MONDAY = datetime(2026, 1, 5)

TRAIN = range(WEEK, 4 * WEEK)  # weeks 2-4; week 1 only feeds the lags
VALID = range(3 * WEEK, 4 * WEEK)  # last training week, for early stopping
TEST = range(4 * WEEK, 6 * WEEK)  # weeks 5-6, never seen in training

LGB_PARAMS = {
    "objective": "poisson",  # hourly counts
    "learning_rate": 0.05,
    "num_leaves": 31,
    "min_data_in_leaf": 20,
    "feature_fraction": 0.9,
    "lambda_l2": 1.0,
    "seed": 42,
    "deterministic": True,
    "force_row_wise": True,
    "verbose": -1,
}
METHODS = ("Same hour last week", "Historical hour-of-week mean", "LightGBM")
COLORS = {"Same hour last week": "#9aa3b2", "Historical hour-of-week mean": "#5b6b86",
          "LightGBM": "#2f6fde"}


def oracle_counts(start, n_hours, factors, hex_scores, events, trips_per_day):
    """Expected pickups per (hex, hour) under the simulator's own parameters.

    The gap between this and the observed counts is pure Poisson noise, so its
    error is the floor no forecaster can beat. Only computable on synthetic data.
    """
    hexes = sorted(hex_scores)
    cache = {}

    def blends(when):
        key = tuple(curves.profile(c, "production", when) for c in curves.CATEGORIES)
        if key not in cache:
            weights = dict(zip(curves.CATEGORIES, key))
            cache[key] = [sum(s * weights[c] for c, s in hex_scores[h].items()) for h in hexes]
        return cache[key]

    mean_daily = sum(sum(blends(REFERENCE_MONDAY + timedelta(hours=k))) for k in range(WEEK)) / 7
    expected = defaultdict(float)
    for t in range(n_hours):
        when = start + timedelta(hours=t)
        scale = trips_per_day * factors[when.date()] / mean_daily
        for h, b in zip(hexes, blends(when)):
            if b:
                expected[(h, t)] += scale * b
    for venue, starts_at, ends_at, attendees in events:
        arrive = int((starts_at - start).total_seconds() // 3600) - 1
        b = blends(start + timedelta(hours=arrive))
        total = sum(b)
        for h, v in zip(hexes, b):
            expected[(h, arrive)] += attendees * v / total
        expected[(venue, int((ends_at - start).total_seconds() // 3600))] += attendees
    return [(h, t, v) for (h, t), v in expected.items()]


def load(conn):
    with conn.cursor() as cur:
        cur.execute("SELECT day, rain, demand_factor FROM demand_days ORDER BY day")
        days = cur.fetchall()
        start = datetime.combine(days[0][0], datetime.min.time())
        n_hours = len(days) * 24
        if n_hours < TEST.stop:
            raise SystemExit(f"need {TEST.stop // 24} simulated days, found {len(days)}")
        cur.execute(
            "SELECT origin_hex, TIMESTAMPDIFF(HOUR, %s, requested_at), COUNT(*) "
            "FROM demand_requests GROUP BY 1, 2", (start,))
        counts = cur.fetchall()
        cur.execute("SELECT hex_id, starts_at, ends_at, attendees FROM demand_events")
        events = cur.fetchall()
        cur.execute("SELECT hex_id, zone_id FROM hex_zones")
        zones = {h: f"zone {z:02d}" for h, z in cur.fetchall()}
        cur.execute("SELECT hex_id, category, score FROM poi_hex_scores WHERE score > 0")
        hex_scores = defaultdict(dict)
        for h, c, s in cur.fetchall():
            hex_scores[h][c] = s
    if not zones:
        raise SystemExit("hex_zones is empty - run scripts/cluster_zones.py first")
    rain_days = {d for d, r, _ in days if r}
    factors = {d: f for d, _, f in days}
    oracle = oracle_counts(start, n_hours, factors, hex_scores, events,
                           HistoryConfig().trips_per_day)
    return start, n_hours, counts, events, rain_days, zones, oracle


def to_matrix(rows, unit_codes):
    x = np.full((len(rows), len(FEATURES)), np.nan)
    for i, r in enumerate(rows):
        for j, f in enumerate(FEATURES):
            v = unit_codes[r[f]] if f == "unit" else r[f]
            if v is not None:
                x[i, j] = v
    return x


def fit_lightgbm(series, start, rain_days, event_hours):
    units = sorted(series)
    codes = {u: i for i, u in enumerate(units)}
    cat = [FEATURES.index(c) for c in CATEGORICAL]

    def data(hours):
        rows, y = build_rows(series, hours, start, rain_days, event_hours)
        return to_matrix(rows, codes), np.array(y)

    fit_x, fit_y = data(range(TRAIN.start, VALID.start))
    val_x, val_y = data(VALID)
    probe = lgb.train(
        LGB_PARAMS, lgb.Dataset(fit_x, fit_y, categorical_feature=cat), num_boost_round=2000,
        valid_sets=[lgb.Dataset(val_x, val_y, categorical_feature=cat)],
        callbacks=[lgb.early_stopping(50, verbose=False)],
    )
    train_x, train_y = data(TRAIN)
    model = lgb.train(LGB_PARAMS, lgb.Dataset(train_x, train_y, categorical_feature=cat),
                      num_boost_round=probe.best_iteration)
    test_x, _ = data(TEST)
    return model, model.predict(test_x)


def evaluate(name, unit_of, start, n_hours, counts, events, rain_days, oracle):
    series = hourly_series(counts, unit_of, n_hours)
    event_hours = event_hours_by_unit([e[:3] for e in events], unit_of, start)
    rows, actual = build_rows(series, TEST, start, rain_days, event_hours)
    model, lgb_pred = fit_lightgbm(series, start, rain_days, event_hours)
    expected = hourly_series(oracle, unit_of, n_hours)
    preds = {
        "Same hour last week": [r["lag168"] for r in rows],
        "Historical hour-of-week mean": [r["hist_mean"] for r in rows],
        "LightGBM": list(lgb_pred),
        ORACLE: [expected[u][t] for u in sorted(series) for t in TEST],
    }
    rain = [r["rain"] == 1 for r in rows]
    event = [r["event"] == 1 for r in rows]
    result = {"name": name, "units": len(series), "rows": rows, "actual": actual,
              "preds": preds, "model": model, "series": series, "metrics": {}}
    for method, p in preds.items():
        a, q = np.array(actual), np.array(p)
        result["metrics"][method] = {
            "wape": wape(actual, p),
            "mae": float(np.abs(a - q).mean()),
            "rmse": float(np.sqrt(((a - q) ** 2).mean())),
            "wape_rain": wape(list(a[rain]), list(q[rain])),
            "wape_dry": wape(list(a[~np.array(rain)]), list(q[~np.array(rain)])),
            "wape_event": wape(list(a[event]), list(q[event])) if any(event) else float("nan"),
        }
    result["mean_per_unit_hour"] = float(np.mean(actual))
    return result


def main():
    parser = argparse.ArgumentParser(description="Evaluate per-unit demand forecasts.")
    parser.add_argument("--out", type=Path, default=ROOT / "docs" / "media")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    sys.stdout.reconfigure(encoding="utf-8")
    plt.rcParams.update(STYLE)

    conn = connect()
    try:
        start, n_hours, counts, events, rain_days, zones, oracle = load(conn)
    finally:
        conn.close()
    hexes = sorted(zones)
    schemes = [
        (f"Ward zones ({len(set(zones.values()))})", zones),
        ("H3 res-7 cells", {h: h3.cell_to_parent(h, 7) for h in hexes}),
        ("H3 res-8 cells", {h: h3.cell_to_parent(h, 8) for h in hexes}),
    ]
    results = []
    for name, unit_of in schemes:
        r = evaluate(name, unit_of, start, n_hours, counts, events, rain_days, oracle)
        r["name"] = f"{name}" if "Ward" in name else f"{name} ({r['units']})"
        results.append(r)
        print(f"{r['name']}: {r['model'].num_trees()} trees")

    # Fig. 1 - WAPE per unit scheme and method.
    fig, ax = plt.subplots(figsize=(9, 4.2))
    width = 0.26
    xs = np.arange(len(results))
    for k, method in enumerate(METHODS):
        vals = [100 * r["metrics"][method]["wape"] for r in results]
        bars = ax.bar(xs + (k - 1) * width, vals, width, label=method, color=COLORS[method])
        ax.bar_label(bars, fmt="%.1f", fontsize=8, padding=2)
    for x, r in zip(xs, results):
        floor = 100 * r["metrics"][ORACLE]["wape"]
        ax.hlines(floor, x - 1.6 * width, x + 1.6 * width, colors="#222222", linestyles=":", lw=1.4,
                  label="noise floor (oracle)" if x == 0 else None)
    ax.set_xticks(xs, [r["name"] for r in results])
    ax.set_ylabel("WAPE on held-out weeks (%)")
    ax.set_title("Next-hour pickup forecast error (lower is better)")
    ax.legend(loc="upper left")
    ax.set_ylim(0, max(100 * r["metrics"][m]["wape"] for r in results for m in METHODS) * 1.2)
    fig.savefig(args.out / "forecast-wape.png")
    plt.close(fig)

    # Fig. 2 - one held-out week for three zones: actual vs forecasts.
    zres = results[0]
    by_unit = defaultdict(list)
    for i, row in enumerate(zres["rows"]):
        by_unit[row["unit"]].append(i)
    week = range(WEEK)  # first held-out week
    picks = ["zone 00", "zone 03", "zone 11"]
    fig, axs = plt.subplots(len(picks), 1, figsize=(12, 7.5), sharex=True)
    for ax, unit in zip(axs, picks):
        idx = [by_unit[unit][t] for t in week]
        ax.plot(week, [zres["actual"][i] for i in idx], color="#222222", lw=1.3, label="actual")
        ax.plot(week, [zres["preds"]["Same hour last week"][i] for i in idx],
                color=COLORS["Same hour last week"], lw=1, ls="--", label="same hour last week")
        ax.plot(week, [zres["preds"]["LightGBM"][i] for i in idx],
                color=COLORS["LightGBM"], lw=1.2, label="LightGBM")
        ax.set_title(unit.capitalize(), loc="left", fontsize=10)
        ax.set_ylabel("pickups / hour")
    axs[0].legend(loc="upper right", ncol=3)
    days = [(start + timedelta(hours=TEST.start + d * 24)).strftime("%a %d %b") for d in range(7)]
    axs[-1].set_xticks(np.arange(0, WEEK, 24), days)
    fig.tight_layout()
    fig.savefig(args.out / "forecast-week.png")
    plt.close(fig)

    # Fig. 3 - what the zone model relies on.
    model = zres["model"]
    gain = model.feature_importance("gain")
    order = np.argsort(gain)
    fig, ax = plt.subplots(figsize=(7, 4.6))
    ax.barh([FEATURES[i] for i in order], 100 * gain[order] / gain.sum(), color=COLORS["LightGBM"])
    ax.set_xlabel("share of total split gain (%)")
    ax.set_title("LightGBM feature importance (Ward zones)")
    fig.savefig(args.out / "forecast-importance.png")
    plt.close(fig)

    # Tables for the write-up.
    print("\n| Units | Mean pickups / unit-hour | Method | WAPE | MAE | RMSE | WAPE rainy days | WAPE dry days | WAPE event hours |")
    print("|---|---|---|---|---|---|---|---|---|")
    for r in results:
        for m in (*METHODS, ORACLE):
            s = r["metrics"][m]
            print(f"| {r['name']} | {r['mean_per_unit_hour']:.1f} | {m} | {100 * s['wape']:.1f}% "
                  f"| {s['mae']:.2f} | {s['rmse']:.2f} | {100 * s['wape_rain']:.1f}% "
                  f"| {100 * s['wape_dry']:.1f}% | {100 * s['wape_event']:.1f}% |")
    print("\nFeature gain share (zones):",
          {FEATURES[i]: round(100 * gain[i] / gain.sum(), 1) for i in order[::-1]})
    print(f"Rainy days in test: {sum(1 for d in rain_days if start + timedelta(hours=TEST.start) <= datetime.combine(d, datetime.min.time()) < start + timedelta(hours=TEST.stop))}")
    print(f"\nFigures written to {args.out}")


if __name__ == "__main__":
    main()
