"""DB-free tests: message validation, id ordering, and WebSocket plumbing."""

import uuid

import pytest
import websockets
from pydantic import ValidationError

import server
from tests.conftest import SEED_NODE_1, LiveServer

U1, U2, U3 = (str(uuid.UUID(int=i)) for i in (1, 2, 3))


def test_sorted_ids_is_lexicographic_canonical_and_deduplicated():
    ids = ["BBBBBBBB-0000-0000-0000-000000000000", "aaaaaaaa-0000-0000-0000-000000000000",
           "bbbbbbbb-0000-0000-0000-000000000000", uuid.UUID(int=1)]
    assert server.sorted_ids(ids) == [
        "00000000-0000-0000-0000-000000000001",
        "aaaaaaaa-0000-0000-0000-000000000000",
        "bbbbbbbb-0000-0000-0000-000000000000",
    ]


def test_sorted_ids_matches_uuid_byte_order():
    # PostgreSQL orders uuid by bytes; our string order must agree so that
    # ORDER BY id ... FOR UPDATE and the Python-sorted list lock identically.
    ids = [uuid.uuid4() for _ in range(500)]
    assert server.sorted_ids(ids) == [str(u) for u in sorted(ids, key=lambda u: u.bytes)]


@pytest.mark.parametrize("payload", [
    {"action": "LOCK", "req_id": 101, "ids": [U1, U2]},
    {"action": "CREATE", "id": U3, "object_type": "NODE", "parent_id": None,
     "properties": {"x": 100, "y": 100, "label": "Router"}},
    {"action": "CREATE", "id": U3, "object_type": "EDGE", "source_node_id": U1,
     "target_node_id": U2, "source_port": "EAST", "target_port": "WEST"},
    {"action": "UPDATE", "id": U1, "properties": {"x": 240, "y": 180}, "expected_version": 4},
    {"action": "UPDATE", "id": U1, "properties": {"x": 240}},
    {"action": "DELETE", "ids": [U1, U2]},
    {"action": "UNLOCK", "ids": [U1, U2]},
])
def test_skill_md_examples_validate(payload):
    msg = server.client_message_adapter.validate_python(payload)
    assert msg.action == payload["action"]


@pytest.mark.parametrize("payload", [
    {"action": "LOCK", "ids": []},
    {"action": "LOCK", "ids": ["nope"]},
    {"action": "CREATE", "id": U3, "object_type": "EDGE", "source_node_id": U1},
    {"action": "CREATE", "id": U3, "object_type": "NODE", "source_node_id": U1, "target_node_id": U2},
    {"action": "CREATE", "id": U3, "object_type": "BLOB"},
    {"action": "CREATE", "id": U3, "object_type": "NODE", "parent_id": U3},
    {"action": "UPDATE", "id": U1},
    {"action": "UPDATE", "id": U1, "properties": {}, "expected_version": "four"},
    {"action": "TELEPORT"},
])
def test_invalid_payloads_rejected(payload):
    with pytest.raises(ValidationError):
        server.client_message_adapter.validate_python(payload)


@pytest.mark.parametrize("payload, code", [
    ("not json", "INVALID_JSON"),
    ({"action": "FLY", "ids": []}, "INVALID_MESSAGE"),
    ({"action": "LOCK", "ids": ["not-a-uuid"]}, "INVALID_MESSAGE"),
    ({"action": "LOCK", "ids": []}, "INVALID_MESSAGE"),
    ({"action": "CREATE", "id": U3, "object_type": "EDGE"}, "INVALID_MESSAGE"),
    ({"action": "UPDATE", "req_id": 42, "id": SEED_NODE_1}, "INVALID_MESSAGE"),
])
async def test_invalid_messages_get_error_event(stub_server: LiveServer, payload, code):
    a = await stub_server.connect("User_A")
    err = await a.request(payload, "ERROR")
    assert err["code"] == code
    assert set(err) == {"event", "code", "message", "action", "req_id", "ids"}
    if isinstance(payload, dict) and "req_id" in payload:
        assert err["req_id"] == payload["req_id"]
    # connection survives and keeps answering
    again = await a.request("[]", "ERROR")
    assert again["code"] == "INVALID_MESSAGE"


async def test_overlong_user_id_rejected(stub_server: LiveServer):
    with pytest.raises(websockets.InvalidStatus):
        await websockets.connect(f"ws://127.0.0.1:{stub_server.port}/ws/{'x' * 65}")
