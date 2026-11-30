#!/usr/bin/env python3
"""Replay held-out days of demand through the dispatch engine, with and without
ghost requests, and write the figures and tables for docs/ghost-requests.md.

Needs running dispatch_engine instances (DISPATCH_ENGINE_URL, default
http://127.0.0.1:8080; comma-separate several to replay in parallel) that
nothing else is using: each run clears its engine.
Simulated time advances through /tick's elapsed_s, so a day replays in minutes,
not hours. Ghosts come from the LightGBM zone forecasts of forecast_zones.py.
`python scripts/replay_ghosts.py [--fleets 150 200 250 300] [--plot-only]`.
"""
import argparse
import json
import os
import queue
import random
import sys
import time
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from datetime import date, datetime, timedelta
from pathlib import Path

import h3
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
import requests  # noqa: E402
from matplotlib.ticker import FormatStrFormatter, NullFormatter  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cluster_zones import ROOT, connect  # noqa: E402
from forecast_zones import TEST, evaluate, load  # noqa: E402
from plot_zones import STYLE  # noqa: E402
from app.demand.forecast import WEEK  # noqa: E402

# 127.0.0.1, not localhost: on Windows the IPv6 fallback adds ~100 ms per call.
ENGINE = os.environ.get("DISPATCH_ENGINE_URL", "http://127.0.0.1:8080")
TICK_S = 10.0
GHOST_REFRESH_S = 60.0
LOOKAHEAD_MIN = 10.0  # ghosts per zone = forecast pickups in the next this-many minutes
DRAIN_S = 3600.0  # keep ticking after the last request so trips can finish
DAYS = (date(2026, 2, 4), date(2026, 2, 7))  # held-out Wednesday and Saturday
RESULTS = ROOT / "data" / "ghost_replay.json"
SERVED_WITHIN_S = 300.0


class Engine:
    def __init__(self, url):
        self.url = url
        self.http = requests.Session()

    def call(self, method, path, **kwargs):
        # The engine closes kept-alive sockets after a while; retry on a fresh one.
        for attempt in range(3):
            try:
                resp = self.http.request(method, self.url + path, timeout=30, **kwargs)
                break
            except requests.ConnectionError:
                if attempt == 2:
                    raise
                self.http.close()
        resp.raise_for_status()
        return resp.json()

    def nearest(self, lat, lon):
        return self.call("GET", "/nearest-node", params={"lat": lat, "lon": lon})["node_id"]


# ---- inputs -------------------------------------------------------------

def load_inputs(conn, days):
    """Requests for the replay days, plus what the ghost policy may know."""
    start, n_hours, counts, events, rain_days, zones, oracle = load(conn)
    zone_result = evaluate("zones", zones, start, n_hours, counts, events, rain_days, oracle)
    forecast = {}  # (zone, hour index) -> predicted pickups that hour
    for row_idx, (zone, t) in enumerate((u, t) for u in sorted(zone_result["series"]) for t in TEST):
        forecast[(zone, t)] = float(zone_result["preds"]["LightGBM"][row_idx])

    train_end = start + timedelta(hours=TEST.start)
    with conn.cursor() as cur:
        # Where inside a zone demand lands, from training weeks only.
        cur.execute(
            "SELECT origin_hex, WEEKDAY(requested_at) * 24 + HOUR(requested_at), COUNT(*) "
            "FROM demand_requests WHERE requested_at < %s GROUP BY 1, 2", (train_end,))
        hex_share = defaultdict(lambda: defaultdict(float))  # (zone, how) -> hex -> count
        for hex_id, how, n in cur.fetchall():
            if hex_id in zones:
                hex_share[(zones[hex_id], how)][hex_id] += n
        trips = {}
        for day in days:
            cur.execute(
                "SELECT requested_at, origin_lat, origin_lon, destination_lat, destination_lon "
                "FROM demand_requests WHERE requested_at >= %s AND requested_at < %s "
                "ORDER BY requested_at",
                (day, day + timedelta(days=1)))
            trips[day] = cur.fetchall()
    return start, zones, forecast, hex_share, trips


