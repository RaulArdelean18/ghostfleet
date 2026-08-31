#!/usr/bin/env python3
"""Fetch Cluj-Napoca POIs from Overpass, categorize them, and store locations +
H3 per-hex scores in MySQL (db/schema.sql poi_* tables).

One-off, not for the live loop/tests/CI. `pip install -r scripts/requirements.txt`,
then `python scripts/fetch_pois.py [--dry-run]`. Reuses the API's MYSQL_* env vars.
"""
import argparse
import os
import sys
import time
from collections import Counter

import h3
import pymysql
import requests

OVERPASS_URL = "https://overpass-api.de/api/interpreter"

# S,W,N,E - matches fetch_osm_extract.sh so POI hexes align with the road graph.
BBOX = "46.72,23.54,46.82,23.68"

# Must match the resolution trips are aggregated at later. Res 9 ~ 174 m edge.
H3_RESOLUTION = 9

CATEGORY_MAP = {
    "university": "campus",
    "college": "campus",
    "school": "school",
    "kindergarten": "school",
    "restaurant": "entertainment",
    "bar": "entertainment",
    "cafe": "entertainment",
    "mall": "shopping",
    "department_store": "shopping",
}

# residential is the base demand layer; large landuse=residential polygons are
# skipped, the signal comes from per-building tags (well-mapped in Cluj).
RESIDENTIAL_BUILDINGS = ("apartments", "residential", "dormitory", "house", "terrace")

CATEGORIES = ("residential", "campus", "school", "entertainment", "shopping", "office", "transport_hub")

_AMENITY_RE = "^(university|college|school|kindergarten|restaurant|bar|cafe)$"
_SHOP_RE = "^(mall|department_store)$"
_BUILDING_RE = "^(" + "|".join(RESIDENTIAL_BUILDINGS) + ")$"

# node + way: campuses/malls/offices are often polygons; `out center` gives a centroid.
QUERY = f"""
[out:json][timeout:180];
(
  node["amenity"~"{_AMENITY_RE}"]({BBOX});
  way ["amenity"~"{_AMENITY_RE}"]({BBOX});
  node["shop"~"{_SHOP_RE}"]({BBOX});
  way ["shop"~"{_SHOP_RE}"]({BBOX});
  node["office"]({BBOX});
  way ["office"]({BBOX});
  node["railway"="station"]({BBOX});
  way ["railway"="station"]({BBOX});
  node["aeroway"="aerodrome"]({BBOX});
  way ["aeroway"="aerodrome"]({BBOX});
  node["building"~"{_BUILDING_RE}"]({BBOX});
  way ["building"~"{_BUILDING_RE}"]({BBOX});
);
out center;
"""


def fetch_elements():
    """POST the query, retrying transient 429/504s."""
    for attempt in range(1, 4):
        try:
            resp = requests.post(OVERPASS_URL, data={"data": QUERY}, timeout=(10, 180))
            if resp.status_code in (429, 504):
                raise requests.HTTPError(f"Overpass returned {resp.status_code}")
            resp.raise_for_status()
            return resp.json()["elements"]
        except (requests.RequestException, ValueError) as exc:
            if attempt == 3:
                raise SystemExit(f"Overpass fetch failed after 3 attempts: {exc}")
            wait = 5 * attempt
            print(f"  attempt {attempt} failed ({exc}); retrying in {wait}s", file=sys.stderr)
            time.sleep(wait)


def categorize(tags):
    """Return (category, subtype), or None for tags we don't track."""
    if "office" in tags:
        return "office", tags["office"]
    if tags.get("railway") == "station":
        return "transport_hub", "station"
    if tags.get("aeroway") == "aerodrome":
        return "transport_hub", "aerodrome"
    if tags.get("shop") in ("mall", "department_store"):
        return "shopping", tags["shop"]
    if tags.get("amenity") in CATEGORY_MAP:
        return CATEGORY_MAP[tags["amenity"]], tags["amenity"]
    if tags.get("building") in RESIDENTIAL_BUILDINGS:
        return "residential", tags["building"]
    return None


def _latlon(el):
    """Node coords are top-level; way coords come from `out center`."""
    if "lat" in el and "lon" in el:
        return el["lat"], el["lon"]
    center = el.get("center")
    if center:
        return center["lat"], center["lon"]
    return None


def build_rows(elements):
    """-> (rows, Counter{(hex, category): count}, skipped)."""
    rows = []
    hex_scores = Counter()
    skipped = 0
    for el in elements:
        tags = el.get("tags") or {}
        result = categorize(tags)
        coords = _latlon(el)
        if result is None or coords is None:
            skipped += 1
            continue
        category, subtype = result
        lat, lon = coords
        hex_id = h3.latlng_to_cell(lat, lon, H3_RESOLUTION)
        rows.append((el["type"], el["id"], category, subtype, lat, lon, tags.get("name"), hex_id))
        hex_scores[(hex_id, category)] += 1
    return rows, hex_scores, skipped


def _print_breakdown(rows):
    by_cat = Counter(r[2] for r in rows)
    for category in CATEGORIES:
        print(f"  {category:<14} {by_cat.get(category, 0)}")


def write(rows, hex_scores):
    conn = pymysql.connect(
        host=os.environ.get("MYSQL_HOST", "127.0.0.1"),
        port=int(os.environ.get("MYSQL_PORT", "3306")),
        user=os.environ.get("MYSQL_USER", "root"),
        password=os.environ.get("MYSQL_PASSWORD", ""),
        database=os.environ.get("MYSQL_DB", "ghostfleet"),
        charset="utf8mb4",
    )
    try:
        with conn.cursor() as cur:
            # Full rebuild in one transaction - no stale hexes on re-run.
            cur.execute("DELETE FROM poi_hex_scores")
            cur.execute("DELETE FROM poi_locations")
            cur.executemany(
                "INSERT INTO poi_locations "
                "(osm_type, osm_id, category, subtype, lat, lon, name, hex_id) "
                "VALUES (%s, %s, %s, %s, %s, %s, %s, %s)",
                rows,
            )
            cur.executemany(
                "INSERT INTO poi_hex_scores (hex_id, category, score) VALUES (%s, %s, %s)",
                [(hex_id, category, score)
                 for (hex_id, category), score in hex_scores.items()],
            )
        conn.commit()
    except Exception:
        conn.rollback()
        raise
    finally:
        conn.close()


def main():
    parser = argparse.ArgumentParser(description="Fetch, categorize and store Cluj-Napoca POIs.")
    parser.add_argument("--dry-run", action="store_true",
                        help="fetch and categorize, but don't write to MySQL")
    args = parser.parse_args()

    elements = fetch_elements()
    print(f"Fetched {len(elements)} raw elements")

    rows, hex_scores, skipped = build_rows(elements)
    print(f"Categorized {len(rows)} POIs ({skipped} skipped):")
    _print_breakdown(rows)
    print(f"  -> {len(hex_scores)} (hex, category) scores")

    if args.dry_run:
        print("dry run - nothing written")
        return

    write(rows, hex_scores)
    print(f"Wrote {len(rows)} POIs and {len(hex_scores)} hex scores to MySQL")


if __name__ == "__main__":
    main()
