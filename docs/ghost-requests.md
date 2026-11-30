# Ghost requests: repositioning idle vehicles towards forecast demand

Without foresight a dispatcher only reacts: a vehicle that drops a passenger
off in an office district on a weekday morning waits there, idle, while the
next requests appear in the residential areas it just left. **Ghost
requests** are predicted pickups placed in the assignment problem alongside
real ones, so spare vehicles are pulled towards where demand is about to
appear. This write-up describes the mechanism in the C++ engine and measures
its effect by replaying held-out days of demand.

Reproduce (after `forecast_zones.py`, with `dispatch_engine` built):

```
# one or more engines, each on its own port
DISPATCH_ENGINE_PORT=8090 dispatch-engine/build/dispatch_engine
DISPATCH_ENGINE_URL=http://127.0.0.1:8090 python scripts/replay_ghosts.py
```

## Mechanism

### Ghosts in the min-cost flow

Every tick the engine solves a min-cost max-flow over a bipartite graph:
source → idle vehicles → requests → sink, with vehicle → request edges
costed by the road-network ETA (the k nearest idle vehicles per request, see
the main README). Ghosts are added to the same network as extra request
nodes with two differences (`dispatch-engine/src/matching_pipeline.cpp`):

- the ghost → sink edge costs a fixed **penalty** `P = 3,600 s`, where a real
  request's costs 0;
- a vehicle is a candidate for a ghost only if it can reach it within
  **5 minutes** (`max_eta_s = 300`).

Max-flow-min-cost first maximises the number of matches, then minimises
cost. Swapping a ghost match for a real one changes the cost by
`eta_real − eta_ghost − P`, which is negative whenever the real ETA is
within an hour of the ghost's — so **real requests always win**, and only
vehicles no real request can use are sent towards ghosts. One solve handles
both, with no second pass.

### What a ghost match does (`dispatch_service.cpp`)

- **Covered**: if the matched vehicle is within 60 s of the ghost, nothing
  happens — the vehicle already sits where demand is expected and stays idle.
- **Repositioning**: otherwise the vehicle drives empty towards the ghost's
  node with a new `Repositioning` status, unavailable until it arrives, then
  becomes idle there. A ghost being driven to is *claimed*, so no second
  vehicle chases it.

### Where ghosts come from (`scripts/replay_ghosts.py`)

Once a minute, for every zone *z*:

```
ghosts_z = round( forecast_z(current hour) × 10 min / 60 min )
```

— the LightGBM next-hour forecast from
[`demand-forecast.md`](demand-forecast.md), scaled to a 10-minute lookahead.
Inside the zone, ghosts go to hex centres in proportion to each hex's share
of the zone's pickups at that hour of the week, counted over the training
weeks only. The set is sent to the engine for a single tick (one
rebalancing round per minute), then cleared.

## Experiment

- **Demand**: two held-out days, replayed request by request with their real
  origin and destination — Wednesday 4 February (rainy, 19,180 requests)
  and Saturday 7 February.
- **Engine**: the production C++ engine over HTTP, simulated time advanced
  by `/tick` with `elapsed_s = 10` (8,640 ticks a day plus an hour to drain).
- **Fleet**: 150, 200, 250 and 300 vehicles, placed at the same seeded
  random nodes in every run. Each day × fleet is run with and without ghosts;
  the 16 runs are independent and go in parallel on separate engines.
- **Metrics**: wait = time from request to pickup (simulated seconds); share
  picked up within 5 minutes; driving hours to pickups and to ghosts.

## Results

<img src="media/ghosts-fleet.png" width="900" alt="Mean wait and share picked up within 5 minutes against fleet size, with and without ghost requests, for a weekday and a Saturday" />

