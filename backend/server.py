"""Real-time collaborative graph backend (FastAPI + asyncpg).

Implements the WebSocket protocol defined in ``.claude/skills/sync-protocol/SKILL.md``.

Concurrency rules enforced here:
* Every multi-row lock is taken inside ``async with conn.transaction()`` with
  ``SELECT ... FOR UPDATE`` over an id list that is sorted lexicographically
  (canonical lowercase UUID strings; this is identical to PostgreSQL's ``uuid``
  ordering, so ``ORDER BY id`` locks rows in the same order).
* Lock checks use ``clock_timestamp()`` (not ``now()``, which is frozen at the
  start of the transaction and would be stale after waiting on a row lock).
* Broadcasts are emitted only after the transaction has committed.
"""

import asyncio
import contextlib
import datetime as dt
import json
import logging
import os
import uuid
from collections.abc import AsyncIterator, Iterable, Sequence
from pathlib import Path
from typing import Annotated, Any, Literal, Union

import asyncpg
from fastapi import FastAPI, Header, WebSocket
from fastapi.responses import JSONResponse
from pydantic import BaseModel, ConfigDict, Field, TypeAdapter, ValidationError, model_validator
from starlette.websockets import WebSocketState

import auth
import library
import pages
import rules
from library import CategoryIn, ItemIn, LibraryError

logger = logging.getLogger("visio.backend")

DEFAULT_DATABASE_URL = "postgresql://visio_user:visio_password@localhost:5432/visio_graph"

# Read at call time (module globals) so tests can monkeypatch them.
LOCK_TTL_SECONDS: float = float(os.environ.get("LOCK_TTL_SECONDS", "30"))
SWEEP_INTERVAL_SECONDS: float = float(os.environ.get("LOCK_SWEEP_INTERVAL_SECONDS", "5"))
# Postgres lock_timeout guard so a pathological wait can never hang a handler forever.
DB_LOCK_TIMEOUT_MS: int = int(os.environ.get("DB_LOCK_TIMEOUT_MS", "5000"))
EDGE_INDEX_MIGRATION = Path(__file__).resolve().parent / "migrations" / "007_edge_indexes.sql"
MAX_IDS_PER_MESSAGE = 20000  # an undoable file import may lock/delete up to 20000 objects at once
MAX_USER_ID_LEN = 64  # graph_objects.locked_by is VARCHAR(64)
WS_CLOSE_UNAUTHORIZED = 4401  # WebSocket close code: not logged in / session invalid
WS_CLOSE_ALREADY_CONNECTED = 4409  # the user is already connected from another client
WS_CLOSE_REPLACED = 4000  # this client reconnected; the stale connection is closed
CLOSURE_RETRIES = 3
OUTBOUND_QUEUE_MAX = 5000


# ---------------------------------------------------------------------------
# Pydantic v2 models for client -> server messages
# ---------------------------------------------------------------------------

ReqId = int | str | None
IdList = Annotated[list[uuid.UUID], Field(min_length=1, max_length=MAX_IDS_PER_MESSAGE)]
PortName = Annotated[str, Field(min_length=1, max_length=20)]


class _Msg(BaseModel):
    model_config = ConfigDict(extra="ignore")
    req_id: ReqId = None


class LockMsg(_Msg):
    action: Literal["LOCK"]
    ids: IdList


class CreateItem(BaseModel):
    """The fields of one CREATE (also an item of CREATE_BATCH)."""
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    object_type: Literal["NODE", "CONTAINER", "EDGE"]
    parent_id: uuid.UUID | None = None
    properties: dict[str, Any] = Field(default_factory=dict)
    # EDGE-only fields (protocol addition, see SKILL.md)
    source_node_id: uuid.UUID | None = None
    target_node_id: uuid.UUID | None = None
    source_port: PortName = "EAST"
    target_port: PortName = "WEST"

    @model_validator(mode="after")
    def _check_edge_fields(self) -> "CreateItem":
        if self.object_type == "EDGE":
            if self.source_node_id is None or self.target_node_id is None:
                raise ValueError("EDGE requires source_node_id and target_node_id")
            if self.id in (self.source_node_id, self.target_node_id):
                raise ValueError("EDGE cannot reference itself")
        elif self.source_node_id is not None or self.target_node_id is not None:
            raise ValueError("source_node_id/target_node_id are only valid for EDGE")
        if self.parent_id == self.id:
            raise ValueError("object cannot be its own parent")
        return self


class CreateMsg(CreateItem):
    action: Literal["CREATE"]
    req_id: ReqId = None


class CreateBatchMsg(_Msg):
    """v1.11: many CREATEs in one transaction (paste, duplicate, import, undo of a
    delete). All or nothing. Items may reference each other (parents, edge ends)."""
    action: Literal["CREATE_BATCH"]
    items: Annotated[list[CreateItem], Field(min_length=1, max_length=MAX_IDS_PER_MESSAGE)]


class _Reparent:
    """v1.13: an UPDATE (or UPDATE_BATCH item) may move the object into another
    container: ``"parent_id": "<container uuid>"``, or to the top level with
    ``"parent_id": null``. Leaving the key out keeps the current parent."""

    def reparent(self) -> tuple[bool, str | None]:
        if "parent_id" not in self.model_fields_set:  # type: ignore[attr-defined]
            return False, None
        pid = self.parent_id  # type: ignore[attr-defined]
        return True, (str(pid) if pid is not None else None)


class UpdateMsg(_Msg, _Reparent):
    action: Literal["UPDATE"]
    id: uuid.UUID
    properties: dict[str, Any]
    expected_version: int | None = None
    parent_id: uuid.UUID | None = None

    @model_validator(mode="after")
    def _not_own_parent(self) -> "UpdateMsg":
        if self.parent_id == self.id:
            raise ValueError("object cannot be its own parent")
        return self


class UpdateItem(BaseModel, _Reparent):
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    properties: dict[str, Any]
    expected_version: int | None = None
    parent_id: uuid.UUID | None = None

    @model_validator(mode="after")
    def _not_own_parent(self) -> "UpdateItem":
        if self.parent_id == self.id:
            raise ValueError("object cannot be its own parent")
        return self


class UpdateBatchMsg(_Msg):
    """v1.9: many UPDATEs in one transaction (Re-Layout, bulk edits and their undo).
    All or nothing: any missing object, missing lock or version mismatch rejects
    the whole batch."""
    action: Literal["UPDATE_BATCH"]
    items: Annotated[list[UpdateItem], Field(min_length=1, max_length=MAX_IDS_PER_MESSAGE)]


class DeleteMsg(_Msg):
    action: Literal["DELETE"]
    ids: IdList


class UnlockMsg(_Msg):
    action: Literal["UNLOCK"]
    ids: IdList


# ---- per-user stencil library (protocol v1.2, see SKILL.md) ----
# scope "personal" (default): the caller's own library.
# scope "shared": the team-wide catalog every user can read and edit (v1.3).
LibraryScope = Literal["personal", "shared"]


class LibraryGetMsg(_Msg):
    action: Literal["LIBRARY_GET"]
    scope: LibraryScope = "personal"


