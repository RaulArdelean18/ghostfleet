# Demand zones: spatially-constrained Ward clustering of H3 hexes

Demand prediction needs a spatial unit. Single H3 res-9 hexes (~0.1 km²) are
too sparse to forecast — 8 of the 508 hexes average less than one pickup a
day — while a fixed coarse grid ignores where behaviour actually changes.
This write-up groups neighbouring hexes with similar weekly demand into
contiguous **zones**: the unit the forecaster will predict and the dispatcher
will send vehicles to.

Reproduce (after `simulate_demand.py` and `build_hex_profiles.py`):

```
python scripts/cluster_zones.py            # writes hex_zones
python scripts/plot_zones.py               # figures below + result tables
```

## Data

- **History**: 42 simulated days (6 full weeks, 2026-01-05 .. 2026-02-15,
  seed `42`), 679,984 requests from `scripts/simulate_demand.py`, driven by
  13,779 OpenStreetMap POIs from the Geofabrik Romania extract.
- **Profiles** (`hex_week_profiles`): for each of the 508 hexes that see any
  demand, the mean number of pickups and of dropoffs in each of the 168 hours
  of the week — a 336-value weekly signature.

## Method

**Features.** Each hex *i* becomes a vector

```
x_i = [ s_i , λ·u_i , λ·v_i ]
```

where `s_i` is its 336-value profile divided by its total (the *shape* of its
week, independent of volume), `(u_i, v_i)` is its centre in km on a local
equirectangular plane, and `λ` is the spatial weight (per km). Each hex
carries a weight `w_i` equal to its weekly pickups + dropoffs.

**Ward linkage.** Agglomerative clustering starts with every hex as its own
cluster and repeatedly merges the pair that least increases the total
weighted within-cluster sum of squares:

```
Δ(A, B) = (W_A · W_B) / (W_A + W_B) · ‖c_A − c_B‖²
```

with `W` the summed weights and `c` the weighted centroids. Weighting by
volume makes this Ward on individual requests: a near-empty hex has a noisy
shape but almost no weight, so it is absorbed cheaply, while two busy hexes
with different shapes are expensive to join.

**Contiguity constraint.** Only clusters that share an H3 edge may merge, so
every zone is a connected patch of the city. Hexes and small groups with no
demand-bearing neighbour (villages inside the bounding box) are bridged to
their nearest hex first, so the adjacency graph is connected and the
hierarchy runs all the way to one cluster.

**Implementation.** `api/app/demand/zones.py`, pure Python with no ML
dependency: a lazy-deletion min-heap of adjacent pairs, `O(E log E)` over
1,232 adjacencies; the full 507-merge hierarchy takes ~0.3 s. Cutting it at
any `k` is a union-find pass. The PCA used for the figures is
`api/app/demand/pca.py`, weighted and computed by power iteration. Both are
unit-tested (`api/tests/test_demand_zones.py`, `test_demand_pca.py`).

## Results

### The hexes, unlabeled and clustered

The 336-dimensional shapes, projected on their first two principal
components. PC1 (55% of shape variance) runs from hexes people **leave** on
weekday mornings (pickups Mon–Fri 07–08h: homes) to hexes people **arrive
at** (dropoffs Mon–Fri 07–08h: offices, campuses). PC2 (4%) separates
evening and late-night arrivals (nightlife) from morning departures. Dot size
is weekly volume.

<img src="media/zones-pca.png" width="900" alt="PCA scatter of hex demand shapes: unlabeled on the left, coloured by zone on the right" />

Unlike a textbook k-means picture the colours overlap on the left of the
plot. That dense cloud is every block-of-flats neighbourhood in the city:
they behave almost identically, and the spatial term deliberately splits
them by location rather than lumping them into one zone. The same 20 zones on
the map:

<img src="media/zones-map.png" width="900" alt="Map of Cluj-Napoca hexes shaded by weekly volume, and the same hexes coloured by demand zone" />

### Why not k-means?

The same 20-way split from three methods, in shape space (top) and on the
map (bottom). k-means here is weighted Lloyd's algorithm with k-means++
seeding, best of 10 restarts, on shapes only.

<img src="media/zones-comparison.png" width="1000" alt="Three clusterings compared in PCA space and on the map: k-means, Ward without spatial weight, Ward with spatial weight" />

