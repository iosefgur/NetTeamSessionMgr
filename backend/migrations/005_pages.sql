-- Pages of the shared drawing, each with its own layers (protocol v1.8).
-- Objects belong to a page through properties.page (a page id). Objects without
-- it (created before pages existed) belong to the default page below.
CREATE TABLE IF NOT EXISTS pages (
    id          UUID PRIMARY KEY,
    name        VARCHAR(128) NOT NULL,
    sort_order  INT NOT NULL DEFAULT 0,
    -- [{"id","name","visible","locked","print","color"}]
    layers      JSONB NOT NULL DEFAULT '[]'::jsonb,
    version     INT NOT NULL DEFAULT 1,
    updated_by  VARCHAR(64),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- A drawing always has at least one page.
INSERT INTO pages (id, name, sort_order)
SELECT '00000000-0000-0000-0000-000000000001'::uuid, 'Page-1', 0
WHERE NOT EXISTS (SELECT 1 FROM pages);
