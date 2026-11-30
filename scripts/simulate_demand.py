#!/usr/bin/env python3
"""Generate weeks of synthetic ride requests from the POI demand model and store
them in MySQL (db/schema.sql demand_* tables) - the demand-prediction training set.

Offline: never touches the dispatch engine. Needs poi_* tables filled by
fetch_pois.py. `pip install -r scripts/requirements.txt`, then
`python scripts/simulate_demand.py [--days 42] [--seed 42] [--dry-run]`.
Reruns replace the previous history. Reuses the API's MYSQL_* env vars.
"""
import argparse
import os
import random
import sys
import time
from collections import defaultdict
from datetime import date
from pathlib import Path

import pymysql

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "api"))
from app.demand import DemandModel, HistoryConfig, HistoryGenerator  # noqa: E402

DEFAULT_START = date(2026, 1, 5)  # a Monday, so weeks line up
INSERT_BATCH = 5000


def connect():
    return pymysql.connect(
        host=os.environ.get("MYSQL_HOST", "127.0.0.1"),
        port=int(os.environ.get("MYSQL_PORT", "3306")),
        user=os.environ.get("MYSQL_USER", "root"),
        password=os.environ.get("MYSQL_PASSWORD", ""),
        database=os.environ.get("MYSQL_DB", "ghostfleet"),
        charset="utf8mb4",
    )


def load_city(conn):
    """-> (hex_scores, hex_points) in the shape DemandModel expects."""
    hex_scores = defaultdict(dict)
    hex_points = defaultdict(list)
    with conn.cursor() as cur:
        cur.execute("SELECT hex_id, category, score FROM poi_hex_scores WHERE score > 0")
        for hex_id, category, score in cur.fetchall():
            hex_scores[hex_id][category] = score
        cur.execute("SELECT hex_id, lat, lon FROM poi_locations WHERE hex_id IS NOT NULL")
        for hex_id, lat, lon in cur.fetchall():
            hex_points[hex_id].append((lat, lon))
    if not hex_scores:
        raise SystemExit("poi_hex_scores is empty - run scripts/fetch_pois.py first")
    return dict(hex_scores), dict(hex_points)


def reset_tables(conn):
    with conn.cursor() as cur:
        for table in ("demand_requests", "demand_days", "demand_events"):
            cur.execute(f"TRUNCATE TABLE {table}")


def write_day(conn, sim_day):
    rows = [
        (
            r.requested_at, r.trip.origin[0], r.trip.origin[1], r.trip.origin_hex,
            r.trip.destination[0], r.trip.destination[1], r.trip.destination_hex, r.source,
        )
        for r in sim_day.requests
    ]
    with conn.cursor() as cur:
        cur.execute(
            "INSERT INTO demand_days (day, demand_factor, rain) VALUES (%s, %s, %s)",
            (sim_day.day, sim_day.demand_factor, sim_day.rain),
        )
        cur.executemany(
            "INSERT INTO demand_events (hex_id, starts_at, ends_at, attendees) "
            "VALUES (%s, %s, %s, %s)",
            [(e.hex_id, e.starts_at, e.ends_at, e.attendees) for e in sim_day.events],
        )
        for i in range(0, len(rows), INSERT_BATCH):
            cur.executemany(
                "INSERT INTO demand_requests "
                "(requested_at, origin_lat, origin_lon, origin_hex, "
                " destination_lat, destination_lon, destination_hex, source) "
                "VALUES (%s, %s, %s, %s, %s, %s, %s, %s)",
                rows[i:i + INSERT_BATCH],
            )
    conn.commit()


def main():
    parser = argparse.ArgumentParser(description="Simulate a synthetic ride-request history.")
    parser.add_argument("--start", type=date.fromisoformat, default=DEFAULT_START,
                        help=f"first simulated day, YYYY-MM-DD (default {DEFAULT_START})")
    parser.add_argument("--days", type=int, default=42, help="number of days (default 42)")
    parser.add_argument("--trips-per-day", type=float, default=HistoryConfig.trips_per_day,
                        help="base daily request volume, before noise/rain/events")
    parser.add_argument("--seed", type=int, default=42, help="RNG seed; same seed, same history")
    parser.add_argument("--decay-m", type=float, default=2500.0,
                        help="gravity distance-decay scale for destinations")
    parser.add_argument("--dry-run", action="store_true",
                        help="generate and summarize, but don't write to MySQL")
    args = parser.parse_args()

    conn = connect()
    try:
        hex_scores, hex_points = load_city(conn)
        rng = random.Random(args.seed)
        model = DemandModel(hex_scores, hex_points, rng=rng, decay_m=args.decay_m)
        generator = HistoryGenerator(
            model, HistoryConfig(trips_per_day=args.trips_per_day), rng=rng
        )
        print(f"City: {len(model.hex_ids)} usable hexes; simulating {args.days} days "
              f"from {args.start} (seed {args.seed})")

        if not args.dry_run:
            reset_tables(conn)

        total, t0 = 0, time.perf_counter()
        for sim_day in generator.days(args.start, args.days):
            if not args.dry_run:
                write_day(conn, sim_day)
            total += len(sim_day.requests)
            notes = ["rain"] if sim_day.rain else []
            notes += [f"event {e.hex_id} {e.starts_at:%H}h x{e.attendees}" for e in sim_day.events]
            print(f"  {sim_day.day} {sim_day.day:%a}  {len(sim_day.requests):>7} requests  "
                  f"x{sim_day.demand_factor:.2f}  {', '.join(notes)}")
    finally:
        conn.close()

    elapsed = time.perf_counter() - t0
    verb = "Generated" if args.dry_run else "Wrote"
    print(f"{verb} {total} requests in {elapsed:.1f}s" + (" (dry run)" if args.dry_run else ""))


if __name__ == "__main__":
    main()
