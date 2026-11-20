"""Pages and layers of the shared drawing (protocol v1.8, see the sync-protocol skill).

A page row holds its name, order and layer definitions. Objects belong to a page
through ``properties.page``; objects without it belong to DEFAULT_PAGE_ID.

Deleting a page never cascades to objects here: the client first deletes the
page's objects with the normal locked DELETE (so other users' locks are honoured
and the client can undo it), then deletes the then-empty page. PAGE_DELETE is
refused while objects remain (NOT_EMPTY) and for the last page (LAST_PAGE).

Locking (CLAUDE.md rule 1): a mutation touches exactly one page row
(SELECT ... FOR UPDATE on that id).
"""

from __future__ import annotations

import json
import re
import uuid
from pathlib import Path
from typing import Annotated, Any

import asyncpg
from pydantic import BaseModel, ConfigDict, Field, field_validator

MIGRATION_FILE = Path(__file__).resolve().parent / "migrations" / "005_pages.sql"
GRAPHICS_MIGRATION = Path(__file__).resolve().parent / "migrations" / "006_page_graphics.sql"
DEFAULT_PAGE_ID = uuid.UUID("00000000-0000-0000-0000-000000000001")
MAX_PAGES = 200
MAX_LAYERS = 64
MAX_GRAPHIC_ITEMS = 16
MAX_GRAPHICS_BYTES = 32 * 1024
_COLOR = re.compile(r"^#[0-9A-Fa-f]{6}$")


class PageError(Exception):
    def __init__(self, code: str, message: str, ids: list[str] | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.ids = ids or []


class LayerIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    id: Annotated[str, Field(min_length=1, max_length=64)]
    name: Annotated[str, Field(min_length=1, max_length=64)]
    visible: bool = True
    locked: bool = False
    print: bool = True
    color: str | None = None

    @field_validator("color")
    @classmethod
    def _color(cls, value: str | None) -> str | None:
        if value in (None, ""):
            return None
        if not _COLOR.match(value):
            raise ValueError("color must look like #RRGGBB")
        return value


class PageIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    name: Annotated[str, Field(min_length=1, max_length=128)]
    sort_order: int = 0
    layers: Annotated[list[LayerIn], Field(max_length=MAX_LAYERS)] = Field(default_factory=list)
    # Data Graphics (v1.10): {"items": [...], "legend": bool}; interpreted by the clients.
    graphics: dict[str, Any] = Field(default_factory=dict)

    @field_validator("graphics")
    @classmethod
    def _graphics(cls, value: dict[str, Any]) -> dict[str, Any]:
        items = value.get("items", [])
        if not isinstance(items, list) or len(items) > MAX_GRAPHIC_ITEMS:
            raise ValueError(f"graphics.items must be a list of at most {MAX_GRAPHIC_ITEMS}")
        if len(json.dumps(value)) > MAX_GRAPHICS_BYTES:
            raise ValueError("graphics too large")
        return value

    @field_validator("layers")
    @classmethod
    def _unique_layers(cls, value: list[LayerIn]) -> list[LayerIn]:
        ids = [layer.id for layer in value]
        if len(ids) != len(set(ids)):
            raise ValueError("layer ids must be unique")
        return value


async def ensure_schema(pool: asyncpg.Pool) -> None:
    await pool.execute(MIGRATION_FILE.read_text(encoding="utf-8"))
    await pool.execute(GRAPHICS_MIGRATION.read_text(encoding="utf-8"))


def _row(r: asyncpg.Record) -> dict[str, Any]:
    return {
        "id": str(r["id"]), "name": r["name"], "sort_order": r["sort_order"], "layers": r["layers"] or [],
        "graphics": r["graphics"] or {},
        "version": r["version"], "updated_by": r["updated_by"],
        "updated_at": r["updated_at"].isoformat() if r["updated_at"] else None,
    }


async def load_pages(pool: asyncpg.Pool) -> list[dict[str, Any]]:
    rows = await pool.fetch(
        "SELECT id, name, sort_order, layers, graphics, version, updated_by, updated_at FROM pages "
        "ORDER BY sort_order, name, id")
    return [_row(r) for r in rows]


def _check_version(current: int, expected: int | None, page_id: str) -> None:
    if expected is not None and expected != current:
        raise PageError("CONFLICT", f"page was changed by someone else (now version {current})", [page_id])


async def upsert_page(pool: asyncpg.Pool, user_id: str, page: PageIn, expected_version: int | None) -> None:
    """expected_version: None = no check; 0 = the page must not exist yet; n = must be at version n."""
    pid = str(page.id)
    layers = [layer.model_dump() for layer in page.layers]
    async with pool.acquire() as conn, conn.transaction():
        row = await conn.fetchrow("SELECT version FROM pages WHERE id = $1 FOR UPDATE", page.id)
        if row is None:
            if expected_version not in (None, 0):
                raise PageError("CONFLICT", "page was deleted by someone else", [pid])
            if await conn.fetchval("SELECT COUNT(*) FROM pages") >= MAX_PAGES:
                raise PageError("LIMIT", f"at most {MAX_PAGES} pages", [pid])
            await conn.execute(
                "INSERT INTO pages (id, name, sort_order, layers, graphics, updated_by) VALUES ($1, $2, $3, $4, $5, $6)",
                page.id, page.name, page.sort_order, layers, page.graphics, user_id)
            return
        if expected_version == 0:
            raise PageError("CONFLICT", "page already exists", [pid])
        _check_version(row["version"], expected_version, pid)
        await conn.execute(
            "UPDATE pages SET name = $2, sort_order = $3, layers = $4, graphics = $5, version = version + 1, "
            "updated_by = $6, updated_at = NOW() WHERE id = $1",
            page.id, page.name, page.sort_order, layers, page.graphics, user_id)


async def delete_page(pool: asyncpg.Pool, page_id: uuid.UUID, expected_version: int | None) -> None:
    pid = str(page_id)
    async with pool.acquire() as conn, conn.transaction():
        # Lock every page row in id order: the "last page" check must see a stable count
        # when two users delete different pages at once (sorted: CLAUDE.md rule 1).
        rows = await conn.fetch("SELECT id, version FROM pages ORDER BY id FOR UPDATE")
        row = next((r for r in rows if r["id"] == page_id), None)
        if row is None:
            raise PageError("NOT_FOUND", "page not found", [pid])
        _check_version(row["version"], expected_version, pid)
        if len(rows) <= 1:
            raise PageError("LAST_PAGE", "a drawing needs at least one page", [pid])
        remaining = await conn.fetchval(
            "SELECT COUNT(*) FROM graph_objects WHERE COALESCE(properties->>'page', $2) = $1",
            pid, str(DEFAULT_PAGE_ID))
        if remaining:
            raise PageError("NOT_EMPTY", f"the page still has {remaining} objects; delete them first", [pid])
        await conn.execute("DELETE FROM pages WHERE id = $1", page_id)