def snap_all(engine, trips, zones):
    points = {(round(p[1], 6), round(p[2], 6)) for day in trips.values() for p in day}
    points |= {(round(p[3], 6), round(p[4], 6)) for day in trips.values() for p in day}
    centres = {h: h3.cell_to_latlng(h) for h in zones}
    t0 = time.perf_counter()
    node_of = {pt: engine.nearest(*pt) for pt in points}
    hex_node = {h: engine.nearest(*c) for h, c in centres.items()}
    print(f"snapped {len(node_of)} points and {len(hex_node)} hex centres "
          f"in {time.perf_counter() - t0:.0f}s")
    return node_of, hex_node


# ---- ghost policy ---------------------------------------------------------

def ghost_nodes(t_abs_h, how, zones_list, forecast, hex_share, hex_node):
    """Ghosts for every zone: forecast pickups over the lookahead, spread over
    the zone's hexes by their training-weeks share at this hour of the week."""
    nodes = []
    for zone in zones_list:
        expected = forecast.get((zone, t_abs_h), 0.0) * LOOKAHEAD_MIN / 60.0
        count = int(round(expected))
        shares = hex_share.get((zone, how))
        if count <= 0 or not shares:
            continue
        total = sum(shares.values())
        quotas = {h: count * s / total for h, s in shares.items()}
        alloc = {h: int(q) for h, q in quotas.items()}
        leftover = count - sum(alloc.values())
        for h in sorted(quotas, key=lambda h: quotas[h] - alloc[h], reverse=True)[:leftover]:
            alloc[h] += 1
        for h, k in alloc.items():
            nodes.extend([hex_node[h]] * k)
    return nodes


# ---- one replayed day ------------------------------------------------------

