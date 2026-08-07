from contextlib import asynccontextmanager
from typing import AsyncIterator

from fastapi import Depends, FastAPI, HTTPException, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

from .dispatch_client import DispatchEngineClient, DispatchEngineError
from .metrics import MetricsCollector
from .tick_loop import TickLoop
from .trip_store import TripStore
from .ws_manager import ConnectionManager

_dispatch_client = DispatchEngineClient()
_ws_manager = ConnectionManager()
_trip_store = TripStore()
_metrics = MetricsCollector()
_tick_loop = TickLoop(
    _dispatch_client, on_tick=_ws_manager.broadcast, trip_store=_trip_store, metrics=_metrics
)


def get_dispatch_client() -> DispatchEngineClient:
    return _dispatch_client


def get_tick_loop() -> TickLoop:
    return _tick_loop


def get_ws_manager() -> ConnectionManager:
    return _ws_manager


def get_trip_store() -> TripStore:
    return _trip_store


def get_metrics() -> MetricsCollector:
    return _metrics


@asynccontextmanager
async def lifespan(app: FastAPI) -> AsyncIterator[None]:
    await _trip_store.connect()
    _tick_loop.start()
    yield
    await _tick_loop.stop()
    await _dispatch_client.aclose()
    await _trip_store.close()


app = FastAPI(title="ghostfleet-api", lifespan=lifespan)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["http://localhost:5173"],
    allow_methods=["*"],
    allow_headers=["*"],
)


class VehicleIn(BaseModel):
    vehicle_id: int
    node_id: int


class RequestIn(BaseModel):
    request_id: int
    node_id: int


@app.get("/health")
def health() -> dict:
    return {"status": "ok", "service": "api"}


@app.post("/vehicle")
async def add_vehicle(
    vehicle: VehicleIn, client: DispatchEngineClient = Depends(get_dispatch_client)
) -> dict:
    return await _forward(client.add_vehicle(vehicle.vehicle_id, vehicle.node_id))


@app.post("/request")
async def add_request(
    request: RequestIn,
    client: DispatchEngineClient = Depends(get_dispatch_client),
    trip_store: TripStore = Depends(get_trip_store),
    metrics: MetricsCollector = Depends(get_metrics),
) -> dict:
    result = await _forward(client.add_request(request.request_id, request.node_id))
    await trip_store.record_requested(result)
    metrics.record_requested(request.request_id)
    return result


@app.delete("/vehicle/{vehicle_id}")
async def remove_vehicle(
    vehicle_id: int, client: DispatchEngineClient = Depends(get_dispatch_client)
) -> dict:
    return await _forward(client.remove_vehicle(vehicle_id))


@app.get("/random-node")
async def random_node(client: DispatchEngineClient = Depends(get_dispatch_client)) -> dict:
    return await _forward(client.random_node())


@app.post("/clear")
async def clear(
    client: DispatchEngineClient = Depends(get_dispatch_client),
    metrics: MetricsCollector = Depends(get_metrics),
) -> dict:
    result = await _forward(client.clear())
    metrics.clear_pending()
    return result


@app.post("/tick")
async def tick(client: DispatchEngineClient = Depends(get_dispatch_client)) -> dict:
    return await _forward(client.tick())


@app.get("/state")
async def state(client: DispatchEngineClient = Depends(get_dispatch_client)) -> dict:
    return await _forward(client.state())


@app.get("/nearest-node")
async def nearest_node(
    lat: float, lon: float, client: DispatchEngineClient = Depends(get_dispatch_client)
) -> dict:
    return await _forward(client.nearest_node(lat, lon))


@app.get("/tick/status")
async def tick_status(loop: TickLoop = Depends(get_tick_loop)) -> dict:
    return loop.snapshot()


@app.get("/metrics")
async def metrics(metrics: MetricsCollector = Depends(get_metrics)) -> dict:
    return metrics.snapshot()


@app.websocket("/ws")
async def state_ws(
    websocket: WebSocket,
    client: DispatchEngineClient = Depends(get_dispatch_client),
    manager: ConnectionManager = Depends(get_ws_manager),
) -> None:
    await manager.connect(websocket)
    try:
        await websocket.send_json(await client.state())
    except DispatchEngineError:
        pass
    try:
        while True:
            await websocket.receive_text()
    except WebSocketDisconnect:
        pass
    finally:
        manager.disconnect(websocket)


async def _forward(call) -> dict:
    try:
        return await call
    except DispatchEngineError as exc:
        raise HTTPException(status_code=exc.status_code, detail=exc.detail) from exc
