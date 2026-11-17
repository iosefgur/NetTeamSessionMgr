"""Team-wide shared shapes catalog (protocol v1.3, ``"scope": "shared"``)."""

import uuid

import pytest

import server
from tests.conftest import LiveServer


def new_id() -> str:
    return str(uuid.uuid4())


def shared(msg: dict) -> dict:
    return {**msg, "scope": "shared"}


@pytest.mark.parametrize("action", ["LIBRARY_GET", "CATEGORY_DELETE", "ITEM_DELETE"])
def test_scope_defaults_to_personal_and_validates(action):
    payload = {"action": action} if action == "LIBRARY_GET" else {"action": action, "id": new_id()}
    assert server.client_message_adapter.validate_python(payload).scope == "personal"
    assert server.client_message_adapter.validate_python({**payload, "scope": "shared"}).scope == "shared"
    with pytest.raises(Exception):
        server.client_message_adapter.validate_python({**payload, "scope": "team"})


async def test_shared_catalog_is_visible_to_everyone(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await a.wait_for("LIBRARY")
    await b.wait_for("LIBRARY")

    empty = await a.request(shared({"action": "LIBRARY_GET", "req_id": 1}), "LIBRARY")
    assert empty["scope"] == "shared" and empty["categories"] == []  # not seeded

    cat, item = new_id(), new_id()
    reply = await a.request(shared({"action": "CATEGORY_UPSERT", "req_id": 2, "category": {
        "id": cat, "name": "Team Network", "items": [
            {"id": item, "name": "Core Switch", "shape": "switch", "properties": {"vlan": "10"}}]}}), "LIBRARY")
    assert reply["req_id"] == 2 and reply["scope"] == "shared"
    assert [c["name"] for c in reply["categories"]] == ["Team Network"]

    # B (another user) receives the shared catalog without asking.
    pushed = await b.wait_for("LIBRARY", lambda m: m.get("scope") == "shared")
    assert pushed["req_id"] is None
    assert pushed["categories"][0]["items"][0]["properties"] == {"vlan": "10"}

    # The personal libraries are untouched.
    for c in (a, b):
        mine = await c.request({"action": "LIBRARY_GET", "req_id": 3}, "LIBRARY")
        assert mine["scope"] == "personal"
        assert "Team Network" not in [x["name"] for x in mine["categories"]]


async def test_other_users_edit_shared_items_with_versions(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    cat, item = new_id(), new_id()
    await a.request(shared({"action": "CATEGORY_UPSERT", "req_id": 1, "category": {
        "id": cat, "name": "Team", "items": [{"id": item, "name": "FW", "shape": "firewall"}]}}), "LIBRARY")
    await b.wait_for("LIBRARY", lambda m: m.get("scope") == "shared")

    base = {"id": item, "category_id": cat, "name": "Edge FW", "shape": "firewall"}
    await b.send(shared({"action": "ITEM_UPSERT", "req_id": 2, "expected_version": 1, "item": base}))
    ok = await b.wait_for("LIBRARY", lambda m: m.get("req_id") == 2)
    assert ok["categories"][0]["items"][0]["name"] == "Edge FW"
    assert ok["categories"][0]["items"][0]["version"] == 2
    await a.wait_for("LIBRARY", lambda m: m.get("scope") == "shared" and m["req_id"] is None)

    # A still thinks it is version 1: CONFLICT, then a shared resync.
    await a.send(shared({"action": "ITEM_UPSERT", "req_id": 3, "expected_version": 1,
                         "item": {**base, "name": "Stale"}}))
    err = await a.wait_for("ERROR")
    assert err["code"] == "CONFLICT" and err["req_id"] == 3
    resync = await a.wait_for("LIBRARY", lambda m: m.get("req_id") == 3)
    assert resync["scope"] == "shared"
    assert resync["categories"][0]["items"][0]["name"] == "Edge FW"


async def test_scopes_cannot_reach_each_other(live_server: LiveServer):
    a = await live_server.connect("User_A")
    personal = (await a.wait_for("LIBRARY"))["categories"][0]
    team_cat = new_id()
    await a.request(shared({"action": "CATEGORY_UPSERT", "req_id": 1,
                            "category": {"id": team_cat, "name": "Team"}}), "LIBRARY")

    # A personal-scope message cannot touch a shared category ...
    await a.send({"action": "CATEGORY_DELETE", "req_id": 2, "id": team_cat})
    assert (await a.wait_for("ERROR"))["code"] == "NOT_FOUND"
    # ... and a shared-scope message cannot touch a personal one.
    await a.send(shared({"action": "CATEGORY_DELETE", "req_id": 3, "id": personal["id"]}))
    assert (await a.wait_for("ERROR"))["code"] == "NOT_FOUND"
    await a.send(shared({"action": "ITEM_UPSERT", "req_id": 4, "item": {
        "id": new_id(), "category_id": personal["id"], "name": "Sneaky"}}))
    assert (await a.wait_for("ERROR"))["code"] == "NOT_FOUND"

    after = await a.request(shared({"action": "LIBRARY_GET", "req_id": 5}), "LIBRARY")
    assert [c["id"] for c in after["categories"]] == [team_cat]


async def test_personal_changes_are_not_broadcast(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await a.wait_for("LIBRARY")
    await b.wait_for("LIBRARY")
    await a.request({"action": "CATEGORY_UPSERT", "req_id": 1,
                     "category": {"id": new_id(), "name": "Private"}}, "LIBRARY")
    await b.assert_no("LIBRARY")
