---
name: visio-routing
description: Algorithms and Qt6 rendering rules for Visio-style orthogonal Manhattan connectors, A* obstacle avoidance, magnetic ports, and dynamic alignment smart guides.
---

# Visio Canvas & Connector Routing Specification

## 1. Orthogonal (Manhattan) Connector Routing
- Connectors (`VisioEdgeItem : public QGraphicsPathItem`) must route using strictly horizontal and vertical segments (`90°` angles).
- **Port Exit Stub**: Every connector must extend at least `20px` straight outward along the port's normal vector (`NORTH`: `(0,-1)`, `SOUTH`: `(0,1)`, `EAST`: `(1,0)`, `WEST`: `(-1,0)`) before turning.
- **A* Grid Routing**:
  - Discretize the connector's **route window** into a `20px` grid matching the snap grid: the rectangle spanned by its two ports, expanded by a detour margin of `max(240px, 10% of the longer side)` (`VisioScene::routeWindow`). Not the visible viewport: routes must not depend on zoom, and per-connector windows keep 3000+ node diagrams fast (load ~0.6 s Release; see `frontend/tests/tst_perf.cpp`).
  - Obstacles come from the scene's node grid index (`VisioScene::nodesIn(window)`), never `QGraphicsScene::items()` (returns connectors/labels and sorts by z: ~85% of routing time at 3000 nodes).
  - **Incremental rerouting**: a moved/added/removed/hidden node marks its old and new body rects dirty; the debounced (60 ms) pass reroutes only connectors whose route window meets a dirty rect. Connectors attached to the moving node are rerouted immediately. A full reroute happens only when a snapshot loads.
  - Mark grid cells intersecting any `VisioNodeItem::sceneBoundingRect().adjusted(-10, -10, 10, 10)` as blocked obstacles (except the source and target port cells).
  - Run A* with Manhattan distance heuristic + a **turn penalty (`+15` cost)** whenever direction changes so paths prefer clean L-shapes and Z-shapes over stair-stepping.
  - Simplify collinear consecutive points before constructing the `QPainterPath`.
- **Manual Waypoints**: If `properties["waypoints"]` is non-empty, render user-dragged elbow points directly and bypass auto-routing until the user clicks "Reset Routing".

## 2. Dynamic Smart Alignment Guides
- During `VisioNodeItem::mouseMoveEvent`, compare the dragged item's `left`, `horizontalCenter`, `right`, `top`, `verticalCenter`, and `bottom` against all other visible items in `scene()->items(view->mapToScene(view->viewport()->rect()))`.
- If any edge or center aligns within `<= 5.0px`:
  - Snap the dragged item's coordinate to match exactly.
  - Store active guide `QLineF` segments on `VisioScene` and render them in `VisioScene::drawForeground()` using a `1px` dashed magenta pen (`#EC4899`).
  - Clear guide lines immediately on `mouseReleaseEvent`.
