# Next-hour demand forecasting per zone

Given everything known when an hour starts, predict how many pickups each
spatial unit will see during that hour. This is the input for ghost requests:
idle vehicles are steered towards units whose forecast exceeds the supply
already there. The units are the 20 Ward demand zones from
[`demand-zones.md`](demand-zones.md), compared against fixed H3 grids.

Reproduce (after `cluster_zones.py`):

```
python scripts/forecast_zones.py           # figures below + result table
```

## Setup

**Data.** The 42-day synthetic history (679,984 requests, seed `42`),
aggregated to pickups per unit per hour. Rain is a per-day flag; four of the
14 held-out days are rainy.

**Split by time, never shuffled.**

| Weeks | Days | Role |
|---|---|---|
| 1 | 2026-01-05 .. 01-11 | history only, feeds the lag features |
| 2–4 | 01-12 .. 02-01 | training (week 4 doubles as early-stopping validation) |
| 5–6 | 02-02 .. 02-15 | held out, 6,720 zone-hours |

**Units.** Ward zones (20) against the H3 cells that contain the same hexes
at resolution 7 (24 cells, the closest fixed-grid match in count) and
resolution 8 (113 cells).

**Features** (`api/app/demand/forecast.py`), all computable at the start of
hour *t*:

| Feature | Meaning |
|---|---|
| `lag1`, `lag2`, `lag3`, `lag24`, `lag168`, `lag336` | pickups 1, 2, 3 hours, 1 day, 1 and 2 weeks earlier |
| `recent3` | mean of the last three hours |
| `hist_mean` | mean of the same hour-of-week over all earlier weeks |
| `recent_vs_usual` | last three hours relative to their usual level |
| `today_vs_usual` | today so far relative to its usual level (from 03:00) |
| `hour`, `weekday`, `weekend` | calendar |
| `rain` | today's rain flag, treated as a known forecast |
| `event` | a scheduled event touches the unit this hour |
| `unit` | unit id, categorical |

A unit test asserts that no feature can read the target hour itself.

**Methods.**

- *Same hour last week*: `ŷ = y(t − 168)`.
- *Historical hour-of-week mean*: the average of that hour across all earlier
  weeks.
- *LightGBM*: one gradient-boosted tree model across all units, Poisson
  objective (the target is a count), learning rate 0.05, 31 leaves; the
  number of trees is set by early stopping on week 4 (~280), then the model
  is refit on weeks 2–4.
- *Oracle*: the simulator's true expected rate for each unit-hour, including
  the realised day factor and scheduled events. What remains is Poisson
  noise in the arrivals, which no forecaster can predict, so its error is the
  **noise floor**. Only computable because the data is synthetic; as a check,
  its total is within 0.03% of the observed total, and the standardised
  residuals `(y − λ)/√λ` have mean 0.01 and variance 0.99, as Poisson
  arrivals should.

**Metric.** WAPE = Σ|y − ŷ| / Σy over all held-out unit-hours — the share
of demand mispredicted. It is comparable across unit schemes of different
size, unlike MAE.

## Results

<img src="media/forecast-wape.png" width="850" alt="Forecast error (WAPE) per unit scheme and method, with the oracle noise floor marked" />

