"""Create, back up and restore Network Designer databases.

Every database is one shared drawing "session": all pages, shapes, connectors,
layers, validation rules, Shapes libraries and user accounts of a team. A server
serves exactly one database (DATABASE_URL); run several servers on different
ports to work on several databases at the same time.

Usage (from the backend folder; PostgreSQL running, e.g. dbserver_start.bat):
    python db_tool.py list
    python db_tool.py create  <name> [--sample]      # empty database with all tables
    python db_tool.py migrate <name>                 # bring an older database up to date
    python db_tool.py ensure  <name>                 # create if missing, else migrate (used by dbserver_start.bat)
    python db_tool.py backup  <name> [file.dump]     # snapshot to a file (default: backups/<name>-<time>.dump)
    python db_tool.py restore <file.dump> <name> [--replace]
    python db_tool.py copy    <source> <target>      # quick snapshot inside the server
    python db_tool.py drop    <name> [--yes]

Connection: DATABASE_URL (as for the server; its database part is ignored),
default postgresql://visio_user:visio_password@localhost:5432/visio_graph.
Backups and restores run pg_dump / pg_restore inside the Docker container
"visio_graph_db" (VISIO_DB_CONTAINER) when it is running, otherwise the
PostgreSQL client tools on PATH (or always with --local).
"""

from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from urllib.parse import urlsplit, urlunsplit

import asyncpg

DEFAULT_URL = "postgresql://visio_user:visio_password@localhost:5432/visio_graph"
MIGRATIONS = Path(__file__).resolve().parent / "migrations"
BACKUPS = Path(__file__).resolve().parent / "backups"
CONTAINER = os.environ.get("VISIO_DB_CONTAINER", "visio_graph_db")
NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,62}$")
SYSTEM = {"postgres", "template0", "template1"}


class ToolError(Exception):
    pass


def base_url() -> str:
    return os.environ.get("DATABASE_URL", DEFAULT_URL)


def url_for(name: str) -> str:
    parts = urlsplit(base_url())
    return urlunsplit((parts.scheme, parts.netloc, "/" + name, parts.query, parts.fragment))


def credentials() -> tuple[str, str | None]:
    parts = urlsplit(base_url())
    return parts.username or "postgres", parts.password


def check_name(name: str) -> str:
    if not NAME.match(name) or name in SYSTEM:
        raise ToolError(f"invalid database name {name!r} (letters, digits, _; not a system database)")
    return name


async def admin() -> asyncpg.Connection:
    try:
        return await asyncpg.connect(url_for("postgres"), timeout=5)
    except (OSError, asyncpg.PostgresError) as exc:
        raise ToolError(f"cannot reach PostgreSQL ({exc}); start it with dbserver_start.bat "
                        "or: docker compose up -d db") from exc


async def exists(conn: asyncpg.Connection, name: str) -> bool:
    return bool(await conn.fetchval("SELECT 1 FROM pg_database WHERE datname = $1", name))


def schema_sql(with_sample: bool) -> list[tuple[str, str]]:
    """All migrations in order; 001 without its two sample shapes unless asked."""
    out = []
    for path in sorted(MIGRATIONS.glob("[0-9][0-9][0-9]_*.sql")):
        sql = path.read_text(encoding="utf-8")
        if path.name.startswith("001_") and not with_sample:
            sql = sql.split("-- Seed", 1)[0]
        out.append((path.name, sql))
    return out


async def apply_migrations(name: str, with_sample: bool) -> None:
    conn = await asyncpg.connect(url_for(name), timeout=5)
    try:
        has_tables = await conn.fetchval("SELECT to_regclass('graph_objects') IS NOT NULL")
        for file, sql in schema_sql(with_sample and not has_tables):
            if file.startswith("001_") and has_tables:
                sql = sql.split("-- Seed", 1)[0]  # never seed an existing drawing again
            await conn.execute(sql)
            print(f"  applied {file}")
    finally:
        await conn.close()


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