class CategoryUpsertMsg(_Msg):
    action: Literal["CATEGORY_UPSERT"]
    category: CategoryIn
    expected_version: int | None = None
    scope: LibraryScope = "personal"


class CategoryDeleteMsg(_Msg):
    action: Literal["CATEGORY_DELETE"]
    id: uuid.UUID
    scope: LibraryScope = "personal"


class ItemUpsertMsg(_Msg):
    action: Literal["ITEM_UPSERT"]
    item: ItemIn
    expected_version: int | None = None
    scope: LibraryScope = "personal"


class ItemDeleteMsg(_Msg):
    action: Literal["ITEM_DELETE"]
    id: uuid.UUID
    scope: LibraryScope = "personal"


# ---- team-wide validation rules (protocol v1.6, see SKILL.md) ----
class RulesGetMsg(_Msg):
    action: Literal["RULES_GET"]


class RuleUpsertMsg(_Msg):
    action: Literal["RULE_UPSERT"]
    rule: rules.RuleIn
    expected_version: int | None = None  # 0: must not exist yet


class RuleDeleteMsg(_Msg):
    action: Literal["RULE_DELETE"]
    id: uuid.UUID
    expected_version: int | None = None


# ---- pages & layers of the shared drawing (protocol v1.8, see SKILL.md) ----
class PagesGetMsg(_Msg):
    action: Literal["PAGES_GET"]


class PageUpsertMsg(_Msg):
    action: Literal["PAGE_UPSERT"]
    page: pages.PageIn
    expected_version: int | None = None  # 0: must not exist yet


class PageDeleteMsg(_Msg):
    action: Literal["PAGE_DELETE"]
    id: uuid.UUID
    expected_version: int | None = None


ClientMessage = Annotated[
    Union[LockMsg, CreateMsg, CreateBatchMsg, UpdateMsg, UpdateBatchMsg, DeleteMsg, UnlockMsg,
          LibraryGetMsg, CategoryUpsertMsg, CategoryDeleteMsg, ItemUpsertMsg, ItemDeleteMsg,
          RulesGetMsg, RuleUpsertMsg, RuleDeleteMsg, PagesGetMsg, PageUpsertMsg, PageDeleteMsg],
    Field(discriminator="action"),
]
client_message_adapter: TypeAdapter[ClientMessage] = TypeAdapter(ClientMessage)


# ---------------------------------------------------------------------------
# JSON helpers
# ---------------------------------------------------------------------------

def _json_default(value: Any) -> Any:
    if isinstance(value, uuid.UUID):  # asyncpg's UUID subclasses uuid.UUID
        return str(value)
    if isinstance(value, (dt.datetime, dt.date)):
        return value.isoformat()
    raise TypeError(f"Object of type {type(value).__name__} is not JSON serializable")


def dumps(payload: dict[str, Any]) -> str:
    return json.dumps(payload, default=_json_default, separators=(",", ":"))


def sorted_ids(ids: Iterable[Any]) -> list[str]:
    """Canonical lowercase UUID strings, de-duplicated and sorted lexicographically.

    CLAUDE.md rule 1: every multi-row ``FOR UPDATE`` must use this order.
    """
    return sorted({str(uuid.UUID(str(i))) for i in ids})


def error_event(
    code: str,
    message: str,
    *,
    action: str | None = None,
    req_id: ReqId = None,
    ids: Sequence[str] | None = None,
) -> dict[str, Any]:
    return {
        "event": "ERROR",
        "code": code,
        "message": message,
        "action": action,
        "req_id": req_id,
        "ids": list(ids) if ids is not None else [],
    }


# ---------------------------------------------------------------------------
# Connection / room manager
# ---------------------------------------------------------------------------

class Client:
    """One WebSocket connection. Outbound messages go through a queue drained by
    a single writer task, so concurrent producers (handler, sweeper, other
    users' handlers) never interleave sends and per-connection order is kept."""

    def __init__(self, websocket: WebSocket, user_id: str, session: str = "") -> None:
        self.websocket = websocket
        self.user_id = user_id
        self.session = session  # auth.token_hash of the login session this connection uses
        self.queue: asyncio.Queue[str | None] = asyncio.Queue(maxsize=OUTBOUND_QUEUE_MAX)
        self._writer: asyncio.Task[None] | None = None
        self.closed = False

    def enqueue(self, text: str) -> None:
        if self.closed:
            return
        try:
            self.queue.put_nowait(text)
        except asyncio.QueueFull:
            logger.warning("outbound queue full for %s; dropping connection", self.user_id)
            self.closed = True
            asyncio.get_running_loop().create_task(self._force_close())

    async def _force_close(self, code: int = 1013, reason: str = "") -> None:
        with contextlib.suppress(Exception):
            await self.websocket.close(code=code, reason=reason)

    def kick(self, code: int, reason: str) -> None:
        """Close this connection from another task (e.g. replaced by a reconnect)."""
        self.closed = True
        asyncio.get_running_loop().create_task(self._force_close(code, reason))

    def start_writer(self) -> None:
        self._writer = asyncio.create_task(self._writer_loop(), name=f"ws-writer-{self.user_id}")

    async def _writer_loop(self) -> None:
        try:
            while True:
                text = await self.queue.get()
                if text is None:
                    return
                await self.websocket.send_text(text)
        except Exception:  # connection gone; the reader side will clean up
            self.closed = True

    async def stop(self) -> None:
        self.closed = True
        if self._writer is not None:
            self._writer.cancel()
            with contextlib.suppress(asyncio.CancelledError, Exception):
                await self._writer


class ConnectionManager:
    """Single shared room (one graph document)."""

    def __init__(self) -> None:
        self.clients: set[Client] = set()

    def register(self, client: Client) -> None:
        self.clients.add(client)

    def unregister(self, client: Client) -> None:
        self.clients.discard(client)

    def user_connected(self, user_id: str) -> bool:
        return any(c.user_id == user_id for c in self.clients)

    def user_clients(self, user_id: str) -> list[Client]:
        return [c for c in self.clients if c.user_id == user_id]

    def unicast(self, client: Client, payload: dict[str, Any]) -> None:
        client.enqueue(dumps(payload))

    def send_to_user(self, user_id: str, payload: dict[str, Any], exclude: Client | None = None) -> None:
        text = dumps(payload)
        for c in list(self.clients):
            if c.user_id == user_id and c is not exclude:
                c.enqueue(text)

    def broadcast(self, payload: dict[str, Any], exclude: Client | None = None) -> None:
        text = dumps(payload)
        for c in list(self.clients):
            if c is not exclude:
                c.enqueue(text)


# ---------------------------------------------------------------------------
# Database helpers
# ---------------------------------------------------------------------------

async def _init_connection(conn: asyncpg.Connection) -> None:
    for typename in ("jsonb", "json"):
        await conn.set_type_codec(
            typename, encoder=json.dumps, decoder=json.loads, schema="pg_catalog"
        )


async def create_pool(dsn: str) -> asyncpg.Pool:
    return await asyncpg.create_pool(
        dsn,
        min_size=1,
        max_size=int(os.environ.get("DB_POOL_MAX", "10")),
        init=_init_connection,
        server_settings={
            "application_name": "visio-backend",
            "lock_timeout": str(DB_LOCK_TIMEOUT_MS),
        },
    )


