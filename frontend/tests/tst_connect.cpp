// Connecting shapes that are far apart or tiny at the current zoom:
// the "Connect to..." dialog, dropping a connector on a shape's body, and port
// grab areas that stay usable on screen.
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "ui/ConnectDialog.h"

#include <QGraphicsView>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalSpy>
#include <QtTest>

using namespace visio;

namespace {
ObjectRecord node(const QString& id, const QString& label, qreal x, qreal y, const QJsonObject& data = {},
                  const QString& parent = QString(), const QString& type = kTypeNode, qreal w = 120, qreal h = 60)
{
    ObjectRecord r;
    r.id = id;
    r.objectType = type;
    r.parentId = parent;
    r.properties = QJsonObject{{"x", x},         {"y", y},
                               {"width", w},     {"height", h},
                               {"label", label}, {"shape", type == kTypeContainer ? "container" : "switch"},
                               {"data", data}};
    return r;
}
} // namespace

class TstConnect : public QObject {
    Q_OBJECT
private slots:
    void dialogFiltersAndPicks()
    {
        VisioScene scene(nullptr);
        scene.ensureObject(node("a", "SW-1", 0, 0, {{"vendor", "Cisco"}}));
        scene.ensureObject(node("b", "SW-10", 300, 0, {{"vendor", "Arista"}}));
        scene.ensureObject(node("c", "SW-2", 600, 0, {{"vendor", "Cisco"}, {"ip_address", "10.0.0.7"}}));
        ConnectDialog dlg(&scene, "a");
        auto* filter = dlg.findChild<QLineEdit*>();
        auto* list = dlg.findChild<QListWidget*>();
        QVERIFY(filter && list);
        QCOMPARE(list->count(), 2); // everything but the source
        QVERIFY(list->item(0)->text().startsWith("SW-2")); // natural order: SW-2 before SW-10
        filter->setText("10.0.0.7"); // a Shape Data value
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QString("c"));
        filter->setText("sw");
        QCOMPARE(list->count(), 2);
        QTest::keyClick(filter, Qt::Key_Down); // arrows in the search box move the list
        QCOMPARE(list->currentRow(), 1);
        QTest::keyClick(filter, Qt::Key_Return);
        QCOMPARE(dlg.result(), int(QDialog::Accepted));
        QCOMPARE(dlg.targetId(), QString("b"));
    }

    void dropOnTinyShapeSnaps()
    {
        VisioScene scene(nullptr);
        scene.ensureObject(node("a", "A", 0, 0));
        scene.ensureObject(node("b", "B", 5000, 0));
        scene.ensureObject(node("box", "Site", 5000, 600, {}, QString(), kTypeContainer, 600, 400));
        scene.ensureObject(node("d", "D", 200, 150, {}, "box"));
        QGraphicsView view(&scene);
        view.resize(800, 600);
        view.scale(0.1, 0.1); // B is 12 x 6 px on screen
        view.show();
        QSignalSpy requested(&scene, &VisioScene::connectionRequested);

        // Released anywhere over B's body (not near a port): connects to its nearest port.
        scene.beginConnection(scene.node("a"), core::PortSide::East);
        scene.finishConnection(QPointF(5000 + 100, 0 + 30)); // right part of B -> EAST
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.at(0).at(2).toString(), QString("b"));
        QCOMPARE(requested.at(0).at(3).toString(), QString("EAST"));

        // A device inside a container wins over the container.
        scene.beginConnection(scene.node("a"), core::PortSide::East);
        scene.finishConnection(scene.node("d")->bodySceneRect().center() + QPointF(0, -20));
        QCOMPARE(requested.count(), 2);
        QCOMPARE(requested.at(1).at(2).toString(), QString("d"));
        QCOMPARE(requested.at(1).at(3).toString(), QString("NORTH"));

        // Empty page far from everything: nothing.
        scene.beginConnection(scene.node("a"), core::PortSide::East);
        scene.finishConnection(QPointF(2500, 3000));
        QCOMPARE(requested.count(), 2);
    }

    void portGrabAreaStaysUsableOnScreen()
    {
        VisioScene scene(nullptr);
        scene.ensureObject(node("a", "A", 0, 0)); // 120 x 60
        const VisioNodeItem* a = scene.node("a");
        QCOMPARE(scene.portHitRadius(a), VisioNodeItem::kPortHitRadius); // no view: scene units
        QGraphicsView view(&scene);
        view.scale(0.25, 0.25);
        QCOMPARE(scene.portHitRadius(a), 18.0); // 9 px / 0.25 = 36, capped at 30% of 60
        view.resetTransform();
        view.scale(4, 4);
        QCOMPARE(scene.portHitRadius(a), VisioNodeItem::kPortHitRadius); // never smaller than before
        view.resetTransform();
        view.scale(0.75, 0.75);
        QCOMPARE(scene.portHitRadius(a), 12.0); // 9 px on screen
    }
};

QTEST_MAIN(TstConnect)
#include "tst_connect.moc"
