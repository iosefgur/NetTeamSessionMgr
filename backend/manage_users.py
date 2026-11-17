"""Administer user accounts of the Network Designer server.

Usage (from the backend folder, database running; DATABASE_URL as for the server):
    python manage_users.py list
    python manage_users.py add <user>        # asks for the password
    python manage_users.py passwd <user>     # new password; logs the user out everywhere
    python manage_users.py disable <user>    # blocks login and ends the user's sessions
    python manage_users.py enable <user>

Passwords are read with a hidden prompt (or from the VISIO_PASSWORD environment
variable for scripts) and never appear on the command line.

Self sign-up from the login dialog can be turned off by starting the server with
VISIO_ALLOW_SIGNUP=0; accounts then exist only if created here.
"""

from __future__ import annotations

import argparse
import asyncio
import getpass
import os
import sys

import asyncpg

import auth
from server import DEFAULT_DATABASE_URL


def read_password(user_id: str) -> str:
    env = os.environ.get("VISIO_PASSWORD")
    if env:
        return env
    first = getpass.getpass(f"Password for {user_id}: ")
    second = getpass.getpass("Repeat password: ")
    if first != second:
        raise auth.AuthError("MISMATCH", "the passwords do not match")
    return first


async def run(args: argparse.Namespace) -> int:
    pool = await asyncpg.create_pool(os.environ.get("DATABASE_URL", DEFAULT_DATABASE_URL), min_size=1, max_size=2)
    try:
        await auth.ensure_schema(pool)
        if args.command == "list":
            rows = await auth.list_users(pool)
            if not rows:
                print("(no accounts)")
            for r in rows:
                state = "disabled" if r["disabled"] else "active"
                print(f"{r['user_id']:<32} {state:<9} sessions={r['sessions']:<3} "
                      f"created {r['created_at']:%Y-%m-%d %H:%M}")
        elif args.command == "add":
            auth.validate_user_id(args.user)
            await auth.create_user(pool, args.user, read_password(args.user))
            print(f"created {args.user}")
        elif args.command == "passwd":
            await auth.set_password(pool, args.user, read_password(args.user))
            print(f"password changed for {args.user}; existing sessions ended")
        elif args.command in ("disable", "enable"):
            await auth.set_disabled(pool, args.user, args.command == "disable")
            print(f"{args.user} {args.command}d")
        return 0
    except auth.AuthError as exc:
        print(f"error: {exc.message}", file=sys.stderr)
        return 1
    finally:
        await pool.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="Manage Network Designer user accounts.")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list", help="list accounts")
    for name, text in (("add", "create an account"), ("passwd", "set a new password"),
                       ("disable", "disable an account"), ("enable", "re-enable an account")):
        sub.add_parser(name, help=text).add_argument("user")
    return asyncio.run(run(parser.parse_args()))


if __name__ == "__main__":
    sys.exit(main())
