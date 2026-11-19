// Re-Layout algorithms (core/Layout) and line jumps (core/LineJumps + the scene).
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "core/Layout.h"
#include "core/LineJumps.h"
#include "net/SyncClient.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QtTest>

#include <random>

using namespace visio;
using namespace visio::core;

namespace {

// A network like the test DB: a core, distribution switches, access switches,
// some cross links, a second small component and two unconnected shapes.
struct Net {
    std::vector<LayoutNode> nodes;
    std::vector<std::pair<int, int>> edges;
};

Net network(int access = 40)
{
    Net n;
    auto add = [&](double w, double h) {
        n.nodes.push_back({w, h});
        return int(n.nodes.size()) - 1;
    };
    const int core = add(140, 80);
    std::vector<int> dist;
    for (int i = 0; i < 4; ++i) {
        dist.push_back(add(120, 70));
        n.edges.push_back({core, dist.back()});
    }
    for (int i = 0; i < access; ++i) {
        const int a = add(100, 60);
        n.edges.push_back({dist[size_t(i) % dist.size()], a});
        if (i % 7 == 0)
            n.edges.push_back({dist[(size_t(i) + 1) % dist.size()], a}); // redundant uplink
    }
    const int s1 = add(100, 60), s2 = add(100, 60), s3 = add(100, 60); // second component
    n.edges.push_back({s1, s2});
    n.edges.push_back({s2, s3});
    add(80, 40); // unconnected
    add(80, 40);
    n.edges.push_back({core, core}); // self loop: ignored
    n.edges.push_back({core, dist[0]}); // duplicate: ignored
    return n;
}

bool overlaps(const Net& n, const std::vector<Point>& p, QString* why)
{
    for (size_t i = 0; i < p.size(); ++i)
        for (size_t j = i + 1; j < p.size(); ++j) {
            const bool apart = p[i].x + n.nodes[i].w <= p[j].x || p[j].x + n.nodes[j].w <= p[i].x ||
                               p[i].y + n.nodes[i].h <= p[j].y || p[j].y + n.nodes[j].h <= p[i].y;
            if (!apart) {
                *why = QString("nodes %1 and %2 overlap").arg(i).arg(j);
                return true;
            }
        }
    return false;
}

QJsonObject obj(const QString& id, const QString& type, QJsonObject props)
{
    return {{"id", id}, {"object_type", type}, {"parent_id", QJsonValue()}, {"version", 1},
            {"locked_by", QJsonValue()}, {"properties", props}};
}

} // namespace

class TstLayout : public QObject {
    Q_OBJECT
private slots:
    void everyStyleIsTidy_data()
    {
        QTest::addColumn<int>("style");
        QTest::newRow("hierarchy") << int(LayoutStyle::HierarchyTopDown);
        QTest::newRow("hierarchy-lr") << int(LayoutStyle::HierarchyLeftRight);
        QTest::newRow("radial") << int(LayoutStyle::Radial);
        QTest::newRow("circular") << int(LayoutStyle::Circular);
        QTest::newRow("grid") << int(LayoutStyle::Grid);
    }

    void everyStyleIsTidy()
    {
        QFETCH(int, style);
        const Net n = network();
        LayoutOptions opt;
        opt.style = LayoutStyle(style);
        opt.origin = {1000, 400};
        const std::vector<Point> p = layoutGraph(n.nodes, n.edges, opt);
        QCOMPARE(p.size(), n.nodes.size());
        QString why;
        QVERIFY2(!overlaps(n, p, &why), qPrintable(why));
        double left = 1e9, top = 1e9;
        for (const Point& q : p) {
            QCOMPARE(std::fmod(q.x, 20.0), 0.0); // on the grid
            QCOMPARE(std::fmod(q.y, 20.0), 0.0);
            left = std::min(left, q.x);
            top = std::min(top, q.y);
        }
        QVERIFY(std::abs(left - 1000) <= 20 && std::abs(top - 400) <= 20); // starts at the origin
        // Deterministic.
        const std::vector<Point> again = layoutGraph(n.nodes, n.edges, opt);
        for (size_t i = 0; i < p.size(); ++i)
            QVERIFY(p[i].x == again[i].x && p[i].y == again[i].y);
    }

