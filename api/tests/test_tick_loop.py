import asyncio

from app.dispatch_client import DispatchEngineError
from app.tick_loop import TickLoop


class FakeClient:
    def __init__(self):
        self.calls = 0
        self.fail_with: DispatchEngineError | None = None
        self.tick_response = {"assignments": []}

    async def tick(self):
        self.calls += 1
        if self.fail_with:
            raise self.fail_with
        return self.tick_response


async def _run_for(loop: TickLoop, seconds: float) -> None:
    loop.start()
    await asyncio.sleep(seconds)
    await loop.stop()


def test_ticks_repeatedly_on_interval():
    fake = FakeClient()
    loop = TickLoop(fake, interval_s=0.01)

    asyncio.run(_run_for(loop, 0.05))

    assert fake.calls >= 2
    assert loop.tick_count == fake.calls
    assert loop.last_result == {"assignments": []}
    assert loop.last_error is None


def test_stop_cancels_the_background_task():
    fake = FakeClient()
    loop = TickLoop(fake, interval_s=0.01)

    async def scenario():
        loop.start()
        await asyncio.sleep(0.03)
        await loop.stop()
        calls_after_stop = fake.calls
        await asyncio.sleep(0.03)
        return calls_after_stop

    calls_after_stop = asyncio.run(scenario())

    assert not loop.running
    assert fake.calls == calls_after_stop


def test_a_failed_tick_does_not_kill_the_loop():
    fake = FakeClient()
    fake.fail_with = DispatchEngineError(502, "dispatch engine unreachable")
    loop = TickLoop(fake, interval_s=0.01)

    asyncio.run(_run_for(loop, 0.05))

    assert fake.calls >= 2
    assert loop.last_error == "dispatch engine unreachable"
    assert loop.last_result is None


def test_snapshot_reports_loop_state():
    fake = FakeClient()
    loop = TickLoop(fake, interval_s=0.01)

    asyncio.run(_run_for(loop, 0.03))

    snapshot = loop.snapshot()
    assert snapshot["running"] is False
    assert snapshot["interval_s"] == 0.01
    assert snapshot["tick_count"] >= 1
    assert snapshot["last_tick_at"] is not None
