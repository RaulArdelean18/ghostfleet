# ALT vs. Dijkstra vs. plain A* — benchmark results

Numbers from `dispatch-engine/tools/benchmark_astar.cpp`, run on the
development machine (Windows, Release-equivalent build via Ninja/GCC,
fixed RNG seed `42`). Reproduce with:

```
cmake --build dispatch-engine/build --target benchmark_astar
dispatch-engine/build/benchmark_astar.exe [path-to-osm-file]
```

Three algorithms compared, all against the same graph:

- **Dijkstra** — single-source, builds the full shortest-path tree (no target-directed pruning).
- **A\*** — point-to-point, straight-line (haversine) distance as the heuristic.
- **A\* ALT** — point-to-point, landmark lower-bound heuristic (A*, Landmarks, Triangle inequality). Up to 16 landmarks, picked greedily by farthest-reachable-node from a deterministic seed node; preprocessing (forward + reversed Dijkstra per landmark) is a one-time cost per graph.

## Correctness

600/600 random (source, target) pairs across three synthetic graph sizes
(5, 20, 100 nodes) — A* and A* ALT distances match Dijkstra exactly
whenever a path exists, and agree on reachability otherwise.

## Timing and nodes expanded

Mean over 20 random-pair queries per graph. "Nodes expanded" is the
count of vertices popped from the open set/priority queue — the
apples-to-apples measure of search work, independent of machine noise.

| Graph | Nodes / Edges | Algorithm | Mean time | Nodes expanded | Notes |
|---|---|---|---|---|---|
| synthetic random | 1,000 / 2,994 | Dijkstra | 0.197 ms | 890 | full tree |
| | | A* (straight-line) | 0.167 ms | 360 | |
| | | A* ALT | **0.076 ms** | **50** | 12 landmarks, prep 5.4 ms |
| synthetic random | 10,000 / 29,996 | Dijkstra | 2.551 ms | 9,417 | full tree |
| | | A* (straight-line) | 2.195 ms | 4,562 | |
| | | A* ALT | **1.716 ms** | **2,789** | only 3 landmarks, prep 36.5 ms |
| synthetic random | 100,000 / 299,996 | Dijkstra | 107.086 ms | 84,662 | full tree |
| | | A* (straight-line) | 103.283 ms | 41,876 | |
| | | A* ALT | **85.440 ms** | **11,970** | 16 landmarks, prep 4.22 s |
| Cluj-Napoca (real OSM) | 11,897 / 25,944 | Dijkstra | 4.723 ms | 11,808 | full tree |
| | | A* (straight-line) | 2.092 ms | 3,186 | |
| | | A* ALT | **1.934 ms** | **632** | 16 landmarks, prep 154 ms |

## Reading the results

- **Nodes expanded is where ALT wins decisively.** On the real Cluj-Napoca
  graph, ALT expands ~19x fewer nodes than Dijkstra and ~5x fewer than
  straight-line A* — the landmark lower bound is a much tighter guide
  toward the target than Euclidean distance on a road network with
  detours.
- **Wall-clock time doesn't scale 1:1 with nodes expanded.** ALT's
  per-node work is heavier (a lower bound computed from up to 16
  landmark lookups instead of one haversine call), so the timing gap is
  smaller than the expansion-count gap. This is expected and matches
  the literature: ALT trades a larger constant factor per node for far
  fewer nodes touched, and wins clearly once the graph is large or
  well-connected enough for the landmark bound to bite.
- **Synthetic graphs are directed and randomly generated, not fully
  connected** (edges are added between uniformly random node pairs,
  not derived from real road topology). This makes greedy landmark
  selection [landmarks.cpp](../dispatch-engine/src/landmarks.cpp)
  terminate early once it runs out of reachable, unpicked candidates
  from the seed node — hence the 10,000-node synthetic graph only got
  3 landmarks (weaker heuristic, smaller win) while the 1,000- and
  100,000-node draws happened to get more. The real OSM graph is
  strongly connected (bidirectional streets), so it reliably fills all
  16 requested landmarks and shows the largest, most representative
  win.
- **Landmark preprocessing is a one-time, per-graph cost** (paid once
  when the road network loads, not per query), so it's reported
  separately rather than folded into per-query timing. It scales with
  landmark count x graph size (each landmark requires a forward +
  reversed Dijkstra over the whole graph): 5 ms at 1k nodes, ~150 ms on
  the real 12k-node Cluj-Napoca graph, up to ~4.2 s on the 100k-node
  synthetic graph.

## Takeaway

ALT is the right default for point-to-point routing in this project:
correctness matches Dijkstra exactly, and on the real road graph it
cuts both search work and wall-clock time versus both Dijkstra and
plain straight-line A*, at the cost of a one-time preprocessing pass
per graph load.
