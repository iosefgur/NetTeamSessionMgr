#pragma once
// Line jumps (Visio "hops") where connectors cross, pure C++17.
//
// Where two segments of different connectors cross, the more horizontal one
// jumps over the other (equal: the connector with the higher index jumps).
// Crossings closer than `radius` to either segment's end (ports, elbows) and
// overlapping collinear segments get no jump; jumps closer than 2 * radius on
// one segment are merged into one. A uniform grid keeps it near-linear for
// thousands of connectors.

#include "core/Geometry.h"

#include <vector>

namespace visio::core {

// result[route][segment] = distances along that segment (from its first point)
// where a jump is centred, ascending. Segment k runs from route[k] to route[k+1].
using LineJumps = std::vector<std::vector<std::vector<double>>>;

LineJumps computeLineJumps(const std::vector<std::vector<Point>>& routes, double radius);

} // namespace visio::core