    void hierarchyShape()
    {
        const Net n = network(20);
        LayoutOptions opt;
        const std::vector<Point> td = layoutGraph(n.nodes, n.edges, opt);
        // The core (node 0, best connected) is on top; distribution below it; access below those.
        for (int d = 1; d <= 4; ++d)
            QVERIFY(td[0].y < td[size_t(d)].y);
        for (int a = 5; a < 25; ++a)
            QVERIFY(td[1].y < td[size_t(a)].y);
        opt.style = LayoutStyle::HierarchyLeftRight;
        const std::vector<Point> lr = layoutGraph(n.nodes, n.edges, opt);
        for (int d = 1; d <= 4; ++d)
            QVERIFY(lr[0].x < lr[size_t(d)].x);

        // A star with 100 leaves wraps into rows of at most 40.
        Net star;
        star.nodes.assign(101, {100, 60});
        for (int i = 1; i <= 100; ++i)
            star.edges.push_back({0, i});
        LayoutOptions wrap;
        wrap.maxPerRow = 40;
        const std::vector<Point> s = layoutGraph(star.nodes, star.edges, wrap);
        QSet<double> rows;
        for (int i = 1; i <= 100; ++i)
            rows.insert(s[size_t(i)].y);
        QCOMPARE(rows.size(), 3);
    }

    void radialCentre()
    {
        Net star;
        star.nodes.assign(13, {100, 60});
        for (int i = 1; i <= 12; ++i)
            star.edges.push_back({0, i});
        LayoutOptions opt;
        opt.style = LayoutStyle::Radial;
        opt.grid = 0;
        const std::vector<Point> p = layoutGraph(star.nodes, star.edges, opt);
        double l = 1e9, r = -1e9, t = 1e9, b = -1e9;
        for (const Point& q : p) {
            l = std::min(l, q.x);
            r = std::max(r, q.x + 100);
            t = std::min(t, q.y);
            b = std::max(b, q.y + 60);
        }
        QVERIFY(std::abs((p[0].x + 50) - (l + r) / 2) < 2.0);
        QVERIFY(std::abs((p[0].y + 30) - (t + b) / 2) < 2.0);
    }

    void largeNetworksAreFast()
    {
        // ~3000 shapes: a tree with cross links, like the 3000-node test network.
        Net n;
        std::mt19937 rng(7);
        n.nodes.assign(3000, {100, 60});
        for (int i = 1; i < 3000; ++i)
            n.edges.push_back({(i - 1) / 6, i});
        for (int k = 0; k < 600; ++k)
            n.edges.push_back({int(rng() % 3000), int(rng() % 3000)});
        for (int style = 0; style <= int(LayoutStyle::Grid); ++style) {
            LayoutOptions opt;
            opt.style = LayoutStyle(style);
            QElapsedTimer t;
            t.start();
            const std::vector<Point> p = layoutGraph(n.nodes, n.edges, opt);
            qInfo("style %d: 3000 shapes in %lld ms", style, t.elapsed());
            QVERIFY(t.elapsed() < 2000);
            QCOMPARE(p.size(), size_t(3000));
        }
    }

    void lineJumpRules()
    {
        const double r = 6.0;
        // A plus: the horizontal route jumps over the vertical one, in the middle.
        LineJumps j = computeLineJumps({{{0, 100}, {200, 100}}, {{100, 0}, {100, 200}}}, r);
        QCOMPARE(j[0][0].size(), size_t(1));
        QCOMPARE(j[0][0][0], 100.0);
        QVERIFY(j[1][0].empty());
        // T junction / shared end / crossing near an elbow: no jump.
        j = computeLineJumps({{{0, 100}, {200, 100}}, {{100, 100}, {100, 200}}}, r);
        QVERIFY(j[0][0].empty() && j[1][0].empty());
        j = computeLineJumps({{{0, 0}, {200, 0}}, {{0, 0}, {0, 200}}}, r);
        QVERIFY(j[0][0].empty());
        j = computeLineJumps({{{0, 100}, {200, 100}}, {{197, 0}, {197, 200}}}, r);
        QVERIFY(j[0][0].empty());
        // Parallel / collinear / the same route: nothing.
        j = computeLineJumps({{{0, 0}, {200, 0}}, {{50, 0}, {150, 0}}}, r);
        QVERIFY(j[0][0].empty() && j[1][0].empty());
        j = computeLineJumps({{{0, 100}, {200, 100}, {200, 300}, {100, 300}, {100, 0}}}, r);
        for (const auto& seg : j[0])
            QVERIFY(seg.empty());
        // Two crossings close together on one segment merge into one hop.
        j = computeLineJumps({{{0, 100}, {300, 100}}, {{100, 0}, {100, 200}}, {{105, 0}, {105, 200}},
                              {{200, 0}, {200, 200}}},
                             r);
        QCOMPARE(j[0][0].size(), size_t(2)); // 100 (+105 merged) and 200
        // Diagonal vs vertical: the diagonal (more horizontal) jumps.
        j = computeLineJumps({{{0, 0}, {200, 150}}, {{100, -50}, {100, 250}}}, r);
        QCOMPARE(j[0][0].size(), size_t(1));
        QVERIFY(j[1][0].empty());
    }

