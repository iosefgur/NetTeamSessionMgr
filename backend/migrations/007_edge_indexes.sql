-- Connector ends (v1.11): deleting a shape cascades to its connectors and the
-- delete closure looks them up by end; without these indexes every deleted shape
-- scanned the whole graph_edges table (a 2000-object undo of a paste took seconds).
CREATE INDEX IF NOT EXISTS idx_graph_edges_source ON graph_edges(source_node_id);
CREATE INDEX IF NOT EXISTS idx_graph_edges_target ON graph_edges(target_node_id);
