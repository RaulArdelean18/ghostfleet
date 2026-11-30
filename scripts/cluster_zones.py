#!/usr/bin/env python3
"""Cluster hexes into demand zones from hex_week_profiles and store them in
hex_zones (db/schema.sql). Method and results: docs/demand-zones.md.

Run after build_hex_profiles.py.
`python scripts/cluster_zones.py [--zones 20] [--spatial-weight 0.02] [--dry-run]`.
Reruns replace the table. Reuses the API's MYSQL_* env vars.
"""
import argparse
import math
import os
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

import h3
import pymysql

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "api"))
from app.demand.profiles import HOURS_PER_WEEK  # noqa: E402
from app.demand.zones import Merge, connect_components, cut, hex_features, ward_merges  # noqa: E402

KM_PER_DEG_LAT = 110.57
DEFAULT_ZONES = 20
DEFAULT_SPATIAL_WEIGHT = 0.02


@dataclass
class City:
    hexes: list[str]
    pickups: list[list[float]]
    dropoffs: list[list[float]]
    pois: dict[str, dict[str, int]]
    positions: list[tuple[float, float]]  # planar km
    neighbors: list[set[int]]  # H3 adjacency, before bridging islands


@dataclass
class Clustering:
    features: list[list[float]]
    weights: list[float]
    merges: list[Merge]
    zones: list[int]  # per hex, 0 = busiest zone


def connect():
    return pymysql.connect(
        host=os.environ.get("MYSQL_HOST", "127.0.0.1"),
        port=int(os.environ.get("MYSQL_PORT", "3306")),
        user=os.environ.get("MYSQL_USER", "root"),
        password=os.environ.get("MYSQL_PASSWORD", ""),
        database=os.environ.get("MYSQL_DB", "ghostfleet"),
        charset="utf8mb4",
    )


def load_city(conn) -> City:
    pickups = defaultdict(lambda: [0.0] * HOURS_PER_WEEK)
    dropoffs = defaultdict(lambda: [0.0] * HOURS_PER_WEEK)
    pois = defaultdict(dict)
    with conn.cursor() as cur:
        cur.execute("SELECT hex_id, hour_of_week, pickups, dropoffs FROM hex_week_profiles")
        for hex_id, how, p, d in cur.fetchall():
            pickups[hex_id][how] = p
            dropoffs[hex_id][how] = d
        cur.execute("SELECT hex_id, category, score FROM poi_hex_scores WHERE score > 0")
        for hex_id, category, score in cur.fetchall():
            pois[hex_id][category] = score
    if not pickups:
        raise SystemExit("hex_week_profiles is empty - run scripts/build_hex_profiles.py first")
    hexes = sorted(pickups)
    return City(
        hexes=hexes,
        pickups=[pickups[h] for h in hexes],
        dropoffs=[dropoffs[h] for h in hexes],
        pois=dict(pois),
        positions=planar_km(hexes),
        neighbors=h3_neighbors(hexes),
    )


def planar_km(hexes):
    """Hex centres on a local equirectangular plane, in km."""
    centres = [h3.cell_to_latlng(h) for h in hexes]
    lat0 = sum(lat for lat, _ in centres) / len(centres)
    km_per_deg_lon = 111.32 * math.cos(math.radians(lat0))
    return [(lon * km_per_deg_lon, lat * KM_PER_DEG_LAT) for lat, lon in centres]


def h3_neighbors(hexes):
    index = {h: i for i, h in enumerate(hexes)}
    return [{index[g] for g in h3.grid_disk(h, 1) if g in index and g != h} for h in hexes]


def cluster(city: City, n_zones: int, spatial_weight: float) -> Clustering:
    features, weights = hex_features(city.pickups, city.dropoffs, city.positions, spatial_weight)
    neighbors = connect_components(city.neighbors, city.positions)
    merges = ward_merges(features, weights, neighbors)
    zones = rank_by_volume(cut(merges, len(city.hexes), n_zones), weights)
    return Clustering(features, weights, merges, zones)


def rank_by_volume(labels, weights):
    """Renumber zones so 0 is the busiest."""
    volume = Counter()
    for label, w in zip(labels, weights):
        volume[label] += w
    order = {label: rank for rank, (label, _) in enumerate(volume.most_common())}
    return [order[label] for label in labels]


def write(conn, hexes, zones):
    with conn.cursor() as cur:
        cur.execute("DELETE FROM hex_zones")
        cur.executemany("INSERT INTO hex_zones (hex_id, zone_id) VALUES (%s, %s)",
                        list(zip(hexes, zones)))
    conn.commit()


def main():
    parser = argparse.ArgumentParser(description="Cluster hexes into demand zones.")
    parser.add_argument("--zones", type=int, default=DEFAULT_ZONES,
                        help=f"number of zones (default {DEFAULT_ZONES})")
    parser.add_argument("--spatial-weight", type=float, default=DEFAULT_SPATIAL_WEIGHT,
                        help="position term per km vs the demand shape; higher = more compact")
    parser.add_argument("--dry-run", action="store_true",
                        help="cluster and summarize, but don't write to MySQL")
    args = parser.parse_args()

    conn = connect()
    try:
        city = load_city(conn)
        result = cluster(city, args.zones, args.spatial_weight)

        sizes = Counter(result.zones)
        volume = Counter()
        for z, w in zip(result.zones, result.weights):
            volume[z] += w
        print(f"{len(city.hexes)} hexes -> {len(sizes)} zones "
              f"(spatial weight {args.spatial_weight})")
        for z in sorted(sizes):
            print(f"  zone {z:>2}: {sizes[z]:>3} hexes, {volume[z]:8.0f} pickups+dropoffs/week")

        if args.dry_run:
            print("dry run - nothing written to MySQL")
            return
        write(conn, city.hexes, result.zones)
        print(f"Wrote {len(city.hexes)} rows to hex_zones")
    finally:
        conn.close()


if __name__ == "__main__":
    main()
