from contextlib import asynccontextmanager
from typing import AsyncIterator

from fastapi import Depends, FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

from .dispatch_client import DispatchEngineClient, DispatchEngineError
from .tick_loop import TickLoop

_dispatch_client = DispatchEngineClient()
_tick_loop = TickLoop(_dispatch_client)


def get_dispatch_client() -> DispatchEngineClient:
    return _dispatch_client


def get_tick_loop() -> TickLoop:
    return _tick_loop


@asynccontextmanager
async def lifespan(app: FastAPI) -> AsyncIterator[None]:
    _tick_loop.start()
    yield
    await _tick_loop.stop()
    await _dispatch_client.aclose()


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
    request: RequestIn, client: DispatchEngineClient = Depends(get_dispatch_client)
) -> dict:
    return await _forward(client.add_request(request.request_id, request.node_id))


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


async def _forward(call) -> dict:
    try:
        return await call
    except DispatchEngineError as exc:
        raise HTTPException(status_code=exc.status_code, detail=exc.detail) from exc
