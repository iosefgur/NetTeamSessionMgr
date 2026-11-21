"""Test fixtures: a real PostgreSQL database plus the FastAPI app served in-process
by uvicorn on a random port, driven by real WebSocket clients.

Database selection:
* ``TEST_DATABASE_URL`` if set is used as-is (its tables are dropped and recreated!).
* Otherwise ``DATABASE_URL`` (or the docker-compose default) is used only to
  connect to the server; tests run in a separate database named ``<db>_test``
  which is created on demand, so the development data is never touched.

If PostgreSQL is unreachable every DB-backed test is skipped with a clear reason.
"""

import asyncio
import contextlib
import json
import os
import pathlib
import socket
import urllib.error
import urllib.request
from collections.abc import AsyncIterator, Callable
from typing import Any
from urllib.parse import urlsplit, urlunsplit

import asyncpg
import pytest
import uvicorn
import websockets

import server

MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "001_init.sql"
LIBRARY_MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "002_stencil_library.sql"
LIBRARY_TABLES = "stencil_items, stencil_categories, stencil_library_seeded"
USERS_MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "003_users.sql"
USER_TABLES = "user_sessions, users"
RULES_MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "004_validation_rules.sql"
RULE_TABLES = "validation_rules, validation_rules_seeded"
PAGES_MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "005_pages.sql"
GRAPHICS_MIGRATION = pathlib.Path(__file__).resolve().parents[1] / "migrations" / "006_page_graphics.sql"
PAGE_TABLES = "pages"
TEST_PASSWORD = "test-password-123"
SEED_NODE_1 = "11111111-1111-1111-1111-111111111111"
SEED_NODE_2 = "22222222-2222-2222-2222-222222222222"
SEED_EDGE = "33333333-3333-3333-3333-333333333333"


def _with_dbname(url: str, dbname: str) -> str:
    parts = urlsplit(url)
    return urlunsplit((parts.scheme, parts.netloc, "/" + dbname, parts.query, parts.fragment))


async def _provision(base_url: str, explicit: bool) -> str:
    if explicit:
        test_url = base_url
    else:
        dbname = (urlsplit(base_url).path.lstrip("/") or "visio_graph") + "_test"
        test_url = _with_dbname(base_url, dbname)
        admin = await asyncpg.connect(base_url, timeout=5)
        try:
            exists = await admin.fetchval("SELECT 1 FROM pg_database WHERE datname = $1", dbname)
            if not exists:
                await admin.execute(f'CREATE DATABASE "{dbname}"')
        finally:
            await admin.close()
    conn = await asyncpg.connect(test_url, timeout=5)
    try:
        await conn.execute(f"DROP TABLE IF EXISTS graph_edges, graph_objects, {LIBRARY_TABLES}, {USER_TABLES}, {RULE_TABLES}, {PAGE_TABLES} CASCADE")
        await conn.execute(MIGRATION.read_text(encoding="utf-8"))
        await conn.execute(LIBRARY_MIGRATION.read_text(encoding="utf-8"))
        await conn.execute(USERS_MIGRATION.read_text(encoding="utf-8"))
        await conn.execute(RULES_MIGRATION.read_text(encoding="utf-8"))
        await conn.execute(PAGES_MIGRATION.read_text(encoding="utf-8"))
        await conn.execute(GRAPHICS_MIGRATION.read_text(encoding="utf-8"))
    finally:
        await conn.close()
    return test_url


@pytest.fixture(scope="session")
def database_url() -> str:
    explicit = os.environ.get("TEST_DATABASE_URL")
    base = explicit or os.environ.get("DATABASE_URL", server.DEFAULT_DATABASE_URL)
    try:
        return asyncio.run(_provision(base, explicit is not None))
    except (OSError, asyncio.TimeoutError, asyncpg.PostgresError) as exc:
        u = urlsplit(base)
        safe = u._replace(netloc=f"{u.hostname or ''}:{u.port or 5432}").geturl()  # no password
        pytest.skip(
            f"PostgreSQL not reachable/usable at {safe} ({type(exc).__name__}: {exc}). "
            "Start it with `docker-compose up -d db` or set TEST_DATABASE_URL."
        )