| Units | Pickups / unit-hour | Method | WAPE | MAE | RMSE | WAPE rainy days | WAPE dry days |
|---|---|---|---|---|---|---|---|
| Ward zones (20) | 32.9 | Same hour last week | 24.5% | 8.06 | 15.16 | 23.7% | 24.9% |
| | | Historical hour-of-week mean | 17.8% | 5.83 | 10.80 | 16.3% | 18.5% |
| | | **LightGBM** | **15.2%** | **4.99** | **9.36** | **15.5%** | **15.0%** |
| | | *Oracle (noise floor)* | *11.7%* | *3.83* | *5.61* | *10.6%* | *12.2%* |
| H3 res-7 (24) | 27.4 | Same hour last week | 23.9% | 6.54 | 15.50 | 23.5% | 24.1% |
| | | Historical hour-of-week mean | 17.3% | 4.73 | 10.86 | 15.9% | 18.0% |
| | | **LightGBM** | **14.6%** | **3.99** | **8.83** | **15.4%** | **14.1%** |
| | | *Oracle (noise floor)* | *10.9%* | *2.98* | *5.17* | *10.1%* | *11.2%* |
| H3 res-8 (113) | 5.8 | Same hour last week | 38.6% | 2.24 | 5.29 | 35.3% | 40.3% |
| | | Historical hour-of-week mean | 29.6% | 1.72 | 3.88 | 26.8% | 31.0% |
| | | **LightGBM** | **28.9%** | **1.68** | **3.79** | **30.1%** | **28.2%** |
| | | *Oracle (noise floor)* | *24.1%* | *1.40* | *2.38* | *22.3%* | *25.0%* |

### Reading the results

- **LightGBM beats both baselines on every unit scheme.** On the Ward zones
  it cuts WAPE from 17.8% (best baseline) to 15.2%, and from 24.5% for the
  naive "same hour last week".
- **Measured against what is achievable, it closes ~43% of the reducible
  error.** Between the best baseline (17.8%) and the noise floor (11.7%) lie
  6.1 points; LightGBM recovers 2.6 of them on zones and 2.7 of 6.4 on res-7
  cells. On res-8 cells it recovers only 0.7 of 5.5: with ~6 pickups per
  cell-hour the recent-hour signal is mostly noise, which is the sparsity
  problem zones exist to fix.
- **Coarse units are what make forecasting work.** Every method is ~2x worse
  on res-8 cells than on zones or res-7 cells, and even the oracle cannot
  get below 24% there.
- **Ward zones do not beat a fixed grid of similar size on accuracy.** H3
  res-7 cells come out 0.6 points better with LightGBM — and 0.8 points
  better at the noise floor, so the gap is in how predictable the units are
  by construction, not in what the model learns. The case for the zones
  rests on what the grid lacks: boundaries that follow behaviour (homes vs
  offices), no cells straddling unrelated areas, and zones sized to their
  demand. Accuracy alone would favour the simpler grid.

### Where the gain comes from

<img src="media/forecast-importance.png" width="620" alt="LightGBM split-gain share per feature for the zone model" />

`hist_mean` carries ~91% of the split gain: the city's weekly rhythm is by
far the strongest signal, which is also why the historical mean is a strong
baseline. The model's advantage comes from the next tier — `lag168`, and
`today_vs_usual` (2%), which tells it today is running hot or cold. Adding
`today_vs_usual` alone took the zone WAPE from 16.5% to 15.2%, and the
rainy-day WAPE from 18.9% (worse than the historical mean) to 15.5%.

<img src="media/forecast-week.png" width="1000" alt="Actual hourly pickups against LightGBM and same-hour-last-week forecasts for three zones over the first held-out week" />

The first held-out week for the busiest zone (00), a residential zone (03) and a
smaller work-area zone (11). The
naive forecast replays last week, including its noise and last Sunday's
level; LightGBM follows the weekly shape and adjusts the level within the
day — Sunday 8 February, a rainy day, is the clearest case.

## Limitations

- **Events are not learned.** Hours touched by a scheduled event are
  forecast at ~80% WAPE by every method against ~5% for the oracle, and the
  `event` feature has zero importance: the only event before the held-out
  period falls in week 1, which only feeds lags, so the model never saw one.
  A longer history with more events, and the expected attendance as a
  feature, would be needed.
- **Synthetic data.** The demand is generated from stationary weekly curves
  plus day-level noise, so the weekly mean is unusually dominant and the
  achievable error is known exactly. Real demand adds trends, holidays and
  weather effects at hourly scale.
- **One horizon.** Only next-hour forecasts are evaluated; repositioning may
  want 15-minute buckets or a 2–3 hour lookahead.
