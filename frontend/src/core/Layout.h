#pragma once
// Automatic layout (Visio "Re-Layout Page"), pure C++17.
//
// Every connected component is laid out on its own, then the components are
// packed in rows (largest first); unconnected shapes go into a compact grid.
//   HierarchyTopDown / LeftRight - layered: the best-connected shape of a
//       component (the core) on the first layer, then by link distance; layer
//       order by barycentre sweeps (fewer crossings); very wide layers wrap.
//   Radial   - the core in the middle, rings by link distance, each subtree in
//              its own wedge.
//   Circular - each component on a circle, in depth-first order.
//   Grid     - a compact grid in breadth-first order.
// Results are top-left corners, snapped to the grid, starting at `origin`.

#include "core/Geometry.h"

#include <utility>
#include <vector>

namespace visio::core {

enum class LayoutStyle { HierarchyTopDown, HierarchyLeftRight, Radial, Circular, Grid };

struct LayoutNode {
    double w = 100.0;
    double h = 60.0;
};

struct LayoutOptions {
    LayoutStyle style = LayoutStyle::HierarchyTopDown;
    double gapX = 60.0;      // between neighbours in a row / ring
    double gapY = 100.0;     // between layers
    double grid = 20.0;      // snap (0 = off)
    int maxPerRow = 40;      // hierarchy: wider layers wrap into several rows
    Point origin;            // top-left of the result
};

// One top-left position per node (same order as `nodes`). Edges are undirected
// pairs of node indices; duplicates and self loops are ignored.
std::vector<Point> layoutGraph(const std::vector<LayoutNode>& nodes, const std::vector<std::pair<int, int>>& edges,
                               const LayoutOptions& options);

} // namespace visio::core