@pytest.fixture
async def db(database_url: str) -> AsyncIterator[asyncpg.Connection]:
    """Direct DB connection with the seed data restored before each test."""
    conn = await asyncpg.connect(database_url)
    await server._init_connection(conn)
    await conn.execute(f"TRUNCATE graph_edges, graph_objects, {LIBRARY_TABLES}, {USER_TABLES}, {RULE_TABLES}, {PAGE_TABLES} CASCADE")
    server.login_throttle.reset()
    seed = MIGRATION.read_text(encoding="utf-8").split("-- Seed", 1)[1].split("\n", 1)[1]
    await conn.execute(seed)
    await conn.execute(PAGES_MIGRATION.read_text(encoding="utf-8"))  # the default page
    try:
        yield conn
    finally:
        await conn.close()


class WSClient:
    """WebSocket test client that buffers every event it receives."""

    def __init__(self, ws: Any, user_id: str) -> None:
        self.ws = ws
        self.user_id = user_id
        self.inbox: list[dict[str, Any]] = []
        self.history: list[dict[str, Any]] = []
        self._new = asyncio.Event()
        self._reader = asyncio.create_task(self._read())

    async def _read(self) -> None:
        try:
            async for raw in self.ws:
                msg = json.loads(raw)
                self.inbox.append(msg)
                self.history.append(msg)
                self._new.set()
        except websockets.ConnectionClosed:
            pass

    async def send(self, payload: dict[str, Any] | str) -> None:
        await self.ws.send(payload if isinstance(payload, str) else json.dumps(payload))

    async def wait_for(
        self,
        event: str,
        predicate: Callable[[dict[str, Any]], bool] = lambda m: True,
        timeout: float = 5.0,
    ) -> dict[str, Any]:
        """Pop and return the first buffered message matching ``event``/``predicate``."""

        async def _wait() -> dict[str, Any]:
            while True:
                for i, msg in enumerate(self.inbox):
                    if msg.get("event") == event and predicate(msg):
                        return self.inbox.pop(i)
                self._new.clear()
                await self._new.wait()

        try:
            return await asyncio.wait_for(_wait(), timeout)
        except asyncio.TimeoutError:
            raise AssertionError(
                f"{self.user_id}: no {event} within {timeout}s; inbox={self.inbox}"
            ) from None

    async def assert_no(self, event: str, within: float = 0.3,
                        predicate: Callable[[dict[str, Any]], bool] = lambda m: True) -> None:
        await asyncio.sleep(within)
        hits = [m for m in self.inbox if m.get("event") == event and predicate(m)]
        assert not hits, f"{self.user_id}: unexpected {event}: {hits}"

    async def request(self, payload: dict[str, Any], event: str, timeout: float = 5.0) -> dict[str, Any]:
        await self.send(payload)
        return await self.wait_for(event, timeout=timeout)

    async def close(self) -> None:
        await self.ws.close()
        await self._reader


def _post_json(url: str, body: dict[str, Any], headers: dict[str, str] | None = None) -> tuple[int, dict[str, Any]]:
    req = urllib.request.Request(url, data=json.dumps(body).encode("utf-8"), method="POST",
                                 headers={"Content-Type": "application/json", **(headers or {})})
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, json.loads(resp.read() or b"{}")
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read() or b"{}")


