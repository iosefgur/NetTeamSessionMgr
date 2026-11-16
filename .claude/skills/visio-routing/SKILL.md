---
name: visio-routing
description: Algorithms and Qt6 rendering rules for Visio-style orthogonal Manhattan connectors, A* obstacle avoidance, magnetic ports, and dynamic alignment smart guides.
---

# Visio Canvas & Connector Routing Specification

## 1. Orthogonal (Manhattan) Connector Routing
- Connectors (`VisioEdgeItem : public QGraphicsPathItem`) must route using strictly horizontal and vertical segments (`90°` angles).
- **Port Exit Stub**: Every connector must extend at least `20px` straight outward along the port's normal vector (`NORTH`: `(0,-1)`, `SOUTH`: `(0,1)`, `EAST`: `(1,0)`, `WEST`: `(-1,0)`) before turning.
- **A* Grid Routing**:
  - Discretize the visible scene bounds into a `20px` grid matching the snap grid.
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