OBJECT_COLUMNS = """
    id, object_type, parent_id, properties, version,
    CASE WHEN lock_expires_at > clock_timestamp() THEN locked_by END AS locked_by,
    CASE WHEN lock_expires_at > clock_timestamp() THEN lock_expires_at END AS lock_expires_at
"""


def object_row_to_dict(row: asyncpg.Record) -> dict[str, Any]:
    return {
        "id": str(row["id"]),
        "object_type": row["object_type"],
        "parent_id": str(row["parent_id"]) if row["parent_id"] is not None else None,
        "properties": row["properties"],
        "locked_by": row["locked_by"],
        "lock_expires_at": row["lock_expires_at"],
        "version": row["version"],
    }


def edge_row_to_dict(row: asyncpg.Record) -> dict[str, Any]:
    return {
        "edge_id": str(row["edge_id"]),
        "source_node_id": str(row["source_node_id"]),
        "target_node_id": str(row["target_node_id"]),
        "source_port": row["source_port"],
        "target_port": row["target_port"],
    }


async def load_snapshot(pool: asyncpg.Pool) -> dict[str, Any]:
    async with pool.acquire() as conn:
        # One consistent snapshot for both tables.
        async with conn.transaction(isolation="repeatable_read", readonly=True):
            objects = await conn.fetch(f"SELECT {OBJECT_COLUMNS} FROM graph_objects ORDER BY id")
            edges = await conn.fetch(
                "SELECT edge_id, source_node_id, target_node_id, source_port, target_port "
                "FROM graph_edges ORDER BY edge_id"
            )
    return {
        "event": "INIT_GRAPH",
        "objects": [object_row_to_dict(r) for r in objects],
        "edges": [edge_row_to_dict(r) for r in edges],
        # v1.8: the page list comes with the graph, so a client never shows the
        # objects of every page at once before it knows the pages.
        "pages": await pages.load_pages(pool),
    }


DESCENDANTS_SQL = """
WITH RECURSIVE tree AS (
    SELECT id FROM graph_objects WHERE id = ANY($1::uuid[])
    UNION
    SELECT c.id FROM graph_objects c JOIN tree t ON c.parent_id = t.id
)
SELECT id FROM tree
"""

DELETE_CLOSURE_SQL = """
WITH RECURSIVE tree AS (
    SELECT id FROM graph_objects WHERE id = ANY($1::uuid[])
    UNION
    SELECT c.id FROM graph_objects c JOIN tree t ON c.parent_id = t.id
)
SELECT id FROM tree
UNION
SELECT e.edge_id FROM graph_edges e
WHERE e.source_node_id IN (SELECT id FROM tree) OR e.target_node_id IN (SELECT id FROM tree)
"""

LOCK_ROWS_SQL = """
SELECT id, locked_by, lock_expires_at,
       (lock_expires_at IS NOT NULL AND lock_expires_at > clock_timestamp()) AS lock_active
FROM graph_objects
WHERE id = ANY($1::uuid[])
ORDER BY id
FOR UPDATE
"""


class _ClosureChanged(Exception):
    """The descendant/edge closure changed between computing it and locking it."""


async def _closure(conn: asyncpg.Connection, sql: str, ids: Sequence[str]) -> list[str]:
    rows = await conn.fetch(sql, list(ids))
    return sorted_ids(r["id"] for r in rows)


def _held_by(row: asyncpg.Record, user_id: str) -> bool:
    return bool(row["lock_active"]) and row["locked_by"] == user_id


# ---------------------------------------------------------------------------
# Action handlers
# ---------------------------------------------------------------------------

async def handle_lock(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: LockMsg) -> None:
    user = client.user_id
    requested = sorted_ids(msg.ids)

    def fail(reason: str, holder: str | None, message: str) -> None:
        mgr.unicast(client, {
            "event": "LOCK_ACK", "req_id": msg.req_id, "success": False,
            "ids": requested, "locked_by": holder, "reason": reason, "message": message,
        })

    for _attempt in range(CLOSURE_RETRIES):
        try:
            async with pool.acquire() as conn:
                async with conn.transaction():
                    closure = await _closure(conn, DESCENDANTS_SQL, requested)
                    missing = sorted(set(requested) - set(closure))
                    if missing:
                        fail("NOT_FOUND", None, f"unknown ids: {missing}")
                        return
                    rows = await conn.fetch(LOCK_ROWS_SQL, closure)  # sorted FOR UPDATE
                    # With the rows locked, no child/edge can be attached to them;
                    # re-check the closure in case one was attached before we locked.
                    if await _closure(conn, DESCENDANTS_SQL, requested) != closure:
                        raise _ClosureChanged
                    if len(rows) != len(closure):
                        fail("NOT_FOUND", None, "objects were deleted concurrently")
                        return
                    for row in rows:
                        if row["lock_active"] and row["locked_by"] != user:
                            fail("LOCKED", row["locked_by"],
                                 f"{row['id']} is locked by {row['locked_by']}")
                            return  # rollback: all-or-nothing
                    await conn.execute(
                        "UPDATE graph_objects SET locked_by = $2, "
                        "lock_expires_at = clock_timestamp() + make_interval(secs => $3) "
                        "WHERE id = ANY($1::uuid[])",
                        closure, user, float(LOCK_TTL_SECONDS),
                    )
        except _ClosureChanged:
            continue
        except asyncpg.LockNotAvailableError:
            fail("BUSY", None, "timed out waiting for row locks")
            return
        mgr.unicast(client, {
            "event": "LOCK_ACK", "req_id": msg.req_id, "success": True,
            "ids": closure, "locked_by": user,
        })
        mgr.broadcast({"event": "OBJECT_LOCKED", "ids": closure, "locked_by": user}, exclude=client)
        return
    fail("BUSY", None, "graph changed repeatedly while locking; retry")


# Serialises every re-parenting transaction (v1.13). Two concurrent moves (X into
# Y, Y into X) could otherwise both pass the cycle check. Taken before any row
# lock, so the lock order stays: advisory lock, then rows sorted by id.
REPARENT_ADVISORY_KEY = 0x7EA2E7


async def _check_reparents(conn: asyncpg.Connection, found: dict[str, asyncpg.Record],
                           moves: dict[str, str | None]) -> tuple[str, str, list[str]] | None:
    """Validate ``moves`` (object id -> new parent id or None). ``found`` holds the
    rows of the moved objects AND of their new parents, already locked FOR UPDATE.
    Returns (code, message, ids) on failure, None when every move is valid."""
    bad_type = sorted(i for i in moves if found[i]["object_type"] == "EDGE")
    if bad_type:
        return "INVALID_REFERENCE", "connectors cannot be placed in a container", bad_type
    targets = {p for p in moves.values() if p is not None}
    missing = sorted(p for p in targets if p not in found)
    if missing:
        return "INVALID_REFERENCE", "parent_id must reference an existing CONTAINER", missing
    not_container = sorted(p for p in targets if found[p]["object_type"] != "CONTAINER")
    if not_container:
        return "INVALID_REFERENCE", "parent_id must reference a CONTAINER", not_container
    # Cycle check on the tree as it will be after the moves: walk up from every new
    # parent; reaching the moved object means it would contain itself.
    parent_of: dict[str, str | None] = {}

    async def parent(oid: str) -> str | None:
        if oid in moves:
            return moves[oid]
        if oid not in parent_of:
            if oid in found:
                p = found[oid]["parent_id"]
            else:
                p = await conn.fetchval("SELECT parent_id FROM graph_objects WHERE id = $1", oid)
            parent_of[oid] = str(p) if p is not None else None
        return parent_of[oid]

    cyclic: set[str] = set()
    for oid, target in moves.items():
        seen: set[str] = set()
        node = target
        while node is not None:
            if node == oid or node in seen:  # contains itself (or an existing loop)
                cyclic.add(oid)
                break
            seen.add(node)
            node = await parent(node)
    if cyclic:
        return ("INVALID_REFERENCE", "a container cannot be placed inside itself or its contents",
                sorted(cyclic))
    return None


