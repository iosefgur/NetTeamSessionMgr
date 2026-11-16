"""Concurrency / protocol tests driven through real WebSocket clients."""

import asyncio
import json
import uuid

import pytest

import server
from tests.conftest import SEED_EDGE, SEED_NODE_1, SEED_NODE_2, LiveServer


async def _lock_ok(client, ids, req_id=1):
    ack = await client.request({"action": "LOCK", "req_id": req_id, "ids": ids}, "LOCK_ACK")
    assert ack["success"], ack
    return ack


async def _create_nodes(client, n, **extra):
    ids = [str(uuid.uuid4()) for _ in range(n)]
    for i, oid in enumerate(ids):
        await client.send({"action": "CREATE", "id": oid, "object_type": "NODE",
                           "properties": {"x": i * 10, "y": 0}, **extra})
    for oid in ids:
        await client.wait_for("OBJECT_CREATED", lambda m, oid=oid: m["object"]["id"] == oid)
    return ids


# ---------------------------------------------------------------------------

async def test_init_graph_snapshot(live_server: LiveServer):
    ws = await live_server.connect("User_A")
    init = ws.history[0]
    assert init["event"] == "INIT_GRAPH"
    objs = {o["id"]: o for o in init["objects"]}
    assert set(objs) == {SEED_NODE_1, SEED_NODE_2, SEED_EDGE}
    assert all(o["locked_by"] is None and o["version"] == 1 for o in objs.values())
    assert init["edges"] == [{
        "edge_id": SEED_EDGE, "source_node_id": SEED_NODE_1, "target_node_id": SEED_NODE_2,
        "source_port": "EAST", "target_port": "WEST",
    }]


