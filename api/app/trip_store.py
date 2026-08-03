import logging
import os
from typing import Optional

import aiomysql

logger = logging.getLogger(__name__)

MYSQL_HOST = os.getenv("MYSQL_HOST", "127.0.0.1")
MYSQL_PORT = int(os.getenv("MYSQL_PORT", "3306"))
MYSQL_USER = os.getenv("MYSQL_USER", "root")
MYSQL_PASSWORD = os.getenv("MYSQL_PASSWORD", "")
MYSQL_DB = os.getenv("MYSQL_DB", "ghostfleet")


class TripStore:
    """Persists the trip lifecycle (db/schema.sql `trips` table); every write swallows its own errors."""

    def __init__(
        self,
        host: str = MYSQL_HOST,
        port: int = MYSQL_PORT,
        user: str = MYSQL_USER,
        password: str = MYSQL_PASSWORD,
        db: str = MYSQL_DB,
    ):
        self._host = host
        self._port = port
        self._user = user
        self._password = password
        self._db = db
        self._pool: Optional[aiomysql.Pool] = None

    async def connect(self) -> None:
        try:
            self._pool = await aiomysql.create_pool(
                host=self._host,
                port=self._port,
                user=self._user,
                password=self._password,
                db=self._db,
                autocommit=True,
            )
        except Exception as exc:
            logger.warning("MySQL unavailable, trip persistence disabled: %s", exc)
            self._pool = None

    async def close(self) -> None:
        if self._pool is None:
            return
        self._pool.close()
        await self._pool.wait_closed()

    async def record_requested(self, request: dict) -> None:
        await self._execute(
            """
            INSERT INTO trips
                (request_id, origin_lat, origin_lon, destination_lat, destination_lon,
                 status, requested_at)
            VALUES (%s, %s, %s, %s, %s, 'requested', NOW(3))
            """,
            (
                str(request["request_id"]),
                request["lat"],
                request["lon"],
                request["destination_lat"],
                request["destination_lon"],
            ),
        )

    async def record_assigned(self, request_id: int, vehicle_id: int) -> None:
        await self._execute(
            "UPDATE trips SET status='assigned', vehicle_id=%s, assigned_at=NOW(3) "
            "WHERE request_id=%s",
            (str(vehicle_id), str(request_id)),
        )

    async def record_picked_up(self, request_id: int) -> None:
        await self._execute(
            "UPDATE trips SET status='picked_up', pickup_at=NOW(3) WHERE request_id=%s",
            (str(request_id),),
        )

    async def record_completed(self, request_id: int, distance_m: float) -> None:
        await self._execute(
            "UPDATE trips SET status='completed', dropoff_at=NOW(3), distance_m=%s "
            "WHERE request_id=%s",
            (distance_m, str(request_id)),
        )

    async def record_tick_events(self, tick_result: dict) -> None:
        for assignment in tick_result.get("assignments", []):
            await self.record_assigned(assignment["request_id"], assignment["vehicle_id"])
        for pickup in tick_result.get("pickups", []):
            await self.record_picked_up(pickup["request_id"])
        for completion in tick_result.get("completions", []):
            await self.record_completed(completion["request_id"], completion["distance_m"])

    async def _execute(self, query: str, params: tuple) -> None:
        if self._pool is None:
            return
        try:
            async with self._pool.acquire() as conn:
                async with conn.cursor() as cursor:
                    await cursor.execute(query, params)
        except Exception as exc:
            logger.warning("trip persistence write failed: %s", exc)