def replay(engine, day, trips, node_of, fleet, ghosts_on, start, inputs, seed=7):
    zones, forecast, hex_share, hex_node = inputs
    zones_list = sorted(set(zones.values()))
    engine.call("POST", "/clear", json={})
    rng = random.Random(seed)
    depot_nodes = sorted(set(node_of.values()))
    for v in range(fleet):
        engine.call("POST", "/vehicle", json={"vehicle_id": v, "node_id": rng.choice(depot_nodes)})

    day_start = datetime.combine(day, datetime.min.time())
    requested_at, waits = {}, {}
    pickup_drive_s = reposition_drive_s = 0.0
    repositions = 0
    next_trip, next_ghost, clock = 0, 0.0, 0.0
    end = 24 * 3600 + DRAIN_S
    wall = time.perf_counter()
    while clock < end:
        if os.environ.get("REPLAY_PROGRESS") and clock % 3600 == 0:
            print(f"    {clock / 3600:4.0f}h  pending {next_trip - len(waits):5d}  "
                  f"{time.perf_counter() - wall:6.1f}s", flush=True)
        while next_trip < len(trips) and (trips[next_trip][0] - day_start).total_seconds() <= clock:
            _, olat, olon, dlat, dlon = trips[next_trip]
            body = {"request_id": next_trip + 1,
                    "node_id": node_of[(round(olat, 6), round(olon, 6))],
                    "destination_node_id": node_of[(round(dlat, 6), round(dlon, 6))]}
            engine.call("POST", "/request", json=body)
            requested_at[next_trip + 1] = clock
            next_trip += 1
        # One rebalancing round per refresh: ghosts are set for a single tick, then cleared.
        rebalance = ghosts_on and clock >= next_ghost
        if rebalance:
            when = day_start + timedelta(seconds=clock)
            t_abs = int((when - start).total_seconds() // 3600)
            how = when.weekday() * 24 + when.hour
            nodes = ghost_nodes(t_abs, how, zones_list, forecast, hex_share, hex_node)
            engine.call("POST", "/ghosts", json={"node_ids": nodes})
            next_ghost += GHOST_REFRESH_S
        result = engine.call("POST", "/tick", json={"elapsed_s": TICK_S})
        if rebalance:
            engine.call("POST", "/ghosts", json={"node_ids": []})
        clock += TICK_S
        for a in result["assignments"]:
            pickup_drive_s += a["eta_s"]
        for p in result["pickups"]:
            waits[p["request_id"]] = clock - requested_at[p["request_id"]]
        for r in result.get("repositions", []):
            reposition_drive_s += r["eta_s"]
            repositions += 1

    wait_list = [waits.get(r) for r in sorted(requested_at)]
    served = [w for w in wait_list if w is not None]
    hours = [int(requested_at[r] // 3600) for r in sorted(requested_at)]
    by_hour = defaultdict(list)
    for h, w in zip(hours, wait_list):
        by_hour[h].append(w)
    return {
        "day": day.isoformat(), "fleet": fleet, "ghosts": ghosts_on,
        "requests": len(requested_at), "served": len(served),
        "mean_wait_s": float(np.mean(served)), "p90_wait_s": float(np.percentile(served, 90)),
        "served_within": sum(1 for w in served if w <= SERVED_WITHIN_S) / len(requested_at),
        "pickup_drive_h": pickup_drive_s / 3600, "reposition_drive_h": reposition_drive_s / 3600,
        "repositions": repositions,
        "hourly_mean_wait_s": [
            float(np.mean([w for w in by_hour[h] if w is not None]))
            if any(w is not None for w in by_hour[h]) else None
            for h in range(24)
        ],
    }


# ---- figures -----------------------------------------------------------------

def plot(results, out):
    plt.rcParams.update(STYLE)
    colors = {False: "#9aa3b2", True: "#2f6fde"}
    labels = {False: "without ghosts", True: "with ghosts"}
    days = sorted({r["day"] for r in results})

    fig, axs = plt.subplots(len(days), 2, figsize=(11, 3.8 * len(days)), squeeze=False)
    for row, day in enumerate(days):
        name = datetime.fromisoformat(day).strftime("%A %d %b")
        for on in (False, True):
            rs = sorted((r for r in results if r["day"] == day and r["ghosts"] == on),
                        key=lambda r: r["fleet"])
            fleets = [r["fleet"] for r in rs]
            axs[row, 0].plot(fleets, [r["mean_wait_s"] / 60 for r in rs], marker="o",
                             color=colors[on], label=labels[on])
            axs[row, 1].plot(fleets, [100 * r["served_within"] for r in rs], marker="o",
                             color=colors[on], label=labels[on])
        axs[row, 0].set_title(f"{name}: mean wait for pickup")
        axs[row, 0].set_ylabel("minutes")
        waits = [r["mean_wait_s"] for r in results if r["day"] == day]
        if max(waits) > 10 * min(waits):  # an overloaded fleet would flatten the rest
            axs[row, 0].set_yscale("log")
            axs[row, 0].set_ylabel("minutes (log scale)")
            axs[row, 0].yaxis.set_major_formatter(FormatStrFormatter("%g"))
            axs[row, 0].yaxis.set_minor_formatter(NullFormatter())
            axs[row, 0].set_yticks([1, 2, 3, 5, 10, 20, 50, 100])
            axs[row, 0].set_ylim(min(waits) / 60 * 0.8, max(waits) / 60 * 1.25)
        axs[row, 1].set_title(f"{name}: picked up within 5 min")
        axs[row, 1].set_ylabel("% of requests")
        for ax in axs[row]:
            ax.set_xlabel("fleet size (vehicles)")
            ax.legend()
    fig.tight_layout()
    fig.savefig(out / "ghosts-fleet.png")
    plt.close(fig)

    # Hourly wait per day, at the fleet where ghosts cut the mean wait the most (relative).
    def run_of(day, fleet, on):
        return next(x for x in results if x["day"] == day and x["fleet"] == fleet and x["ghosts"] == on)

    chosen = {}
    fig, axs = plt.subplots(1, len(days), figsize=(6 * len(days), 3.8), sharey=True, squeeze=False)
    for ax, day in zip(axs[0], days):
        fleets = sorted({r["fleet"] for r in results if r["day"] == day})
        fleet = max(fleets, key=lambda f: 1 - run_of(day, f, True)["mean_wait_s"]
                    / run_of(day, f, False)["mean_wait_s"])
        chosen[day] = fleet
        for on in (False, True):
            vals = run_of(day, fleet, on)["hourly_mean_wait_s"]
            ax.plot(range(24), [v / 60 if v is not None else np.nan for v in vals], marker="o",
                    ms=3, color=colors[on], label=labels[on])
        ax.set_xticks(range(0, 24, 3))
        ax.set_xlabel("hour of day (request time)")
        ax.set_title(f"{datetime.fromisoformat(day).strftime('%A %d %b')}, {fleet} vehicles")
        ax.legend()
    axs[0, 0].set_ylabel("mean wait (minutes)")
    fig.tight_layout()
    fig.savefig(out / "ghosts-hourly.png")
    plt.close(fig)
    return chosen


def print_tables(results):
    print("\n| Day | Fleet | Ghosts | Mean wait (min) | P90 wait (min) | Picked up ≤ 5 min "
          "| Served | Empty driving to pickups (h) | Repositioning (h) | Repositions |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    for r in sorted(results, key=lambda r: (r["day"], r["fleet"], r["ghosts"])):
        print(f"| {r['day']} | {r['fleet']} | {'yes' if r['ghosts'] else 'no'} "
              f"| {r['mean_wait_s'] / 60:.2f} | {r['p90_wait_s'] / 60:.2f} "
              f"| {100 * r['served_within']:.1f}% | {r['served']}/{r['requests']} "
              f"| {r['pickup_drive_h']:.1f} | {r['reposition_drive_h']:.1f} | {r['repositions']} |")


def main():
    parser = argparse.ArgumentParser(description="Replay demand with and without ghost requests.")
    parser.add_argument("--fleets", type=int, nargs="+", default=[150, 200, 250, 300])
    parser.add_argument("--days", nargs="+", default=[d.isoformat() for d in DAYS])
    parser.add_argument("--out", type=Path, default=ROOT / "docs" / "media")
    parser.add_argument("--plot-only", action="store_true",
                        help=f"redraw from {RESULTS.name} without replaying")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    args.out.mkdir(parents=True, exist_ok=True)

    if not args.plot_only:
        days = [date.fromisoformat(d) for d in args.days]
        # Comma-separated URLs run independent replays in parallel, one per engine.
        engines = [Engine(u.strip()) for u in ENGINE.split(",")]
        for engine in engines:
            engine.call("GET", "/health")
        conn = connect()
        try:
            start, zones, forecast, hex_share, trips = load_inputs(conn, days)
        finally:
            conn.close()
        for d in days:
            if not (start + timedelta(hours=TEST.start)).date() <= d < (start + timedelta(hours=TEST.stop)).date():
                raise SystemExit(f"{d} is not a held-out day")
        node_of, hex_node = snap_all(engines[0], trips, zones)
        jobs = [(day, fleet, on) for day in days for fleet in args.fleets for on in (False, True)]
        free = queue.Queue()
        for engine in engines:
            free.put(engine)

        def run(job):
            day, fleet, on = job
            engine = free.get()
            try:
                t0 = time.perf_counter()
                r = replay(engine, day, trips[day], node_of, fleet, on, start,
                           (zones, forecast, hex_share, hex_node))
            finally:
                free.put(engine)
            print(f"{day} fleet {fleet:>3} ghosts {'on ' if on else 'off'}: "
                  f"mean wait {r['mean_wait_s'] / 60:5.2f} min, "
                  f"≤5 min {100 * r['served_within']:5.1f}%, "
                  f"{r['repositions']} repositions ({time.perf_counter() - t0:.0f}s)", flush=True)
            return r

        with ThreadPoolExecutor(max_workers=len(engines)) as pool:
            results = list(pool.map(run, jobs))
        RESULTS.parent.mkdir(parents=True, exist_ok=True)
        RESULTS.write_text(json.dumps(results, indent=1), encoding="utf-8")
    results = json.loads(RESULTS.read_text(encoding="utf-8"))
    fleet = plot(results, args.out)
    print_tables(results)
    print(f"\nHourly figure fleets: {fleet}. Figures written to {args.out}")


if __name__ == "__main__":
    main()
