# Grid vs. k-d tree — spatial index benchmark results

Numbers from `dispatch-engine/tools/benchmark_spatial_index.cpp`, run on
the development machine (Windows, Release-equivalent build via
Ninja/GCC, fixed RNG seed `42`), simulating a fleet of vehicles moving
around Cluj-Napoca. Reproduce with:

```
cmake --build dispatch-engine/build --target benchmark_spatial_index
dispatch-engine/build/benchmark_spatial_index.exe
```

Both structures share the same `insert`/`remove`/`kNearest` interface.
`GridIndex` (uniform grid, expanding-ring search) updates a single point
in O(1); `KdTree` is a static tree that rebuilds from scratch
(median-partition, O(n log n)) on every `insert`/`remove`, so a
fleet-position update costs proportionally more the larger the fleet
gets.

## Agreement

200/200 random queries (k=8, 3,000 indexed points) return identical
(id, distance) results from both structures — confirms they're
behaviorally interchangeable before comparing performance.

## Build cost (n sequential inserts into an empty index)

| Points | Structure | Mean/insert |
|---|---|---|
| 100 | grid | 0.0003 ms |
| | k-d tree | 0.0028 ms |
| 1,000 | grid | 0.0002 ms |
| | k-d tree | 0.0478 ms |
| 5,000 | grid | 0.0003 ms |
| | k-d tree | 0.2879 ms |
| 10,000 | grid | 0.0003 ms |
| | k-d tree | 0.5907 ms |

## Steady-state single-update cost (already-populated index)

| Points | Structure | Mean/update |
|---|---|---|
| 100 | grid | 0.0002 ms |
| | k-d tree | 0.0049 ms |
| 1,000 | grid | 0.0011 ms |
| | k-d tree | 0.1555 ms |
| 5,000 | grid | 0.0013 ms |
| | k-d tree | 0.5354 ms |
| 10,000 | grid | 0.0021 ms |
| | **k-d tree** | **1.2554 ms** |

## k-NN query cost (k=8, already-populated index)

| Points | Structure | Mean/query |
|---|---|---|
| 100 | grid | 0.0011 ms |
| | k-d tree | 0.0007 ms |
| 1,000 | grid | 0.0014 ms |
| | k-d tree | 0.0009 ms |
| 5,000 | grid | 0.0041 ms |
| | k-d tree | 0.0014 ms |
| 10,000 | grid | 0.0041 ms |
| | k-d tree | 0.0011 ms |

## Reading the results

- **Updates are where the grid wins decisively.** Its O(1) insert stays
  flat (~0.0002-0.0021 ms) regardless of fleet size, while the k-d
  tree's full-rebuild-per-update cost grows with n: ~600x slower than
  the grid at 10,000 points (1.25 ms vs. 0.002 ms per moved vehicle).
  At a ~2s tick cadence with thousands of vehicles updating position
  every tick, that difference compounds fast.
- **Queries mildly favor the k-d tree.** Its O(log n + k) traversal of a
  balanced tree stays near-constant across scales, while the grid's
  ring-expansion pays a growing constant factor (more cells touched
  per ring, more hash-map lookups) even with cell size tuned to keep
  ~1 point/cell. The gap is small in absolute terms (microseconds) and
  never the bottleneck next to the update cost above.
- **Build cost mirrors the update cost**, since building either
  structure from empty is just n sequential inserts — the grid stays
  O(1) per insert, the k-d tree pays increasing rebuild cost as it
  grows, dominated by the same O(n log n) rebuild.

## Takeaway

The grid is the right choice for the live vehicle index: this system's
dominant spatial-index workload is frequent single-vehicle position
updates on a fleet that only grows, and the k-d tree's rebuild-on-every-
mutation cost scales directly against that. The k-d tree's query edge is
real but small, and irrelevant once update cost dominates at fleet
scale — it stays in this repo as a benchmark comparison, not as the
live index backing dispatch.