UPDATE_ROWS_SQL = (
    "SELECT id, object_type, parent_id, version, properties, locked_by, "
    "(lock_expires_at IS NOT NULL AND lock_expires_at > clock_timestamp()) AS lock_active "
    "FROM graph_objects WHERE id = ANY($1::uuid[]) ORDER BY id FOR UPDATE"
)


def _updated_event(row: asyncpg.Record, user_id: str) -> dict[str, Any]:
    return {
        "event": "OBJECT_UPDATED", "id": str(row["id"]),
        "properties": row["properties"], "version": row["version"],
        "parent_id": str(row["parent_id"]) if row["parent_id"] is not None else None,
        "updated_by": user_id,
    }


async def handle_update(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: UpdateMsg) -> None:
    oid = str(msg.id)
    reparent, new_parent = msg.reparent()

    def err(code: str, message: str, ids: Sequence[str]) -> None:
        mgr.unicast(client, error_event(code, message, action="UPDATE", req_id=msg.req_id, ids=list(ids)))

    async with pool.acquire() as conn:
        async with conn.transaction():
            if reparent:
                await conn.execute("SELECT pg_advisory_xact_lock($1)", REPARENT_ADVISORY_KEY)
            # The object and its new container, sorted (CLAUDE.md rule 1).
            lock_ids = sorted_ids([oid] + ([new_parent] if new_parent else []))
            found = {str(r["id"]): r for r in await conn.fetch(UPDATE_ROWS_SQL, lock_ids)}
            row = found.get(oid)
            if row is None:
                err("NOT_FOUND", f"{oid} does not exist", [oid])
                return
            if not _held_by(row, client.user_id):
                err("LOCK_REQUIRED", f"you must hold an active lock on {oid} to update it", [oid])
                return
            if msg.expected_version is not None and msg.expected_version != row["version"]:
                mgr.unicast(client, {
                    "event": "CONFLICT", "id": oid, "req_id": msg.req_id,
                    "expected_version": msg.expected_version,
                    "current_version": row["version"],
                    "current_properties": row["properties"],
                })
                return
            if reparent:
                problem = await _check_reparents(conn, found, {oid: new_parent})
                if problem:
                    err(*problem)
                    return
            updated = await conn.fetchrow(
                "UPDATE graph_objects SET properties = properties || $2::jsonb, "
                "parent_id = CASE WHEN $4 THEN $5::uuid ELSE parent_id END, "
                "version = version + 1, updated_at = now(), "
                "lock_expires_at = clock_timestamp() + make_interval(secs => $3) "
                "WHERE id = $1 RETURNING id, parent_id, properties, version",
                oid, msg.properties, float(LOCK_TTL_SECONDS), reparent, new_parent,
            )
    mgr.broadcast(_updated_event(updated, client.user_id))


async def handle_update_batch(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client,
                              msg: UpdateBatchMsg) -> None:
    """All items in one transaction; rows locked in sorted id order (CLAUDE.md rule 1).
    Everyone gets the usual OBJECT_UPDATED per object; the requester then gets
    UPDATE_BATCH_ACK {req_id, versions}. A rejection is one ERROR (code CONFLICT /
    LOCK_REQUIRED / NOT_FOUND / INVALID_MESSAGE) listing the offending ids."""

    def err(code: str, message: str, ids: Sequence[str]) -> None:
        mgr.unicast(client, error_event(code, message, action="UPDATE_BATCH", req_id=msg.req_id, ids=list(ids)))

    items = {str(i.id): i for i in msg.items}
    if len(items) != len(msg.items):
        err("INVALID_MESSAGE", "an object may appear only once per batch", [])
        return
    ids = sorted_ids(items)
    moves: dict[str, str | None] = {}
    for i in ids:
        changes, new_parent = items[i].reparent()
        if changes:
            moves[i] = new_parent
    async with pool.acquire() as conn:
        async with conn.transaction():
            if moves:
                await conn.execute("SELECT pg_advisory_xact_lock($1)", REPARENT_ADVISORY_KEY)
            # Objects and their new containers in one sorted pass (CLAUDE.md rule 1).
            lock_ids = sorted_ids(set(ids) | {p for p in moves.values() if p})
            found = {str(r["id"]): r for r in await conn.fetch(UPDATE_ROWS_SQL, lock_ids)}
            missing = [i for i in ids if i not in found]
            if missing:
                err("NOT_FOUND", "some objects do not exist", missing)
                return
            not_held = [i for i in ids if not _held_by(found[i], client.user_id)]
            if not_held:
                err("LOCK_REQUIRED", "you must hold an active lock on every object of the batch", not_held)
                return
            stale = [i for i in ids if items[i].expected_version is not None
                     and items[i].expected_version != found[i]["version"]]
            if stale:
                err("CONFLICT", "objects were changed by someone else", stale)
                return
            if moves:
                problem = await _check_reparents(conn, found, moves)
                if problem:
                    err(*problem)
                    return
            updated = await conn.fetch(
                "UPDATE graph_objects AS g SET properties = g.properties || u.patch, "
                "parent_id = CASE WHEN u.reparent THEN u.parent ELSE g.parent_id END, "
                "version = g.version + 1, updated_at = now(), "
                "lock_expires_at = clock_timestamp() + make_interval(secs => $3) "
                "FROM unnest($1::uuid[], $2::jsonb[], $4::bool[], $5::uuid[]) "
                "AS u(id, patch, reparent, parent) WHERE g.id = u.id "
                "RETURNING g.id, g.parent_id, g.properties, g.version",
                ids, [items[i].properties for i in ids], float(LOCK_TTL_SECONDS),
                [i in moves for i in ids], [moves.get(i) for i in ids],
            )
    versions: dict[str, int] = {}
    for r in updated:
        versions[str(r["id"])] = r["version"]
        mgr.broadcast(_updated_event(r, client.user_id))
    mgr.unicast(client, {"event": "UPDATE_BATCH_ACK", "req_id": msg.req_id, "versions": versions})


