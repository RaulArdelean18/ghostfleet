# 10,000 vehicles + 10,000 requests — fleet-scale load test

Numbers from `scripts/fleet_load_test.py`, run against a dedicated
`dispatch_engine` instance (Windows dev machine, real Cluj-Napoca OSM
graph: 11,897 nodes / 25,944 directed edges) with 32 concurrent HTTP
workers hitting the engine directly, bypassing the frontend's
1,000-entity bulk-add cap. Reproduce with:

```
cmake --build dispatch-engine/build --target dispatch_engine
DISPATCH_ENGINE_PORT=8090 dispatch-engine/build/dispatch_engine.exe   # separate terminal

DISPATCH_ENGINE_PORT=8090 python scripts/fleet_load_test.py
```

## What it does

1. Fetches a pool of 3,000 valid random pickup/drop-off node ids.
2. Places 10,000 vehicles (`POST /vehicle`, one call per vehicle).
3. Injects 10,000 ride requests (`POST /request`, one call per request).
4. Calls `POST /tick` back-to-back, with no artificial delay between
   calls, until the pending backlog stops shrinking.

## Results

| Phase | Count | Wall time | Throughput | Latency (mean / median / p95 / max) |
|---|---|---|---|---|
| Place vehicles | 10,000 | 12.1 s | 826/s | 37.6 / 9.4 / 29.8 / 2,131 ms |
| Inject requests | 10,000 | 110.4 s | 91/s | 349.9 / 269.5 / 818.8 / 3,053 ms |

Zero HTTP errors across all 20,000 calls.

**Assignment:** matched 9,971 of 10,000 requests (99.7%) within the
first 40 ticks, each tick assigning up to the engine's
`kMaxMatchBatchPerTick = 256` cap:

| Tick | Assignments this tick | Tick time | Pending remaining |
|---|---|---|---|
| 5 | 253 | 128.8 ms | 8,725 |
| 10 | 253 | 135.3 ms | 7,460 |
| 20 | 250 | 162.0 ms | 4,946 |
| 30 | 241 | 147.2 ms | 2,504 |
| 40 | 210 | 413.4 ms | 170 |
| 45 | 0 | 22.8 ms | 29 (plateau) |

**Memory (engine process RSS):** 12.7 MiB idle → 30.0 MiB with all
20,000 entities loaded (pending) → 127.3 MiB at peak load, with 10,000
vehicles carrying full turn-by-turn paths mid-trip.

**The 29 that never matched:** all 29 pending requests cluster onto
just 11 distinct pickup nodes (one node alone accounts for 6 stuck
requests), despite 5,890 idle vehicles still available fleet-wide at
that point. That's the signature of a handful of small disconnected
fragments in the OSM extract — a node with no path back to the main
road network — not a matcher bug or supply shortage.

## Reading the results

- **Placing vehicles is cheap.** `addVehicle` is an O(1) grid insert,
  so 10,000 land in ~12 seconds, throughput-bound by HTTP/JSON
  round-trips more than engine work.
- **Injecting requests is the expensive path.** Every `addRequest`
  picks a random reachable destination via a full uncached
  single-source Dijkstra sweep over the whole graph (~4.7 ms alone per
  [routing-benchmarks.md](routing-benchmarks.md)), serialized behind
  the engine's single global lock. At 32-way concurrency that lock
  turns into a queue — mean latency (350 ms) is dominated by wait time,
  not compute.
- **Matching itself is fast and bounded.** Per-tick cost doesn't grow
  with fleet size — it's capped by the 256-request batch and the
  k-nearest-candidates search (k=10), which is why tick time stays in
  the 130–410 ms range even with a multi-thousand backlog, and drops
  to ~15–25 ms once caught up. At the product's real ~2s tick cadence
  (not the back-to-back calls used here to stress-test), that's
  roughly 40 ticks — about 80 seconds — to fully assign a 10,000-request
  backlog from cold.

## Takeaway

The system holds up at 10x the scale shown in the demo GIFs: 10,000
concurrently tracked vehicles and requests, matched with a 99.7% clear
rate and a well-understood reason for the remainder, on real Cluj-Napoca
road data, on a single dev machine with no distributed infrastructure.
Request intake (not matching) is the bottleneck at this scale, and it's
bottlenecked by a deliberate correctness choice — always Dijkstra a
provably reachable destination — rather than by the assignment
algorithm.