async def cmd_list(_: argparse.Namespace) -> None:
    conn = await admin()
    try:
        rows = await conn.fetch(
            "SELECT datname, pg_database_size(datname) AS size FROM pg_database "
            "WHERE NOT datistemplate AND datname <> 'postgres' ORDER BY datname")
    finally:
        await conn.close()
    print(f"{'database':<28}{'size':>10}  {'shapes':>7} {'connectors':>11} {'pages':>6} {'users':>6}  last change")
    for r in rows:
        counts = "  (not a Network Designer database)"
        try:
            db = await asyncpg.connect(url_for(r["datname"]), timeout=5)
            try:
                c = await db.fetchrow(
                    "SELECT count(*) FILTER (WHERE object_type <> 'EDGE') AS shapes, "
                    "count(*) FILTER (WHERE object_type = 'EDGE') AS edges, max(updated_at) AS last "
                    "FROM graph_objects")
                pages = await db.fetchval("SELECT count(*) FROM pages") \
                    if await db.fetchval("SELECT to_regclass('pages') IS NOT NULL") else 0
                users = await db.fetchval("SELECT count(*) FROM users") \
                    if await db.fetchval("SELECT to_regclass('users') IS NOT NULL") else 0
                last = c["last"].strftime("%Y-%m-%d %H:%M") if c["last"] else "-"
                counts = f"  {c['shapes']:>7} {c['edges']:>11} {pages:>6} {users:>6}  {last}"
            finally:
                await db.close()
        except asyncpg.PostgresError:
            pass
        print(f"{r['datname']:<28}{r['size'] / 1e6:>8.1f}MB{counts}")