async def handle_create_batch(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client,
                              msg: CreateBatchMsg) -> None:
    """All items in one transaction (two multi-row INSERTs). References may point at
    existing objects or at other items of the batch; the existing ones are KEY SHARE
    locked in sorted id order (CLAUDE.md rule 1), like CREATE. Everyone gets ONE
    OBJECTS_CREATED {req_id, created_by, objects: [{object, edge}]} in item order:
    a client applies (and routes) the whole batch at once. A rejection is one ERROR
    (ALREADY_EXISTS / INVALID_REFERENCE / INVALID_MESSAGE) listing the offending ids."""

    def err(code: str, message: str, ids: Sequence[str]) -> None:
        mgr.unicast(client, error_event(code, message, action="CREATE_BATCH", req_id=msg.req_id, ids=list(ids)))

    items = msg.items
    new_ids = [str(i.id) for i in items]
    if len(set(new_ids)) != len(new_ids):
        err("INVALID_MESSAGE", "an object may appear only once per batch", [])
        return
    types: dict[str, str] = {str(i.id): i.object_type for i in items}
    parents: dict[str, str] = {str(i.id): str(i.parent_id) for i in items if i.parent_id is not None}
    refs = {str(r) for i in items for r in (i.parent_id, i.source_node_id, i.target_node_id) if r is not None}
    outside = sorted_ids(r for r in refs if r not in types)
    # A parent chain inside the batch must end (no A-in-B-in-A).
    for start in parents:
        seen, cur = set(), start
        while cur in parents and cur not in seen:
            seen.add(cur)
            cur = parents[cur]
        if cur in seen:
            err("INVALID_REFERENCE", "the parents of the batch form a cycle", sorted(seen))
            return
    edges = [i for i in items if i.object_type == "EDGE"]
    try:
        async with pool.acquire() as conn:
            async with conn.transaction():
                if outside:
                    rows = await conn.fetch(
                        "SELECT id, object_type FROM graph_objects WHERE id = ANY($1::uuid[]) "
                        "ORDER BY id FOR KEY SHARE",
                        outside,
                    )
                    found = {str(r["id"]): r["object_type"] for r in rows}
                    missing = [r for r in outside if r not in found]
                    if missing:
                        err("INVALID_REFERENCE", "referenced objects do not exist", missing)
                        return
                    types.update(found)
                bad = [str(i.parent_id) for i in items if i.parent_id is not None
                       and types[str(i.parent_id)] != "CONTAINER"]
                if bad:
                    err("INVALID_REFERENCE", "parent_id must reference a CONTAINER", sorted(set(bad)))
                    return
                bad = [str(e) for i in edges for e in (i.source_node_id, i.target_node_id)
                       if types[str(e)] == "EDGE"]
                if bad:
                    err("INVALID_REFERENCE", "edge endpoints must be NODE or CONTAINER", sorted(set(bad)))
                    return
                taken = await conn.fetch("SELECT id FROM graph_objects WHERE id = ANY($1::uuid[]) ORDER BY id",
                                         new_ids)
                if taken:
                    err("ALREADY_EXISTS", "some objects already exist", [str(r["id"]) for r in taken])
                    return
                # One statement each: the foreign keys are checked at its end, so items
                # may reference each other in any order.
                objs = await conn.fetch(
                    "INSERT INTO graph_objects (id, object_type, parent_id, properties) "
                    "SELECT * FROM unnest($1::uuid[], $2::varchar[], $3::uuid[], $4::jsonb[]) "
                    f"RETURNING {OBJECT_COLUMNS}",
                    new_ids, [i.object_type for i in items],
                    [str(i.parent_id) if i.parent_id else None for i in items],
                    [i.properties for i in items],
                )
                edge_rows = []
                if edges:
                    edge_rows = await conn.fetch(
                        "INSERT INTO graph_edges (edge_id, source_node_id, target_node_id, source_port, target_port) "
                        "SELECT * FROM unnest($1::uuid[], $2::uuid[], $3::uuid[], $4::varchar[], $5::varchar[]) "
                        "RETURNING edge_id, source_node_id, target_node_id, source_port, target_port",
                        [str(i.id) for i in edges], [str(i.source_node_id) for i in edges],
                        [str(i.target_node_id) for i in edges], [i.source_port for i in edges],
                        [i.target_port for i in edges],
                    )
    except asyncpg.UniqueViolationError:  # created concurrently by someone else
        err("ALREADY_EXISTS", "some objects already exist", [])
        return
    except asyncpg.ForeignKeyViolationError as exc:  # a referenced object was deleted concurrently
        err("INVALID_REFERENCE", str(exc), [])
        return
    by_id = {str(r["id"]): r for r in objs}
    edge_by_id = {str(r["edge_id"]): r for r in edge_rows}
    mgr.broadcast({
        "event": "OBJECTS_CREATED", "req_id": msg.req_id, "created_by": client.user_id,
        "objects": [{"object": object_row_to_dict(by_id[oid]),
                     "edge": edge_row_to_dict(edge_by_id[oid]) if oid in edge_by_id else None}
                    for oid in new_ids],
    })


async def handle_create(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: CreateMsg) -> None:
    oid = str(msg.id)
    refs = [r for r in (msg.parent_id, msg.source_node_id, msg.target_node_id) if r is not None]
    ref_ids = sorted_ids(refs)
    try:
        async with pool.acquire() as conn:
            async with conn.transaction():
                if ref_ids:
                    # Take the FK KEY SHARE locks ourselves, in sorted order, so the
                    # implicit FK checks cannot deadlock with a sorted DELETE.
                    ref_rows = await conn.fetch(
                        "SELECT id, object_type FROM graph_objects WHERE id = ANY($1::uuid[]) "
                        "ORDER BY id FOR KEY SHARE",
                        ref_ids,
                    )
                    types = {str(r["id"]): r["object_type"] for r in ref_rows}
                    missing = [r for r in ref_ids if r not in types]
                    if missing:
                        mgr.unicast(client, error_event(
                            "INVALID_REFERENCE", "referenced objects do not exist",
                            action="CREATE", req_id=msg.req_id, ids=missing))
                        return
                    if msg.parent_id is not None and types[str(msg.parent_id)] != "CONTAINER":
                        mgr.unicast(client, error_event(
                            "INVALID_REFERENCE", "parent_id must reference a CONTAINER",
                            action="CREATE", req_id=msg.req_id, ids=[str(msg.parent_id)]))
                        return
                    for end in (msg.source_node_id, msg.target_node_id):
                        if end is not None and types[str(end)] == "EDGE":
                            mgr.unicast(client, error_event(
                                "INVALID_REFERENCE", "edge endpoints must be NODE or CONTAINER",
                                action="CREATE", req_id=msg.req_id, ids=[str(end)]))
                            return
                obj = await conn.fetchrow(
                    "INSERT INTO graph_objects (id, object_type, parent_id, properties) "
                    "VALUES ($1, $2, $3, $4::jsonb) "
                    f"RETURNING {OBJECT_COLUMNS}",
                    oid, msg.object_type,
                    str(msg.parent_id) if msg.parent_id else None, msg.properties,
                )
                edge = None
                if msg.object_type == "EDGE":
                    edge = await conn.fetchrow(
                        "INSERT INTO graph_edges (edge_id, source_node_id, target_node_id, "
                        "source_port, target_port) VALUES ($1, $2, $3, $4, $5) "
                        "RETURNING edge_id, source_node_id, target_node_id, source_port, target_port",
                        oid, str(msg.source_node_id), str(msg.target_node_id),
                        msg.source_port, msg.target_port,
                    )
    except asyncpg.UniqueViolationError:
        mgr.unicast(client, error_event("ALREADY_EXISTS", f"{oid} already exists",
                                        action="CREATE", req_id=msg.req_id, ids=[oid]))
        return
    except asyncpg.ForeignKeyViolationError as exc:
        mgr.unicast(client, error_event("INVALID_REFERENCE", str(exc),
                                        action="CREATE", req_id=msg.req_id, ids=[oid]))
        return
    mgr.broadcast({
        "event": "OBJECT_CREATED", "req_id": msg.req_id, "created_by": client.user_id,
        "object": object_row_to_dict(obj),
        "edge": edge_row_to_dict(edge) if edge is not None else None,
    })


