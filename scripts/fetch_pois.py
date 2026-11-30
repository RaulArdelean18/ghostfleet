#!/usr/bin/env python3
"""Load Cluj-Napoca POIs, categorize them, and store locations + H3 per-hex
scores in MySQL (db/schema.sql poi_* tables).

Source: the Geofabrik Romania extract clipped to the Cluj BBOX
(https://download.geofabrik.de/europe/romania.html -> data/romania-latest.osm.pbf),
or the same tags queried live from Overpass when --pbf is omitted.
One-off, not for the live loop/tests/CI. `pip install -r scripts/requirements.txt`,
then `python scripts/fetch_pois.py --pbf data/romania-latest.osm.pbf [--dry-run]`.
Reuses the API's MYSQL_* env vars; OVERPASS_URL pins one Overpass instance.
"""
import argparse
import os
import sys
import time
from collections import Counter

import h3
import pymysql
import requests

# Overpass instances, tried in order each round.
OVERPASS_URLS = (
    [os.environ["OVERPASS_URL"]] if os.environ.get("OVERPASS_URL") else [
        "https://overpass-api.de/api/interpreter",
        "https://maps.mail.ru/osm/tools/overpass/api/interpreter",
        "https://overpass.private.coffee/api/interpreter",
    ]
)
ROUNDS = 4

# Overpass rejects the default python-requests User-Agent.
HEADERS = {"User-Agent": "poi-fetch-script/1.0 (python-requests)"}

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
    """POST the query, cycling through instances on timeouts/429/5xx."""
    for round_no in range(1, ROUNDS + 1):
        for url in OVERPASS_URLS:
            try:
                resp = requests.post(url, data={"data": QUERY}, headers=HEADERS, timeout=(15, 240))
                if 400 <= resp.status_code < 500 and resp.status_code != 429:
                    raise SystemExit(f"{url} rejected the request: {resp.status_code} {resp.reason}")
                resp.raise_for_status()
                return resp.json()["elements"]
            except (requests.RequestException, ValueError) as exc:
                print(f"  {url} failed: {type(exc).__name__} {exc}"[:200], file=sys.stderr)
        if round_no < ROUNDS:
            wait = 30 * round_no
            print(f"  round {round_no}/{ROUNDS} failed on every instance; retrying in {wait}s",
                  file=sys.stderr)
            time.sleep(wait)
    raise SystemExit(f"Overpass fetch failed on every instance after {ROUNDS} rounds")


def read_pbf(path):
    """Tracked POI nodes/ways inside BBOX, as Overpass-style JSON elements."""
    import osmium  # only needed for --pbf

    south, west, north, east = map(float, BBOX.split(","))

    def inside(lat, lon):
        return south <= lat <= north and west <= lon <= east

    processor = (
        osmium.FileProcessor(path, osmium.osm.NODE | osmium.osm.WAY)
        .with_locations()
        .with_filter(osmium.filter.KeyFilter(
            "amenity", "shop", "office", "railway", "aeroway", "building"))
    )
    elements = []
    for obj in processor:
        tags = {tag.k: tag.v for tag in obj.tags}
        if categorize(tags) is None:
            continue
        if obj.is_node():
            if obj.location.valid() and inside(obj.location.lat, obj.location.lon):
                elements.append({"type": "node", "id": obj.id, "tags": tags,
                                 "lat": obj.location.lat, "lon": obj.location.lon})
            continue
        locs = [n.location for n in obj.nodes if n.location.valid()]
        if not locs:
            continue
        # A way sits at the centre of its bounding box.
        lat = (min(l.lat for l in locs) + max(l.lat for l in locs)) / 2
        lon = (min(l.lon for l in locs) + max(l.lon for l in locs)) / 2
        if inside(lat, lon):
            elements.append({"type": "way", "id": obj.id, "tags": tags,
                             "center": {"lat": lat, "lon": lon}})
    return elements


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
    parser.add_argument("--pbf", metavar="PATH",
                        help="local .osm.pbf extract, e.g. data/romania-latest.osm.pbf")
    args = parser.parse_args()

    if args.pbf:
        elements = read_pbf(args.pbf)
        print(f"Read {len(elements)} POI elements from {args.pbf}")
    else:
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
