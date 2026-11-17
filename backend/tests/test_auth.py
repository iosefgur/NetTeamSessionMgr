"""Credentials login: sign-up, login, sessions, WebSocket authentication, admin operations."""

import asyncio
import json
import uuid

import asyncpg
import pytest
import websockets

import auth
import server
from tests.conftest import TEST_PASSWORD, LiveServer


async def expect_rejected(live: LiveServer, user_id: str, token: str | None) -> None:
    """The socket is closed with 4401 before any graph data is sent."""
    ws = await live.open_ws(user_id, token)
    try:
        with pytest.raises(websockets.ConnectionClosed) as info:
            await ws.recv()
        assert info.value.rcvd is not None and info.value.rcvd.code == server.WS_CLOSE_UNAUTHORIZED
    finally:
        await ws.close()


async def test_signup_then_connect(live_server: LiveServer, db: asyncpg.Connection):
    status, body = await live_server.post("/auth/register", {"user_id": "Alice", "password": TEST_PASSWORD})
    assert status == 200, body
    assert body["user_id"] == "Alice" and len(body["token"]) >= 32 and body["expires_at"]
    stored = await db.fetchval("SELECT password_hash FROM users WHERE user_id = 'Alice'")
    assert stored.startswith("scrypt$") and TEST_PASSWORD not in stored
    live_server.tokens["Alice"] = body["token"]
    alice = await live_server.connect("Alice")  # INIT_GRAPH received
    await alice.wait_for("LIBRARY")


async def test_websocket_requires_valid_token(live_server: LiveServer):
    await expect_rejected(live_server, "Bob", None)
    await expect_rejected(live_server, "Bob", "not-a-real-token")
    carol_token = await live_server.token_for("Carol")
    await expect_rejected(live_server, "Bob", carol_token)  # someone else's session
    await live_server.connect("Carol")  # her own works


async def test_login_and_wrong_password(live_server: LiveServer):
    await live_server.token_for("Dave")
    ok, body = await live_server.post("/auth/login", {"user_id": "Dave", "password": TEST_PASSWORD})
    assert ok == 200 and body["token"] != live_server.tokens["Dave"]  # a new session
    bad, body = await live_server.post("/auth/login", {"user_id": "Dave", "password": "wrong-password"})
    assert bad == 401 and body["code"] == "INVALID_CREDENTIALS"
    unknown, body2 = await live_server.post("/auth/login", {"user_id": "Nobody", "password": "whatever-123"})
    assert unknown == 401 and body2["message"] == body["message"]  # no user enumeration


async def test_signup_validation(live_server: LiveServer):
    await live_server.token_for("Erin")
    dup, body = await live_server.post("/auth/register", {"user_id": "Erin", "password": TEST_PASSWORD})
    assert dup == 409 and body["code"] == "USER_EXISTS"
    case, body = await live_server.post("/auth/register", {"user_id": "erin", "password": TEST_PASSWORD})
    assert case == 409 and body["code"] == "USER_EXISTS"
    weak, body = await live_server.post("/auth/register", {"user_id": "Frank", "password": "short"})
    assert weak == 400 and body["code"] == "WEAK_PASSWORD"
    bad, body = await live_server.post("/auth/register", {"user_id": "bad name", "password": TEST_PASSWORD})
    assert bad == 400 and body["code"] == "INVALID_USER_ID"


async def test_failed_logins_are_throttled(live_server: LiveServer):
    await live_server.token_for("Gina")
    for _ in range(auth.MAX_FAILED_LOGINS):
        status, _ = await live_server.post("/auth/login", {"user_id": "Gina", "password": "wrong-password"})
        assert status == 401
    status, body = await live_server.post("/auth/login", {"user_id": "Gina", "password": TEST_PASSWORD})
    assert status == 429 and body["code"] == "TOO_MANY_ATTEMPTS"


async def test_logout_ends_session(live_server: LiveServer):
    token = await live_server.token_for("Hank")
    status, _ = await live_server.post("/auth/logout", {}, {"Authorization": f"Bearer {token}"})
    assert status == 200
    await expect_rejected(live_server, "Hank", token)


@pytest.fixture
async def pool(database_url: str):
    p = await asyncpg.create_pool(database_url, min_size=1, max_size=2)
    yield p
    await p.close()


async def test_signup_disabled_admin_creates_account(live_server: LiveServer, pool: asyncpg.Pool,
                                                     monkeypatch: pytest.MonkeyPatch):
    monkeypatch.setenv("VISIO_ALLOW_SIGNUP", "0")
    status, body = await live_server.post("/auth/register", {"user_id": "Ivy", "password": TEST_PASSWORD})
    assert status == 403 and body["code"] == "SIGNUP_DISABLED"
    await auth.create_user(pool, "Ivy", TEST_PASSWORD)  # manage_users.py add
    status, body = await live_server.post("/auth/login", {"user_id": "Ivy", "password": TEST_PASSWORD})
    assert status == 200
    live_server.tokens["Ivy"] = body["token"]
    await live_server.connect("Ivy")


