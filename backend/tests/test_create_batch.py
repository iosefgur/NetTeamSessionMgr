"""CREATE_BATCH (protocol v1.11): many creates in one transaction, all or nothing."""

import uuid

from tests.conftest import LiveServer


def _id() -> str:
    return str(uuid.uuid4())


def _node(oid: str, x: int = 0, **extra) -> dict:
    return {"id": oid, "object_type": "NODE", "properties": {"x": x, "y": 0}, **extra}


def _edge(oid: str, src: str, dst: str) -> dict:
    return {"id": oid, "object_type": "EDGE", "source_node_id": src, "target_node_id": dst,
            "source_port": "SOUTH", "target_port": "NORTH", "properties": {"label": "l"}}


async def test_batch_creates_everything_in_order_for_everyone(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    existing = _id()
    await a.send({"action": "CREATE", "req_id": 1, **_node(existing)})
    await a.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == existing)
    box, n1, n2, e1, e2 = _id(), _id(), _id(), _id(), _id()
    # Edges first and a child before its container: references inside the batch
    # may come in any order.
    items = [_edge(e1, n1, n2), _edge(e2, existing, n1),
             {"id": n1, "object_type": "NODE", "parent_id": box, "properties": {"x": 5}},
             _node(n2, 100), {"id": box, "object_type": "CONTAINER", "properties": {"w": 1}}]
    await a.send({"action": "CREATE_BATCH", "req_id": 2, "items": items})
    for client in (a, b):
        ev = await client.wait_for("OBJECTS_CREATED", lambda m: m["req_id"] == 2)
        assert ev["created_by"] == "User_A"
        assert [o["object"]["id"] for o in ev["objects"]] == [e1, e2, n1, n2, box]
        first = ev["objects"][0]
        assert first["object"]["object_type"] == "EDGE" and first["object"]["version"] == 1
        assert first["object"]["properties"] == {"label": "l"}
        assert first["edge"] == {"edge_id": e1, "source_node_id": n1, "target_node_id": n2,
                                 "source_port": "SOUTH", "target_port": "NORTH"}
        assert ev["objects"][2]["object"]["parent_id"] == box and ev["objects"][2]["edge"] is None


async def test_batch_is_all_or_nothing(live_server: LiveServer):
    a = await live_server.connect("User_A")
    taken = _id()
    await a.send({"action": "CREATE", "req_id": 1, **_node(taken)})
    await a.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == taken)
    fresh = _id()

    await a.send({"action": "CREATE_BATCH", "req_id": 2, "items": [_node(fresh), _node(taken)]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 2)
    assert err["code"] == "ALREADY_EXISTS" and err["ids"] == [taken]

    ghost = _id()
    await a.send({"action": "CREATE_BATCH", "req_id": 3, "items": [_node(fresh), _edge(_id(), fresh, ghost)]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 3)
    assert err["code"] == "INVALID_REFERENCE" and err["ids"] == [ghost]

    await a.send({"action": "CREATE_BATCH", "req_id": 4, "items": [_node(fresh, parent_id=taken)]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 4)
    assert err["code"] == "INVALID_REFERENCE"  # a NODE is not a container

    p, q = _id(), _id()
    await a.send({"action": "CREATE_BATCH", "req_id": 5, "items": [
        {"id": p, "object_type": "CONTAINER", "parent_id": q},
        {"id": q, "object_type": "CONTAINER", "parent_id": p}]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 5)
    assert err["code"] == "INVALID_REFERENCE" and sorted(err["ids"]) == sorted([p, q])

    await a.send({"action": "CREATE_BATCH", "req_id": 6, "items": [_node(fresh), _node(fresh)]})
    err = await a.wait_for("ERROR", lambda m: m.get("req_id") == 6)
    assert err["code"] == "INVALID_MESSAGE"

    # Nothing of the rejected batches exists: the fresh id is still free.
    await a.send({"action": "CREATE_BATCH", "req_id": 7, "items": [_node(fresh)]})
    ev = await a.wait_for("OBJECTS_CREATED", lambda m: m["req_id"] == 7)
    assert ev["objects"][0]["object"]["id"] == fresh


async def test_batch_of_thousands_is_one_transaction(live_server: LiveServer):
    a = await live_server.connect("User_A")
    nodes = [_id() for _ in range(2000)]
    items = [_node(n, i) for i, n in enumerate(nodes)] + \
            [_edge(_id(), nodes[(i - 1) // 4], nodes[i]) for i in range(1, 2000)]
    await a.send({"action": "CREATE_BATCH", "req_id": 9, "items": items})
    ev = await a.wait_for("OBJECTS_CREATED", lambda m: m["req_id"] == 9, timeout=30.0)
    assert len(ev["objects"]) == 3999
