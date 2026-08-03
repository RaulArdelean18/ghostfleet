from fastapi.testclient import TestClient

from app.dispatch_client import DispatchEngineError
from app.main import app, get_dispatch_client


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
        return {"request_id": request_id, "node_id": node_id, "status": "pending"}

    async def tick(self):
        return self.tick_response

    async def state(self):
        return self.state_response


def make_client() -> tuple[TestClient, FakeDispatchClient]:
    fake = FakeDispatchClient()
    app.dependency_overrides[get_dispatch_client] = lambda: fake
    return TestClient(app), fake


def test_add_vehicle_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.post("/vehicle", json={"vehicle_id": 1, "node_id": 100})
    assert response.status_code == 200
    assert response.json() == {"vehicle_id": 1, "node_id": 100, "status": "idle"}


def test_add_request_forwards_to_dispatch_engine():
    client, _ = make_client()
    response = client.post("/request", json={"request_id": 10, "node_id": 200})
    assert response.status_code == 200
    assert response.json() == {"request_id": 10, "node_id": 200, "status": "pending"}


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


def test_dispatch_engine_error_propagates_as_http_error():
    client, fake = make_client()
    fake.fail_with = DispatchEngineError(400, "unknown node_id")
    response = client.post("/vehicle", json={"vehicle_id": 1, "node_id": 999})
    assert response.status_code == 400
    assert response.json()["detail"] == "unknown node_id"
