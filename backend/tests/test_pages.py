"""Pages & layers: PAGES_GET / PAGE_UPSERT / PAGE_DELETE -> PAGES (protocol v1.8)."""

import uuid

import pages
from tests.conftest import LiveServer

DEFAULT = str(pages.DEFAULT_PAGE_ID)


def new_id() -> str:
    return str(uuid.uuid4())


async def reply(client, msg: dict, event: str = "PAGES") -> dict:
    """Send and wait for the event answering THIS request (req_id), skipping broadcasts/resyncs."""
    await client.send(msg)
    return await client.wait_for(event, lambda m: m.get("req_id") == msg["req_id"])


async def test_default_page_and_changes_reach_everyone(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    assert [p["id"] for p in a.history[0]["pages"]] == [DEFAULT]  # INIT_GRAPH carries the pages
    first = await a.request({"action": "PAGES_GET", "req_id": 1}, "PAGES")
    assert [(p["id"], p["name"], p["layers"]) for p in first["pages"]] == [(DEFAULT, "Page-1", [])]

    pid = new_id()
    page = {"id": pid, "name": "Core", "sort_order": 1,
            "layers": [{"id": "L1", "name": "Routers", "visible": True, "locked": False, "print": True,
                        "color": "#2563EB"}]}
    mine = await reply(a, {"action": "PAGE_UPSERT", "req_id": 2, "page": page, "expected_version": 0})
    created = next(p for p in mine["pages"] if p["id"] == pid)
    assert created["version"] == 1 and created["updated_by"] == "User_A"
    assert created["layers"][0]["name"] == "Routers" and created["layers"][0]["color"] == "#2563EB"
    assert [p["name"] for p in mine["pages"]] == ["Page-1", "Core"]  # by sort_order
    pushed = await b.wait_for("PAGES", lambda m: any(p["id"] == pid for p in m["pages"]))
    assert pushed["req_id"] is None

    # Hide the layer (version 1 -> 2); a stale write is a conflict + resync.
    page["layers"][0]["visible"] = False
    upd = await reply(b, {"action": "PAGE_UPSERT", "req_id": 3, "page": page, "expected_version": 1})
    assert next(p for p in upd["pages"] if p["id"] == pid)["version"] == 2
    err = await reply(a, {"action": "PAGE_UPSERT", "req_id": 4, "page": page, "expected_version": 1}, "ERROR")
    assert err["code"] == "CONFLICT" and err["ids"] == [pid]
    await a.wait_for("PAGES", lambda m: any(p["id"] == pid and p["version"] == 2 for p in m["pages"]))

    # Data Graphics are stored with the page (v1.10).
    page["graphics"] = {"items": [{"type": "text", "key": "ip_address", "position": "below"}], "legend": True}
    g = await reply(b, {"action": "PAGE_UPSERT", "req_id": 31, "page": page, "expected_version": 2})
    assert next(p for p in g["pages"] if p["id"] == pid)["graphics"] == page["graphics"]
    too_many = {**page, "graphics": {"items": [{"type": "text", "key": "k"}] * 17}}
    err = await reply(a, {"action": "PAGE_UPSERT", "req_id": 32, "page": too_many}, "ERROR")
    assert err["code"] == "INVALID_MESSAGE"

    # Invalid layers are rejected by validation.
    bad = {**page, "layers": [{"id": "x", "name": "a", "color": "red"}]}
    err = await reply(a, {"action": "PAGE_UPSERT", "req_id": 5, "page": bad}, "ERROR")
    assert err["code"] == "INVALID_MESSAGE"


async def test_delete_only_empty_pages_and_never_the_last(live_server: LiveServer):
    a = await live_server.connect("User_A")
    await a.request({"action": "PAGES_GET", "req_id": 1}, "PAGES")
    pid = new_id()
    await reply(a, {"action": "PAGE_UPSERT", "req_id": 2, "expected_version": 0,
                    "page": {"id": pid, "name": "Edge", "sort_order": 5}})
    # An object on the page blocks the delete.
    oid = new_id()
    await a.send({"action": "CREATE", "id": oid, "object_type": "NODE", "properties": {"x": 0, "y": 0, "page": pid}})
    await a.wait_for("OBJECT_CREATED", lambda m: m["object"]["id"] == oid)
    err = await reply(a, {"action": "PAGE_DELETE", "req_id": 3, "id": pid}, "ERROR")
    assert err["code"] == "NOT_EMPTY"
    # Seed objects have no "page": they belong to the default page, which is not empty either.
    err = await reply(a, {"action": "PAGE_DELETE", "req_id": 4, "id": DEFAULT}, "ERROR")
    assert err["code"] == "NOT_EMPTY"

    lock = await a.request({"action": "LOCK", "req_id": 5, "ids": [oid]}, "LOCK_ACK")
    assert lock["success"]
    await a.send({"action": "DELETE", "req_id": 6, "ids": [oid]})
    await a.wait_for("OBJECT_DELETED", lambda m: oid in m["ids"])
    ok = await reply(a, {"action": "PAGE_DELETE", "req_id": 7, "id": pid, "expected_version": 1})
    assert all(p["id"] != pid for p in ok["pages"])
    err = await reply(a, {"action": "PAGE_DELETE", "req_id": 8, "id": pid}, "ERROR")
    assert err["code"] == "NOT_FOUND"


async def test_last_page_stays(live_server: LiveServer, db):
    await db.execute("DELETE FROM graph_edges")
    await db.execute("DELETE FROM graph_objects")
    a = await live_server.connect("User_A")
    await a.request({"action": "PAGES_GET", "req_id": 1}, "PAGES")
    err = await reply(a, {"action": "PAGE_DELETE", "req_id": 2, "id": DEFAULT}, "ERROR")
    assert err["code"] == "LAST_PAGE"
    # Re-creating a deleted page (undo of a delete) uses expected_version 0.
    pid = new_id()
    page = {"id": pid, "name": "Tmp", "sort_order": 2}
    await reply(a, {"action": "PAGE_UPSERT", "req_id": 3, "page": page, "expected_version": 0})
    await reply(a, {"action": "PAGE_DELETE", "req_id": 4, "id": pid, "expected_version": 1})
    again = await reply(a, {"action": "PAGE_UPSERT", "req_id": 5, "page": page, "expected_version": 0})
    assert any(p["id"] == pid and p["version"] == 1 for p in again["pages"])
