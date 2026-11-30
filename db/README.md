# Database

MySQL schema for the road graph (nodes/edges), trip logs, and Phase 6 POI data.

Apply it with:

```
mysql -u root -p < schema.sql
```

The Python API layer (`api/app/trip_store.py`) writes to the `trips` table as
requests move through their lifecycle (requested/assigned/picked_up/completed).
It connects using these env vars, defaulting to a local root login:
`MYSQL_HOST` (127.0.0.1), `MYSQL_PORT` (3306), `MYSQL_USER` (root),
`MYSQL_PASSWORD` (empty), `MYSQL_DB` (ghostfleet). If MySQL isn't reachable at
startup, persistence is silently disabled and the live simulation keeps running.

## POI tables (Phase 6)

`poi_locations` and `poi_hex_scores` back the demand-prediction layer. They're
populated by `scripts/fetch_pois.py` — a one-off load from the Geofabrik
Romania extract (`--pbf data/romania-latest.osm.pbf`) clipped to Cluj, or from
the Overpass API without `--pbf` (`pip install -r scripts/requirements.txt`
first). It's separate from the routing extract in `data/cluj-napoca.osm`,
which carries no POI tags. `poi_hex_scores` holds POI counts per H3 res-9 hex
per category; that resolution must match
whatever the later trip aggregation uses. Categories: `residential` (from OSM
buildings — the base demand layer), `campus`, `school`, `entertainment`,
`shopping`, `office`, `transport_hub`. Each `poi_locations` row also carries the
`hex_id` it falls in. The script reuses the same `MYSQL_*` env vars.

## Synthetic demand history (Phase 6)

`demand_requests`, `demand_days` and `demand_events` hold the training set for
demand prediction, generated offline by `scripts/simulate_demand.py` from the
POI tables (run `fetch_pois.py` first). Each request carries its origin and
destination H3 res-9 hex and whether it is `organic` or caused by a simulated
`event`. `demand_days` records each day's demand multiplier and rain flag,
`demand_events` the one-off venue spikes. A rerun replaces the whole history;
the same `--seed` reproduces it exactly.

`hex_week_profiles` condenses that history into one week per hex: for each of
the 168 hours of the week (`0` = Monday 00:00), the mean number of pickups and
dropoffs. Every hex gets all 168 rows, zeros included. Built by
`scripts/build_hex_profiles.py`; it is the input for clustering hexes into zones.

`hex_zones` maps every hex to a demand zone (`0` = busiest), built by
`scripts/cluster_zones.py`: spatially-constrained Ward clustering of the weekly
profiles, so each zone is a contiguous patch of hexes that behave alike.
