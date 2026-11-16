CREATE EXTENSION IF NOT EXISTS "uuid-ossp";

CREATE TABLE IF NOT EXISTS graph_objects (
    id UUID PRIMARY KEY DEFAULT uuid_generate_v4(),
    object_type VARCHAR(20) NOT NULL CHECK (object_type IN ('NODE', 'CONTAINER', 'EDGE')),
    parent_id UUID NULL REFERENCES graph_objects(id) ON DELETE CASCADE,
    
    -- Stores x, y, width, height, label, shape, waypoints, layer_id, z_index
    properties JSONB NOT NULL DEFAULT '{}'::jsonb,
    
    -- Pessimistic object-level locking
    locked_by VARCHAR(64) NULL,
    lock_expires_at TIMESTAMPTZ NULL,
    
    -- Optimistic version counter for safe multi-user Undo/Redo
    version INT NOT NULL DEFAULT 1,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS graph_edges (
    edge_id UUID PRIMARY KEY REFERENCES graph_objects(id) ON DELETE CASCADE,
    source_node_id UUID NOT NULL REFERENCES graph_objects(id) ON DELETE CASCADE,
    target_node_id UUID NOT NULL REFERENCES graph_objects(id) ON DELETE CASCADE,
    source_port VARCHAR(20) NOT NULL DEFAULT 'EAST',
    target_port VARCHAR(20) NOT NULL DEFAULT 'WEST'
);

-- Fast lookup for the background TTL lock sweeper
CREATE INDEX IF NOT EXISTS idx_graph_objects_lock_expiry 
    ON graph_objects(lock_expires_at) 
    WHERE locked_by IS NOT NULL;

-- Fast lookup for child items inside Visio containers
CREATE INDEX IF NOT EXISTS idx_graph_objects_parent_id 
    ON graph_objects(parent_id) 
    WHERE parent_id IS NOT NULL;

-- Seed two sample nodes and one edge for immediate visual verification
WITH n1 AS (
    INSERT INTO graph_objects (id, object_type, properties)
    VALUES ('11111111-1111-1111-1111-111111111111', 'NODE', '{"x": 100, "y": 140, "width": 140, "height": 80, "label": "Core Router", "shape": "router"}')
    RETURNING id
),
n2 AS (
    INSERT INTO graph_objects (id, object_type, properties)
    VALUES ('22222222-2222-2222-2222-222222222222', 'NODE', '{"x": 420, "y": 240, "width": 140, "height": 80, "label": "Firewall Cluster", "shape": "firewall"}')
    RETURNING id
),
e1 AS (
    INSERT INTO graph_objects (id, object_type, properties)
    VALUES ('33333333-3333-3333-3333-333333333333', 'EDGE', '{"waypoints": [], "style": "orthogonal"}')
    RETURNING id
)
INSERT INTO graph_edges (edge_id, source_node_id, target_node_id, source_port, target_port)
SELECT e1.id, n1.id, n2.id, 'EAST', 'WEST' FROM e1, n1, n2;