async def handle_delete(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: DeleteMsg) -> None:
    user = client.user_id
    requested = sorted_ids(msg.ids)

    def err(code: str, message: str, ids: Sequence[str]) -> None:
        mgr.unicast(client, error_event(code, message, action="DELETE", req_id=msg.req_id, ids=ids))

    for _attempt in range(CLOSURE_RETRIES):
        try:
            async with pool.acquire() as conn:
                async with conn.transaction():
                    closure = await _closure(conn, DELETE_CLOSURE_SQL, requested)
                    missing = sorted(set(requested) - set(closure))
                    if missing:
                        err("NOT_FOUND", "some ids do not exist", missing)
                        return
                    rows = await conn.fetch(LOCK_ROWS_SQL, closure)  # sorted FOR UPDATE
                    # FOR UPDATE blocks new FK references (children/edges) to these
                    # rows, so the re-computed closure is now stable.
                    if await _closure(conn, DELETE_CLOSURE_SQL, requested) != closure:
                        raise _ClosureChanged
                    not_held = sorted(str(r["id"]) for r in rows if not _held_by(r, user))
                    if len(rows) != len(closure):
                        err("NOT_FOUND", "objects were deleted concurrently", requested)
                        return
                    if not_held:
                        err("LOCK_REQUIRED",
                            "DELETE requires your active lock on every target, every "
                            "descendant, and every attached edge", not_held)
                        return
                    await conn.execute("DELETE FROM graph_objects WHERE id = ANY($1::uuid[])", closure)
        except _ClosureChanged:
            continue
        except asyncpg.LockNotAvailableError:
            err("BUSY", "timed out waiting for row locks", requested)
            return
        mgr.broadcast({"event": "OBJECT_DELETED", "ids": closure, "deleted_by": user})
        return
    err("BUSY", "graph changed repeatedly while deleting; retry", requested)


async def release_locks(
    pool: asyncpg.Pool, user_id: str, ids: Sequence[str] | None = None
) -> list[str]:
    """Release locks held by ``user_id`` (all of them when ``ids`` is None).

    Rows are locked in sorted order first, then updated, to stay consistent
    with the global lock ordering."""
    async with pool.acquire() as conn:
        async with conn.transaction():
            if ids is None:
                rows = await conn.fetch(
                    "SELECT id FROM graph_objects WHERE locked_by = $1 ORDER BY id FOR UPDATE",
                    user_id,
                )
            else:
                targets = await _closure(conn, DESCENDANTS_SQL, sorted_ids(ids))
                rows = await conn.fetch(
                    "SELECT id FROM graph_objects WHERE id = ANY($1::uuid[]) AND locked_by = $2 "
                    "ORDER BY id FOR UPDATE",
                    targets, user_id,
                )
            released = sorted_ids(r["id"] for r in rows)
            if released:
                await conn.execute(
                    "UPDATE graph_objects SET locked_by = NULL, lock_expires_at = NULL "
                    "WHERE id = ANY($1::uuid[]) AND locked_by = $2",
                    released, user_id,
                )
    return released


async def handle_unlock(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: UnlockMsg) -> None:
    released = await release_locks(pool, client.user_id, [str(i) for i in msg.ids])
    if released:
        mgr.broadcast({"event": "OBJECT_UNLOCKED", "ids": released})


async def sweep_expired_locks(pool: asyncpg.Pool, mgr: ConnectionManager) -> list[str]:
    """Release every lock whose TTL has elapsed; broadcast OBJECT_UNLOCKED."""
    async with pool.acquire() as conn:
        async with conn.transaction():
            rows = await conn.fetch(
                "SELECT id FROM graph_objects "
                "WHERE locked_by IS NOT NULL AND lock_expires_at <= clock_timestamp() "
                "ORDER BY id FOR UPDATE SKIP LOCKED"
            )
            ids = sorted_ids(r["id"] for r in rows)
            if ids:
                await conn.execute(
                    "UPDATE graph_objects SET locked_by = NULL, lock_expires_at = NULL "
                    "WHERE id = ANY($1::uuid[])",
                    ids,
                )
    if ids:
        mgr.broadcast({"event": "OBJECT_UNLOCKED", "ids": ids})
    return ids


async def _sweeper_loop(pool: asyncpg.Pool, mgr: ConnectionManager) -> None:
    while True:
        await asyncio.sleep(SWEEP_INTERVAL_SECONDS)
        try:
            await sweep_expired_locks(pool, mgr)
        except asyncio.CancelledError:
            raise
        except Exception:
            logger.exception("lock sweeper iteration failed")


# ---------------------------------------------------------------------------
# Stencil library (per-user customization)
# ---------------------------------------------------------------------------

def library_owner(client: Client, scope: str) -> str:
    """Rows of the shared catalog belong to library.SHARED_OWNER, which can never
    be a real user id, so the per-owner checks also keep the scopes apart."""
    return library.SHARED_OWNER if scope == "shared" else client.user_id


async def library_event(pool: asyncpg.Pool, user_id: str, req_id: ReqId = None,
                        scope: str = "personal") -> dict[str, Any]:
    owner = library.SHARED_OWNER if scope == "shared" else user_id
    return {"event": "LIBRARY", "req_id": req_id, "scope": scope,
            "categories": await library.load_library(pool, owner)}


async def _library_op(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: _Msg, op: Any) -> None:
    """Runs one library mutation, then pushes the full library of that scope: a
    personal library to every connection of its user, the shared catalog to every
    connection. The requester's copy carries its req_id."""
    action = getattr(msg, "action", None)
    scope = getattr(msg, "scope", "personal")
    try:
        await op()
    except LibraryError as exc:
        mgr.unicast(client, error_event(exc.code, exc.message, action=action, req_id=msg.req_id, ids=exc.ids))
        if exc.code == "CONFLICT":  # resync the stale client
            mgr.unicast(client, await library_event(pool, client.user_id, msg.req_id, scope))
        return
    event = await library_event(pool, client.user_id, scope=scope)
    if scope == "shared":
        mgr.broadcast(event, exclude=client)
    else:
        mgr.send_to_user(client.user_id, event, exclude=client)
    mgr.unicast(client, {**event, "req_id": msg.req_id})


