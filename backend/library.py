"""Per-user stencil library (categories -> items -> custom properties).

Every user owns an independent library stored in PostgreSQL
(``migrations/002_stencil_library.sql``). This module is pure database logic;
``server.py`` wires it into the WebSocket protocol (LIBRARY_GET,
CATEGORY_UPSERT, CATEGORY_DELETE, ITEM_UPSERT, ITEM_DELETE -> LIBRARY).

Locking order (CLAUDE.md rule 1): category rows first, in sorted id order,
then item rows in sorted id order. Deleting a category cascades to its items,
which also takes the category before the items, so the order is consistent.
"""

from __future__ import annotations

import uuid
from pathlib import Path
from typing import Annotated, Any

import asyncpg
from pydantic import BaseModel, ConfigDict, Field, field_validator

MIGRATION_FILE = Path(__file__).parent / "migrations" / "002_stencil_library.sql"

MAX_PROPERTIES = 200
# Owner id of the team-wide shared catalog. User ids are 1-64 characters, so no
# real user can own (or reach through the per-owner checks) these rows.
SHARED_OWNER = ""
MAX_ITEMS_PER_CATEGORY = 500

Name = Annotated[str, Field(min_length=1, max_length=128)]
ShapeName = Annotated[str, Field(min_length=1, max_length=32, pattern=r"^[A-Za-z0-9_\-]+$")]
Dimension = Annotated[float, Field(gt=0, le=10000)]
PropValue = str | bool | int | float | None


def _check_props(value: dict[str, Any]) -> dict[str, Any]:
    if len(value) > MAX_PROPERTIES:
        raise ValueError(f"at most {MAX_PROPERTIES} properties")
    for key, val in value.items():
        if not key or len(key) > 64:
            raise ValueError("property names must be 1-64 characters")
        if isinstance(val, str) and len(val) > 2048:
            raise ValueError(f"property {key!r} value is longer than 2048 characters")
    return value


class ItemIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    category_id: uuid.UUID | None = None  # required for ITEM_UPSERT; implied inside CATEGORY_UPSERT
    name: Name
    shape: ShapeName = "rectangle"
    width: Dimension = 120
    height: Dimension = 80
    properties: dict[str, PropValue] = Field(default_factory=dict)
    style: dict[str, PropValue] = Field(default_factory=dict)
    sort_order: int = 0

    _v_props = field_validator("properties", "style")(_check_props)


class CategoryIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    name: Name
    sort_order: int = 0
    # Only accepted when the category is new (paste of a whole category).
    items: list[ItemIn] | None = Field(default=None, max_length=MAX_ITEMS_PER_CATEGORY)


