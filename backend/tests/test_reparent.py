"""Re-parenting (protocol v1.13): UPDATE / UPDATE_BATCH may carry "parent_id"."""

import asyncio
import uuid

from tests.conftest import LiveServer


async def _create(client, object_type, parent=None, **extra):
    oid = str(uuid.uuid4())
    msg = {"action": "CREATE", "id": oid, "object_type": object_type, "parent_id": parent,
           "properties": {"x": 10, "y": 10}}
    msg.update(extra)
    await client.send(msg)
    await client.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == oid)
    return oid


async def _lock(client, ids, req_id=1):
    ack = await client.request({"action": "LOCK", "req_id": req_id, "ids": sorted(ids)}, "LOCK_ACK")
    assert ack["success"], ack
    return ack


async def _parent_in_db(db, oid):
    return await db.fetchval("SELECT parent_id::text FROM graph_objects WHERE id = $1", oid)


async def test_move_into_and_out_of_container(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    box = await _create(a, "CONTAINER")
    node = await _create(a, "NODE")
    # The container needs no edit lock: only the moved shape does.
    await _lock(a, [node])
    await a.send({"action": "UPDATE", "req_id": 2, "id": node, "parent_id": box,
                  "properties": {"x": 5, "y": 6}, "expected_version": 1})
    upd = await b.wait_for("OBJECT_UPDATED", lambda m: m["id"] == node)
    assert upd["parent_id"] == box and upd["version"] == 2 and upd["properties"]["x"] == 5
    assert await _parent_in_db(db, node) == box
    # Moving the container's lock now covers the node too.
    await a.send({"action": "UNLOCK", "ids": [node]})
    ack = await _lock(a, [box], req_id=3)
    assert node in ack["ids"]
    # Back to the top level: "parent_id": null.
    await a.send({"action": "UPDATE", "req_id": 4, "id": node, "parent_id": None, "properties": {}})
    upd = await b.wait_for("OBJECT_UPDATED", lambda m: m["id"] == node and m["version"] == 3)
    assert upd["parent_id"] is None
    assert await _parent_in_db(db, node) is None


async def test_plain_update_keeps_parent(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    box = await _create(a, "CONTAINER")
    node = await _create(a, "NODE", parent=box)
    await _lock(a, [node])
    await a.send({"action": "UPDATE", "req_id": 2, "id": node, "properties": {"x": 1}})
    upd = await a.wait_for("OBJECT_UPDATED", lambda m: m["id"] == node)
    assert upd["parent_id"] == box
    assert await _parent_in_db(db, node) == box


async def test_invalid_targets_are_rejected(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    outer = await _create(a, "CONTAINER")
    inner = await _create(a, "CONTAINER", parent=outer)
    node = await _create(a, "NODE")
    other = await _create(a, "NODE")
    edge = await _create(a, "EDGE", source_node_id=node, target_node_id=other)
    await _lock(a, [outer, node, other, edge])  # outer's lock covers inner

    async def rejected(req_id, oid, parent):
        await a.send({"action": "UPDATE", "req_id": req_id, "id": oid, "parent_id": parent, "properties": {}})
        return await a.wait_for("ERROR", lambda m: m.get("req_id") == req_id)

    err = await rejected(10, outer, inner)  # into its own child
    assert err["code"] == "INVALID_REFERENCE" and err["ids"] == [outer]
    assert (await rejected(11, node, other))["code"] == "INVALID_REFERENCE"  # parent is a NODE
    assert (await rejected(12, node, str(uuid.uuid4())))["code"] == "INVALID_REFERENCE"  # unknown
    assert (await rejected(13, edge, outer))["code"] == "INVALID_REFERENCE"  # connectors stay top-level
    assert (await rejected(14, node, node))["code"] == "INVALID_MESSAGE"  # own parent
    assert await _parent_in_db(db, outer) is None and await _parent_in_db(db, node) is None


async def test_reparent_requires_lock_and_version(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    box = await _create(a, "CONTAINER")
    node = await _create(a, "NODE")
    await b.send({"action": "UPDATE", "req_id": 1, "id": node, "parent_id": box, "properties": {}})
    assert (await b.wait_for("ERROR", lambda m: m.get("req_id") == 1))["code"] == "LOCK_REQUIRED"
    await _lock(a, [node], req_id=2)
    await a.send({"action": "UPDATE", "req_id": 3, "id": node, "parent_id": box, "properties": {},
                  "expected_version": 9})
    conflict = await a.wait_for("CONFLICT", lambda m: m.get("req_id") == 3)
    assert conflict["current_version"] == 1


async def test_batch_reparent_is_all_or_nothing(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    box = await _create(a, "CONTAINER")
    n1 = await _create(a, "NODE")
    n2 = await _create(a, "NODE", parent=box)
    other = await _create(a, "CONTAINER")
    await _lock(a, [n1, box, other])  # box's lock covers n2
    # One bad item (a container into a NODE) rejects the whole batch.
    await a.send({"action": "UPDATE_BATCH", "req_id": 2, "items": [
        {"id": n1, "properties": {"x": 1}, "parent_id": box},
        {"id": other, "properties": {}, "parent_id": n1}]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 2)
    assert err["code"] == "INVALID_REFERENCE"
    assert await _parent_in_db(db, n1) is None
    # Mixed batch: one in, one out, one plain update.
    await a.send({"action": "UPDATE_BATCH", "req_id": 3, "items": [
        {"id": n1, "properties": {"x": 1}, "parent_id": box},
        {"id": n2, "properties": {"x": 2}, "parent_id": None},
        {"id": other, "properties": {"x": 3}}]})
    ack = await a.wait_for("UPDATE_BATCH_ACK", lambda m: m["req_id"] == 3)
    assert set(ack["versions"]) == {n1, n2, other}
    seen = {}
    for oid in (n1, n2, other):
        seen[oid] = (await b.wait_for("OBJECT_UPDATED", lambda m, oid=oid: m["id"] == oid))["parent_id"]
    assert seen == {n1: box, n2: None, other: None}
    # Swapping containers into each other in one batch is a cycle.
    await a.send({"action": "UPDATE_BATCH", "req_id": 4, "items": [
        {"id": box, "properties": {}, "parent_id": other},
        {"id": other, "properties": {}, "parent_id": box}]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 4)
    assert err["code"] == "INVALID_REFERENCE" and set(err["ids"]) == {box, other}


async def test_concurrent_cross_moves_cannot_make_a_cycle(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    x = await _create(a, "CONTAINER")
    y = await _create(a, "CONTAINER")
    await _lock(a, [x])
    await _lock(b, [y])
    for round_ in range(5):
        await asyncio.gather(
            a.send({"action": "UPDATE", "id": x, "parent_id": y, "properties": {}}),
            b.send({"action": "UPDATE", "id": y, "parent_id": x, "properties": {}}),
        )
        await asyncio.sleep(0.3)
        px, py = await _parent_in_db(db, x), await _parent_in_db(db, y)
        assert not (px == y and py == x), f"cycle written in round {round_}"
        assert px == y or py == x, "one of the two moves should win"
        for c, oid in ((a, x), (b, y)):  # back to the top level for the next round
            await c.send({"action": "UPDATE", "id": oid, "parent_id": None, "properties": {}})
        await asyncio.sleep(0.2)
        assert await _parent_in_db(db, x) is None and await _parent_in_db(db, y) is None
