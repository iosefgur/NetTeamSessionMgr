"""Per-user stencil library: categories, items and their custom properties."""

import uuid
from typing import Any

import pytest
from pydantic import ValidationError

import server
from tests.conftest import LiveServer


def new_id() -> str:
    return str(uuid.uuid4())


def find(categories: list[dict[str, Any]], name: str) -> dict[str, Any]:
    return next(c for c in categories if c["name"] == name)


# ---------------------------------------------------------------------------
# DB-free validation
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("payload", [
    {"action": "LIBRARY_GET", "req_id": 1},
    {"action": "CATEGORY_UPSERT", "category": {"id": new_id(), "name": "Cloud"}},
    {"action": "CATEGORY_UPSERT", "category": {"id": new_id(), "name": "Copy", "items": [
        {"id": new_id(), "name": "VM", "shape": "server", "properties": {"cpu": 4, "os": "linux"}}]}},
    {"action": "CATEGORY_DELETE", "id": new_id()},
    {"action": "ITEM_UPSERT", "expected_version": 2, "item": {
        "id": new_id(), "category_id": new_id(), "name": "Edge Router", "shape": "router",
        "width": 160, "height": 90, "properties": {"asn": 65001, "managed": True, "notes": None},
        "style": {"fill": "#DBEAFE"}}},
    {"action": "ITEM_DELETE", "id": new_id()},
])
def test_library_messages_validate(payload):
    assert server.client_message_adapter.validate_python(payload).action == payload["action"]


@pytest.mark.parametrize("payload", [
    {"action": "CATEGORY_UPSERT", "category": {"id": new_id(), "name": ""}},
    {"action": "CATEGORY_UPSERT", "category": {"id": "nope", "name": "X"}},
    {"action": "ITEM_UPSERT", "item": {"id": new_id(), "category_id": new_id(), "name": "A", "width": 0}},
    {"action": "ITEM_UPSERT", "item": {"id": new_id(), "category_id": new_id(), "name": "A", "shape": "a b"}},
    {"action": "ITEM_UPSERT", "item": {"id": new_id(), "category_id": new_id(), "name": "A",
                                       "properties": {"": 1}}},
    {"action": "ITEM_UPSERT", "item": {"id": new_id(), "category_id": new_id(), "name": "A",
                                       "properties": {"nested": {"x": 1}}}},
    {"action": "ITEM_DELETE"},
])
def test_invalid_library_messages_rejected(payload):
    with pytest.raises(ValidationError):
        server.client_message_adapter.validate_python(payload)


# ---------------------------------------------------------------------------
# Against PostgreSQL
# ---------------------------------------------------------------------------

async def test_default_library_seeded_on_connect(live_server: LiveServer):
    a = await live_server.connect("User_A")
    lib = (await a.wait_for("LIBRARY"))["categories"]
    names = [c["name"] for c in lib]
    assert names == ["Network", "Basic Shapes", "Containers"]
    router = next(i for i in find(lib, "Network")["items"] if i["shape"] == "router")
    assert "ip_address" in router["properties"]


async def test_deleting_everything_is_not_reseeded(live_server: LiveServer):
    a = await live_server.connect("User_A")
    for cat in (await a.wait_for("LIBRARY"))["categories"]:
        await a.request({"action": "CATEGORY_DELETE", "req_id": 1, "id": cat["id"]}, "LIBRARY")
    await a.close()
    b = await live_server.connect("User_A")
    assert (await b.wait_for("LIBRARY"))["categories"] == []


async def test_category_and_item_crud_with_properties(live_server: LiveServer):
    a = await live_server.connect("User_A")
    await a.wait_for("LIBRARY")
    cat_id, item_id = new_id(), new_id()

    lib = await a.request({"action": "CATEGORY_UPSERT", "req_id": 7,
                           "category": {"id": cat_id, "name": "Data Center", "sort_order": 9}}, "LIBRARY")
    assert lib["req_id"] == 7
    assert find(lib["categories"], "Data Center")["items"] == []

    item = {"id": item_id, "category_id": cat_id, "name": "Spine", "shape": "switch",
            "properties": {"asn": 65000, "role": "spine"}, "style": {"fill": "#E0F2FE"}}
    lib = await a.request({"action": "ITEM_UPSERT", "req_id": 8, "item": item}, "LIBRARY")
    spine = find(lib["categories"], "Data Center")["items"][0]
    assert spine["properties"] == {"asn": 65000, "role": "spine"}
    assert spine["version"] == 1

    # Update: add one property, remove one, change one.
    item["properties"] = {"asn": 65010, "rack": "R12"}
    lib = await a.request({"action": "ITEM_UPSERT", "req_id": 9, "expected_version": 1, "item": item}, "LIBRARY")
    spine = find(lib["categories"], "Data Center")["items"][0]
    assert spine["properties"] == {"asn": 65010, "rack": "R12"}
    assert spine["version"] == 2

    lib = await a.request({"action": "CATEGORY_UPSERT", "req_id": 10, "expected_version": 1,
                           "category": {"id": cat_id, "name": "DC-1", "sort_order": 9}}, "LIBRARY")
    assert find(lib["categories"], "DC-1")["version"] == 2

    lib = await a.request({"action": "ITEM_DELETE", "req_id": 11, "id": item_id}, "LIBRARY")
    assert find(lib["categories"], "DC-1")["items"] == []