class LibraryError(Exception):
    def __init__(self, code: str, message: str, ids: list[str] | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.ids = ids or []


# ---------------------------------------------------------------------------
# Schema + default content
# ---------------------------------------------------------------------------

async def ensure_schema(pool: asyncpg.Pool) -> None:
    await pool.execute(MIGRATION_FILE.read_text(encoding="utf-8"))


DEFAULT_LIBRARY: list[dict[str, Any]] = [
    {
        "name": "Network",
        "items": [
            ("Router", "router", 140, 80, {"hostname": "", "ip_address": "", "vendor": "", "model": ""}),
            ("Switch", "switch", 140, 80, {"hostname": "", "ip_address": "", "port_count": 48, "vlan": ""}),
            ("Firewall", "firewall", 140, 80, {"hostname": "", "ip_address": "", "policy": ""}),
            ("Server", "server", 140, 80, {"hostname": "", "ip_address": "", "os": "", "role": ""}),
            ("Workstation", "workstation", 140, 80, {"hostname": "", "ip_address": "", "user": ""}),
            ("Access Point", "access_point", 140, 80, {"ssid": "", "ip_address": "", "channel": ""}),
            ("Database", "database", 140, 80, {"engine": "", "ip_address": "", "port": 5432}),
            ("Internet", "cloud", 160, 100, {"provider": "", "bandwidth": ""}),
        ],
    },
    {
        "name": "Basic Shapes",
        "items": [
            ("Rectangle", "rectangle", 120, 80, {}),
            ("Rounded Rectangle", "rounded", 120, 80, {}),
            ("Ellipse", "ellipse", 120, 80, {}),
            ("Diamond", "diamond", 120, 100, {}),
            ("Text", "text", 120, 40, {}),
        ],
    },
    {
        "name": "Containers",
        "items": [
            ("Container", "container", 320, 220, {"zone": "", "subnet": ""}),
        ],
    },
]


async def ensure_seeded(pool: asyncpg.Pool, owner: str) -> None:
    """Gives a user the default library the first time they connect."""
    async with pool.acquire() as conn, conn.transaction():
        first = await conn.fetchval(
            "INSERT INTO stencil_library_seeded (owner_id) VALUES ($1) "
            "ON CONFLICT DO NOTHING RETURNING owner_id",
            owner,
        )
        if first is None:
            return
        for c_order, cat in enumerate(DEFAULT_LIBRARY):
            cat_id = uuid.uuid4()
            await conn.execute(
                "INSERT INTO stencil_categories (id, owner_id, name, sort_order) VALUES ($1, $2, $3, $4)",
                cat_id, owner, cat["name"], c_order,
            )
            for i_order, (name, shape, w, h, props) in enumerate(cat["items"]):
                await conn.execute(
                    "INSERT INTO stencil_items (id, category_id, name, shape, width, height, properties, sort_order) "
                    "VALUES ($1, $2, $3, $4, $5, $6, $7, $8)",
                    uuid.uuid4(), cat_id, name, shape, float(w), float(h), props, i_order,
                )


# ---------------------------------------------------------------------------
# Reads
# ---------------------------------------------------------------------------

def _item_dict(row: asyncpg.Record) -> dict[str, Any]:
    return {
        "id": str(row["id"]),
        "category_id": str(row["category_id"]),
        "name": row["name"],
        "shape": row["shape"],
        "width": row["width"],
        "height": row["height"],
        "properties": row["properties"] or {},
        "style": row["style"] or {},
        "sort_order": row["sort_order"],
        "version": row["version"],
    }


async def load_library(pool: asyncpg.Pool, owner: str) -> list[dict[str, Any]]:
    async with pool.acquire() as conn:
        cats = await conn.fetch(
            "SELECT id, name, sort_order, version FROM stencil_categories "
            "WHERE owner_id = $1 ORDER BY sort_order, name, id",
            owner,
        )
        items = await conn.fetch(
            "SELECT i.id, i.category_id, i.name, i.shape, i.width, i.height, i.properties, i.style, "
            "       i.sort_order, i.version "
            "FROM stencil_items i JOIN stencil_categories c ON c.id = i.category_id "
            "WHERE c.owner_id = $1 ORDER BY i.sort_order, i.name, i.id",
            owner,
        )
    by_cat: dict[str, list[dict[str, Any]]] = {}
    for row in items:
        by_cat.setdefault(str(row["category_id"]), []).append(_item_dict(row))
    return [
        {
            "id": str(c["id"]),
            "name": c["name"],
            "sort_order": c["sort_order"],
            "version": c["version"],
            "items": by_cat.get(str(c["id"]), []),
        }
        for c in cats
    ]


# ---------------------------------------------------------------------------
# Writes
# ---------------------------------------------------------------------------

async def _lock_owned_categories(conn: asyncpg.Connection, owner: str, ids: list[str]) -> dict[str, asyncpg.Record]:
    ids = sorted(set(ids))
    rows = await conn.fetch(
        "SELECT id, owner_id, version FROM stencil_categories WHERE id = ANY($1::uuid[]) "
        "ORDER BY id FOR UPDATE",
        ids,
    )
    found = {str(r["id"]): r for r in rows if r["owner_id"] == owner}
    missing = [i for i in ids if i not in found]
    if missing:
        raise LibraryError("NOT_FOUND", "category not found", missing)
    return found


def _check_version(current: int, expected: int | None, obj_id: str) -> None:
    if expected is not None and expected != current:
        raise LibraryError(
            "CONFLICT",
            f"stale version: expected {expected}, current {current}; library reloaded",
            [obj_id],
        )


async def _insert_item(conn: asyncpg.Connection, cat_id: uuid.UUID, item: ItemIn) -> None:
    await conn.execute(
        "INSERT INTO stencil_items (id, category_id, name, shape, width, height, properties, style, sort_order) "
        "VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9)",
        item.id, cat_id, item.name, item.shape, item.width, item.height,
        item.properties, item.style, item.sort_order,
    )


async def upsert_category(pool: asyncpg.Pool, owner: str, cat: CategoryIn, expected_version: int | None) -> None:
    cat_id = str(cat.id)
    async with pool.acquire() as conn:
        try:
            async with conn.transaction():
                row = await conn.fetchrow(
                    "SELECT owner_id, version FROM stencil_categories WHERE id = $1 FOR UPDATE", cat.id
                )
                if row is None:
                    await conn.execute(
                        "INSERT INTO stencil_categories (id, owner_id, name, sort_order) VALUES ($1, $2, $3, $4)",
                        cat.id, owner, cat.name, cat.sort_order,
                    )
                    # Items are inserted in sorted id order (consistent row-lock order).
                    for item in sorted(cat.items or [], key=lambda i: str(i.id)):
                        await _insert_item(conn, cat.id, item)
                    return
                if row["owner_id"] != owner:
                    raise LibraryError("NOT_FOUND", "category not found", [cat_id])
                if cat.items is not None:
                    raise LibraryError("INVALID_MESSAGE", "items are only accepted when creating a category",
                                       [cat_id])
                _check_version(row["version"], expected_version, cat_id)
                await conn.execute(
                    "UPDATE stencil_categories SET name = $2, sort_order = $3, version = version + 1, "
                    "updated_at = NOW() WHERE id = $1",
                    cat.id, cat.name, cat.sort_order,
                )
        except asyncpg.UniqueViolationError as exc:
            raise LibraryError("ALREADY_EXISTS", "an item id already exists", [cat_id]) from exc


async def delete_category(pool: asyncpg.Pool, owner: str, cat_id: uuid.UUID) -> None:
    async with pool.acquire() as conn, conn.transaction():
        await _lock_owned_categories(conn, owner, [str(cat_id)])
        await conn.execute("DELETE FROM stencil_categories WHERE id = $1", cat_id)  # cascades to items


async def upsert_item(pool: asyncpg.Pool, owner: str, item: ItemIn, expected_version: int | None) -> None:
    item_id = str(item.id)
    if item.category_id is None:
        raise LibraryError("INVALID_MESSAGE", "item.category_id is required", [item_id])
    async with pool.acquire() as conn, conn.transaction():
        existing = await conn.fetchrow(
            "SELECT category_id FROM stencil_items WHERE id = $1", item.id
        )
        cat_ids = [str(item.category_id)]
        if existing is not None:
            cat_ids.append(str(existing["category_id"]))
        # Categories first (sorted), then the item: same order as delete_category's cascade.
        await _lock_owned_categories(conn, owner, cat_ids)
        row = await conn.fetchrow(
            "SELECT category_id, version FROM stencil_items WHERE id = $1 FOR UPDATE", item.id
        )
        if row is None:  # new item (or deleted concurrently: re-created)
            await _insert_item(conn, item.category_id, item)
            return
        if str(row["category_id"]) not in cat_ids:  # moved concurrently by another session
            raise LibraryError("CONFLICT", "item changed concurrently; library reloaded", [item_id])
        _check_version(row["version"], expected_version, item_id)
        await conn.execute(
            "UPDATE stencil_items SET category_id = $2, name = $3, shape = $4, width = $5, height = $6, "
            "properties = $7, style = $8, sort_order = $9, version = version + 1, updated_at = NOW() "
            "WHERE id = $1",
            item.id, item.category_id, item.name, item.shape, item.width, item.height,
            item.properties, item.style, item.sort_order,
        )


async def delete_item(pool: asyncpg.Pool, owner: str, item_id: uuid.UUID) -> None:
    async with pool.acquire() as conn, conn.transaction():
        cat = await conn.fetchval("SELECT category_id FROM stencil_items WHERE id = $1", item_id)
        if cat is None:
            raise LibraryError("NOT_FOUND", "item not found", [str(item_id)])
        await _lock_owned_categories(conn, owner, [str(cat)])
        await conn.execute("DELETE FROM stencil_items WHERE id = $1 AND category_id = $2", item_id, cat)
