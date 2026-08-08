#!/usr/bin/env python3
"""Bulk-adds vehicles/requests straight to the dispatch engine and drains them via /tick.

Bypasses the frontend's 1,000-entity cap and the Python API layer - run
against a dedicated engine instance, not one serving live traffic.

Usage: start dispatch_engine.exe, then `python scripts/fleet_load_test.py`.
Env vars: DISPATCH_ENGINE_HOST/PORT, FLEET_LOAD_TEST_VEHICLES/REQUESTS/CONCURRENCY,
DISPATCH_ENGINE_PID (optional, enables memory snapshots via PowerShell, Windows only).
"""

import http.client
import json
import os
import random
import statistics
import subprocess
import threading
import time

HOST = os.environ.get("DISPATCH_ENGINE_HOST", "localhost")
PORT = int(os.environ.get("DISPATCH_ENGINE_PORT", "8080"))
N_VEHICLES = int(os.environ.get("FLEET_LOAD_TEST_VEHICLES", "10000"))
N_REQUESTS = int(os.environ.get("FLEET_LOAD_TEST_REQUESTS", "10000"))
CONCURRENCY = int(os.environ.get("FLEET_LOAD_TEST_CONCURRENCY", "32"))
NODE_POOL_SIZE = 3000
ENGINE_PID = os.environ.get("DISPATCH_ENGINE_PID")

_local = threading.local()


def conn():
    c = getattr(_local, "conn", None)
    if c is None:
        c = http.client.HTTPConnection(HOST, PORT, timeout=30)
        _local.conn = c
    return c


def request(method, path, body=None):
    c = conn()
    payload = json.dumps(body) if body is not None else None
    headers = {"Content-Type": "application/json"} if payload is not None else {}
    try:
        c.request(method, path, body=payload, headers=headers)
        resp = c.getresponse()
        data = resp.read()
        return resp.status, json.loads(data)
    except (http.client.HTTPException, ConnectionError, OSError):
        _local.conn = None
        c2 = conn()
        c2.request(method, path, body=payload, headers=headers)
        resp = c2.getresponse()
        data = resp.read()
        return resp.status, json.loads(data)


def get_random_node():
    status, data = request("GET", "/random-node")
    assert status == 200, data
    return data["node_id"]


def fetch_node_pool(n):
    pool = [None] * n
    lock = threading.Lock()
    idx = {"i": 0}

    def worker():
        while True:
            with lock:
                i = idx["i"]
                if i >= n:
                    return
                idx["i"] += 1
            pool[i] = get_random_node()

    threads = [threading.Thread(target=worker) for _ in range(CONCURRENCY)]
    t0 = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    return pool, time.perf_counter() - t0


def run_batch(label, ids, path, key, node_pool):
    latencies = []
    lat_lock = threading.Lock()
    errors = []
    idx = {"i": 0}
    idx_lock = threading.Lock()

    def worker():
        rng = random.Random()
        local_latencies = []
        while True:
            with idx_lock:
                i = idx["i"]
                if i >= len(ids):
                    break
                idx["i"] += 1
            entity_id = ids[i]
            node_id = rng.choice(node_pool)
            t0 = time.perf_counter()
            status, data = request("POST", path, {key: entity_id, "node_id": node_id})
            dt = time.perf_counter() - t0
            local_latencies.append(dt)
            if status != 200:
                errors.append((entity_id, status, data))
        with lat_lock:
            latencies.extend(local_latencies)

    threads = [threading.Thread(target=worker) for _ in range(CONCURRENCY)]
    t0 = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    elapsed = time.perf_counter() - t0

    latencies.sort()
    n = len(latencies)
    print(f"\n=== {label} ===", flush=True)
    print(f"count={n} elapsed={elapsed:.2f}s throughput={n / elapsed:.1f}/s errors={len(errors)}", flush=True)
    if n:
        print(
            f"latency ms: mean={statistics.mean(latencies) * 1000:.2f} "
            f"median={latencies[n // 2] * 1000:.2f} "
            f"p95={latencies[int(n * 0.95)] * 1000:.2f} "
            f"max={latencies[-1] * 1000:.2f}",
            flush=True,
        )
    if errors[:5]:
        print("sample errors:", errors[:5], flush=True)
    return elapsed, latencies, errors


