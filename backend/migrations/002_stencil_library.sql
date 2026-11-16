-- Per-user stencil library (user customization): categories and their items.
-- Idempotent: also executed by server.py at startup so existing databases get it.

CREATE TABLE IF NOT EXISTS stencil_categories (
    id UUID PRIMARY KEY,
    owner_id VARCHAR(64) NOT NULL,
    name VARCHAR(128) NOT NULL,
    sort_order INT NOT NULL DEFAULT 0,
    version INT NOT NULL DEFAULT 1,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_stencil_categories_owner
    ON stencil_categories(owner_id, sort_order);

CREATE TABLE IF NOT EXISTS stencil_items (
    id UUID PRIMARY KEY,
    category_id UUID NOT NULL REFERENCES stencil_categories(id) ON DELETE CASCADE,
    name VARCHAR(128) NOT NULL,
    shape VARCHAR(32) NOT NULL DEFAULT 'rectangle',
    width DOUBLE PRECISION NOT NULL DEFAULT 120 CHECK (width > 0),
    height DOUBLE PRECISION NOT NULL DEFAULT 80 CHECK (height > 0),
    -- Custom item properties (copied into a dropped shape's "data"): {"ip_address": "", ...}
    properties JSONB NOT NULL DEFAULT '{}'::jsonb,
    -- Visual defaults (fill, line_color, line_width, text_color, font_size)
    style JSONB NOT NULL DEFAULT '{}'::jsonb,
    sort_order INT NOT NULL DEFAULT 0,
    version INT NOT NULL DEFAULT 1,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_stencil_items_category
    ON stencil_items(category_id, sort_order);

-- A user gets the default library once; deleting everything afterwards is respected.
CREATE TABLE IF NOT EXISTS stencil_library_seeded (
    owner_id VARCHAR(64) PRIMARY KEY,
    seeded_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
