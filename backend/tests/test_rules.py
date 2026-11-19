"""Team-wide validation rules: RULES_GET / RULE_UPSERT / RULE_DELETE -> RULES (protocol v1.6)."""

import uuid

import rules
from tests.conftest import LiveServer


def new_id() -> str:
    return str(uuid.uuid4())


async def reply(client, msg: dict, event: str = "RULES") -> dict:
    """Send and wait for the event answering THIS request (req_id), skipping broadcasts/resyncs."""
    await client.send(msg)
    return await client.wait_for(event, lambda m: m.get("req_id") == msg["req_id"])


async def test_defaults_seeded_once(live_server: LiveServer):
    a = await live_server.connect("User_A")
    first = await a.request({"action": "RULES_GET", "req_id": 1}, "RULES")
    assert first["req_id"] == 1
    names = [r["name"] for r in first["rules"]]
    assert len(names) == len(rules.DEFAULT_RULES)
    assert "Device not connected" in names and "Duplicate IP address" in names
    unconnected = next(r for r in first["rules"] if r["kind"] == "unconnected")
    assert unconnected["params"]["applies_to"] == rules.DEVICE_KINDS and unconnected["version"] == 1
    # Deleting every rule does not bring the defaults back.
    for r in first["rules"]:
        await reply(a, {"action": "RULE_DELETE", "req_id": 2, "id": r["id"]}, "RULES")
    again = await a.request({"action": "RULES_GET", "req_id": 3}, "RULES")
    assert again["rules"] == []


async def test_changes_reach_every_user(live_server: LiveServer):
    a = await live_server.connect("User_A")
    b = await live_server.connect("User_B")
    await a.request({"action": "RULES_GET", "req_id": 1}, "RULES")
    rid = new_id()
    rule = {"id": rid, "name": "VLAN required", "kind": "link_required", "severity": "error",
            "params": {"property": "vlan"}, "sort_order": 50}
    mine = await reply(a, {"action": "RULE_UPSERT", "req_id": 7, "rule": rule, "expected_version": 0}, "RULES")
    assert mine["req_id"] == 7
    created = next(r for r in mine["rules"] if r["id"] == rid)
    assert created["version"] == 1 and created["updated_by"] == "User_A" and created["params"] == {"property": "vlan"}
    pushed = await b.wait_for("RULES", lambda m: any(r["id"] == rid for r in m["rules"]))
    assert pushed["req_id"] is None

    # update with the right version, then a stale one
    rule["enabled"] = False
    upd = await reply(b, {"action": "RULE_UPSERT", "req_id": 8, "rule": rule, "expected_version": 1}, "RULES")
    assert next(r for r in upd["rules"] if r["id"] == rid)["version"] == 2
    err = await reply(a, {"action": "RULE_UPSERT", "req_id": 9, "rule": rule, "expected_version": 1}, "ERROR")
    assert err["code"] == "CONFLICT" and err["ids"] == [rid]
    resync = await a.wait_for("RULES", lambda m: any(r["id"] == rid and r["version"] == 2 for r in m["rules"]))
    assert resync is not None
    # creating an existing id with expected_version 0 is a conflict too (undo of a delete after a re-create)
    err = await reply(a, {"action": "RULE_UPSERT", "req_id": 10, "rule": rule, "expected_version": 0}, "ERROR")
    assert err["code"] == "CONFLICT"

    err = await reply(a, {"action": "RULE_DELETE", "req_id": 11, "id": rid, "expected_version": 1}, "ERROR")
    assert err["code"] == "CONFLICT"
    gone = await reply(a, {"action": "RULE_DELETE", "req_id": 12, "id": rid, "expected_version": 2}, "RULES")
    assert all(r["id"] != rid for r in gone["rules"])
    await b.wait_for("RULES", lambda m: all(r["id"] != rid for r in m["rules"]))
    err = await reply(a, {"action": "RULE_DELETE", "req_id": 13, "id": rid}, "ERROR")
    assert err["code"] == "NOT_FOUND"


async def test_invalid_rules_rejected(live_server: LiveServer):
    a = await live_server.connect("User_A")
    for bad in (
        {"id": new_id(), "name": "x", "kind": "magic"},
        {"id": new_id(), "name": "", "kind": "required"},
        {"id": new_id(), "name": "x", "kind": "required", "severity": "fatal"},
        {"id": new_id(), "name": "x", "kind": "required", "params": {"property": {"nested": 1}}},
    ):
        err = await reply(a, {"action": "RULE_UPSERT", "req_id": 1, "rule": bad}, "ERROR")
        assert err["code"] == "INVALID_MESSAGE", bad