    void lineJumpsAreFast()
    {
        // 3000 orthogonal routes of 3 segments over a 6000 x 4000 area.
        std::mt19937 rng(3);
        std::vector<std::vector<Point>> routes;
        for (int i = 0; i < 3000; ++i) {
            const double x0 = rng() % 6000, y0 = rng() % 4000, x1 = rng() % 6000, y1 = rng() % 4000;
            const double mx = (x0 + x1) / 2;
            routes.push_back({{x0, y0}, {mx, y0}, {mx, y1}, {x1, y1}});
        }
        QElapsedTimer t;
        t.start();
        const LineJumps j = computeLineJumps(routes, 6.0);
        int hops = 0;
        for (const auto& route : j)
            for (const auto& seg : route)
                hops += int(seg.size());
        qInfo("3000 routes: %d hops in %lld ms", hops, t.elapsed());
        QVERIFY(hops > 0);
        QVERIFY(t.elapsed() < 1000);
    }

    void sceneDrawsHops()
    {
        // left -> right over a top -> bottom link: the horizontal connector hops.
        SyncClient sync;
        VisioScene scene(&sync);
        auto node = [](int x, int y) {
            return QJsonObject{{"x", x}, {"y", y}, {"width", 80}, {"height", 40}, {"label", "n"}, {"shape", "router"}};
        };
        const QJsonArray objects{
            obj("00000000-0000-0000-0000-000000000001", "NODE", node(0, 280)),   // left
            obj("00000000-0000-0000-0000-000000000002", "NODE", node(600, 280)), // right
            obj("00000000-0000-0000-0000-000000000003", "NODE", node(280, 0)),   // top
            obj("00000000-0000-0000-0000-000000000004", "NODE", node(280, 600)), // bottom
            obj("00000000-0000-0000-0000-0000000000e1", "EDGE", {{"waypoints", QJsonArray()}}),
            obj("00000000-0000-0000-0000-0000000000e2", "EDGE", {{"waypoints", QJsonArray()}}),
        };
        const QJsonArray edges{
            QJsonObject{{"edge_id", "00000000-0000-0000-0000-0000000000e1"},
                        {"source_node_id", "00000000-0000-0000-0000-000000000001"},
                        {"target_node_id", "00000000-0000-0000-0000-000000000002"},
                        {"source_port", "EAST"}, {"target_port", "WEST"}},
            QJsonObject{{"edge_id", "00000000-0000-0000-0000-0000000000e2"},
                        {"source_node_id", "00000000-0000-0000-0000-000000000003"},
                        {"target_node_id", "00000000-0000-0000-0000-000000000004"},
                        {"source_port", "SOUTH"}, {"target_port", "NORTH"}},
        };
        scene.loadSnapshot(objects, edges);
        VisioEdgeItem* horizontal = scene.edge("00000000-0000-0000-0000-0000000000e1");
        VisioEdgeItem* vertical = scene.edge("00000000-0000-0000-0000-0000000000e2");
        QTRY_COMPARE(horizontal->jumpCount(), 1);
        QCOMPARE(vertical->jumpCount(), 0);
        QVERIFY(horizontal->hopPath().boundingRect().height() > 4.0); // the hop bulges out of the line
        scene.setLineJumps(false);
        QCOMPARE(horizontal->jumpCount(), 0);
        scene.setLineJumps(true);
        QCOMPARE(horizontal->jumpCount(), 1);
        // Moving a shape re-routes: the hop is recomputed (none once they no longer cross).
        scene.applyPropertiesLocal("00000000-0000-0000-0000-000000000004", {{"x", 900}, {"y", 600}}, 2);
        scene.applyPropertiesLocal("00000000-0000-0000-0000-000000000003", {{"x", 900}, {"y", 0}}, 2);
        QTRY_COMPARE(horizontal->jumpCount(), 0);
    }
};

QTEST_MAIN(TstLayout)
#include "tst_layout.moc"