| Method | Shape R² | Largest zone (hexes) | Median zone | Single-hex zones | Min weekly pickups+dropoffs | Zones split in pieces | Widest zone (km) |
|---|---|---|---|---|---|---|---|
| k-means (shape only) | **0.62** | 124 | 5 | 7 | 10 | 12 (186 pieces) | 13.9 |
| Ward, neighbours only (λ = 0) | 0.56 | 115 | 5 | 3 | 88 | 0 | 9.3 |
| Ward, neighbours + position (λ = 0.02) | 0.50 | **64** | **24** | **1** | **1,169** | **0** | **5.2** |

*Shape R²*: share of the volume-weighted shape variance explained by the
zones. *Pieces* are connected components on the clustering graph.

- **k-means explains the most variance and is useless as a map.** Twelve of
  its 20 "zones" are scattered across 186 disconnected pieces up to 13.9 km
  apart, and one has a total of 10 trip ends a week. A dispatcher cannot send
  a vehicle to a cluster that is everywhere.
- **Contiguity alone is not enough.** With λ = 0, Ward grows one 115-hex
  residential zone spanning 9.3 km, plus many tiny ones — again because all
  residential hexes look alike.
- **The spatial term buys balanced, compact zones** for 0.06–0.12 of R²:
  median 24 hexes, none wider than 5.2 km, and the quietest zone still sees
  over 1,100 trip ends a week — enough to forecast.

### Choosing k

<img src="media/zones-choosing-k.png" width="900" alt="Ward merge cost and explained shape variance as functions of the number of zones" />

Merge costs stay low and flat down to ~25 zones, then climb steeply — below
20 zones every further merge joins areas that really differ (the merge cost
is 4.5 at k = 20, 12 at k = 10 and 40 at k = 6). Explained variance grows slowly past 20
(0.50 at k = 20, 0.57 at 30, 0.64 at 60) while zones shrink back towards
sparse. `k = 20` sits at the knee.

### Choosing λ

<img src="media/zones-spatial-weight.png" width="1000" alt="Explained variance, largest zone size and widest zone diameter as functions of the spatial weight" />

| λ (per km) | Shape R² | Largest zone | Median zone | Min weekly volume | Widest zone (km) |
|---|---|---|---|---|---|
| 0 | 0.56 | 115 | 5 | 88 | 9.3 |
| 0.005 | 0.56 | 114 | 7 | 88 | 8.4 |
| 0.01 | 0.54 | 73 | 22 | 88 | 7.2 |
| **0.02** | **0.50** | **64** | **24** | **1,169** | **5.2** |
| 0.04 | 0.44 | 54 | 21 | 1,546 | 5.2 |
| 0.08 | 0.37 | 56 | 22 | 1,546 | 5.4 |

For scale: the median squared shape distance between adjacent hexes is
2.3·10⁻³ and adjacent centres are 0.35 km apart, so at λ = 0.02 position
starts to matter once hexes are a few km apart. λ = 0.02 is the smallest
weight that caps zone width at ~5 km and removes the near-empty zones;
beyond it compactness no longer improves but R² keeps falling.

### What the zones look like

Weekly pickups (orange) and dropoffs (blue) per hour, summed over each zone.

<img src="media/zones-profiles.png" width="1000" alt="Weekly pickup and dropoff curves for each of the 20 zones" />

Two families emerge without being specified. **Residential zones** (e.g. 3,
6, 7, 13, 14) send trips out on weekday mornings — the pickup peak leads —
and have a busy, flatter weekend. **Work and study zones** (10, 11, 15, 16,
19) are the mirror image: tall dropoff spikes on weekday mornings and almost
nothing on weekends. Central mixed zones (0, 1, 2) carry both.

## Limitations and next steps

- **The data is synthetic.** The profiles come from hand-written hourly
  curves per POI category, so the clustering partly recovers structure the
  simulator put in. The pipeline is the deliverable here; on real trip logs
  only the input table changes.
- **One-off events leak into the profiles.** Zone 18 is a single hex: the
  venue of the largest simulated event (360 attendees, Saturday 2026-02-07),
  whose one evening spike makes its mean week look unlike its neighbours'.
  Building profiles from a robust statistic (median over weeks) instead of
  the mean would stop a single night from shaping a zone.
- **Zones do not win on forecast accuracy.** In
  [`demand-forecast.md`](demand-forecast.md), next-hour forecasts on these
  zones (15.2% WAPE) are slightly worse than on fixed H3 res-7 cells of
  similar count (14.6%). Their value is behavioural boundaries and
  demand-sized units, not a lower error.