class LiveServer:
    def __init__(self, port: int, stub: bool = False) -> None:
        self.port = port
        self.stub = stub  # stub server: the token is simply the user id
        self.clients: list[WSClient] = []
        self.tokens: dict[str, str] = {}

    async def post(self, path: str, body: dict[str, Any],
                   headers: dict[str, str] | None = None) -> tuple[int, dict[str, Any]]:
        return await asyncio.to_thread(_post_json, f"http://127.0.0.1:{self.port}{path}", body, headers)

    async def token_for(self, user_id: str, password: str = TEST_PASSWORD) -> str:
        """Session token for ``user_id``: signs up on first use, else logs in."""
        if self.stub:
            return user_id
        if user_id not in self.tokens:
            creds = {"user_id": user_id, "password": password}
            status, body = await self.post("/auth/register", creds)
            if status == 409:
                status, body = await self.post("/auth/login", creds)
            assert status == 200, (status, body)
            self.tokens[user_id] = body["token"]
        return self.tokens[user_id]

    async def open_ws(self, user_id: str, token: str | None) -> websockets.ClientConnection:
        headers = {"Authorization": f"Bearer {token}"} if token else None
        # no 1 MiB cap: batch events of thousands of objects are larger (the Qt client has none)
        return await websockets.connect(f"ws://127.0.0.1:{self.port}/ws/{user_id}", additional_headers=headers,
                                        max_size=None)

    async def connect(self, user_id: str) -> WSClient:
        ws = await self.open_ws(user_id, await self.token_for(user_id))
        client = WSClient(ws, user_id)
        await client.wait_for("INIT_GRAPH")
        self.clients.append(client)
        return client


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


@contextlib.asynccontextmanager
async def run_uvicorn(app: Any, lifespan: str = "on", stub: bool = False) -> AsyncIterator[LiveServer]:
    port = _free_port()
    config = uvicorn.Config(app, host="127.0.0.1", port=port, lifespan=lifespan,
                            log_level="warning", timeout_graceful_shutdown=2)
    srv = uvicorn.Server(config)
    task = asyncio.create_task(srv.serve())
    for _ in range(400):
        if srv.started:
            break
        if task.done():
            task.result()
            raise RuntimeError("uvicorn exited during startup")
        await asyncio.sleep(0.025)
    else:
        raise RuntimeError("uvicorn did not start")
    live = LiveServer(port, stub=stub)
    try:
        yield live
    finally:
        for c in live.clients:
            if c.ws.state is not websockets.State.CLOSED:
                await c.close()
        srv.should_exit = True
        await asyncio.wait_for(task, 10)


@pytest.fixture
async def live_server(
    request: pytest.FixtureRequest,
    database_url: str,
    db: asyncpg.Connection,
    monkeypatch: pytest.MonkeyPatch,
) -> AsyncIterator[LiveServer]:
    """Full app (real lifespan, real pool, real sweeper) against the test DB.

    ``@pytest.mark.sweep_interval(seconds)`` sets the sweeper period *before*
    startup (the sweeper's first sleep starts during lifespan)."""
    monkeypatch.setenv("DATABASE_URL", database_url)
    marker = request.node.get_closest_marker("sweep_interval")
    if marker is not None:
        monkeypatch.setattr(server, "SWEEP_INTERVAL_SECONDS", float(marker.args[0]))
    async with run_uvicorn(server.app) as live:
        yield live


@pytest.fixture
async def stub_server(monkeypatch: pytest.MonkeyPatch) -> AsyncIterator[LiveServer]:
    """DB-free server: lifespan disabled, empty snapshot. Only exercises the
    WebSocket plumbing and message validation paths (which never touch the pool)."""

    async def empty_snapshot(pool: Any) -> dict[str, Any]:
        return {"event": "INIT_GRAPH", "objects": [], "edges": []}

    async def no_seed(pool: Any, owner: str) -> None:
        return None

    async def empty_library(pool: Any, owner: str) -> list[dict[str, Any]]:
        return []

    async def token_is_user(pool: Any, token: str) -> str:
        return token

    monkeypatch.setattr(server, "load_snapshot", empty_snapshot)
    monkeypatch.setattr(server.auth, "session_user", token_is_user)
    monkeypatch.setattr(server.library, "ensure_seeded", no_seed)
    monkeypatch.setattr(server.library, "load_library", empty_library)
    server.app.state.pool = None
    server.app.state.manager = server.ConnectionManager()
    async with run_uvicorn(server.app, lifespan="off", stub=True) as live:
        yield live
