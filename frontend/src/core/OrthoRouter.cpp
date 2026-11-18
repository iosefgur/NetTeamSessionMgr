#include "core/OrthoRouter.h"

#include <cstdint>
#include <limits>
#include <queue>
#include <utility>

namespace visio::core {

namespace {

// Direction indices: 0 = East, 1 = South, 2 = West, 3 = North (y grows downwards).
constexpr int kDx[4] = {1, 0, -1, 0};
constexpr int kDy[4] = {0, 1, 0, -1};

int dirFromSide(PortSide side)
{
    switch (side) {
    case PortSide::East: return 0;
    case PortSide::South: return 1;
    case PortSide::West: return 2;
    case PortSide::North: return 3;
    }
    return 0;
}

int opposite(int dir) { return (dir + 2) % 4; }

constexpr double kEps = 1e-9;

struct Grid {
    double originX = 0.0;
    double originY = 0.0;
    double step = 20.0;
    int cols = 0;
    int rows = 0;

    int index(int c, int r) const { return r * cols + c; }
    bool inside(int c, int r) const { return c >= 0 && r >= 0 && c < cols && r < rows; }
    Point point(int c, int r) const { return {originX + c * step, originY + r * step}; }
    int col(double x) const { return static_cast<int>(std::lround((x - originX) / step)); }
    int row(double y) const { return static_cast<int>(std::lround((y - originY) / step)); }
};

// Grid-aligned end of a port stub. The stub runs along the port normal for at
// least `stub` px and is extended to the next grid line on the normal axis;
// the perpendicular coordinate is rounded to the nearest grid line (which
// introduces a <= gridSize/2 jog only when the port itself is off-grid).
struct StubInfo {
    Point stubEnd;   // still collinear with the port
    Point gridPoint; // first A* node
};

StubInfo makeStub(const Point& port, int dir, double stub, double g)
{
    const Point s{port.x + kDx[dir] * stub, port.y + kDy[dir] * stub};
    Point gp;
    switch (dir) {
    case 0: gp.x = std::ceil(s.x / g - kEps) * g; gp.y = std::round(s.y / g) * g; break;
    case 2: gp.x = std::floor(s.x / g + kEps) * g; gp.y = std::round(s.y / g) * g; break;
    case 1: gp.y = std::ceil(s.y / g - kEps) * g; gp.x = std::round(s.x / g) * g; break;
    default: gp.y = std::floor(s.y / g + kEps) * g; gp.x = std::round(s.x / g) * g; break;
    }
    const bool horizontal = (dir == 0 || dir == 2);
    const Point stubEnd = horizontal ? Point{gp.x, port.y} : Point{port.x, gp.y};
    return {stubEnd, gp};
}

// Search buffers reused by every route on this thread (a 3000-node diagram routes
// thousands of connectors in a row): no per-route allocation or clearing. A state's
// gCost/parent are valid only if its stamp equals the current generation.
struct Workspace {
    std::vector<std::uint8_t> blocked;
    std::vector<double> gCost;
    std::vector<int> parent;
    std::vector<std::uint32_t> seen;   // == generation: gCost/parent valid
    std::vector<std::uint32_t> closed; // == generation: expanded
    std::uint32_t generation = 0;

