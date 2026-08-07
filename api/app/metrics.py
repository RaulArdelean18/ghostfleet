import logging
import time
from collections import deque
from typing import Deque, Optional

logger = logging.getLogger(__name__)

_MAX_SAMPLES = 500


class MetricsCollector:
    """In-memory rolling metrics: request wait times, assignment counts, ETAs."""

    def __init__(self, max_samples: int = _MAX_SAMPLES):
        self._requested_at: dict[int, float] = {}
        self.assignment_count = 0
        self.wait_times_s: Deque[float] = deque(maxlen=max_samples)
        self.etas_s: Deque[float] = deque(maxlen=max_samples)

    def record_requested(self, request_id: int, now: Optional[float] = None) -> None:
        self._requested_at[request_id] = now if now is not None else time.time()

    def clear_pending(self) -> None:
        """Drop wait-time tracking for requests that no longer exist (map cleared)."""
        self._requested_at.clear()

    def record_tick_events(self, tick_result: dict, now: Optional[float] = None) -> None:
        assignments = tick_result.get("assignments", [])
        if not assignments:
            return
        now = now if now is not None else time.time()
        for assignment in assignments:
            self.assignment_count += 1
            self.etas_s.append(assignment["eta_s"])
            requested_at = self._requested_at.pop(assignment["request_id"], None)
            if requested_at is not None:
                self.wait_times_s.append(now - requested_at)
        logger.info(
            "%d new assignment(s), %d total, avg wait %.1fs, avg eta %.1fs",
            len(assignments),
            self.assignment_count,
            _avg(self.wait_times_s),
            _avg(self.etas_s),
        )

    def snapshot(self) -> dict:
        return {
            "assignment_count": self.assignment_count,
            "pending_requests": len(self._requested_at),
            "wait_time_s": _stats(self.wait_times_s),
            "eta_s": _stats(self.etas_s),
        }


def _avg(samples: Deque[float]) -> float:
    return sum(samples) / len(samples) if samples else 0.0


def _stats(samples: Deque[float]) -> dict:
    if not samples:
        return {"count": 0, "avg": None, "min": None, "max": None}
    return {
        "count": len(samples),
        "avg": sum(samples) / len(samples),
        "min": min(samples),
        "max": max(samples),
    }