async def cmd_create(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    conn = await admin()
    try:
        if await exists(conn, name):
            raise ToolError(f"database {name} already exists (use: migrate {name})")
        await conn.execute(f'CREATE DATABASE "{name}"')
    finally:
        await conn.close()
    print(f"created database {name}")
    await apply_migrations(name, args.sample)
    print(f"ready: start a server on it with  dbserver_start.bat {name} 8000")


async def cmd_migrate(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    conn = await admin()
    try:
        if not await exists(conn, name):
            raise ToolError(f"database {name} does not exist")
    finally:
        await conn.close()
    await apply_migrations(name, False)
    print(f"database {name} is up to date")


async def cmd_ensure(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    conn = await admin()
    try:
        missing = not await exists(conn, name)
        if missing:
            await conn.execute(f'CREATE DATABASE "{name}"')
    finally:
        await conn.close()
    if missing:
        print(f"created database {name}")
    await apply_migrations(name, False)
    print(f"database {name} is ready")


def docker_available() -> bool:
    if not shutil.which("docker"):
        return False
    probe = subprocess.run(["docker", "inspect", "-f", "{{.State.Running}}", CONTAINER],
                           capture_output=True, text=True)
    return probe.returncode == 0 and probe.stdout.strip() == "true"


def tool_command(tool: str, args: list[str], local: bool) -> list[str]:
    user, _ = credentials()
    if not local and docker_available():
        return ["docker", "exec", "-i", CONTAINER, tool, "-U", user, *args]
    exe = shutil.which(tool)
    if not exe:
        raise ToolError(f"{tool} not found: start the Docker container {CONTAINER} or install the "
                        "PostgreSQL client tools")
    parts = urlsplit(base_url())
    return [exe, "-h", parts.hostname or "localhost", "-p", str(parts.port or 5432), "-U", user, *args]


def tool_env() -> dict[str, str]:
    env = dict(os.environ)
    _, password = credentials()
    if password:
        env["PGPASSWORD"] = password
    return env


async def cmd_backup(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    conn = await admin()
    try:
        if not await exists(conn, name):
            raise ToolError(f"database {name} does not exist")
    finally:
        await conn.close()
    if args.file:
        target = Path(args.file)
    else:
        BACKUPS.mkdir(exist_ok=True)
        target = BACKUPS / f"{name}-{dt.datetime.now():%Y%m%d-%H%M%S}.dump"
    cmd = tool_command("pg_dump", ["-Fc", "--no-owner", "-d", name], args.local)
    with open(target, "wb") as out:
        result = subprocess.run(cmd, stdout=out, stderr=subprocess.PIPE, env=tool_env())
    if result.returncode != 0:
        target.unlink(missing_ok=True)
        raise ToolError(f"pg_dump failed: {result.stderr.decode(errors='replace').strip()}")
    print(f"backed up {name} to {target} ({target.stat().st_size / 1e6:.1f} MB)")


async def cmd_restore(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    source = Path(args.file)
    if not source.is_file():
        raise ToolError(f"no such backup file: {source}")
    conn = await admin()
    try:
        if await exists(conn, name):
            if not args.replace:
                raise ToolError(f"database {name} exists; restore into a new name, or add --replace "
                                "(its current content is lost; stop its server first)")
            await conn.execute(f'DROP DATABASE "{name}" WITH (FORCE)')
            print(f"dropped the old {name}")
        await conn.execute(f'CREATE DATABASE "{name}"')
    finally:
        await conn.close()
    cmd = tool_command("pg_restore", ["--no-owner", "--exit-on-error", "-d", name], args.local)
    with open(source, "rb") as data:
        result = subprocess.run(cmd, stdin=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=tool_env())
    if result.returncode != 0:
        raise ToolError(f"pg_restore failed: {result.stderr.decode(errors='replace').strip()}")
    print(f"restored {source.name} into {name}")
    await apply_migrations(name, False)  # a backup of an older version is upgraded
    print(f"ready: start a server on it with  dbserver_start.bat {name} 8000")


async def cmd_copy(args: argparse.Namespace) -> None:
    source, target = check_name(args.source), check_name(args.target)
    conn = await admin()
    try:
        if not await exists(conn, source):
            raise ToolError(f"database {source} does not exist")
        if await exists(conn, target):
            raise ToolError(f"database {target} already exists")
        try:
            await conn.execute(f'CREATE DATABASE "{target}" TEMPLATE "{source}"')
        except asyncpg.ObjectInUseError as exc:
            raise ToolError(f"{source} is in use: stop its server (or use backup + restore)") from exc
    finally:
        await conn.close()
    print(f"copied {source} to {target}")


async def cmd_drop(args: argparse.Namespace) -> None:
    name = check_name(args.name)
    if not args.yes:
        answer = input(f"Permanently delete database {name} and every drawing in it? Type its name: ")
        if answer.strip() != name:
            raise ToolError("not deleted")
    conn = await admin()
    try:
        if not await exists(conn, name):
            raise ToolError(f"database {name} does not exist")
        await conn.execute(f'DROP DATABASE "{name}" WITH (FORCE)')
    finally:
        await conn.close()
    print(f"dropped database {name}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list", help="databases with their content")
    p = sub.add_parser("create", help="new empty database with all tables")
    p.add_argument("name")
    p.add_argument("--sample", action="store_true", help="add two sample shapes and a connector")
    p = sub.add_parser("migrate", help="apply all migrations to an existing database")
    p.add_argument("name")
    p = sub.add_parser("ensure", help="create the database if it is missing, otherwise migrate it")
    p.add_argument("name")
    p = sub.add_parser("backup", help="save a database to a file (pg_dump custom format)")
    p.add_argument("name")
    p.add_argument("file", nargs="?")
    p.add_argument("--local", action="store_true", help="use pg_dump on PATH instead of Docker")
    p = sub.add_parser("restore", help="load a backup file into a (new) database")
    p.add_argument("file")
    p.add_argument("name")
    p.add_argument("--replace", action="store_true", help="overwrite an existing database")
    p.add_argument("--local", action="store_true", help="use pg_restore on PATH instead of Docker")
    p = sub.add_parser("copy", help="duplicate a database inside the server")
    p.add_argument("source")
    p.add_argument("target")
    p = sub.add_parser("drop", help="delete a database")
    p.add_argument("name")
    p.add_argument("--yes", action="store_true", help="do not ask")
    args = parser.parse_args(argv)
    handler = {"list": cmd_list, "create": cmd_create, "migrate": cmd_migrate, "ensure": cmd_ensure,
               "backup": cmd_backup,
               "restore": cmd_restore, "copy": cmd_copy, "drop": cmd_drop}[args.command]
    try:
        asyncio.run(handler(args))
    except ToolError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    except (OSError, asyncio.TimeoutError) as exc:  # PostgreSQL not running / not reachable
        print(f"error: cannot connect to PostgreSQL ({exc}); is the database container running?",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
