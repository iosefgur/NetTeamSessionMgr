-- User accounts and login sessions (credentials login).
-- Idempotent: also executed by server.py at startup so existing databases get it.
--
-- user_id is the same string that already identifies a user everywhere else
-- (graph_objects.locked_by, stencil_categories.owner_id), so signing up with a
-- name that was used before the accounts existed claims that user's data.

CREATE TABLE IF NOT EXISTS users (
    user_id VARCHAR(64) PRIMARY KEY CHECK (user_id <> ''),
    -- "scrypt$<n>$<r>$<p>$<salt b64>$<hash b64>"; never the password itself
    password_hash TEXT NOT NULL,
    disabled BOOLEAN NOT NULL DEFAULT FALSE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    password_changed_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- "User_A" and "user_a" cannot both exist (they would look like the same person).
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_user_id_lower ON users (lower(user_id));

CREATE TABLE IF NOT EXISTS user_sessions (
    -- SHA-256 (hex) of the bearer token; the token itself is never stored
    token_hash CHAR(64) PRIMARY KEY,
    user_id VARCHAR(64) NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    expires_at TIMESTAMPTZ NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_user_sessions_user ON user_sessions(user_id);
CREATE INDEX IF NOT EXISTS idx_user_sessions_expires ON user_sessions(expires_at);