async def test_two_clients_race_for_same_lock(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    for round_no in range(10):
        await asyncio.gather(
            a.send({"action": "LOCK", "req_id": round_no, "ids": [SEED_NODE_1]}),
            b.send({"action": "LOCK", "req_id": round_no, "ids": [SEED_NODE_1]}),
        )
        ack_a, ack_b = await asyncio.gather(a.wait_for("LOCK_ACK"), b.wait_for("LOCK_ACK"))
        winners = [ack for ack in (ack_a, ack_b) if ack["success"]]
        assert len(winners) == 1, (ack_a, ack_b)
        winner_name = winners[0]["locked_by"]
        winner, loser = (a, b) if winner_name == "User_A" else (b, a)
        loser_ack = ack_b if winner is a else ack_a
        assert loser_ack["reason"] == "LOCKED" and loser_ack["locked_by"] == winner_name
        assert await db.fetchval("SELECT locked_by FROM graph_objects WHERE id=$1",
                                 SEED_NODE_1) == winner_name
        # the loser is told who holds it
        await loser.wait_for("OBJECT_LOCKED", lambda m: m["locked_by"] == winner_name)
        await winner.send({"action": "UNLOCK", "ids": [SEED_NODE_1]})
        await loser.wait_for("OBJECT_UNLOCKED", lambda m: SEED_NODE_1 in m["ids"])
        await winner.wait_for("OBJECT_UNLOCKED", lambda m: SEED_NODE_1 in m["ids"])


async def test_multi_lock_opposite_order_no_deadlock(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    ids = await _create_nodes(a, 6)
    await b.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == ids[-1])
    for round_no in range(15):
        await asyncio.gather(
            a.send({"action": "LOCK", "req_id": round_no, "ids": ids}),
            b.send({"action": "LOCK", "req_id": round_no, "ids": list(reversed(ids))}),
        )
        ack_a, ack_b = await asyncio.gather(a.wait_for("LOCK_ACK", timeout=10),
                                            b.wait_for("LOCK_ACK", timeout=10))
        assert [ack_a["success"], ack_b["success"]].count(True) == 1, (ack_a, ack_b)
        winner_ack = ack_a if ack_a["success"] else ack_b
        loser_ack = ack_b if ack_a["success"] else ack_a
        assert winner_ack["ids"] == sorted(ids)
        assert loser_ack["reason"] == "LOCKED"
        holders = await db.fetch("SELECT DISTINCT locked_by FROM graph_objects WHERE id = ANY($1::uuid[])", ids)
        assert [r["locked_by"] for r in holders] == [winner_ack["locked_by"]]  # all-or-nothing
        winner = a if winner_ack is ack_a else b
        await winner.send({"action": "UNLOCK", "ids": ids})
        await a.wait_for("OBJECT_UNLOCKED")
        await b.wait_for("OBJECT_UNLOCKED")
    for c in (a, b):
        assert not [m for m in c.history if m.get("event") == "ERROR"], c.history


class _RecordingClient:
    """Stand-in for server.Client that records unicast payloads."""

    def __init__(self, user_id: str) -> None:
        self.user_id = user_id
        self.out: list[dict] = []

    def enqueue(self, text: str) -> None:
        self.out.append(json.loads(text))


async def test_many_overlapping_lock_orders_do_not_deadlock(live_server: LiveServer, database_url):
    """8 concurrent handle_lock calls over the same 8 rows, each in a different
    rotation/direction. Sorted FOR UPDATE must yield exactly one winner and no
    deadlock (PostgreSQL would raise DeadlockDetectedError otherwise)."""
    seed = await live_server.connect("seed")
    ids = await _create_nodes(seed, 8)
    pool = await server.create_pool(database_url)
    mgr = server.ConnectionManager()
    try:
        clients = [_RecordingClient(f"U{i}") for i in range(8)]
        msgs = []
        for i in range(8):
            order = ids[i:] + ids[:i]
            if i % 2:
                order.reverse()
            msgs.append(server.LockMsg(action="LOCK", req_id=i, ids=order))
        await asyncio.wait_for(asyncio.gather(*(
            server.dispatch(pool, mgr, c, json.dumps(m.model_dump(mode="json")))
            for c, m in zip(clients, msgs)
        )), 15)
        acks = [c.out[0] for c in clients]
        assert all(a["event"] == "LOCK_ACK" for a in acks), acks
        assert sum(a["success"] for a in acks) == 1, acks
        assert all(a["success"] or a["reason"] == "LOCKED" for a in acks), acks
    finally:
        await pool.close()


async def test_update_without_lock_rejected(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    err = await a.request({"action": "UPDATE", "req_id": 7, "id": SEED_NODE_1,
                           "properties": {"x": 999}}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED" and err["req_id"] == 7 and err["ids"] == [SEED_NODE_1]
    # also rejected while somebody else holds the lock
    await _lock_ok(b, [SEED_NODE_1])
    err = await a.request({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 5}}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED"
    row = await db.fetchrow("SELECT version, properties FROM graph_objects WHERE id=$1", SEED_NODE_1)
    assert row["version"] == 1 and row["properties"]["x"] == 100
    await b.assert_no("OBJECT_UPDATED")


async def test_update_with_lock_merges_and_broadcasts(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1])
    await a.send({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 240, "y": 180}})
    for c in (a, b):
        upd = await c.wait_for("OBJECT_UPDATED")
        assert upd["version"] == 2
        assert upd["properties"]["x"] == 240 and upd["properties"]["label"] == "Core Router"


async def test_stale_expected_version_conflict(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    # A moves the node (v1 -> v2) and releases.
    await _lock_ok(a, [SEED_NODE_1])
    await a.send({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 200}})
    assert (await a.wait_for("OBJECT_UPDATED"))["version"] == 2
    await a.send({"action": "UNLOCK", "ids": [SEED_NODE_1]})
    await a.wait_for("OBJECT_UNLOCKED")
    # B edits on top (v2 -> v3).
    await _lock_ok(b, [SEED_NODE_1])
    await b.send({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 300}, "expected_version": 2})
    assert (await a.wait_for("OBJECT_UPDATED"))["version"] == 3
    await b.send({"action": "UNLOCK", "ids": [SEED_NODE_1]})
    await a.wait_for("OBJECT_UNLOCKED")
    # A's Undo is based on v2 -> must CONFLICT, no write.
    await _lock_ok(a, [SEED_NODE_1], req_id=2)
    conflict = await a.request({"action": "UPDATE", "req_id": 9, "id": SEED_NODE_1,
                                "properties": {"x": 100}, "expected_version": 2}, "CONFLICT")
    assert conflict["id"] == SEED_NODE_1
    assert conflict["current_version"] == 3
    assert conflict["current_properties"]["x"] == 300
    row = await db.fetchrow("SELECT version, properties FROM graph_objects WHERE id=$1", SEED_NODE_1)
    assert row["version"] == 3 and row["properties"]["x"] == 300
    await b.assert_no("CONFLICT")
    await b.assert_no("OBJECT_UPDATED", predicate=lambda m: m["version"] > 3)
    # With the right version it goes through.
    await a.send({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 100}, "expected_version": 3})
    assert (await b.wait_for("OBJECT_UPDATED", lambda m: m["version"] == 4))["properties"]["x"] == 100


