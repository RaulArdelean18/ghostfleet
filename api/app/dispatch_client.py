import os

import httpx

DISPATCH_ENGINE_URL = os.getenv("DISPATCH_ENGINE_URL", "http://localhost:8080")


class DispatchEngineError(Exception):
    def __init__(self, status_code: int, detail: str):
        super().__init__(detail)
        self.status_code = status_code
        self.detail = detail


class DispatchEngineClient:
    def __init__(self, base_url: str = DISPATCH_ENGINE_URL):
        self._client = httpx.AsyncClient(base_url=base_url, timeout=5.0)

    async def add_vehicle(self, vehicle_id: int, node_id: int) -> dict:
        return await self._post("/vehicle", {"vehicle_id": vehicle_id, "node_id": node_id})

    async def add_request(self, request_id: int, node_id: int) -> dict:
        return await self._post("/request", {"request_id": request_id, "node_id": node_id})

    async def remove_vehicle(self, vehicle_id: int) -> dict:
        return await self._delete("/vehicle", {"vehicle_id": vehicle_id})

    async def clear(self) -> dict:
        return await self._post("/clear", {})

    async def tick(self) -> dict:
        return await self._post("/tick", {})

    async def state(self) -> dict:
        return await self._get("/state")

    async def nearest_node(self, lat: float, lon: float) -> dict:
        return await self._get("/nearest-node", params={"lat": lat, "lon": lon})

    async def random_node(self) -> dict:
        return await self._get("/random-node")

    async def aclose(self) -> None:
        await self._client.aclose()

    async def _post(self, path: str, body: dict) -> dict:
        try:
            response = await self._client.post(path, json=body)
        except httpx.RequestError as exc:
            raise DispatchEngineError(502, f"dispatch engine unreachable: {exc}") from exc
        return self._parse(response)

    async def _get(self, path: str, params: dict | None = None) -> dict:
        try:
            response = await self._client.get(path, params=params)
        except httpx.RequestError as exc:
            raise DispatchEngineError(502, f"dispatch engine unreachable: {exc}") from exc
        return self._parse(response)

    async def _delete(self, path: str, body: dict) -> dict:
        try:
            response = await self._client.request("DELETE", path, json=body)
        except httpx.RequestError as exc:
            raise DispatchEngineError(502, f"dispatch engine unreachable: {exc}") from exc
        return self._parse(response)

    @staticmethod
    def _parse(response: httpx.Response) -> dict:
        data = response.json()
        if response.status_code >= 400:
            raise DispatchEngineError(response.status_code, data.get("error", "dispatch engine error"))
        return data
