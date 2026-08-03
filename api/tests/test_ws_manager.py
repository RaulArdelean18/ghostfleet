import asyncio

from app.ws_manager import ConnectionManager


class FakeWebSocket:
    def __init__(self, on_send=None):
        self.accepted = False
        self.sent: list[dict] = []
        self._on_send = on_send

    async def accept(self):
        self.accepted = True

    async def send_json(self, message):
        if self._on_send:
            await self._on_send()
        self.sent.append(message)


def test_broadcast_sends_to_every_connected_client():
    manager = ConnectionManager()
    a, b = FakeWebSocket(), FakeWebSocket()

    async def scenario():
        await manager.connect(a)
        await manager.connect(b)
        await manager.broadcast({"hello": "world"})

    asyncio.run(scenario())

    assert a.sent == [{"hello": "world"}]
    assert b.sent == [{"hello": "world"}]


def test_broadcast_drops_a_client_whose_send_raises():
    manager = ConnectionManager()
    good = FakeWebSocket()
    bad = FakeWebSocket()

    async def failing_send():
        raise ConnectionError("closed")

    bad._on_send = failing_send

    async def scenario():
        await manager.connect(good)
        await manager.connect(bad)
        await manager.broadcast({"hello": "world"})

    asyncio.run(scenario())

    assert good.sent == [{"hello": "world"}]


def test_broadcast_tolerates_a_connect_that_arrives_mid_broadcast():
    # Regression test: a concurrent connect() used to mutate `_connections` mid-iteration.
    manager = ConnectionManager()
    latecomer = FakeWebSocket()

    async def connect_another_client_mid_send():
        await manager.connect(latecomer)

    first = FakeWebSocket(on_send=connect_another_client_mid_send)

    async def scenario():
        await manager.connect(first)
        await manager.broadcast({"hello": "world"})  # must not raise

    asyncio.run(scenario())

    assert first.sent == [{"hello": "world"}]
