"""Generate a large synthetic network diagram for performance testing.

Creates (or refills) a separate database -- ``visio_graph_perf`` by default, never
the development database unless --force -- with a realistic hierarchical network:

    Internet -- 2 firewalls -- 2 core routers
        -> N site containers, each: 2 distribution switches, access switches,
           and endpoints (servers, workstations, access points, databases)

Every node carries the default Shape Data (vendor, type, ports, port_count,
speed, sfp) plus hostname and ip_address. Containers hold their nodes
(container-relative coordinates, as the client expects).

Usage (from the backend folder, PostgreSQL running):
    python generate_network.py                      # 3000 nodes, 20 sites
    python generate_network.py --nodes 5000 --sites 30 --db-name visio_graph_perf5k
Then run the server on it, e.g.:
    set DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/visio_graph_perf
    python -m uvicorn server:app --port 8798
"""

from __future__ import annotations

import argparse
import asyncio
import math
import os
import random
import sys
import time
import uuid
from pathlib import Path
from typing import Any
from urllib.parse import urlsplit, urlunsplit

import asyncpg

import auth
import library
from server import DEFAULT_DATABASE_URL, _init_connection

MIGRATIONS = Path(__file__).resolve().parent / "migrations"

NODE_W, NODE_H = 120, 60
CELL_W, CELL_H = 160, 100  # grid pitch inside a site (multiples of the 20px grid)
SITE_PAD = 40
SITE_GAP = 200

VENDORS = {
    "router": ["Cisco", "Juniper", "Nokia"],
    "firewall": ["Palo Alto", "Fortinet", "Check Point"],
    "switch": ["Cisco", "Arista", "Juniper", "HPE Aruba"],
    "server": ["Dell", "HPE", "Lenovo", "Supermicro"],
    "workstation": ["Dell", "HP", "Lenovo"],
    "access_point": ["Aruba", "Cisco Meraki", "Ubiquiti"],
    "database": ["Dell", "HPE"],
    "cloud": ["ISP"],
}
ENDPOINT_MIX = [("workstation", 0.55), ("server", 0.25), ("access_point", 0.12), ("database", 0.08)]


def with_dbname(url: str, dbname: str) -> str:
    p = urlsplit(url)
    return urlunsplit((p.scheme, p.netloc, "/" + dbname, p.query, p.fragment))


class Builder:
    def __init__(self, rng: random.Random) -> None:
        self.rng = rng
        self.objects: list[tuple[uuid.UUID, str, uuid.UUID | None, dict[str, Any]]] = []
        self.edges: list[tuple[uuid.UUID, uuid.UUID, uuid.UUID, str, str]] = []
        self.node_count = 0
        self.ip = 0

    def node(self, shape: str, label: str, x: float, y: float, parent: uuid.UUID | None = None,
             kind: str = "", ports: int = 0, speed: str = "", sfp: str = "") -> uuid.UUID:
        oid = uuid.uuid4()
        self.ip += 1
        w, h = (160, 100) if shape == "cloud" else (NODE_W, NODE_H)
        props = {
            "x": x, "y": y, "width": w, "height": h, "label": label, "shape": shape,
            "data": {
                "vendor": self.rng.choice(VENDORS[shape]),
                "type": kind,
                "ports": f"1-{ports}" if ports else "",
                "port_count": ports,
                "speed": speed,
                "sfp": sfp,
                "hostname": label.lower().replace(" ", "-"),
                "ip_address": f"10.{self.ip // 65536 % 256}.{self.ip // 256 % 256}.{self.ip % 256}",
            },
        }
        self.objects.append((oid, "NODE", parent, props))
        self.node_count += 1
        return oid

    def container(self, label: str, x: float, y: float, w: float, h: float) -> uuid.UUID:
        oid = uuid.uuid4()
        self.objects.append((oid, "CONTAINER", None, {
            "x": x, "y": y, "width": w, "height": h, "label": label, "shape": "container"}))
        return oid

    def edge(self, src: uuid.UUID, dst: uuid.UUID, sp: str = "SOUTH", tp: str = "NORTH") -> None:
        eid = uuid.uuid4()
        self.objects.append((eid, "EDGE", None, {"waypoints": [], "style": "orthogonal"}))
        self.edges.append((eid, src, dst, sp, tp))

    def endpoint_shape(self) -> str:
        r, acc = self.rng.random(), 0.0
        for shape, weight in ENDPOINT_MIX:
            acc += weight
            if r < acc:
                return shape
        return ENDPOINT_MIX[0][0]