async def test_delete_node_requires_edge_locks_then_cascades(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1])
    err = await a.request({"action": "DELETE", "req_id": 3, "ids": [SEED_NODE_1]}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED" and err["ids"] == [SEED_EDGE]
    assert await db.fetchval("SELECT count(*) FROM graph_objects") == 3
    await b.assert_no("OBJECT_DELETED")

    await _lock_ok(a, [SEED_EDGE], req_id=2)
    await a.send({"action": "DELETE", "ids": [SEED_NODE_1]})
    for c in (a, b):
        deleted = await c.wait_for("OBJECT_DELETED")
        assert deleted["ids"] == sorted([SEED_NODE_1, SEED_EDGE])
    assert await db.fetchval("SELECT count(*) FROM graph_edges") == 0
    remaining = await db.fetch("SELECT id FROM graph_objects")
    assert [str(r["id"]) for r in remaining] == [SEED_NODE_2]


async def test_delete_rejected_when_edge_locked_by_other_user(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1])
    await _lock_ok(b, [SEED_EDGE])
    err = await a.request({"action": "DELETE", "ids": [SEED_NODE_1]}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED" and err["ids"] == [SEED_EDGE]
    assert await db.fetchval("SELECT count(*) FROM graph_objects") == 3


async def test_container_lock_includes_descendants_and_delete_cascades(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    cont = str(uuid.uuid4())
    await a.send({"action": "CREATE", "id": cont, "object_type": "CONTAINER", "properties": {"label": "DMZ"}})
    await a.wait_for("OBJECT_CREATED")
    kids = await _create_nodes(a, 2, parent_id=cont)
    edge = str(uuid.uuid4())
    await a.send({"action": "CREATE", "id": edge, "object_type": "EDGE", "properties": {},
                  "source_node_id": kids[0], "target_node_id": SEED_NODE_2,
                  "source_port": "SOUTH", "target_port": "NORTH"})
    created = await b.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == edge)
    assert created["edge"] == {"edge_id": edge, "source_node_id": kids[0],
                               "target_node_id": SEED_NODE_2, "source_port": "SOUTH",
                               "target_port": "NORTH"}

    ack = await _lock_ok(a, [cont])
    assert ack["ids"] == sorted([cont, *kids])
    locked = await b.wait_for("OBJECT_LOCKED")
    assert locked["ids"] == ack["ids"] and locked["locked_by"] == "User_A"
    # B cannot grab a child of A's container
    nack = await b.request({"action": "LOCK", "ids": [kids[1]]}, "LOCK_ACK")
    assert not nack["success"] and nack["locked_by"] == "User_A"

    err = await a.request({"action": "DELETE", "ids": [cont]}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED" and err["ids"] == [edge]
    await _lock_ok(a, [edge], req_id=2)
    await a.send({"action": "DELETE", "ids": [cont]})
    deleted = await b.wait_for("OBJECT_DELETED")
    assert deleted["ids"] == sorted([cont, *kids, edge])
    assert await db.fetchval("SELECT count(*) FROM graph_objects WHERE id = ANY($1::uuid[])",
                             [cont, *kids, edge]) == 0


async def test_unlock_only_releases_own_locks(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1])
    await b.send({"action": "UNLOCK", "ids": [SEED_NODE_1]})
    await a.assert_no("OBJECT_UNLOCKED")
    assert await db.fetchval("SELECT locked_by FROM graph_objects WHERE id=$1", SEED_NODE_1) == "User_A"


async def test_disconnect_releases_locks(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1, SEED_EDGE])
    await a.close()
    unlocked = await b.wait_for("OBJECT_UNLOCKED")
    assert unlocked["ids"] == sorted([SEED_NODE_1, SEED_EDGE])
    assert await db.fetchval("SELECT count(*) FROM graph_objects WHERE locked_by IS NOT NULL") == 0
    await _lock_ok(b, [SEED_NODE_1])


@pytest.mark.sweep_interval(0.1)
async def test_ttl_sweeper_releases_expired_locks(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1, SEED_NODE_2])
    # Age only one lock past its TTL.
    await db.execute("UPDATE graph_objects SET lock_expires_at = now() - interval '1 second' "
                     "WHERE id = $1", SEED_NODE_1)
    unlocked = await b.wait_for("OBJECT_UNLOCKED", timeout=3)
    assert unlocked["ids"] == [SEED_NODE_1]
    rows = {str(r["id"]): r["locked_by"] for r in
            await db.fetch("SELECT id, locked_by FROM graph_objects WHERE object_type='NODE'")}
    assert rows == {SEED_NODE_1: None, SEED_NODE_2: "User_A"}
    # A's expired lock no longer authorises updates
    await _lock_ok(b, [SEED_NODE_1])
    err = await a.request({"action": "UPDATE", "id": SEED_NODE_1, "properties": {"x": 1}}, "ERROR")
    assert err["code"] == "LOCK_REQUIRED"


@pytest.mark.sweep_interval(3600)
async def test_expired_lock_can_be_taken_before_sweep(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await _lock_ok(a, [SEED_NODE_1])
    await db.execute("UPDATE graph_objects SET lock_expires_at = now() - interval '1 second'")
    ack = await _lock_ok(b, [SEED_NODE_1])
    assert ack["locked_by"] == "User_B"


async def test_create_duplicate_and_bad_reference(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    err = await a.request({"action": "CREATE", "id": SEED_NODE_1, "object_type": "NODE"}, "ERROR")
    assert err["code"] == "ALREADY_EXISTS"
    err = await a.request({"action": "CREATE", "id": str(uuid.uuid4()), "object_type": "EDGE",
                           "source_node_id": SEED_NODE_1, "target_node_id": str(uuid.uuid4())}, "ERROR")
    assert err["code"] == "INVALID_REFERENCE"
    err = await a.request({"action": "CREATE", "id": str(uuid.uuid4()), "object_type": "NODE",
                           "parent_id": SEED_NODE_1}, "ERROR")
    assert err["code"] == "INVALID_REFERENCE"
    assert await db.fetchval("SELECT count(*) FROM graph_objects") == 3
