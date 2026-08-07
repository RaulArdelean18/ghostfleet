from fastapi.testclient import TestClient

from app.dispatch_client import DispatchEngineError
from app.main import app, get_dispatch_client, get_metrics, get_tick_loop, get_trip_store
from app.metrics import MetricsCollector


class FakeDispatchClient:
    def __init__(self):
        self.tick_response = {"assignments": []}
        self.state_response = {"vehicles": [], "requests": []}
        self.fail_with: DispatchEngineError | None = None

    async def add_vehicle(self, vehicle_id, node_id):
        if self.fail_with:
            raise self.fail_with
        return {"vehicle_id": vehicle_id, "node_id": node_id, "status": "idle"}

    async def add_request(self, request_id, node_id):
        if self.fail_with:
            raise self.fail_with
        return {
            "request_id": request_id,
            "node_id": node_id,
            "lat": 46.77,
            "lon": 23.59,
            "destination_node_id": node_id + 1,
            "destination_lat": 46.78,
            "destination_lon": 23.60,
            "distance_m": 500.0,
            "status": "pending",
        }

    async def tick(self):
        return self.tick_response

    async def state(self):
        return self.state_response

    async def nearest_node(self, lat, lon):
        if self.fail_with:
            raise self.fail_with
        return {"node_id": 1, "lat": lat, "lon": lon}

    async def remove_vehicle(self, vehicle_id):
        if self.fail_with:
            raise self.fail_with
        return {"vehicle_id": vehicle_id, "removed": True}

    async def random_node(self):
        if self.fail_with:
            raise self.fail_with
        return {"node_id": 1, "lat": 46.77, "lon": 23.59}

    async def clear(self):
        if self.fail_with:
            raise self.fail_with
        return {"vehicles_removed": 2, "requests_removed": 3}


class FakeTripStore:
    def __init__(self):
        self.requested: list[dict] = []

    async def record_requested(self, request: dict) -> None:
        self.requested.append(request)


def make_client() -> tuple[TestClient, FakeDispatchClient]:
    fake = FakeDispatchClient()
    app.dependency_overrides[get_dispatch_client] = lambda: fake
    app.dependency_overrides[get_trip_store] = lambda: FakeTripStore()
    return TestClient(app), fake


def test_add_vehicle_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.post("/vehicle", json={"vehicle_id": 1, "node_id": 100})
    assert response.status_code == 200
    assert response.json() == {"vehicle_id": 1, "node_id": 100, "status": "idle"}


def test_add_request_forwards_to_dispatch_engine():
    client, fake = make_client()
    response = client.post("/request", json={"request_id": 10, "node_id": 200})
    assert response.status_code == 200
    assert response.json() == {
        "request_id": 10,
        "node_id": 200,
        "lat": 46.77,
        "lon": 23.59,
        "destination_node_id": 201,
        "destination_lat": 46.78,
        "destination_lon": 23.60,
        "distance_m": 500.0,
        "status": "pending",
    }


def test_add_request_persists_the_trip():
    fake = FakeDispatchClient()
    trip_store = FakeTripStore()
    app.dependency_overrides[get_dispatch_client] = lambda: fake
    app.dependency_overrides[get_trip_store] = lambda: trip_store
    client = TestClient(app)

    response = client.post("/request", json={"request_id": 10, "node_id": 200})

    assert response.status_code == 200
    assert len(trip_store.requested) == 1
    assert trip_store.requested[0]["request_id"] == 10
    assert trip_store.requested[0]["destination_lat"] == 46.78


def test_tick_returns_dispatch_engine_assignments():
    client, fake = make_client()
    fake.tick_response = {"assignments": [{"vehicle_id": 1, "request_id": 10, "eta_s": 42.0}]}
    response = client.post("/tick")
    assert response.status_code == 200
    assert response.json() == fake.tick_response


def test_state_returns_dispatch_engine_state():
    client, fake = make_client()
    fake.state_response = {"vehicles": [{"vehicle_id": 1}], "requests": []}
    response = client.get("/state")
    assert response.status_code == 200
    assert response.json() == fake.state_response


def test_nearest_node_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.get("/nearest-node", params={"lat": 46.77, "lon": 23.59})
    assert response.status_code == 200
    assert response.json() == {"node_id": 1, "lat": 46.77, "lon": 23.59}


def test_remove_vehicle_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.delete("/vehicle/1")
    assert response.status_code == 200
    assert response.json() == {"vehicle_id": 1, "removed": True}


def test_random_node_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.get("/random-node")
    assert response.status_code == 200
    assert response.json() == {"node_id": 1, "lat": 46.77, "lon": 23.59}


def test_clear_forwards_and_resets_pending_metrics():
    client, _ = make_client()
    metrics = MetricsCollector()
    metrics.record_requested(10, now=100.0)
    app.dependency_overrides[get_metrics] = lambda: metrics

    response = client.post("/clear")

    assert response.status_code == 200
    assert response.json() == {"vehicles_removed": 2, "requests_removed": 3}
    assert metrics.snapshot()["pending_requests"] == 0


def test_dispatch_engine_error_propagates_as_http_error():
    client, fake = make_client()
    fake.fail_with = DispatchEngineError(400, "unknown node_id")
    response = client.post("/vehicle", json={"vehicle_id": 1, "node_id": 999})
    assert response.status_code == 400
    assert response.json()["detail"] == "unknown node_id"


def test_tick_status_returns_loop_snapshot():
    fake_client, _ = make_client()
    snapshot = {"running": True, "interval_s": 2.0, "tick_count": 3, "last_tick_at": 123.0,
                "last_result": {"assignments": []}, "last_error": None}
    app.dependency_overrides[get_tick_loop] = lambda: _FakeTickLoop(snapshot)
    response = fake_client.get("/tick/status")
    assert response.status_code == 200
    assert response.json() == snapshot


def test_metrics_endpoint_returns_metrics_snapshot():
    client, _ = make_client()
    metrics = MetricsCollector()
    metrics.record_requested(10, now=100.0)
    metrics.record_tick_events(
        {"assignments": [{"vehicle_id": 1, "request_id": 10, "eta_s": 42.0}]}, now=104.0
    )
    app.dependency_overrides[get_metrics] = lambda: metrics

    response = client.get("/metrics")

    assert response.status_code == 200
    body = response.json()
    assert body["assignment_count"] == 1
    assert body["wait_time_s"]["avg"] == 4.0


class _FakeTickLoop:
    def __init__(self, snapshot: dict):
        self._snapshot = snapshot

    def snapshot(self) -> dict:
        return self._snapshot
