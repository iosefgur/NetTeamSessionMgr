"""Team-wide network validation rules (protocol v1.6, see the sync-protocol skill).

Rules are evaluated by the clients (Problems pane); the server only stores
them, checks versions and broadcasts the full rule list after every change.

Locking (CLAUDE.md rule 1): a mutation touches exactly one rule row
(SELECT ... FOR UPDATE on that id), so there is no multi-row ordering issue.
"""

from __future__ import annotations

import uuid
from pathlib import Path
from typing import Annotated, Any, Literal

import asyncpg
from pydantic import BaseModel, ConfigDict, Field, field_validator

MIGRATION_FILE = Path(__file__).resolve().parent / "migrations" / "004_validation_rules.sql"

RULE_KINDS = (
    "unconnected", "required", "pattern", "port_capacity", "unique",
    "ends_equal", "same_subnet", "link_matches_ends", "interface_unique", "link_required",
)
MAX_RULES = 500
MAX_PARAMS = 32

DEVICE_KINDS = ["router", "switch", "firewall", "server", "workstation", "access_point", "database"]

# (name, kind, severity, enabled, params)
DEFAULT_RULES: list[tuple[str, str, str, bool, dict[str, Any]]] = [
    ("Device not connected", "unconnected", "warning", True, {"applies_to": DEVICE_KINDS}),
    ("Vendor missing", "required", "warning", True, {"property": "vendor", "applies_to": DEVICE_KINDS}),
    ("Device type missing", "required", "info", True, {"property": "type", "applies_to": DEVICE_KINDS}),
    ("Invalid IP address", "pattern", "error", True,
     {"property": "ip_address", "preset": "ipv4", "allow_empty": True}),
    ("More connections than ports", "port_capacity", "error", True, {"property": "port_count"}),
    ("Duplicate IP address", "unique", "error", True, {"property": "ip_address"}),
    ("Duplicate hostname", "unique", "warning", True, {"property": "hostname", "ignore_case": True}),
    ("Interface used by two connections", "interface_unique", "error", True, {}),
    ("Link speed differs from a device", "link_matches_ends", "warning", True,
     {"link_property": "speed", "device_property": "speed"}),
    ("Speed differs at the two ends", "ends_equal", "warning", False, {"property": "speed", "ignore_empty": True}),
    ("SFP type differs at the two ends", "ends_equal", "warning", True, {"property": "sfp", "ignore_empty": True}),
    ("Ends in different subnets", "same_subnet", "error", False, {"property": "ip_address", "prefix": 24}),
]


