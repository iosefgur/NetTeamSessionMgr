-- Team-wide network validation rules (Problems pane, protocol v1.6).
-- Idempotent: also executed by server.py at startup so existing databases get it.

CREATE TABLE IF NOT EXISTS validation_rules (
    id UUID PRIMARY KEY,
    name VARCHAR(128) NOT NULL,
    -- unconnected | required | pattern | port_capacity | unique | ends_equal |
    -- same_subnet | link_matches_ends | interface_unique | link_required
    kind VARCHAR(32) NOT NULL,
    severity VARCHAR(8) NOT NULL DEFAULT 'warning' CHECK (severity IN ('error', 'warning', 'info')),
    enabled BOOLEAN NOT NULL DEFAULT TRUE,
    -- kind-specific settings: {"property": "ip_address", "applies_to": ["router"], ...}
    params JSONB NOT NULL DEFAULT '{}'::jsonb,
    sort_order INT NOT NULL DEFAULT 0,
    version INT NOT NULL DEFAULT 1,
    updated_by VARCHAR(64) NULL,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- Default rules are inserted once; deleting them all does not bring them back.
CREATE TABLE IF NOT EXISTS validation_rules_seeded (
    seeded_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