async def test_paste_category_with_items_and_move_item(live_server: LiveServer):
    a = await live_server.connect("User_A")
    lib = (await a.wait_for("LIBRARY"))["categories"]
    network = find(lib, "Network")
    copy_id = new_id()
    pasted = [{**i, "id": new_id(), "category_id": None} for i in network["items"]]
    lib = await a.request({"action": "CATEGORY_UPSERT", "req_id": 1, "category": {
        "id": copy_id, "name": "Network (copy)", "sort_order": 3, "items": pasted}}, "LIBRARY")
    copy = find(lib["categories"], "Network (copy)")
    assert sorted(i["name"] for i in copy["items"]) == sorted(i["name"] for i in network["items"])

    moved = {**copy["items"][0], "category_id": find(lib["categories"], "Basic Shapes")["id"]}
    lib = await a.request({"action": "ITEM_UPSERT", "req_id": 2, "item": moved}, "LIBRARY")
    assert moved["id"] in [i["id"] for i in find(lib["categories"], "Basic Shapes")["items"]]

    # Items inline are rejected for an existing category.
    await a.send({"action": "CATEGORY_UPSERT", "req_id": 3,
                  "category": {"id": copy_id, "name": "X", "items": []}})
    assert (await a.wait_for("ERROR"))["code"] == "INVALID_MESSAGE"


async def test_delete_category_cascades_items(live_server: LiveServer, db):
    a = await live_server.connect("User_A")
    lib = (await a.wait_for("LIBRARY"))["categories"]
    net = find(lib, "Network")
    await a.request({"action": "CATEGORY_DELETE", "req_id": 1, "id": net["id"]}, "LIBRARY")
    left = await db.fetchval("SELECT count(*) FROM stencil_items WHERE category_id = $1", uuid.UUID(net["id"]))
    assert left == 0


async def test_stale_version_conflict_resyncs(live_server: LiveServer):
    a = await live_server.connect("User_A")
    cat = find((await a.wait_for("LIBRARY"))["categories"], "Network")
    await a.request({"action": "CATEGORY_UPSERT", "req_id": 1, "expected_version": cat["version"],
                     "category": {"id": cat["id"], "name": "Net", "sort_order": 0}}, "LIBRARY")
    await a.send({"action": "CATEGORY_UPSERT", "req_id": 2, "expected_version": cat["version"],
                  "category": {"id": cat["id"], "name": "Stale", "sort_order": 0}})
    err = await a.wait_for("ERROR")
    assert err["code"] == "CONFLICT" and err["ids"] == [cat["id"]]
    resync = await a.wait_for("LIBRARY", lambda m: m["req_id"] == 2)
    assert find(resync["categories"], "Net")["version"] == cat["version"] + 1


async def test_libraries_are_private_per_user(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    lib_a = (await a.wait_for("LIBRARY"))["categories"]
    lib_b = (await b.wait_for("LIBRARY"))["categories"]
    assert {c["id"] for c in lib_a}.isdisjoint({c["id"] for c in lib_b})

    victim = lib_a[0]
    await b.send({"action": "CATEGORY_DELETE", "req_id": 1, "id": victim["id"]})
    assert (await b.wait_for("ERROR"))["code"] == "NOT_FOUND"
    await b.send({"action": "ITEM_UPSERT", "req_id": 2, "item": {
        **victim["items"][0], "name": "pwned"}})
    assert (await b.wait_for("ERROR"))["code"] == "NOT_FOUND"
    await a.assert_no("LIBRARY")


async def test_library_changes_reach_all_sessions_of_the_same_user(live_server: LiveServer):
    a1 = await live_server.connect("User_A")
    a2 = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    for c in (a1, a2, b):
        await c.wait_for("LIBRARY")
    await a1.request({"action": "CATEGORY_UPSERT", "req_id": 5,
                      "category": {"id": new_id(), "name": "Shared"}}, "LIBRARY")
    pushed = await a2.wait_for("LIBRARY")
    assert pushed["req_id"] is None
    assert any(c["name"] == "Shared" for c in pushed["categories"])
    await b.assert_no("LIBRARY")