    void prepare(std::size_t cells)
    {
        blocked.assign(cells, 0);
        const std::size_t states = cells * 4;
        if (seen.size() < states) {
            gCost.resize(states);
            parent.resize(states);
            seen.assign(states, 0);
            closed.assign(states, 0);
            generation = 0;
        }
        if (++generation == 0) { // wrapped: invalidate everything once
            std::fill(seen.begin(), seen.end(), 0);
            std::fill(closed.begin(), closed.end(), 0);
            generation = 1;
        }
    }
};

Workspace& workspace()
{
    thread_local Workspace ws;
    return ws;
}

bool buildGrid(const Rect& area, const RouterConfig& cfg, Grid& grid)
{
    const double g = cfg.gridSize;
    const long long minC = static_cast<long long>(std::floor(area.left() / g));
    const long long maxC = static_cast<long long>(std::ceil(area.right() / g));
    const long long minR = static_cast<long long>(std::floor(area.top() / g));
    const long long maxR = static_cast<long long>(std::ceil(area.bottom() / g));
    const long long cols = maxC - minC + 1;
    const long long rows = maxR - minR + 1;
    if (cols <= 0 || rows <= 0 || cols * rows > cfg.maxCells)
        return false;
    grid.originX = static_cast<double>(minC) * g;
    grid.originY = static_cast<double>(minR) * g;
    grid.step = g;
    grid.cols = static_cast<int>(cols);
    grid.rows = static_cast<int>(rows);
    return true;
}

} // namespace

std::vector<Point> simplifyCollinear(const std::vector<Point>& points, double eps)
{
    std::vector<Point> dedup;
    dedup.reserve(points.size());
    for (const Point& p : points) {
        if (dedup.empty() || !samePoint(dedup.back(), p, eps))
            dedup.push_back(p);
    }
    if (dedup.size() < 3)
        return dedup;

    std::vector<Point> out;
    out.reserve(dedup.size());
    out.push_back(dedup.front());
    for (std::size_t i = 1; i + 1 < dedup.size(); ++i) {
        const Point& prev = out.back();
        const Point& cur = dedup[i];
        const Point& next = dedup[i + 1];
        const double cross = (cur.x - prev.x) * (next.y - cur.y) - (cur.y - prev.y) * (next.x - cur.x);
        if (std::abs(cross) > eps)
            out.push_back(cur);
    }
    out.push_back(dedup.back());
    return out;
}

std::vector<Point> fallbackRoute(const Point& source, PortSide sourceSide, const Point& target,
                                 PortSide targetSide, double stubLength)
{
    const Point ns = portNormal(sourceSide);
    const Point nt = portNormal(targetSide);
    const Point s1{source.x + ns.x * stubLength, source.y + ns.y * stubLength};
    const Point t1{target.x + nt.x * stubLength, target.y + nt.y * stubLength};

    std::vector<Point> pts{source, s1};
    if (isHorizontal(sourceSide)) {
        const double mx = (s1.x + t1.x) / 2.0;
        pts.push_back({mx, s1.y});
        pts.push_back({mx, t1.y});
    } else {
        const double my = (s1.y + t1.y) / 2.0;
        pts.push_back({s1.x, my});
        pts.push_back({t1.x, my});
    }
    pts.push_back(t1);
    pts.push_back(target);
    return simplifyCollinear(pts);
}

RouteResult routeOrthogonal(const RouteRequest& req, const RouterConfig& cfg)
{
    RouteResult fallback{fallbackRoute(req.source, req.sourceSide, req.target, req.targetSide, cfg.stubLength),
                         false};
    const double g = cfg.gridSize;
    if (g <= 0.0)
        return fallback;

    const int sDir = dirFromSide(req.sourceSide);
    const int tDir = dirFromSide(req.targetSide);
    const StubInfo sStub = makeStub(req.source, sDir, cfg.stubLength, g);
    const StubInfo tStub = makeStub(req.target, tDir, cfg.stubLength, g);

    // Discretise the visible area (plus endpoints and a 3-cell margin).
    const Rect endpoints = boundingRectOf({req.source, req.target, sStub.gridPoint, tStub.gridPoint});
    Rect area = req.bounds.isValid() ? req.bounds.united(endpoints) : endpoints;
    area = area.adjusted(3.0 * g);
    Grid grid;
    if (!buildGrid(area, cfg, grid)) {
        // Viewport too large (zoomed far out): fall back to a local window.
        if (!buildGrid(endpoints.adjusted(10.0 * g), cfg, grid))
            return fallback;
    }

    const std::size_t cellCount = static_cast<std::size_t>(grid.cols) * static_cast<std::size_t>(grid.rows);
    Workspace& ws = workspace();
    ws.prepare(cellCount);
    std::vector<std::uint8_t>& blocked = ws.blocked;
    const std::uint32_t gen = ws.generation;

    // A cell is the g x g square centred on its grid point. It intersects the
    // inflated obstacle with positive area iff the grid point lies strictly
    // inside the obstacle inflated by a further g/2.
    const double inflate = cfg.obstacleMargin + g / 2.0;
    for (const Rect& raw : req.obstacles) {
        if (!raw.isValid())
            continue;
        const Rect r = raw.adjusted(inflate);
        const int c0 = std::max(0, static_cast<int>(std::floor((r.left() - grid.originX) / g + kEps)) + 1);
        const int c1 = std::min(grid.cols - 1, static_cast<int>(std::ceil((r.right() - grid.originX) / g - kEps)) - 1);
        const int r0 = std::max(0, static_cast<int>(std::floor((r.top() - grid.originY) / g + kEps)) + 1);
        const int r1 = std::min(grid.rows - 1, static_cast<int>(std::ceil((r.bottom() - grid.originY) / g - kEps)) - 1);
        for (int row = r0; row <= r1; ++row)
            for (int col = c0; col <= c1; ++col)
                blocked[static_cast<std::size_t>(grid.index(col, row))] = 1;
    }

    const int sc = grid.col(sStub.gridPoint.x), sr = grid.row(sStub.gridPoint.y);
    const int tc = grid.col(tStub.gridPoint.x), tr = grid.row(tStub.gridPoint.y);
    if (!grid.inside(sc, sr) || !grid.inside(tc, tr))
        return fallback;
    const int startCell = grid.index(sc, sr);
    const int goalCell = grid.index(tc, tr);
    blocked[static_cast<std::size_t>(startCell)] = 0; // port cells are never obstacles
    blocked[static_cast<std::size_t>(goalCell)] = 0;

    const int requiredArrival = opposite(tDir); // travel direction into the target port
    auto arrivalPenalty = [&](int dir) {
        if (dir == requiredArrival)
            return 0.0;
        if (dir == tDir)
            return 2.0 * cfg.turnPenalty;
        return cfg.turnPenalty;
    };
    const Point goalPt = grid.point(tc, tr);
    auto heuristic = [&](int c, int r) {
        const Point p = grid.point(c, r);
        return std::abs(p.x - goalPt.x) + std::abs(p.y - goalPt.y);
    };

    const double inf = std::numeric_limits<double>::infinity();
    auto costOf = [&](std::size_t s) { return ws.seen[s] == gen ? ws.gCost[s] : inf; };
    auto setCost = [&](std::size_t s, double c, int from) {
        ws.seen[s] = gen;
        ws.gCost[s] = c;
        ws.parent[s] = from;
    };

    struct QItem {
        double f;
        double h;
        std::uint64_t seq;
        int state;
    };
    struct Worse {
        bool operator()(const QItem& a, const QItem& b) const
        {
            if (a.f != b.f)
                return a.f > b.f;
            if (a.h != b.h)
                return a.h > b.h;
            return a.seq > b.seq;
        }
    };
    std::priority_queue<QItem, std::vector<QItem>, Worse> open;
    std::uint64_t seq = 0;

    const int startState = startCell * 4 + sDir;
    setCost(static_cast<std::size_t>(startState), 0.0, -1);
    open.push({heuristic(sc, sr), heuristic(sc, sr), seq++, startState});

    double bestTotal = inf;
    int bestState = -1;

    while (!open.empty()) {
        const QItem item = open.top();
        if (item.f >= bestTotal)
            break; // every remaining candidate is at least as expensive
        open.pop();
        const auto st = static_cast<std::size_t>(item.state);
        if (ws.closed[st] == gen)
            continue;
        ws.closed[st] = gen;

        const int cell = item.state / 4;
        const int dir = item.state % 4;
        const double gc = ws.gCost[st];
        if (cell == goalCell) {
            const double total = gc + arrivalPenalty(dir);
            if (total < bestTotal) {
                bestTotal = total;
                bestState = item.state;
            }
            continue;
        }

        const int c = cell % grid.cols;
        const int r = cell / grid.cols;
        for (int nd = 0; nd < 4; ++nd) {
            if (nd == opposite(dir))
                continue; // never reverse in place
            const int nc = c + kDx[nd];
            const int nr = r + kDy[nd];
            if (!grid.inside(nc, nr))
                continue;
            const int ncell = grid.index(nc, nr);
            if (blocked[static_cast<std::size_t>(ncell)])
                continue;
            const double cost = gc + g + (nd != dir ? cfg.turnPenalty : 0.0);
            const int nstate = ncell * 4 + nd;
            const auto ns = static_cast<std::size_t>(nstate);
            if (cost + kEps < costOf(ns)) {
                setCost(ns, cost, item.state);
                const double h = heuristic(nc, nr);
                open.push({cost + h, h, seq++, nstate});
            }
        }
    }

    if (bestState < 0)
        return fallback;

    std::vector<Point> gridPath;
    for (int s = bestState; s >= 0; s = ws.parent[static_cast<std::size_t>(s)]) {
        const int cell = s / 4;
        gridPath.push_back(grid.point(cell % grid.cols, cell / grid.cols));
    }

    std::vector<Point> full;
    full.reserve(gridPath.size() + 4);
    full.push_back(req.source);
    full.push_back(sStub.stubEnd);
    for (auto it = gridPath.rbegin(); it != gridPath.rend(); ++it)
        full.push_back(*it);
    full.push_back(tStub.stubEnd);
    full.push_back(req.target);

    return {simplifyCollinear(full), true};
}

} // namespace visio::core
