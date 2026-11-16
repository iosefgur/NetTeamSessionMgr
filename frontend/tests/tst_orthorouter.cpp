// Unit tests for the A* orthogonal router (visio-routing skill, section 1).

#include "core/OrthoRouter.h"

#include <QtTest>

using namespace visio::core;

namespace {

bool isOrthogonal(const std::vector<Point>& pts)
{
    for (std::size_t i = 1; i < pts.size(); ++i)
        if (!nearlyEqual(pts[i].x, pts[i - 1].x) && !nearlyEqual(pts[i].y, pts[i - 1].y))
            return false;
    return true;
}

// Axis-aligned segment vs. rect interior (touching the border is allowed).
bool segmentHitsRect(const Point& a, const Point& b, const Rect& r)
{
    if (nearlyEqual(a.y, b.y)) {
        const double lo = std::min(a.x, b.x), hi = std::max(a.x, b.x);
        return a.y > r.top() && a.y < r.bottom() && hi > r.left() && lo < r.right();
    }
    const double lo = std::min(a.y, b.y), hi = std::max(a.y, b.y);
    return a.x > r.left() && a.x < r.right() && hi > r.top() && lo < r.bottom();
}

bool pathHitsRect(const std::vector<Point>& pts, const Rect& r)
{
    for (std::size_t i = 1; i < pts.size(); ++i)
        if (segmentHitsRect(pts[i - 1], pts[i], r))
            return true;
    return false;
}

bool samePt(const Point& a, double x, double y) { return nearlyEqual(a.x, x) && nearlyEqual(a.y, y); }

// Leaves `port` along `normal` for at least `len` px before turning.
bool hasStub(const Point& port, const Point& next, PortSide side, double len)
{
    const Point n = portNormal(side);
    const double along = (next.x - port.x) * n.x + (next.y - port.y) * n.y;
    const double across = std::abs((next.x - port.x) * n.y - (next.y - port.y) * n.x);
    return along >= len - 1e-6 && across < 1e-6;
}

} // namespace

class TestOrthoRouter : public QObject {
    Q_OBJECT

private slots:
    void simplifyRemovesDuplicatesAndCollinearPoints()
    {
        const std::vector<Point> raw{{0, 0}, {0, 0}, {10, 0}, {20, 0}, {20, 10}, {20, 30}, {40, 30}};
        const std::vector<Point> s = simplifyCollinear(raw);
        QCOMPARE(s.size(), std::size_t(4));
        QVERIFY(samePt(s[0], 0, 0));
        QVERIFY(samePt(s[1], 20, 0));
        QVERIFY(samePt(s[2], 20, 30));
        QVERIFY(samePt(s[3], 40, 30));
    }

    void simplifyKeepsShortPaths()
    {
        QCOMPARE(simplifyCollinear({}).size(), std::size_t(0));
        QCOMPARE(simplifyCollinear({{1, 1}, {1, 1}}).size(), std::size_t(1));
        QCOMPARE(simplifyCollinear({{0, 0}, {0, 40}}).size(), std::size_t(2));
    }

    void lShapeWithoutObstacles()
    {
        RouteRequest r;
        r.source = {0, 0};
        r.sourceSide = PortSide::East;
        r.target = {200, 200};
        r.targetSide = PortSide::North;
        r.obstacles = {{-120, -40, 120, 80}, {140, 200, 120, 80}}; // the two endpoint nodes
        r.bounds = {-200, -200, 600, 600};

        const RouteResult res = routeOrthogonal(r);
        QVERIFY(res.usedAStar);
        QCOMPARE(res.points.size(), std::size_t(3)); // exactly one bend
        QVERIFY(samePt(res.points[0], 0, 0));
        QVERIFY(samePt(res.points[1], 200, 0));
        QVERIFY(samePt(res.points[2], 200, 200));
    }

