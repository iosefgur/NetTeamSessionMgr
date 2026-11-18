"""Server performance check against a running backend (e.g. on the generate_network.py database).

Measures, as real WebSocket clients:
  1. INIT_GRAPH: connect -> snapshot received (size, objects), one client and N at once
  2. LOCK node + its connections -> LOCK_ACK latency
  3. Drag: UPDATEs every 50 ms (client throttle) -> echo to the mover and broadcast
     to a second user (latency per update)
  4. LOCK of a whole site container (server adds all descendants)
  5. UNLOCK

Usage:  python perf_check.py --url ws://127.0.0.1:8798 [--clients 10] [--updates 40]
Test accounts perf_user_<n> are created (sign-up) or logged in automatically.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import statistics
import sys
import time
import urllib.error
import urllib.request
from typing import Any

import websockets

PASSWORD = "perf-password-123"


def post(base: str, path: str, body: dict[str, Any]) -> tuple[int, dict[str, Any]]:
    req = urllib.request.Request(base + path, data=json.dumps(body).encode(), method="POST",
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


def token_for(http: str, user: str) -> str:
    status, body = post(http, "/auth/register", {"user_id": user, "password": PASSWORD})
    if status == 409:
        status, body = post(http, "/auth/login", {"user_id": user, "password": PASSWORD})
    if status != 200:
        raise SystemExit(f"cannot log in {user}: {status} {body}")
    return body["token"]


class Client:
    def __init__(self, ws: websockets.ClientConnection, user: str) -> None:
        self.ws, self.user = ws, user
        self.inbox: asyncio.Queue[tuple[float, dict[str, Any]]] = asyncio.Queue()
        self.reader = asyncio.create_task(self._read())

    async def _read(self) -> None:
        try:
            async for raw in self.ws:
                await self.inbox.put((time.perf_counter(), json.loads(raw)))
        except websockets.ConnectionClosed:
            pass

    async def wait(self, pred, timeout: float = 30.0) -> tuple[float, dict[str, Any]]:
        deadline = time.perf_counter() + timeout
        while True:
            t, msg = await asyncio.wait_for(self.inbox.get(), max(0.01, deadline - time.perf_counter()))
            if pred(msg):
                return t, msg

    async def send(self, msg: dict[str, Any]) -> float:
        t = time.perf_counter()
        await self.ws.send(json.dumps(msg))
        return t

    async def close(self) -> None:
        await self.ws.close()
        self.reader.cancel()


async def connect(url: str, http: str, user: str) -> tuple[Client, float, int, dict[str, Any]]:
    token = await asyncio.to_thread(token_for, http, user)
    t0 = time.perf_counter()
    ws = await websockets.connect(f"{url}/ws/{user}", additional_headers={"Authorization": f"Bearer {token}"},
                                  max_size=None)
    raw = await ws.recv()
    dt = time.perf_counter() - t0
    c = Client(ws, user)
    return c, dt, len(raw), json.loads(raw)


def ms(v: float) -> str:
    return f"{v * 1000:7.1f} ms"


def summary(name: str, xs: list[float]) -> None:
    xs = sorted(xs)
    p95 = xs[min(len(xs) - 1, int(len(xs) * 0.95))]
    print(f"  {name:<34} median {ms(statistics.median(xs))}   p95 {ms(p95)}   max {ms(xs[-1])}   (n={len(xs)})")


async def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="ws://127.0.0.1:8798")
    ap.add_argument("--clients", type=int, default=10)
    ap.add_argument("--updates", type=int, default=40)
    args = ap.parse_args()
    url = args.url.rstrip("/")
    http = url.replace("wss://", "https://").replace("ws://", "http://")

    print(f"== Server performance: {url}")
    a, dt, size, snap = await connect(url, http, "perf_user_1")
    objs, edges = snap["objects"], snap["edges"]
    nodes = [o for o in objs if o["object_type"] == "NODE"]
    containers = [o for o in objs if o["object_type"] == "CONTAINER"]
    print(f"INIT_GRAPH: {len(nodes)} nodes, {len(containers)} containers, {len(edges)} edges; "
          f"{size / 1e6:.2f} MB JSON")
    print(f"  single client connect -> snapshot   {ms(dt)}")

    # N clients connecting at the same moment (e.g. start of the working day).
    results = await asyncio.gather(*(connect(url, http, f"perf_user_{i + 10}") for i in range(args.clients)))
    summary(f"{args.clients} simultaneous connects", [r[1] for r in results])
    for r in results:
        await r[0].close()

    b, *_ = await connect(url, http, "perf_user_2")
    for c in (a, b):  # drain LIBRARY etc.
        await asyncio.sleep(0.3)
        while not c.inbox.empty():
            c.inbox.get_nowait()

    # Pick a well-connected access switch.
    attached: dict[str, list[str]] = {}
    for e in edges:
        attached.setdefault(e["source_node_id"], []).append(e["edge_id"])
        attached.setdefault(e["target_node_id"], []).append(e["edge_id"])
    node = max(nodes, key=lambda n: len(attached.get(n["id"], [])))
    lock_ids = sorted([node["id"], *attached[node["id"]]])

    lock_t, unlock_t = [], []
    for i in range(10):
        t = await a.send({"action": "LOCK", "req_id": 1000 + i, "ids": lock_ids})
        tr, ack = await a.wait(lambda m: m.get("event") == "LOCK_ACK" and m.get("req_id") == 1000 + i)
        assert ack["success"], ack
        lock_t.append(tr - t)
        t = await a.send({"action": "UNLOCK", "ids": lock_ids})
        tr, _ = await b.wait(lambda m: m.get("event") == "OBJECT_UNLOCKED")
        unlock_t.append(tr - t)
    print(f"Node '{node['properties']['label']}' with {len(lock_ids) - 1} connections:")
    summary("LOCK -> LOCK_ACK", lock_t)
    summary("UNLOCK -> other user notified", unlock_t)

    # Drag: one UPDATE per 50 ms, like the Qt client.
    await a.send({"action": "LOCK", "req_id": 2000, "ids": lock_ids})
    await a.wait(lambda m: m.get("event") == "LOCK_ACK" and m.get("req_id") == 2000)
    x0, y0 = node["properties"]["x"], node["properties"]["y"]
    echo_t, bcast_t = [], []
    for i in range(args.updates):
        x = x0 + (i % 10) * 20
        t = await a.send({"action": "UPDATE", "id": node["id"], "properties": {"x": x, "y": y0}})
        is_upd = lambda m, x=x: m.get("event") == "OBJECT_UPDATED" and m.get("id") == node["id"] \
            and m["properties"].get("x") == x
        tb, _ = await b.wait(is_upd)
        ta, _ = await a.wait(is_upd)
        echo_t.append(ta - t)
        bcast_t.append(tb - t)
        await asyncio.sleep(max(0.0, 0.05 - (time.perf_counter() - t)))
    await a.send({"action": "UPDATE", "id": node["id"], "properties": {"x": x0, "y": y0}})
    await a.send({"action": "UNLOCK", "ids": lock_ids})
    summary("drag UPDATE -> echo to mover", echo_t)
    summary("drag UPDATE -> other user sees it", bcast_t)

    # Whole site container: the server locks all descendants.
    site = containers[0]
    site_t, count = [], 0
    for i in range(5):
        t = await a.send({"action": "LOCK", "req_id": 3000 + i, "ids": [site["id"]]})
        tr, ack = await a.wait(lambda m: m.get("event") == "LOCK_ACK" and m.get("req_id") == 3000 + i)
        assert ack["success"], ack
        site_t.append(tr - t)
        count = len(ack["ids"])
        await a.send({"action": "UNLOCK", "ids": ack["ids"]})
        await b.wait(lambda m: m.get("event") == "OBJECT_UNLOCKED")
    summary(f"LOCK container ({count} objects)", site_t)

    await a.close()
    await b.close()
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