def build(total_nodes: int, sites: int, seed: int) -> Builder:
    b = Builder(random.Random(seed))
    site_nodes = total_nodes - 5  # 5 nodes in the core/edge block
    per_site = [site_nodes // sites + (1 if i < site_nodes % sites else 0) for i in range(sites)]
    access_per_site = max(1, round(math.sqrt(max(per_site) - 2)))  # square-ish sites
    cols = max(1, round(math.sqrt(sites * 1.6)))

    rows_per_site = math.ceil((max(per_site) - 2 - access_per_site) / access_per_site)
    site_w = access_per_site * CELL_W + 2 * SITE_PAD
    site_h = (2 + rows_per_site) * CELL_H + 2 * SITE_PAD + 40
    total_w = cols * site_w + (cols - 1) * SITE_GAP
    mid = total_w / 2

    # Edge/core block above the sites.
    internet = b.node("cloud", "Internet", mid - 80, 0, kind="ISP uplink", speed="10 Gbps")
    fws = [b.node("firewall", f"FW-{i + 1}", mid - 220 + i * 320, 200, kind="Edge firewall",
                  ports=16, speed="10 Gbps", sfp="8x SFP+") for i in range(2)]
    cores = [b.node("router", f"CORE-{i + 1}", mid - 220 + i * 320, 400, kind="Core router",
                    ports=48, speed="100 Gbps", sfp="32x QSFP28") for i in range(2)]
    for fw in fws:
        b.edge(internet, fw)
        for core in cores:
            b.edge(fw, core)

    top = 640
    for s in range(sites):
        sx = (s % cols) * (site_w + SITE_GAP)
        sy = top + (s // cols) * (site_h + SITE_GAP)
        site = b.container(f"Site {s + 1:02d}", sx, sy, site_w, site_h)
        n = per_site[s]
        n_access = min(access_per_site, max(1, n - 2))
        dists = [b.node("switch", f"S{s + 1:02d}-DIST-{i + 1}",
                        SITE_PAD + (site_w - 2 * SITE_PAD) * (0.3 + 0.4 * i) - NODE_W / 2, SITE_PAD + 40,
                        parent=site, kind="Distribution switch", ports=48, speed="40 Gbps", sfp="4x QSFP+")
                 for i in range(2)]
        for d in dists:
            for core in cores:
                b.edge(core, d)
        accesses = [b.node("switch", f"S{s + 1:02d}-ACC-{i + 1:02d}", SITE_PAD + i * CELL_W, SITE_PAD + 40 + CELL_H,
                           parent=site, kind="Access switch", ports=48, speed="1 Gbps", sfp="4x SFP+")
                    for i in range(n_access)]
        for a in accesses:
            for d in dists:
                b.edge(d, a)
        remaining = n - 2 - n_access
        for k in range(remaining):
            col, row = k % n_access, k // n_access
            shape = b.endpoint_shape()
            label = f"S{s + 1:02d}-{shape[:3].upper()}-{k + 1:03d}"
            ep = b.node(shape, label, SITE_PAD + col * CELL_W, SITE_PAD + 40 + (2 + row) * CELL_H, parent=site,
                        kind=shape.replace("_", " ").title(), ports=2 if shape != "access_point" else 1,
                        speed="1 Gbps")
            b.edge(accesses[col], ep, "SOUTH", "NORTH")
    assert b.node_count == total_nodes, (b.node_count, total_nodes)
    return b


async def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--nodes", type=int, default=3000)
    ap.add_argument("--sites", type=int, default=20)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--db-name", default="visio_graph_perf")
    ap.add_argument("--force", action="store_true", help="allow replacing the development database's graph")
    args = ap.parse_args()
    if args.nodes < 5 + args.sites * 3:
        ap.error("need at least 5 + 3 nodes per site")

    base = os.environ.get("DATABASE_URL", DEFAULT_DATABASE_URL)
    dev_db = urlsplit(base).path.lstrip("/") or "visio_graph"
    if args.db_name == dev_db and not args.force:
        print(f"refusing to overwrite the development database '{dev_db}' (use --force)", file=sys.stderr)
        return 2
    target = with_dbname(base, args.db_name)

    admin = await asyncpg.connect(base)
    try:
        if not await admin.fetchval("SELECT 1 FROM pg_database WHERE datname = $1", args.db_name):
            await admin.execute(f'CREATE DATABASE "{args.db_name}"')
            print(f"created database {args.db_name}")
    finally:
        await admin.close()

    t0 = time.perf_counter()
    b = build(args.nodes, args.sites, args.seed)
    t_build = time.perf_counter() - t0

    conn = await asyncpg.connect(target)
    try:
        await _init_connection(conn)
        await conn.execute((MIGRATIONS / "001_init.sql").read_text(encoding="utf-8").split("-- Seed", 1)[0])
        await conn.execute(library.MIGRATION_FILE.read_text(encoding="utf-8"))
        await conn.execute(auth.MIGRATION_FILE.read_text(encoding="utf-8"))
        t1 = time.perf_counter()
        async with conn.transaction():
            await conn.execute("TRUNCATE graph_edges, graph_objects CASCADE")
            # Containers first (children reference them via parent_id).
            ordered = sorted(b.objects, key=lambda o: {"CONTAINER": 0, "NODE": 1, "EDGE": 2}[o[1]])
            await conn.executemany(
                "INSERT INTO graph_objects (id, object_type, parent_id, properties) VALUES ($1, $2, $3, $4)",
                ordered)
            await conn.executemany(
                "INSERT INTO graph_edges (edge_id, source_node_id, target_node_id, source_port, target_port) "
                "VALUES ($1, $2, $3, $4, $5)", b.edges)
        t_insert = time.perf_counter() - t1
        await conn.execute("ANALYZE graph_objects; ANALYZE graph_edges")
        counts = await conn.fetch("SELECT object_type, COUNT(*) AS n FROM graph_objects GROUP BY 1 ORDER BY 1")
        size = await conn.fetchval("SELECT pg_size_pretty(pg_total_relation_size('graph_objects'))")
    finally:
        await conn.close()

    print(f"database {args.db_name}: " + ", ".join(f"{r['n']} {r['object_type']}" for r in counts)
          + f"; graph_objects {size}")
    print(f"generated in {t_build:.2f}s, inserted in {t_insert:.2f}s")
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
