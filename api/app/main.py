from contextlib import asynccontextmanager
from typing import AsyncIterator

from fastapi import Depends, FastAPI, HTTPException
from pydantic import BaseModel

from .dispatch_client import DispatchEngineClient, DispatchEngineError

_dispatch_client = DispatchEngineClient()


def get_dispatch_client() -> DispatchEngineClient:
    return _dispatch_client


@asynccontextmanager
async def lifespan(app: FastAPI) -> AsyncIterator[None]:
    yield
    await _dispatch_client.aclose()


app = FastAPI(title="ghostfleet-api", lifespan=lifespan)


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


async def _forward(call) -> dict:
    try:
        return await call
    except DispatchEngineError as exc:
        raise HTTPException(status_code=exc.status_code, detail=exc.detail) from exc