async def test_disable_and_password_change_end_sessions(live_server: LiveServer, pool: asyncpg.Pool):
    token = await live_server.token_for("Jack")
    await auth.set_disabled(pool, "Jack", True)  # manage_users.py disable
    await expect_rejected(live_server, "Jack", token)
    status, body = await live_server.post("/auth/login", {"user_id": "Jack", "password": TEST_PASSWORD})
    assert status == 403 and body["code"] == "ACCOUNT_DISABLED"
    await auth.set_disabled(pool, "Jack", False)
    status, body = await live_server.post("/auth/login", {"user_id": "Jack", "password": TEST_PASSWORD})
    assert status == 200
    token = body["token"]
    await auth.set_password(pool, "Jack", "brand-new-password")  # manage_users.py passwd
    await expect_rejected(live_server, "Jack", token)
    status, _ = await live_server.post("/auth/login", {"user_id": "Jack", "password": TEST_PASSWORD})
    assert status == 401
    status, _ = await live_server.post("/auth/login", {"user_id": "Jack", "password": "brand-new-password"})
    assert status == 200


async def test_signup_claims_existing_user_data(live_server: LiveServer, db: asyncpg.Connection):
    """A user from before accounts existed keeps their personal library by signing up with the same name."""
    cat = uuid.uuid4()
    await db.execute("INSERT INTO stencil_categories (id, owner_id, name) VALUES ($1, 'Legacy_User', 'My Old Shapes')",
                     cat)
    await db.execute("INSERT INTO stencil_library_seeded (owner_id) VALUES ('Legacy_User') ON CONFLICT DO NOTHING")
    legacy = await live_server.connect("Legacy_User")  # signs up
    lib = await legacy.wait_for("LIBRARY")
    assert "My Old Shapes" in [c["name"] for c in lib["categories"]]


def test_password_hash_roundtrip():
    h = auth.hash_password("correct horse")
    assert auth.verify_password("correct horse", h)
    assert not auth.verify_password("correct horsE", h)
    assert not auth.verify_password("x", "garbage")
    assert auth.bearer_token("Bearer abc ") == "abc" and auth.bearer_token("Basic abc") == ""


# ---------------------------------------------------------------------------
# One client per user
# ---------------------------------------------------------------------------

async def expect_closed(live: LiveServer, user_id: str, token: str, code: int) -> None:
    ws = await live.open_ws(user_id, token)
    try:
        with pytest.raises(websockets.ConnectionClosed) as info:
            while True:  # nothing but the close frame may arrive
                msg = await ws.recv()
                pytest.fail(f"unexpected message {msg[:80]}")
        assert info.value.rcvd is not None and info.value.rcvd.code == code
    finally:
        await ws.close()


async def test_second_client_of_same_user_is_refused(live_server: LiveServer):
    creds = {"user_id": "Kim", "password": TEST_PASSWORD}
    first = await live_server.token_for("Kim")
    status, body = await live_server.post("/auth/login", creds)  # second client logs in before anyone connects
    assert status == 200
    second = body["token"]
    kim = await live_server.connect("Kim")  # first client connected

    # Another client cannot log in ...
    status, body = await live_server.post("/auth/login", creds)
    assert status == 409 and body["code"] == "ALREADY_CONNECTED" and "Kim" in body["message"]
    # ... nor connect with a session it obtained earlier.
    await expect_closed(live_server, "Kim", second, server.WS_CLOSE_ALREADY_CONNECTED)
    # The connected client itself may log in again (it proves its current session).
    status, _ = await live_server.post("/auth/login", creds, {"Authorization": f"Bearer {first}"})
    assert status == 200
    # Wrong password still says wrong password (online status not revealed).
    status, body = await live_server.post("/auth/login", {"user_id": "Kim", "password": "wrong-password"})
    assert status == 401
    # The first client is unaffected.
    await kim.request({"action": "LIBRARY_GET", "req_id": 3}, "LIBRARY")

    # After it disconnects the other client may connect.
    await kim.close()
    for _ in range(50):
        if not server.app.state.manager.user_connected("Kim"):
            break
        await asyncio.sleep(0.05)
    ws = await live_server.open_ws("Kim", second)
    try:
        assert json.loads(await ws.recv())["event"] == "INIT_GRAPH"
    finally:
        await ws.close()


async def test_reconnect_of_same_client_replaces_stale_connection(live_server: LiveServer):
    token = await live_server.token_for("Lee")
    old = await live_server.connect("Lee")
    new = await live_server.connect("Lee")  # same login session: e.g. reconnect after a network drop
    with pytest.raises(websockets.ConnectionClosed) as info:
        while True:
            await old.ws.recv()
    assert info.value.rcvd is not None and info.value.rcvd.code == server.WS_CLOSE_REPLACED
    assert len(server.app.state.manager.user_clients("Lee")) == 1
    await new.request({"action": "LIBRARY_GET", "req_id": 4}, "LIBRARY")
    assert token
