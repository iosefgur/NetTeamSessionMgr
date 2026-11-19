"""UPDATE_BATCH (protocol v1.9): many updates in one transaction, all or nothing."""

import uuid

from tests.conftest import LiveServer


async def _nodes(client, n):
    ids = [str(uuid.uuid4()) for _ in range(n)]
    for i, oid in enumerate(ids):
        await client.send({"action": "CREATE", "id": oid, "object_type": "NODE", "properties": {"x": i, "y": 0}})
    for oid in ids:
        await client.wait_for("OBJECT_CREATED", lambda m, oid=oid: m["object"]["id"] == oid)
    return ids


async def test_batch_applies_everything_and_everyone_sees_it(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    ids = await _nodes(a, 50)
    lock = await a.request({"action": "LOCK", "req_id": 1, "ids": ids}, "LOCK_ACK")
    assert lock["success"]
    items = [{"id": oid, "properties": {"x": 1000 + i, "y": 7}, "expected_version": 1} for i, oid in enumerate(ids)]
    await a.send({"action": "UPDATE_BATCH", "req_id": 2, "items": items})
    ack = await a.wait_for("UPDATE_BATCH_ACK", lambda m: m["req_id"] == 2)
    assert ack["versions"] == {oid: 2 for oid in ids}
    for i, oid in enumerate(ids):  # the usual per-object events, for everyone
        upd = await b.wait_for("OBJECT_UPDATED", lambda m, oid=oid: m["id"] == oid)
        assert upd["properties"]["x"] == 1000 + i and upd["properties"]["y"] == 7 and upd["version"] == 2
        assert upd["updated_by"] == "User_A"


async def test_batch_is_all_or_nothing(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    ids = await _nodes(a, 3)
    assert (await a.request({"action": "LOCK", "req_id": 1, "ids": ids[:2]}, "LOCK_ACK"))["success"]
    # The third object is not locked by A: nothing is written.
    await a.send({"action": "UPDATE_BATCH", "req_id": 2,
                  "items": [{"id": oid, "properties": {"x": 99}} for oid in ids]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 2)
    assert err["code"] == "LOCK_REQUIRED" and err["ids"] == [ids[2]]
    # A stale expected_version: a CONFLICT naming it, nothing written.
    await a.send({"action": "UPDATE_BATCH", "req_id": 3, "items": [
        {"id": ids[0], "properties": {"x": 5}, "expected_version": 1},
        {"id": ids[1], "properties": {"x": 6}, "expected_version": 7}]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 3)
    assert err["code"] == "CONFLICT" and err["ids"] == [ids[1]]
    await b.assert_no("OBJECT_UPDATED")
    # Duplicate ids and unknown ids are rejected too.
    await a.send({"action": "UPDATE_BATCH", "req_id": 4, "items": [
        {"id": ids[0], "properties": {}}, {"id": ids[0], "properties": {}}]})
    assert (await a.wait_for("ERROR", lambda m: m.get("req_id") == 4))["code"] == "INVALID_MESSAGE"
    ghost = str(uuid.uuid4())
    await a.send({"action": "UPDATE_BATCH", "req_id": 5, "items": [{"id": ghost, "properties": {}}]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 5)
    assert err["code"] == "NOT_FOUND" and err["ids"] == [ghost]
