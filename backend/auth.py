"""User accounts, password hashing and login sessions.

Accounts live in ``users`` (``migrations/003_users.sql``). A successful login
or sign-up returns an opaque bearer token; only its SHA-256 is stored in
``user_sessions``. The WebSocket endpoint accepts a connection only with a
valid token (``Authorization: Bearer <token>``) for the user in the URL.

Passwords are hashed with scrypt (stdlib, memory-hard) and a random salt.
Hashing runs in a worker thread so it never blocks the event loop.

Accounts are created by the user (POST /auth/register, unless the server runs
with VISIO_ALLOW_SIGNUP=0) or by an administrator (``manage_users.py``).
"""

from __future__ import annotations

import asyncio
import base64
import datetime as dt
import hashlib
import hmac
import re
import secrets
import time
from collections import deque
from pathlib import Path

import asyncpg

MIGRATION_FILE = Path(__file__).resolve().parent / "migrations" / "003_users.sql"

# Letters, digits and _ . @ - ; existing ids such as "User_A" stay valid (claimable).
USER_ID_RE = re.compile(r"^[A-Za-z0-9_.@-]{1,64}$")
MIN_PASSWORD_LEN = 8
MAX_PASSWORD_LEN = 256
SESSION_TTL = dt.timedelta(days=7)

SCRYPT_N, SCRYPT_R, SCRYPT_P = 2**14, 8, 1  # ~16 MiB, tens of ms
SCRYPT_MAXMEM = 64 * 1024 * 1024

# Brute-force brake: at most this many failed logins per user name per window.
MAX_FAILED_LOGINS = 5
FAILED_LOGIN_WINDOW_S = 300.0


class AuthError(Exception):
    """Expected failure with a machine-readable code and a user-readable message."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


# ---------------------------------------------------------------------------
# Validation and hashing
# ---------------------------------------------------------------------------

def validate_user_id(user_id: str) -> str:
    if not isinstance(user_id, str) or not USER_ID_RE.match(user_id):
        raise AuthError("INVALID_USER_ID",
                        "user name must be 1-64 characters: letters, digits, _ . @ -")
    return user_id


def validate_password(password: str) -> str:
    if not isinstance(password, str) or len(password) < MIN_PASSWORD_LEN:
        raise AuthError("WEAK_PASSWORD", f"password must be at least {MIN_PASSWORD_LEN} characters")
    if len(password) > MAX_PASSWORD_LEN:
        raise AuthError("WEAK_PASSWORD", f"password must be at most {MAX_PASSWORD_LEN} characters")
    return password


def _b64(b: bytes) -> str:
    return base64.b64encode(b).decode("ascii")


def hash_password(password: str) -> str:
    salt = secrets.token_bytes(16)
    digest = hashlib.scrypt(password.encode("utf-8"), salt=salt, n=SCRYPT_N, r=SCRYPT_R, p=SCRYPT_P,
                            maxmem=SCRYPT_MAXMEM, dklen=32)
    return f"scrypt${SCRYPT_N}${SCRYPT_R}${SCRYPT_P}${_b64(salt)}${_b64(digest)}"


def verify_password(password: str, stored: str) -> bool:
    try:
        scheme, n, r, p, salt, expected = stored.split("$")
        if scheme != "scrypt":
            return False
        digest = hashlib.scrypt(password.encode("utf-8"), salt=base64.b64decode(salt), n=int(n), r=int(r),
                                p=int(p), maxmem=SCRYPT_MAXMEM, dklen=len(base64.b64decode(expected)))
    except (ValueError, TypeError):
        return False
    return hmac.compare_digest(digest, base64.b64decode(expected))


# Verified against when the user does not exist, so both cases take as long.
_DUMMY_HASH = hash_password(secrets.token_urlsafe(16))


def token_hash(token: str) -> str:
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


# ---------------------------------------------------------------------------
# Database operations
# ---------------------------------------------------------------------------

async def ensure_schema(pool: asyncpg.Pool) -> None:
    await pool.execute(MIGRATION_FILE.read_text(encoding="utf-8"))


async def create_user(pool: asyncpg.Pool, user_id: str, password: str) -> None:
    validate_user_id(user_id)
    validate_password(password)
    password_hash = await asyncio.to_thread(hash_password, password)
    try:
        await pool.execute("INSERT INTO users (user_id, password_hash) VALUES ($1, $2)", user_id, password_hash)
    except asyncpg.UniqueViolationError:
        raise AuthError("USER_EXISTS", f"the user name '{user_id}' is already taken") from None


async def set_password(pool: asyncpg.Pool, user_id: str, password: str) -> None:
    """Change a password and end all of the user's sessions."""
    validate_password(password)
    password_hash = await asyncio.to_thread(hash_password, password)
    async with pool.acquire() as conn, conn.transaction():
        status = await conn.execute(
            "UPDATE users SET password_hash = $2, password_changed_at = NOW() WHERE user_id = $1",
            user_id, password_hash)
        if status.endswith(" 0"):
            raise AuthError("NO_SUCH_USER", f"no user '{user_id}'")
        await conn.execute("DELETE FROM user_sessions WHERE user_id = $1", user_id)


