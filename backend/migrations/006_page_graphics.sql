-- Data Graphics per page (protocol v1.10): what Shape Data is shown on the page's
-- shapes (text callouts, colour by value, icon sets, data bars) and its legend.
ALTER TABLE pages ADD COLUMN IF NOT EXISTS graphics JSONB NOT NULL DEFAULT '{}'::jsonb;
