import asyncio
import logging
import os
import time
from typing import Awaitable, Callable, Optional

from .dispatch_client import DispatchEngineClient, DispatchEngineError
from .metrics import MetricsCollector
from .trip_store import TripStore

logger = logging.getLogger(__name__)

TICK_INTERVAL_S = float(os.getenv("TICK_INTERVAL_S", "2.0"))


class TickLoop:
    """Repeatedly calls /tick on the dispatch engine on a fixed interval.

    A single unreachable/erroring tick must not kill the loop, since the next
    interval should still be attempted.
    """

    def __init__(
        self,
        client: DispatchEngineClient,
        interval_s: float = TICK_INTERVAL_S,
        on_tick: Optional[Callable[[dict], Awaitable[None]]] = None,
        trip_store: Optional[TripStore] = None,
        metrics: Optional[MetricsCollector] = None,
    ):
        self._client = client
        self.interval_s = interval_s
        self._on_tick = on_tick
        self._trip_store = trip_store
        self._metrics = metrics
        self._task: Optional[asyncio.Task] = None
        self.last_result: Optional[dict] = None
        self.last_error: Optional[str] = None
        self.last_tick_at: Optional[float] = None
        self.tick_count = 0

    def start(self) -> None:
        if self._task is None:
            self._task = asyncio.create_task(self._run())

    async def stop(self) -> None:
        if self._task is None:
            return
        self._task.cancel()
        try:
            await self._task
        except asyncio.CancelledError:
            pass
        self._task = None

    @property
    def running(self) -> bool:
        return self._task is not None

    def snapshot(self) -> dict:
        return {
            "running": self.running,
            "interval_s": self.interval_s,
            "tick_count": self.tick_count,
            "last_tick_at": self.last_tick_at,
            "last_result": self.last_result,
            "last_error": self.last_error,
        }

    async def _run(self) -> None:
        while True:
            await self._tick_once()
            await asyncio.sleep(self.interval_s)

    async def _tick_once(self) -> None:
        try:
            self.last_result = await self._client.tick()
            self.last_error = None
            if self._trip_store is not None:
                await self._trip_store.record_tick_events(self.last_result)
            if self._metrics is not None:
                self._metrics.record_tick_events(self.last_result)
            if self._on_tick is not None:
                state = await self._client.state()
                await self._on_tick(state)
        except DispatchEngineError as exc:
            logger.warning("tick failed: %s", exc.detail)
            self.last_error = exc.detail
        except Exception as exc:
            # Anything else (e.g. a broadcast callback raising) must not kill the background task either.
            logger.exception("tick failed unexpectedly")
            self.last_error = str(exc)
        self.tick_count += 1
        self.last_tick_at = time.time()
