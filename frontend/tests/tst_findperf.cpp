// Find pane on a large diagram (3000 devices, 3000 connections, built in-process):
// typing a query must stay responsive even when it matches thousands of objects.
#include "canvas/VisioScene.h"
#include "ui/FindPane.h"
#include "ui/MainWindow.h"

#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QLineEdit>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

using namespace visio;

namespace {

QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

void populate(VisioScene* scene, int nodes)
{
    QJsonArray objects, edges;
    QStringList ids;
    for (int i = 0; i < nodes; ++i) {
        const QString id = uid();
        ids.append(id);
        objects.append(QJsonObject{
            {"id", id},
            {"object_type", "NODE"},
            {"parent_id", QJsonValue()},
            {"version", 1},
            {"locked_by", QJsonValue()},
            {"properties",
             QJsonObject{{"x", (i % 60) * 160},
                         {"y", (i / 60) * 100},
                         {"width", 120},
                         {"height", 60},
                         {"label", QString("S%1-SW-%2").arg(i / 150 + 1, 2, 10, QChar('0')).arg(i)},
                         {"shape", "switch"},
                         {"data", QJsonObject{{"vendor", i % 2 ? "Cisco" : "Arista"},
                                              {"type", "Access switch"},
                                              {"port_count", 48},
                                              {"ip_address", QString("10.0.%1.%2").arg(i / 250).arg(i % 250)}}}}}});
    }
    for (int i = 1; i < nodes; ++i) {
        const QString id = uid();
        objects.append(QJsonObject{{"id", id},
                                   {"object_type", "EDGE"},
                                   {"parent_id", QJsonValue()},
                                   {"version", 1},
                                   {"locked_by", QJsonValue()},
                                   {"properties", QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}}}});
        edges.append(QJsonObject{{"edge_id", id},
                                 {"source_node_id", ids[(i - 1) / 2]},
                                 {"target_node_id", ids[i]},
                                 {"source_port", "SOUTH"},
                                 {"target_port", "NORTH"}});
    }
    scene->loadSnapshot(objects, edges);
}

} // namespace

class TstFindPerf : public QObject {
    Q_OBJECT
private slots:
    void typingAQueryStaysResponsive_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<int>("minHits");
        QTest::newRow("one letter (matches everything)") << "s" << 3000;
        QTest::newRow("vendor (half)") << "Cisco" << 1500;
        QTest::newRow("one site") << "S07-" << 150;
        QTest::newRow("one device") << "SW-2999" << 1;
    }

    void typingAQueryStaysResponsive()
    {
        QFETCH(QString, query);
        QFETCH(int, minHits);
        MainWindow w;
        w.resize(1280, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        populate(w.scene(), 3000);
        auto* pane = w.findChild<FindPane*>();
        QVERIFY(pane);
        auto* dock = qobject_cast<QDockWidget*>(pane->parentWidget());
        if (dock)
            dock->show();
        auto* edit = pane->findChild<QLineEdit*>();
        auto* results = pane->findChild<QTreeWidget*>();
        QVERIFY(edit && results);

        QElapsedTimer t;
        t.start();
        edit->setText(query);
        QMetaObject::invokeMethod(edit, "returnPressed"); // run now (no debounce)
        QCoreApplication::processEvents();                 // coalesced ribbon update + paint
        QCoreApplication::processEvents();
        const qint64 ms = t.elapsed();
        const int hits = int(pane->hitIds().size());
        qInfo("query \"%s\": %d hits (%d listed), %lld ms (search + list + select + paint)", qPrintable(query),
              hits, results->topLevelItemCount(), ms);
        QVERIFY(hits >= minHits);
        QVERIFY(results->topLevelItemCount() <= 1000); // long result lists are capped
        QVERIFY2(ms < 1500, qPrintable(QString("search took %1 ms").arg(ms)));

        // Typing (debounced search) selects every hit, also beyond the listed ones.
        edit->clear();
        QTest::qWait(300);
        t.restart();
        edit->setText(query);
        QTRY_COMPARE_WITH_TIMEOUT(int(w.scene()->selectedItems().size()), hits, 5000);
        qInfo("typed search incl. 200 ms debounce + selecting %d objects: %lld ms", hits, t.elapsed());
    }
};

QTEST_MAIN(TstFindPerf)
#include "tst_findperf.moc"
