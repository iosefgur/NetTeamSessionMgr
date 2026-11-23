// Client performance with a large diagram (backend/generate_network.py, 3000 nodes).
// Skipped unless VISIO_PERF_URL is set, e.g.
//   VISIO_PERF_URL=ws://127.0.0.1:8798   (server on the visio_graph_perf database)
// Results are printed as QINFO lines "[perf] ..." (run with -o perf.txt,txt).

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "net/AuthClient.h"
#include "net/SyncClient.h"
#include "ui/MainWindow.h"

#include <QElapsedTimer>
#include <QGraphicsView>
#include <QImage>
#include <QMap>
#include <QPainter>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <memory>

using namespace visio;

namespace {
double ms(qint64 ns) { return ns / 1e6; }

void report(const char* what, double valueMs, const QString& extra = QString())
{
    qInfo().noquote() << QStringLiteral("[perf] %1: %2 ms %3").arg(QLatin1String(what), -40).arg(valueMs, 9, 'f', 1).arg(extra);
}
} // namespace

class TstPerf : public QObject {
    Q_OBJECT

    SyncClient* m_sync = nullptr;
    VisioScene* m_scene = nullptr;
    QGraphicsView* m_view = nullptr;

private slots:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("VISIO_PERF_URL"))
            QSKIP("set VISIO_PERF_URL=ws://host:port of a backend on the generate_network.py database");
        const QUrl server(qEnvironmentVariable("VISIO_PERF_URL"));
        const QString user = QStringLiteral("perf_qt_client");
        QElapsedTimer t;
        t.start();
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("perf-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        report("login (HTTP)", ms(t.nsecsElapsed()));

        m_sync = new SyncClient(this);
        QElapsedTimer received;
        qint64 tReceived = 0, tLoaded = 0;
        // Connected before the scene: runs before VisioScene::loadSnapshot.
        connect(m_sync, &SyncClient::initGraph, this, [&] { tReceived = t.nsecsElapsed(); });
        m_scene = new VisioScene(m_sync, this);
        connect(m_sync, &SyncClient::initGraph, this, [&] { tLoaded = t.nsecsElapsed(); });
        m_view = new QGraphicsView(m_scene);
        m_view->resize(1280, 800); // app-sized viewport: routing bounds = visible area
        m_view->show();
        t.restart();
        m_sync->open(server, user, login.token);
        QTRY_VERIFY_WITH_TIMEOUT(tLoaded > 0, 300000);
        report("connect -> INIT_GRAPH parsed", ms(tReceived));
        report("scene load (items + route all)", ms(tLoaded - tReceived),
               QStringLiteral("(%1 nodes, %2 edges)").arg(m_scene->allNodes().size()).arg(m_scene->allEdges().size()));
        QVERIFY(m_scene->allNodes().size() >= 3000);
    }

    void rerouteAll()
    {
        // What every remote change triggers (scheduleFullReroute), at 100% zoom
        // and zoomed out to the whole diagram.
        m_view->resetTransform();
        m_view->centerOn(m_scene->itemsBoundingRect().center());
        QElapsedTimer t;
        t.start();
        m_scene->rerouteAll();
        report("reroute all edges, 100% zoom", ms(t.nsecsElapsed()));
        m_view->fitInView(m_scene->itemsBoundingRect(), Qt::KeepAspectRatio);
        t.restart();
        m_scene->rerouteAll();
        report("reroute all edges, whole diagram", ms(t.nsecsElapsed()));
        m_view->resetTransform();
    }

    void edgeCostProfile()
    {
        // Where does routing time go? Bucket connectors by span length.
        struct Bucket { int n = 0; double total = 0, worst = 0; };
        QMap<int, Bucket> buckets; // key = span / 1000 px
        for (VisioEdgeItem* e : m_scene->allEdges()) {
            const VisioNodeItem* s = m_scene->effectiveEndpoint(e->endpoints().sourceNodeId);
            const VisioNodeItem* t = m_scene->effectiveEndpoint(e->endpoints().targetNodeId);
            if (!s || !t)
                continue;
            const QPointF d = s->portScenePos(e->sourceSide()) - t->portScenePos(e->targetSide());
            const int key = int(std::max(std::abs(d.x()), std::abs(d.y())) / 1000);
            QElapsedTimer t0;
            t0.start();
            m_scene->rerouteEdge(e);
            const double c = ms(t0.nsecsElapsed());
            Bucket& b = buckets[key];
            ++b.n;
            b.total += c;
            b.worst = std::max(b.worst, c);
        }
        for (auto it = buckets.cbegin(); it != buckets.cend(); ++it)
            qInfo().noquote() << QStringLiteral("[perf] span %1-%2k px: %3 edges, total %4 ms, avg %5 ms, worst %6 ms")
                                     .arg(it.key()).arg(it.key() + 1).arg(it->n).arg(it->total, 0, 'f', 0)
                                     .arg(it->total / it->n, 0, 'f', 2).arg(it->worst, 0, 'f', 1);
    }

    void render()
    {
        QImage img(1280, 800, QImage::Format_ARGB32_Premultiplied);
        for (const bool whole : {false, true}) {
            if (whole)
                m_view->fitInView(m_scene->itemsBoundingRect(), Qt::KeepAspectRatio);
            else {
                m_view->resetTransform();
                m_view->centerOn(m_scene->itemsBoundingRect().center());
            }
            QElapsedTimer t;
            t.start();
            for (int i = 0; i < 5; ++i) {
                img.fill(Qt::white);
                QPainter p(&img);
                m_view->render(&p);
            }
            report(whole ? "paint frame, whole diagram" : "paint frame, 100% zoom", ms(t.nsecsElapsed()) / 5);
        }
        m_view->resetTransform();
    }

    void dragNode()
    {
        // The access switch with most connections, moved like a mouse drag.
        VisioNodeItem* best = nullptr;
        int bestEdges = -1;
        for (VisioNodeItem* n : m_scene->allNodes()) {
            if (n->isContainer())
                continue;
            const int c = m_scene->edgesAttachedTo(n->id()).size();
            if (c > bestEdges) {
                bestEdges = c;
                best = n;
            }
        }
        QVERIFY(best);
        m_view->resetTransform();
        m_view->centerOn(best);
        const QPointF start = best->pos();
        QElapsedTimer t;
        t.start();
        constexpr int kSteps = 30;
        for (int i = 1; i <= kSteps; ++i)
            best->setPos(start + QPointF(i * 4, i * 2));
        report("drag step, node", ms(t.nsecsElapsed()) / kSteps,
               QStringLiteral("(%1 connections)").arg(bestEdges));
        t.restart();
        m_scene->rerouteDirty();
        report("after drag: reroute nearby connectors", ms(t.nsecsElapsed()));
        best->setPos(start);
        m_scene->rerouteDirty();
    }

    void dragContainer()
    {
        VisioNodeItem* site = nullptr;
        for (VisioNodeItem* n : m_scene->allNodes())
            if (n->isContainer()) {
                site = n;
                break;
            }
        QVERIFY(site);
        m_view->resetTransform();
        m_view->centerOn(site);
        const QPointF start = site->pos();
        QElapsedTimer t;
        t.start();
        constexpr int kSteps = 10;
        for (int i = 1; i <= kSteps; ++i)
            site->setPos(start + QPointF(i * 4, i * 2));
        report("drag step, site container", ms(t.nsecsElapsed()) / kSteps,
               QStringLiteral("(%1 objects inside)").arg(m_scene->descendantIds(site->id()).size()));
        t.restart();
        m_scene->rerouteDirty();
        report("after container drag: reroute nearby", ms(t.nsecsElapsed()));
        site->setPos(start);
        m_scene->rerouteDirty();
    }

    void remoteUpdate()
    {
        // Another user moves one node: apply it + the full reroute that follows.
        VisioNodeItem* n = m_scene->allNodes().constFirst();
        QJsonObject props{{QStringLiteral("x"), n->pos().x() + 20}, {QStringLiteral("y"), n->pos().y()}};
        QElapsedTimer t;
        t.start();
        m_scene->onObjectUpdated(n->id(), props, n->version() + 1, QStringLiteral("someone_else"));
        const double apply = ms(t.nsecsElapsed());
        t.restart();
        m_scene->rerouteDirty(); // what the 60 ms debounce timer then runs
        report("remote update: apply", apply);
        report("remote update: debounced reroute pass", ms(t.nsecsElapsed()));
    }

    void mainWindowStartup()
    {
        // The whole client, as a user starts it: connect -> the window responds again.
        // Freezes = the event loop did not run for > 100 ms (a heartbeat every 10 ms).
        const QUrl server(qEnvironmentVariable("VISIO_PERF_URL"));
        const QString user = QStringLiteral("perf_qt_window");
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("perf-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QElapsedTimer t;
        qint64 last = 0, loaded = 0, ready = 0;
        QVector<QPair<qint64, qint64>> freezes; // (at, length) ms
        QTimer beat;
        beat.setInterval(10);
        connect(&beat, &QTimer::timeout, this, [&] {
            const qint64 now = t.elapsed();
            if (now - last > 100)
                freezes.append({last, now - last});
            last = now;
        });
        t.start();
        beat.start();
        w.connectTo(server, user, login.token);
        QTRY_VERIFY_WITH_TIMEOUT((loaded = w.scene()->allNodes().size() >= 3000 ? t.elapsed() : 0) > 0, 300000);
        // Ready: the event loop runs (a recent beat) and has not frozen for 1.5 s.
        const auto freezeEnd = [&] { return freezes.isEmpty() ? qint64(0) : freezes.last().first + freezes.last().second; };
        QTRY_VERIFY_WITH_TIMEOUT(t.elapsed() - last < 50 && t.elapsed() - freezeEnd() > 1500, 300000);
        ready = std::max(loaded, freezeEnd());
        for (const auto& f : freezes)
            qInfo().noquote() << QStringLiteral("[perf] window freeze at %1 ms: %2 ms").arg(f.first).arg(f.second);
        report("window: connect -> shapes loaded", loaded);
        report("window: connect -> responsive", ready);
    }

    void cleanupTestCase()
    {
        if (m_sync)
            m_sync->close();
    }
};

QTEST_MAIN(TstPerf)
#include "tst_perf.moc"
