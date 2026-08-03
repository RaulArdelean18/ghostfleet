import asyncio

from app.trip_store import TripStore


class _FakeCursor:
    def __init__(self, calls: list, fail: bool = False):
        self._calls = calls
        self._fail = fail

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc):
        return False

    async def execute(self, query, params):
        if self._fail:
            raise RuntimeError("connection lost")
        self._calls.append((query, params))


class _FakeConn:
    def __init__(self, calls: list, fail: bool = False):
        self._calls = calls
        self._fail = fail

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc):
        return False

    def cursor(self):
        return _FakeCursor(self._calls, fail=self._fail)


class _FakePool:
    def __init__(self, fail: bool = False):
        self.calls: list = []
        self._fail = fail

    def acquire(self):
        return _FakeConn(self.calls, fail=self._fail)


def _store_with_pool(pool) -> TripStore:
    store = TripStore()
    store._pool = pool
    return store


def test_record_requested_inserts_a_row():
    pool = _FakePool()
    store = _store_with_pool(pool)

    asyncio.run(
        store.record_requested(
            {
                "request_id": 10,
                "lat": 46.77,
                "lon": 23.59,
                "destination_lat": 46.78,
                "destination_lon": 23.60,
            }
        )
    )

    assert len(pool.calls) == 1
    query, params = pool.calls[0]
    assert "INSERT INTO trips" in query
    assert params == ("10", 46.77, 23.59, 46.78, 23.60)


def test_record_tick_events_writes_assigned_then_picked_up_then_completed():
    pool = _FakePool()
    store = _store_with_pool(pool)

    asyncio.run(
        store.record_tick_events(
            {
                "assignments": [{"vehicle_id": 1, "request_id": 10, "eta_s": 5.0}],
                "pickups": [{"vehicle_id": 1, "request_id": 10, "eta_s": 20.0}],
                "completions": [{"vehicle_id": 1, "request_id": 10, "distance_m": 500.0}],
            }
        )
    )

    assert len(pool.calls) == 3
    assert "status='assigned'" in pool.calls[0][0]
    assert pool.calls[0][1] == ("1", "10")
    assert "status='picked_up'" in pool.calls[1][0]
    assert pool.calls[1][1] == ("10",)
    assert "status='completed'" in pool.calls[2][0]
    assert pool.calls[2][1] == (500.0, "10")


def test_record_tick_events_with_no_events_writes_nothing():
    pool = _FakePool()
    store = _store_with_pool(pool)

    asyncio.run(store.record_tick_events({"assignments": [], "pickups": [], "completions": []}))

    assert pool.calls == []


def test_a_failed_write_is_swallowed_not_raised():
    store = _store_with_pool(_FakePool(fail=True))

    asyncio.run(store.record_picked_up(10))  # must not raise


def test_recording_without_a_connected_pool_is_a_no_op():
    store = TripStore()  # connect() never called

    asyncio.run(store.record_completed(10, 500.0))  # must not raise
