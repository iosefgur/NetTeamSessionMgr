// Regression test: constructing and destroying the main window with a populated,
// selected graph must not crash (exit crash: children torn down in the wrong order).
#include "canvas/VisioScene.h"
#include "ui/MainWindow.h"

#include <QGraphicsItem>
#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

using namespace visio;

namespace {
QJsonObject obj(const QString& id, const QString& type, const QJsonObject& props, const QString& parent = {})
{
    return QJsonObject{{"id", id},          {"object_type", type},     {"parent_id", parent.isEmpty() ? QJsonValue() : QJsonValue(parent)},
                       {"properties", props}, {"version", 1},          {"locked_by", QJsonValue()}};
}
QJsonObject nodeProps(int x, int y) { return {{"x", x}, {"y", y}, {"width", 140}, {"height", 80}, {"label", "N"}, {"shape", "router"}}; }

void populate(VisioScene* scene)
{
    const QString c = "00000000-0000-0000-0000-00000000000c";
    const QString a = "11111111-1111-1111-1111-111111111111";
    const QString b = "22222222-2222-2222-2222-222222222222";
    const QString e = "33333333-3333-3333-3333-333333333333";
    QJsonArray objects{obj(c, "CONTAINER", {{"x", 600}, {"y", 0}, {"width", 300}, {"height", 200}, {"label", "C"}}),
                       obj(a, "NODE", nodeProps(100, 100)), obj(b, "NODE", nodeProps(20, 40), c),
                       obj(e, "EDGE", {{"waypoints", QJsonArray()}, {"style", "orthogonal"}})};
    QJsonArray edges{QJsonObject{{"edge_id", e}, {"source_node_id", a}, {"target_node_id", b},
                                 {"source_port", "EAST"}, {"target_port", "WEST"}}};
    scene->loadSnapshot(objects, edges);
    for (QGraphicsItem* it : scene->items())
        if (it->flags() & QGraphicsItem::ItemIsSelectable)
            it->setSelected(true);
}
} // namespace

class TstLifecycle : public QObject {
    Q_OBJECT
private slots:
    void destroyEmptyWindow()
    {
        auto* w = new MainWindow;
        w->show();
        QCoreApplication::processEvents();
        delete w;
    }

    void destroyPopulatedSelectedWindow()
    {
        auto* w = new MainWindow;
        w->show();
        populate(w->scene());
        QVERIFY(!w->scene()->selectedItems().isEmpty());
        QCoreApplication::processEvents();
        delete w;
    }

    void closeConnectingWindow()
    {
        // Mirrors main(): connect (server likely absent -> reconnect timer running), then close.
        auto* w = new MainWindow;
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->show();
        w->connectTo(QUrl("ws://127.0.0.1:1"), "User_T", "test-token");
        populate(w->scene());
        QTest::qWait(300);
        QPointer<MainWindow> guard(w);
        w->close();
        QTRY_VERIFY(guard.isNull());
    }
};

QTEST_MAIN(TstLifecycle)
#include "tst_lifecycle.moc"