class RuleError(Exception):
    def __init__(self, code: str, message: str, ids: list[str] | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.ids = ids or []


def _check_params(value: dict[str, Any]) -> dict[str, Any]:
    if len(value) > MAX_PARAMS:
        raise ValueError(f"at most {MAX_PARAMS} parameters")
    for key, val in value.items():
        if not key or len(key) > 64:
            raise ValueError("parameter names must be 1-64 characters")
        items = val if isinstance(val, list) else [val]
        if len(items) > 200:
            raise ValueError(f"parameter {key!r} has too many values")
        for v in items:
            if not isinstance(v, (str, int, float, bool)) and v is not None:
                raise ValueError(f"parameter {key!r} must be text, a number, yes/no or a list of those")
            if isinstance(v, str) and len(v) > 1024:
                raise ValueError(f"parameter {key!r} is longer than 1024 characters")
    return value


class RuleIn(BaseModel):
    model_config = ConfigDict(extra="ignore")
    id: uuid.UUID
    name: Annotated[str, Field(min_length=1, max_length=128)]
    kind: Literal[RULE_KINDS]  # type: ignore[valid-type]
    severity: Literal["error", "warning", "info"] = "warning"
    enabled: bool = True
    params: dict[str, Any] = Field(default_factory=dict)
    sort_order: int = 0

    _v_params = field_validator("params")(_check_params)


async def ensure_schema(pool: asyncpg.Pool) -> None:
    await pool.execute(MIGRATION_FILE.read_text(encoding="utf-8"))


async def ensure_seeded(pool: asyncpg.Pool) -> None:
    async with pool.acquire() as conn, conn.transaction():
        await conn.execute("LOCK TABLE validation_rules_seeded IN EXCLUSIVE MODE")
        if await conn.fetchval("SELECT 1 FROM validation_rules_seeded"):
            return
        for order, (name, kind, severity, enabled, params) in enumerate(DEFAULT_RULES):
            await conn.execute(
                "INSERT INTO validation_rules (id, name, kind, severity, enabled, params, sort_order) "
                "VALUES ($1, $2, $3, $4, $5, $6, $7)",
                uuid.uuid4(), name, kind, severity, enabled, params, order)
        await conn.execute("INSERT INTO validation_rules_seeded DEFAULT VALUES")


def _row(r: asyncpg.Record) -> dict[str, Any]:
    return {
        "id": str(r["id"]), "name": r["name"], "kind": r["kind"], "severity": r["severity"],
        "enabled": r["enabled"], "params": r["params"] or {}, "sort_order": r["sort_order"],
        "version": r["version"], "updated_by": r["updated_by"],
        "updated_at": r["updated_at"].isoformat() if r["updated_at"] else None,
    }


async def load_rules(pool: asyncpg.Pool) -> list[dict[str, Any]]:
    rows = await pool.fetch(
        "SELECT id, name, kind, severity, enabled, params, sort_order, version, updated_by, updated_at "
        "FROM validation_rules ORDER BY sort_order, name, id")
    return [_row(r) for r in rows]


def _check_version(current: int, expected: int | None, rule_id: str) -> None:
    if expected is not None and expected != current:
        raise RuleError("CONFLICT", f"rule was changed by someone else (now version {current})", [rule_id])


async def upsert_rule(pool: asyncpg.Pool, user_id: str, rule: RuleIn, expected_version: int | None) -> None:
    """expected_version: None = no check; 0 = the rule must not exist yet; n = must be at version n."""
    rid = str(rule.id)
    async with pool.acquire() as conn, conn.transaction():
        row = await conn.fetchrow("SELECT version FROM validation_rules WHERE id = $1 FOR UPDATE", rule.id)
        if row is None:
            if expected_version not in (None, 0):
                raise RuleError("CONFLICT", "rule was deleted by someone else", [rid])
            if await conn.fetchval("SELECT COUNT(*) FROM validation_rules") >= MAX_RULES:
                raise RuleError("LIMIT", f"at most {MAX_RULES} rules", [rid])
            await conn.execute(
                "INSERT INTO validation_rules (id, name, kind, severity, enabled, params, sort_order, updated_by) "
                "VALUES ($1, $2, $3, $4, $5, $6, $7, $8)",
                rule.id, rule.name, rule.kind, rule.severity, rule.enabled, rule.params, rule.sort_order, user_id)
            return
        if expected_version == 0:
            raise RuleError("CONFLICT", "rule already exists", [rid])
        _check_version(row["version"], expected_version, rid)
        await conn.execute(
            "UPDATE validation_rules SET name = $2, kind = $3, severity = $4, enabled = $5, params = $6, "
            "sort_order = $7, version = version + 1, updated_by = $8, updated_at = NOW() WHERE id = $1",
            rule.id, rule.name, rule.kind, rule.severity, rule.enabled, rule.params, rule.sort_order, user_id)


async def delete_rule(pool: asyncpg.Pool, rule_id: uuid.UUID, expected_version: int | None) -> None:
    rid = str(rule_id)
    async with pool.acquire() as conn, conn.transaction():
        row = await conn.fetchrow("SELECT version FROM validation_rules WHERE id = $1 FOR UPDATE", rule_id)
        if row is None:
            raise RuleError("NOT_FOUND", "rule not found", [rid])
        _check_version(row["version"], expected_version, rid)
        await conn.execute("DELETE FROM validation_rules WHERE id = $1", rule_id)