| Day | Fleet | Ghosts | Mean wait | P90 wait | Picked up ≤ 5 min | Served | Driving to pickups | Driving to ghosts | Repositions |
|---|---|---|---|---|---|---|---|---|---|
| Wed 4 Feb | 150 | no | 70.1 min | 142.0 min | 12.9% | 18,689 / 19,180 | 536 h | — | — |
| | | yes | 68.8 min | 138.8 min | 13.3% | 18,737 / 19,180 | 524 h | 22 h | 649 |
| | 200 | no | 6.98 min | 13.5 min | 73.7% | 19,117 / 19,180 | 554 h | — | — |
| | | yes | 6.87 min | 13.2 min | 74.3% | 19,121 / 19,180 | 529 h | 105 h | 3,469 |
| | 250 | no | 2.89 min | 4.33 min | 93.3% | 19,129 / 19,180 | 524 h | — | — |
| | | yes | **2.73 min** | **4.17 min** | **93.8%** | 19,128 / 19,180 | 450 h | 269 h | 8,477 |
| | 300 | no | 2.40 min | 3.83 min | 95.8% | 19,132 / 19,180 | 482 h | — | — |
| | | yes | **2.07 min** | **3.17 min** | **97.4%** | 19,133 / 19,180 | 356 h | 288 h | 9,435 |
| Sat 7 Feb | 150 | no | 3.06 min | 4.83 min | 91.3% | 14,015 / 14,034 | 467 h | — | — |
| | | yes | 3.00 min | 4.83 min | 91.3% | 14,015 / 14,034 | 450 h | 96 h | 3,113 |
| | 200 | no | 2.24 min | 3.50 min | 97.0% | 14,017 / 14,034 | 339 h | — | — |
| | | yes | **1.96 min** | **3.00 min** | **98.2%** | 14,015 / 14,034 | 273 h | 197 h | 6,379 |
| | 250 | no | 2.13 min | 3.50 min | 97.3% | 14,017 / 14,034 | 314 h | — | — |
| | | yes | **1.72 min** | **2.50 min** | **98.9%** | 14,016 / 14,034 | 218 h | 341 h | 10,506 |
| | 300 | no | 2.04 min | 3.33 min | 97.7% | 14,017 / 14,034 | 296 h | — | — |
| | | yes | **1.59 min** | **2.17 min** | **99.1%** | 14,017 / 14,034 | 191 h | 279 h | 8,799 |

Mean and P90 wait are over served requests, so for the overloaded Wednesday
150-vehicle runs (~490 requests never served) they understate the problem.
Elsewhere the 17–63 unserved requests barely move with fleet size or ghosts,
which points to pickups at road nodes no vehicle can reach (not verified
node by node).

### Reading the results

- **Ghosts help in proportion to the slack in the fleet.** Relative cut in
  mean wait:

  | Fleet | Wednesday (rain, 19,180 requests) | Saturday (14,034 requests) |
  |---|---|---|
  | 150 | 1.8% | 2.0% |
  | 200 | 1.6% | 12.5% |
  | 250 | 5.5% | 19.2% |
  | 300 | 13.8% | 22.1% |

  The penalty construction means only vehicles no real request can use are
  ever moved. When the fleet is saturated — Wednesday at 150 or 200 vehicles,
  queues of hundreds of requests at the peaks — there are almost none, and
  ghosts change nothing. As spare capacity grows, so does the gain.
- **On Saturday, forecasting is worth about 50 vehicles.** 250 vehicles with
  ghosts wait 1.72 min on average, against 2.04 min for 300 without; 200 with
  ghosts (1.96 min) also beat 300 without. On the rainy Wednesday the same
  does not hold: 250 with ghosts (2.73 min) stay behind 300 without (2.40).
- **Shorter pickups, at the price of more empty driving.** Vehicles that are
  already near the next request drive 14–36% fewer hours to reach it
  (Saturday 300: 296 h → 191 h). But the repositioning drives cost more than
  that saves: total empty driving (to pickups plus to ghosts) rises by 33–78%
  (Saturday 250: 314 h → 559 h). Every minute of waiting saved here is
  bought with extra vehicle-hours on the road.

<img src="media/ghosts-hourly.png" width="1000" alt="Mean wait by hour of the day with and without ghosts, 300 vehicles, Wednesday and Saturday" />

By hour, at 300 vehicles: the lines coincide overnight — the forecast rounds
to zero ghosts per zone when demand is a few requests an hour — and separate
through the day, most clearly in the weekday morning build-up (07–11h) and
across the whole Saturday afternoon. The spikes at 00h and 05h on Saturday
are identical with and without ghosts: the first is the cold start (every run
places the fleet at random at midnight, when Friday-night demand is still
high), the second a handful of requests with long waits in a near-empty hour.

## Limitations and next steps

- **Repositioning is not cost-aware.** The policy moves a vehicle whenever a
  ghost is open and within 5 minutes, regardless of how many idle vehicles the
  zone already has nearby or how likely the ghost is to turn real. The
  empty-driving bill above is the result. A threshold on expected benefit,
  a smaller lookahead, or a per-zone deficit (forecast minus idle supply)
  instead of raw forecast would trade some of the wait reduction for far
  fewer drives; none of these knobs was tuned.
- **A repositioning vehicle cannot be redirected.** It is unavailable until it
  reaches its ghost, even if a real request appears next to it. Tracking
  positions mid-leg would allow pre-emption.
- **The simulation is idealised.** Constant road speeds, no traffic, drivers
  who always follow instructions, one seed per configuration, two days.
- **Matching cost under overload.** With queues of hundreds of requests the
  engine spends most of each tick on reversed Dijkstra searches, one per
  pending request; the Wednesday 150-vehicle replays took ~75 minutes each.
  Those searches are independent and could run in parallel within a tick.
- **Not yet live.** The API's tick loop does not send ghosts, and the
  frontend does not draw them; the replay script is the only client so far.
