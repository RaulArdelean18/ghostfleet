#!/usr/bin/env python3
"""Condense demand_requests into one average week per hex and store it in
hex_week_profiles (db/schema.sql) - the input for clustering hexes into zones.

Run after simulate_demand.py. `python scripts/build_hex_profiles.py [--dry-run]`.
Reruns replace the table. Reuses the API's MYSQL_* env vars.
"""
import argparse
import os
import sys
from datetime import timedelta
from pathlib import Path

import pymysql

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "api"))
from app.demand.profiles import HOURS_PER_WEEK, build_profiles  # noqa: E402

# MySQL WEEKDAY() is 0 = Monday, same as Python's date.weekday().
_COUNT_SQL = """
    SELECT {hex_col}, WEEKDAY(requested_at) * 24 + HOUR(requested_at), COUNT(*)
    FROM demand_requests
    WHERE requested_at >= %s AND requested_at < %s
    GROUP BY 1, 2
"""


def connect():
    return pymysql.connect(
        host=os.environ.get("MYSQL_HOST", "127.0.0.1"),
        port=int(os.environ.get("MYSQL_PORT", "3306")),
        user=os.environ.get("MYSQL_USER", "root"),
        password=os.environ.get("MYSQL_PASSWORD", ""),
        database=os.environ.get("MYSQL_DB", "ghostfleet"),
        charset="utf8mb4",
    )


def load(conn):
    """-> (pickup counts, dropoff counts, simulated days)."""
    with conn.cursor() as cur:
        cur.execute("SELECT day FROM demand_days ORDER BY day")
        days = [row[0] for row in cur.fetchall()]
        if not days:
            raise SystemExit("demand_days is empty - run scripts/simulate_demand.py first")
        # Late-event departures past the last midnight fall outside the history.
        window = (days[0], days[-1] + timedelta(days=1))
        counts = []
        for hex_col in ("origin_hex", "destination_hex"):
            cur.execute(_COUNT_SQL.format(hex_col=hex_col), window)
            counts.append({(h, how): n for h, how, n in cur.fetchall()})
    return counts[0], counts[1], days


def write(conn, profiles):
    rows = [
        (hex_id, how, p.pickups[how], p.dropoffs[how])
        for hex_id, p in profiles.items()
        for how in range(HOURS_PER_WEEK)
    ]
    with conn.cursor() as cur:
        cur.execute("DELETE FROM hex_week_profiles")
        cur.executemany(
            "INSERT INTO hex_week_profiles (hex_id, hour_of_week, pickups, dropoffs) "
            "VALUES (%s, %s, %s, %s)",
            rows,
        )
    conn.commit()
    return len(rows)


def summarize(profiles, days):
    weeks = len(days) / 7
    ranked = sorted(profiles.items(), key=lambda kv: kv[1].weekly_pickups, reverse=True)
    print(f"{len(profiles)} hexes from {len(days)} days ({days[0]} .. {days[-1]}, {weeks:.1f} weeks)")
    print("Busiest hexes (mean pickups per week):")
    for hex_id, p in ranked[:5]:
        print(f"  {hex_id}  {p.weekly_pickups:8.1f}")
    sparse = sum(1 for _, p in ranked if p.weekly_pickups < 7)
    print(f"Hexes under one pickup a day on average: {sparse}")


def main():
    parser = argparse.ArgumentParser(description="Build weekly demand profiles per hex.")
    parser.add_argument("--dry-run", action="store_true",
                        help="build and summarize, but don't write to MySQL")
    args = parser.parse_args()

    conn = connect()
    try:
        pickups, dropoffs, days = load(conn)
        profiles = build_profiles(pickups, dropoffs, days)
        summarize(profiles, days)
        if args.dry_run:
            print("dry run - nothing written")
            return
        print(f"Wrote {write(conn, profiles)} rows to hex_week_profiles")
    finally:
        conn.close()


if __name__ == "__main__":
    main()