    void avoidsObstacleBetweenPorts()
    {
        const Rect blocker{120, -60, 60, 120};
        RouteRequest r;
        r.source = {0, 0};
        r.sourceSide = PortSide::East;
        r.target = {300, 0};
        r.targetSide = PortSide::West;
        r.obstacles = {{-120, -40, 120, 80}, {300, -40, 120, 80}, blocker};
        r.bounds = {-200, -200, 700, 400};

        const RouteResult res = routeOrthogonal(r);
        QVERIFY(res.usedAStar);
        QVERIFY(isOrthogonal(res.points));
        QVERIFY(samePt(res.points.front(), 0, 0));
        QVERIFY(samePt(res.points.back(), 300, 0));
        // Must clear the obstacle including its 10px inflation.
        QVERIFY(!pathHitsRect(res.points, blocker.adjusted(10)));
        // And must not cut through the endpoint nodes either.
        QVERIFY(!pathHitsRect(res.points, Rect{-120, -40, 120, 80}));
        QVERIFY(!pathHitsRect(res.points, Rect{300, -40, 120, 80}));
    }

    void turnPenaltyPrefersCleanZShape()
    {
        RouteRequest r;
        r.source = {0, 0};
        r.sourceSide = PortSide::East;
        r.target = {200, 100};
        r.targetSide = PortSide::West;
        r.bounds = {-100, -100, 400, 300};

        const RouteResult res = routeOrthogonal(r); // default +15 turn penalty
        QVERIFY(res.usedAStar);
        QVERIFY(isOrthogonal(res.points));
        // Z-shape: source, 2 bends, target. Stair-stepping would add bends.
        QCOMPARE(res.points.size(), std::size_t(4));
    }

    void turnPenaltyBreaksTiesTowardsFewerBends()
    {
        // Large diagonal offset: many equal-length staircases exist; the
        // penalised route must still use the minimum of two bends.
        RouteRequest r;
        r.source = {0, 0};
        r.sourceSide = PortSide::East;
        r.target = {400, 300};
        r.targetSide = PortSide::West;
        r.bounds = {-100, -100, 600, 500};

        RouterConfig cfg;
        QCOMPARE(cfg.turnPenalty, 15.0);
        const RouteResult res = routeOrthogonal(r, cfg);
        QVERIFY(res.usedAStar);
        QCOMPARE(res.points.size(), std::size_t(4));
    }

    void portStubsAreAtLeast20px()
    {
        RouteRequest r;
        r.source = {70, 0}; // off-grid NORTH port (centre of a 140px wide node)
        r.sourceSide = PortSide::North;
        r.target = {300, 100};
        r.targetSide = PortSide::West;
        r.obstacles = {{0, 0, 140, 80}, {300, 60, 120, 80}};
        r.bounds = {-100, -200, 600, 400};

        const RouteResult res = routeOrthogonal(r);
        QVERIFY(res.points.size() >= 3);
        QVERIFY(isOrthogonal(res.points));
        QVERIFY(hasStub(res.points[0], res.points[1], PortSide::North, 20.0));
        const std::size_t n = res.points.size();
        QVERIFY(hasStub(res.points[n - 1], res.points[n - 2], PortSide::West, 20.0));
    }

    void fallsBackWhenNoPathExists()
    {
        RouteRequest r;
        r.source = {0, 0};
        r.sourceSide = PortSide::East;
        r.target = {200, 100};
        r.targetSide = PortSide::West;
        r.obstacles = {{-1000, -1000, 2000, 2000}}; // everything blocked
        r.bounds = {-100, -100, 400, 300};

        const RouteResult res = routeOrthogonal(r);
        QVERIFY(!res.usedAStar);
        QVERIFY(isOrthogonal(res.points));
        QVERIFY(samePt(res.points.front(), 0, 0));
        QVERIFY(samePt(res.points.back(), 200, 100));
    }
};

QTEST_APPLESS_MAIN(TestOrthoRouter)
#include "tst_orthorouter.moc"
