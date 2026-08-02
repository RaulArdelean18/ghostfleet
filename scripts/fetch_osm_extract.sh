#!/usr/bin/env bash
# Fetches a routable OSM extract for Cluj-Napoca from the Overpass API.
#
# Only ways tagged with a highway class useful for vehicle routing are
# requested (pedestrian-only ways like footway/path/steps are excluded),
# plus the nodes they reference (`>;`). Output is OSM XML, matching what
# dispatch-engine/src/osm_graph_loader.cpp expects.
#
# Usage: scripts/fetch_osm_extract.sh [output_path]
set -euo pipefail

OUT="${1:-data/cluj-napoca.osm}"
mkdir -p "$(dirname "$OUT")"

# Bounding box (south,west,north,east) covering Cluj-Napoca's built-up area.
BBOX="46.72,23.54,46.82,23.68"

QUERY='[out:xml][timeout:180];
(
  way["highway"]["highway"!~"^(footway|path|steps|pedestrian|track|bridleway|cycleway|proposed|construction|raceway|corridor|elevator)$"]('"$BBOX"');
);
(._;>;);
out body;'

echo "Fetching OSM extract for Cluj-Napoca (bbox $BBOX) -> $OUT"
# Overpass's main instance is often under load and returns a transient 504;
# retry a few times before giving up.
curl -sS --fail --retry 3 --retry-delay 5 --retry-all-errors \
  --data-urlencode "data=$QUERY" \
  https://overpass-api.de/api/interpreter \
  -o "$OUT"

echo "Done: $(du -h "$OUT" | cut -f1) written to $OUT"
