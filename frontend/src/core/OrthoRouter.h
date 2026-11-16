#pragma once
// Orthogonal (Manhattan) connector router per .claude/skills/visio-routing/SKILL.md:
//  - 20px grid aligned with the snap grid (global multiples of gridSize)
//  - obstacles inflated by 10px; a grid cell (gridSize square centred on a
//    grid point) is blocked when it overlaps an inflated obstacle with
//    positive area. The source/target stub cells are always unblocked.
//  - every route leaves/enters its port with a straight >= 20px stub along the
//    port normal before turning
//  - A* with Manhattan heuristic and a +15 turn penalty
//  - collinear points are simplified before the caller builds a QPainterPath

#include "core/Geometry.h"

#include <vector>

namespace visio::core {

struct RouterConfig {
    double gridSize = 20.0;
    double stubLength = 20.0;
    double obstacleMargin = 10.0;
    double turnPenalty = 15.0;
    long long maxCells = 250000; // guards against huge zoomed-out viewports
};

struct RouteRequest {
    Point source;
    PortSide sourceSide = PortSide::East;
    Point target;
    PortSide targetSide = PortSide::West;
    std::vector<Rect> obstacles; // raw (un-inflated) node rectangles
    Rect bounds;                 // visible scene area; expanded to include endpoints
};

struct RouteResult {
    std::vector<Point> points; // simplified orthogonal polyline, source -> target
    bool usedAStar = false;    // false when the fallback Z-route was used
};

RouteResult routeOrthogonal(const RouteRequest& request, const RouterConfig& config = RouterConfig{});

// Obstacle-agnostic orthogonal Z/L route honouring the port stubs. Used as the
// fallback when A* finds no path and for the live connector preview.
std::vector<Point> fallbackRoute(const Point& source, PortSide sourceSide, const Point& target,
                                 PortSide targetSide, double stubLength = 20.0);

// Removes consecutive duplicates and middle points of collinear triples.
std::vector<Point> simplifyCollinear(const std::vector<Point>& points, double eps = 1e-6);

} // namespace visio::core