async def handle_library_get(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: LibraryGetMsg) -> None:
    if msg.scope == "personal":
        await library.ensure_seeded(pool, client.user_id)
    mgr.unicast(client, await library_event(pool, client.user_id, msg.req_id, msg.scope))


async def handle_category_upsert(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client,
                                 msg: CategoryUpsertMsg) -> None:
    await _library_op(pool, mgr, client, msg, lambda: library.upsert_category(
        pool, library_owner(client, msg.scope), msg.category, msg.expected_version))


async def handle_category_delete(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client,
                                 msg: CategoryDeleteMsg) -> None:
    await _library_op(pool, mgr, client, msg, lambda: library.delete_category(
        pool, library_owner(client, msg.scope), msg.id))


async def handle_item_upsert(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: ItemUpsertMsg) -> None:
    await _library_op(pool, mgr, client, msg, lambda: library.upsert_item(
        pool, library_owner(client, msg.scope), msg.item, msg.expected_version))


async def handle_item_delete(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: ItemDeleteMsg) -> None:
    await _library_op(pool, mgr, client, msg, lambda: library.delete_item(
        pool, library_owner(client, msg.scope), msg.id))


async def rules_event(pool: asyncpg.Pool, req_id: ReqId = None) -> dict[str, Any]:
    return {"event": "RULES", "req_id": req_id, "rules": await rules.load_rules(pool)}


async def _rules_op(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: _Msg, op: Any) -> None:
    """One rule mutation, then the full rule list to everyone (the requester's
    copy carries its req_id). On a version conflict the requester is resynced."""
    action = getattr(msg, "action", None)
    try:
        await op()
    except rules.RuleError as exc:
        mgr.unicast(client, error_event(exc.code, exc.message, action=action, req_id=msg.req_id, ids=exc.ids))
        if exc.code in ("CONFLICT", "NOT_FOUND"):
            mgr.unicast(client, await rules_event(pool))
        return
    event = await rules_event(pool)
    mgr.broadcast(event, exclude=client)
    mgr.unicast(client, {**event, "req_id": msg.req_id})


async def handle_rules_get(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: RulesGetMsg) -> None:
    await rules.ensure_seeded(pool)
    mgr.unicast(client, await rules_event(pool, msg.req_id))


async def handle_rule_upsert(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: RuleUpsertMsg) -> None:
    await _rules_op(pool, mgr, client, msg,
                    lambda: rules.upsert_rule(pool, client.user_id, msg.rule, msg.expected_version))


async def handle_rule_delete(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: RuleDeleteMsg) -> None:
    await _rules_op(pool, mgr, client, msg, lambda: rules.delete_rule(pool, msg.id, msg.expected_version))


async def pages_event(pool: asyncpg.Pool, req_id: ReqId = None) -> dict[str, Any]:
    return {"event": "PAGES", "req_id": req_id, "pages": await pages.load_pages(pool)}


async def _pages_op(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: _Msg, op: Any) -> None:
    """One page mutation, then the full page list to everyone (the requester's
    copy carries its req_id). On a version conflict the requester is resynced."""
    action = getattr(msg, "action", None)
    try:
        await op()
    except pages.PageError as exc:
        mgr.unicast(client, error_event(exc.code, exc.message, action=action, req_id=msg.req_id, ids=exc.ids))
        if exc.code in ("CONFLICT", "NOT_FOUND"):
            mgr.unicast(client, await pages_event(pool))
        return
    event = await pages_event(pool)
    mgr.broadcast(event, exclude=client)
    mgr.unicast(client, {**event, "req_id": msg.req_id})


async def handle_pages_get(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: PagesGetMsg) -> None:
    mgr.unicast(client, await pages_event(pool, msg.req_id))


async def handle_page_upsert(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: PageUpsertMsg) -> None:
    await _pages_op(pool, mgr, client, msg,
                    lambda: pages.upsert_page(pool, client.user_id, msg.page, msg.expected_version))


async def handle_page_delete(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, msg: PageDeleteMsg) -> None:
    await _pages_op(pool, mgr, client, msg, lambda: pages.delete_page(pool, msg.id, msg.expected_version))


HANDLERS = {
    "CREATE_BATCH": handle_create_batch,
    "UPDATE_BATCH": handle_update_batch,
    "PAGES_GET": handle_pages_get,
    "PAGE_UPSERT": handle_page_upsert,
    "PAGE_DELETE": handle_page_delete,
    "RULES_GET": handle_rules_get,
    "RULE_UPSERT": handle_rule_upsert,
    "RULE_DELETE": handle_rule_delete,
    "LIBRARY_GET": handle_library_get,
    "CATEGORY_UPSERT": handle_category_upsert,
    "CATEGORY_DELETE": handle_category_delete,
    "ITEM_UPSERT": handle_item_upsert,
    "ITEM_DELETE": handle_item_delete,
    "LOCK": handle_lock,
    "CREATE": handle_create,
    "UPDATE": handle_update,
    "DELETE": handle_delete,
    "UNLOCK": handle_unlock,
}


async def dispatch(pool: asyncpg.Pool, mgr: ConnectionManager, client: Client, raw: str) -> None:
    try:
        data = json.loads(raw)
    except (json.JSONDecodeError, UnicodeDecodeError) as exc:
        mgr.unicast(client, error_event("INVALID_JSON", f"malformed JSON: {exc}"))
        return
    action = data.get("action") if isinstance(data, dict) else None
    req_id = data.get("req_id") if isinstance(data, dict) else None
    if not isinstance(req_id, (int, str)):
        req_id = None
    try:
        msg = client_message_adapter.validate_python(data)
    except ValidationError as exc:
        mgr.unicast(client, error_event(
            "INVALID_MESSAGE", exc.json(include_url=False),
            action=action if isinstance(action, str) else None, req_id=req_id))
        return
    try:
        await HANDLERS[msg.action](pool, mgr, client, msg)
    except asyncpg.DeadlockDetectedError:
        # Should be impossible given sorted locking; surfaced loudly if it ever happens.
        logger.error("deadlock detected handling %s for %s", msg.action, client.user_id)
        mgr.unicast(client, error_event("DEADLOCK", "database deadlock detected; retry",
                                        action=msg.action, req_id=msg.req_id))
    except Exception:
        logger.exception("error handling %s for %s", msg.action, client.user_id)
        mgr.unicast(client, error_event("INTERNAL_ERROR", "internal server error",
                                        action=msg.action, req_id=msg.req_id))


# ---------------------------------------------------------------------------
# App wiring
# ---------------------------------------------------------------------------

@contextlib.asynccontextmanager
async def lifespan(app: FastAPI) -> AsyncIterator[None]:
    dsn = os.environ.get("DATABASE_URL", DEFAULT_DATABASE_URL)
    pool = await create_pool(dsn)
    await library.ensure_schema(pool)  # idempotent; upgrades databases created before 002
    await auth.ensure_schema(pool)  # idempotent; upgrades databases created before 003
    await rules.ensure_schema(pool)  # idempotent; upgrades databases created before 004
    await pages.ensure_schema(pool)  # idempotent; adds the default page (005)
    await pool.execute(EDGE_INDEX_MIGRATION.read_text(encoding="utf-8"))  # idempotent (007)
    manager = ConnectionManager()
    app.state.pool = pool
    app.state.manager = manager
    sweeper = asyncio.create_task(_sweeper_loop(pool, manager), name="lock-sweeper")
    try:
        yield
    finally:
        sweeper.cancel()
        with contextlib.suppress(asyncio.CancelledError):
            await sweeper
        await pool.close()