def drain(max_ticks=200):
    tick_times = []
    cum_assignments = 0
    cum_completions = 0
    t_start = time.perf_counter()
    for i in range(max_ticks):
        t0 = time.perf_counter()
        status, data = request("POST", "/tick")
        dt = time.perf_counter() - t0
        assert status == 200, data
        tick_times.append(dt)
        cum_assignments += len(data["assignments"])
        cum_completions += len(data["completions"])
        status2, state = request("GET", "/state")
        pending = sum(1 for r in state["requests"] if r["status"] == "pending")
        if (i + 1) % 5 == 0 or pending == 0:
            print(
                f"tick {i + 1}: this_tick_assignments={len(data['assignments'])} "
                f"tick_ms={dt * 1000:.1f} pending_remaining={pending} "
                f"cum_assignments={cum_assignments}",
                flush=True,
            )
        if pending == 0:
            break
    total = time.perf_counter() - t_start
    tick_times.sort()
    n = len(tick_times)
    print("\n=== drain summary ===", flush=True)
    print(f"ticks_to_drain={n} total_wall_s={total:.2f}", flush=True)
    print(
        f"tick latency ms: mean={statistics.mean(tick_times) * 1000:.2f} "
        f"median={tick_times[n // 2] * 1000:.2f} "
        f"p95={tick_times[int(n * 0.95)] * 1000:.2f} "
        f"max={tick_times[-1] * 1000:.2f}",
        flush=True,
    )
    print(f"cum_assignments={cum_assignments} cum_completions={cum_completions}", flush=True)
    return total, tick_times, cum_assignments


def mem_snapshot(label):
    if not ENGINE_PID:
        return None
    try:
        out = subprocess.run(
            ["powershell", "-NonInteractive", "-Command", f"(Get-Process -Id {ENGINE_PID}).WorkingSet64"],
            capture_output=True,
            text=True,
            timeout=10,
        )
        ws = int(out.stdout.strip())
        print(f"[mem] {label}: {ws / (1024 * 1024):.1f} MiB", flush=True)
        return ws
    except Exception as exc:
        print(f"[mem] {label}: failed ({exc})", flush=True)
        return None


if __name__ == "__main__":
    status, health = request("GET", "/health")
    print("health:", status, health, flush=True)
    status, state = request("GET", "/state")
    print("initial state: vehicles=%d requests=%d" % (len(state["vehicles"]), len(state["requests"])), flush=True)

    mem_snapshot("baseline")

    print(f"\nfetching a pool of {NODE_POOL_SIZE} random valid node ids...", flush=True)
    node_pool, node_fetch_s = fetch_node_pool(NODE_POOL_SIZE)
    print(f"node pool fetched in {node_fetch_s:.2f}s", flush=True)

    vehicle_ids = list(range(1, N_VEHICLES + 1))
    request_ids = list(range(1, N_REQUESTS + 1))

    v_elapsed, v_lat, v_err = run_batch(
        f"inject {N_VEHICLES} vehicles", vehicle_ids, "/vehicle", "vehicle_id", node_pool
    )
    mem_snapshot("after vehicles")

    r_elapsed, r_lat, r_err = run_batch(
        f"inject {N_REQUESTS} requests", request_ids, "/request", "request_id", node_pool
    )
    mem_snapshot("after requests")

    drain_total, tick_times, cum_assignments = drain()
    mem_snapshot("after drain")

    print("\n=== FINAL SUMMARY ===", flush=True)
    print(f"vehicles injected: {N_VEHICLES} in {v_elapsed:.2f}s ({N_VEHICLES / v_elapsed:.1f}/s)", flush=True)
    print(f"requests injected: {N_REQUESTS} in {r_elapsed:.2f}s ({N_REQUESTS / r_elapsed:.1f}/s)", flush=True)
    print(f"drain: {len(tick_times)} ticks, {drain_total:.2f}s wall, {cum_assignments} assignments", flush=True)
    print(f"end-to-end (first vehicle added -> fully drained): {v_elapsed + r_elapsed + drain_total:.2f}s", flush=True)