async def set_disabled(pool: asyncpg.Pool, user_id: str, disabled: bool) -> None:
    """Disable (and log out) or re-enable an account."""
    async with pool.acquire() as conn, conn.transaction():
        status = await conn.execute("UPDATE users SET disabled = $2 WHERE user_id = $1", user_id, disabled)
        if status.endswith(" 0"):
            raise AuthError("NO_SUCH_USER", f"no user '{user_id}'")
        if disabled:
            await conn.execute("DELETE FROM user_sessions WHERE user_id = $1", user_id)


async def list_users(pool: asyncpg.Pool) -> list[asyncpg.Record]:
    return await pool.fetch(
        "SELECT u.user_id, u.disabled, u.created_at, "
        "       (SELECT COUNT(*) FROM user_sessions s WHERE s.user_id = u.user_id AND s.expires_at > NOW()) "
        "         AS sessions "
        "FROM users u ORDER BY lower(u.user_id)")


async def authenticate(pool: asyncpg.Pool, user_id: str, password: str) -> str:
    """Return the account's user_id or raise AuthError (same message for unknown user / bad password)."""
    row = None
    if isinstance(user_id, str) and USER_ID_RE.match(user_id):
        row = await pool.fetchrow("SELECT user_id, password_hash, disabled FROM users WHERE user_id = $1", user_id)
    ok = await asyncio.to_thread(verify_password, password if isinstance(password, str) else "",
                                 row["password_hash"] if row else _DUMMY_HASH)
    if row is None or not ok:
        raise AuthError("INVALID_CREDENTIALS", "wrong user name or password")
    if row["disabled"]:
        raise AuthError("ACCOUNT_DISABLED", "this account is disabled; contact your administrator")
    return row["user_id"]


async def create_session(pool: asyncpg.Pool, user_id: str) -> tuple[str, dt.datetime]:
    token = secrets.token_urlsafe(32)
    expires = dt.datetime.now(dt.timezone.utc) + SESSION_TTL
    async with pool.acquire() as conn:
        await conn.execute("DELETE FROM user_sessions WHERE expires_at <= NOW()")  # housekeeping
        await conn.execute("INSERT INTO user_sessions (token_hash, user_id, expires_at) VALUES ($1, $2, $3)",
                           token_hash(token), user_id, expires)
    return token, expires


async def session_user(pool: asyncpg.Pool, token: str) -> str | None:
    """user_id of a valid (unexpired, enabled) session token, else None."""
    if not token or len(token) > 512:
        return None
    return await pool.fetchval(
        "SELECT s.user_id FROM user_sessions s JOIN users u ON u.user_id = s.user_id "
        "WHERE s.token_hash = $1 AND s.expires_at > NOW() AND NOT u.disabled",
        token_hash(token))


async def delete_session(pool: asyncpg.Pool, token: str) -> None:
    await pool.execute("DELETE FROM user_sessions WHERE token_hash = $1", token_hash(token))


def bearer_token(authorization: str | None) -> str:
    """Token from an ``Authorization: Bearer <token>`` header value ('' if absent)."""
    if not authorization:
        return ""
    scheme, _, token = authorization.strip().partition(" ")
    return token.strip() if scheme.lower() == "bearer" else ""


class LoginThrottle:
    """In-memory limit of failed logins per (case-folded) user name."""

    def __init__(self, max_failures: int = MAX_FAILED_LOGINS, window_s: float = FAILED_LOGIN_WINDOW_S) -> None:
        self.max_failures = max_failures
        self.window_s = window_s
        self._failures: dict[str, deque[float]] = {}

    def _recent(self, key: str) -> deque[float]:
        q = self._failures.setdefault(key.lower(), deque())
        cutoff = time.monotonic() - self.window_s
        while q and q[0] < cutoff:
            q.popleft()
        return q

    def blocked(self, user_id: str) -> bool:
        return len(self._recent(user_id)) >= self.max_failures

    def failed(self, user_id: str) -> None:
        self._recent(user_id).append(time.monotonic())

    def succeeded(self, user_id: str) -> None:
        self._failures.pop(user_id.lower(), None)

    def reset(self) -> None:
        self._failures.clear()