app = FastAPI(title="Visio Graph Collaboration Backend", lifespan=lifespan)


@app.get("/health")
async def health() -> dict[str, str]:
    return {"status": "ok"}


# ---------------------------------------------------------------------------
# Accounts (HTTP): sign up, log in, log out. See auth.py and the sync-protocol
# skill ("Authentication"). Errors are {"code": ..., "message": ...}.
# ---------------------------------------------------------------------------

class Credentials(BaseModel):
    model_config = ConfigDict(extra="forbid")
    user_id: str = Field(max_length=MAX_USER_ID_LEN)
    password: str = Field(max_length=auth.MAX_PASSWORD_LEN)


AUTH_STATUS = {
    "INVALID_USER_ID": 400, "WEAK_PASSWORD": 400, "INVALID_CREDENTIALS": 401,
    "SIGNUP_DISABLED": 403, "ACCOUNT_DISABLED": 403, "USER_EXISTS": 409, "ALREADY_CONNECTED": 409,
    "TOO_MANY_ATTEMPTS": 429,
}
login_throttle = auth.LoginThrottle()


def auth_error(code: str, message: str) -> JSONResponse:
    return JSONResponse({"code": code, "message": message}, status_code=AUTH_STATUS.get(code, 400))


def signup_allowed() -> bool:
    return os.environ.get("VISIO_ALLOW_SIGNUP", "1").strip().lower() not in ("0", "false", "no", "off")


async def _session_response(pool: asyncpg.Pool, user_id: str) -> dict[str, Any]:
    token, expires = await auth.create_session(pool, user_id)
    return {"user_id": user_id, "token": token, "expires_at": expires.isoformat()}


@app.post("/auth/register", response_model=None)
async def register(creds: Credentials) -> dict[str, Any] | JSONResponse:
    if not signup_allowed():
        return auth_error("SIGNUP_DISABLED", "sign-up is disabled on this server; ask your administrator")
    pool: asyncpg.Pool = app.state.pool
    try:
        await auth.create_user(pool, creds.user_id, creds.password)
    except auth.AuthError as exc:
        return auth_error(exc.code, exc.message)
    logger.info("account created: %s", creds.user_id)
    return await _session_response(pool, creds.user_id)


def already_connected_message(user_id: str) -> str:
    return f"{user_id} is already logged in on another client; log out there first"


def connected_elsewhere(mgr: ConnectionManager, user_id: str, session: str) -> bool:
    """One client per user: True if ``user_id`` is connected with a different login session."""
    return any(c.session != session for c in mgr.user_clients(user_id))


@app.post("/auth/login", response_model=None)
async def login(creds: Credentials,
                authorization: Annotated[str | None, Header()] = None) -> dict[str, Any] | JSONResponse:
    """``Authorization: Bearer <current token>`` (optional) lets the client that is
    connected as this user log in again (e.g. re-entering its password)."""
    if login_throttle.blocked(creds.user_id):
        return auth_error("TOO_MANY_ATTEMPTS", "too many failed attempts; try again in a few minutes")
    pool: asyncpg.Pool = app.state.pool
    try:
        user_id = await auth.authenticate(pool, creds.user_id, creds.password)
    except auth.AuthError as exc:
        if exc.code == "INVALID_CREDENTIALS":
            login_throttle.failed(creds.user_id)
        return auth_error(exc.code, exc.message)
    login_throttle.succeeded(creds.user_id)
    # Checked only after the password, so the online status is not revealed to strangers.
    current = auth.bearer_token(authorization)
    if connected_elsewhere(app.state.manager, user_id, auth.token_hash(current) if current else ""):
        return auth_error("ALREADY_CONNECTED", already_connected_message(user_id))
    return await _session_response(pool, user_id)


@app.post("/auth/logout")
async def logout(authorization: Annotated[str | None, Header()] = None) -> dict[str, str]:
    token = auth.bearer_token(authorization)
    if token:
        await auth.delete_session(app.state.pool, token)
    return {"status": "ok"}


@app.websocket("/ws/{user_id}")
async def ws_endpoint(websocket: WebSocket, user_id: str) -> None:
    if not user_id or len(user_id) > MAX_USER_ID_LEN:
        await websocket.close(code=1008, reason="user_id must be 1-64 characters")
        return
    pool: asyncpg.Pool = websocket.app.state.pool
    mgr: ConnectionManager = websocket.app.state.manager
    await websocket.accept()
    # Login required: a session token of this very user. Accept first, then
    # close with 4401 so the client can tell "log in again" from network errors.
    token = auth.bearer_token(websocket.headers.get("authorization"))
    try:
        authed = await auth.session_user(pool, token) if token else None
    except Exception:
        logger.exception("session lookup failed for %s", user_id)
        authed = None
    if authed != user_id:
        await websocket.close(code=WS_CLOSE_UNAUTHORIZED,
                              reason="login required" if not token else "session expired or invalid; log in again")
        return
    # One client per user (no await between this check and register(): atomic).
    session = auth.token_hash(token)
    if connected_elsewhere(mgr, user_id, session):
        await websocket.close(code=WS_CLOSE_ALREADY_CONNECTED, reason=already_connected_message(user_id))
        return
    for stale in mgr.user_clients(user_id):  # same login session: this client reconnected
        mgr.unregister(stale)
        stale.kick(WS_CLOSE_REPLACED, "replaced by a newer connection of this client")
    client = Client(websocket, user_id, session)
    # Register before snapshotting so no broadcast between snapshot and
    # registration is lost; they are queued and delivered after INIT_GRAPH
    # (clients must ignore OBJECT_UPDATED whose version <= the known version).
    mgr.register(client)
    try:
        snapshot = await load_snapshot(pool)
        await websocket.send_text(dumps(snapshot))
        await library.ensure_seeded(pool, user_id)
        await websocket.send_text(dumps(await library_event(pool, user_id)))
        client.start_writer()
        while True:
            message = await websocket.receive()
            if message["type"] == "websocket.disconnect":
                break
            raw = message.get("text")
            if raw is None and message.get("bytes") is not None:
                raw = message["bytes"].decode("utf-8", errors="replace")
            if raw is None:
                continue
            await dispatch(pool, mgr, client, raw)
    except Exception as exc:  # abrupt network errors on receive/send
        logger.debug("websocket %s ended: %r", user_id, exc)
    finally:
        mgr.unregister(client)
        await client.stop()
        # Locks are per user_id; only release when the user's last connection is gone.
        if not mgr.user_connected(user_id):
            try:
                released = await release_locks(pool, user_id)
            except Exception:
                logger.exception("failed to release locks for %s on disconnect", user_id)
                released = []
            if released:
                mgr.broadcast({"event": "OBJECT_UNLOCKED", "ids": released})
        if websocket.client_state == WebSocketState.CONNECTED:
            with contextlib.suppress(Exception):
                await websocket.close()
