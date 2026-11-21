// Direct-manipulation editing, offline: resize handles, Ctrl+drag copy, the in-place
// text editor, typing to edit, connector end / segment handles, and the
// re-connect command. (Saving through the server: tst_undo_e2e.)
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "net/SyncClient.h"
#include "ui/CanvasView.h"
#include "ui/InlineTextEditor.h"
#include "undo/GraphCommands.h"

#include <QJsonArray>
#include <QShortcut>
#include <QSignalSpy>
#include <QtTest>

using namespace visio;

namespace {

const QString kA = "00000000-0000-0000-0000-00000000000a";
const QString kB = "00000000-0000-0000-0000-00000000000b";
const QString kC = "00000000-0000-0000-0000-00000000000c";
const QString kE = "00000000-0000-0000-0000-0000000000e1";

QJsonObject obj(const QString& id, const QString& type, QJsonObject props)
{
    return {{"id", id}, {"object_type", type}, {"parent_id", QJsonValue()}, {"version", 1},
            {"locked_by", QJsonValue()}, {"properties", props}};
}

QJsonObject node(int x, int y)
{
    return {{"x", x}, {"y", y}, {"width", 120}, {"height", 60}, {"label", "n"}, {"shape", "router"}};
}

// A (0,0) -> B (400,300) with an elbowed route; C (0,400) unconnected.
void load(VisioScene& scene)
{
    scene.loadSnapshot(
        QJsonArray{obj(kA, "NODE", node(0, 0)), obj(kB, "NODE", node(400, 300)), obj(kC, "NODE", node(0, 400)),
                   obj(kE, "EDGE", {{"waypoints", QJsonArray()}, {"data", QJsonObject{{"vlan", "10"}}}})},
        QJsonArray{QJsonObject{{"edge_id", kE}, {"source_node_id", kA}, {"target_node_id", kB},
                               {"source_port", "EAST"}, {"target_port", "WEST"}}});
}

struct Rig {
    SyncClient sync;
    VisioScene scene{&sync};
    CanvasView view{&scene};
    Rig()
    {
        load(scene);
        view.resize(1000, 800);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.setZoom(1.0);
        view.centerOn(300, 250);
    }
    void send(QEvent::Type type, const QPointF& scenePos, Qt::MouseButtons buttons,
              Qt::KeyboardModifiers mods = Qt::NoModifier, Qt::MouseButton button = Qt::LeftButton)
    {
        const QPoint p = view.mapFromScene(scenePos);
        QMouseEvent ev(type, QPointF(p), QPointF(view.viewport()->mapToGlobal(p)), button, buttons, mods);
        QApplication::sendEvent(view.viewport(), &ev);
    }
    void selectOnly(QGraphicsItem* item)
    {
        scene.clearSelection();
        item->setSelected(true);
        QTest::qWait(20); // single-selection pass
    }
};

} // namespace

class TstEditing : public QObject {
    Q_OBJECT
private slots:
    void resizeHandlesOnlyOnASingleShape()
    {
        Rig rig;
        VisioNodeItem* a = rig.scene.node(kA);
        QCOMPARE(a->handleAt(QPointF(120, 60)), -1); // not selected
        rig.selectOnly(a);
        QCOMPARE(rig.scene.singleSelection(), kA);
        QCOMPARE(a->handleAt(QPointF(0, 0)), 0);
        QCOMPARE(a->handleAt(QPointF(120, 0)), 1);
        QCOMPARE(a->handleAt(QPointF(120, 60)), 2);
        QCOMPARE(a->handleAt(QPointF(0, 60)), 3);
        QCOMPARE(a->handleAt(QPointF(60, 30)), -1); // the middle drags
        rig.scene.node(kC)->setSelected(true);
        QTest::qWait(20);
        QVERIFY(rig.scene.singleSelection().isEmpty()); // two selected: no handles
        QCOMPARE(a->handleAt(QPointF(120, 60)), -1);
    }

    void ctrlDragRequestsACopy()
    {
        Rig rig;
        rig.selectOnly(rig.scene.node(kA));
        QSignalSpy copy(&rig.scene, &VisioScene::copyDragRequested);
        // Ctrl+drag C (not selected): the selection (A) and C are copied, moved by the drag.
        rig.send(QEvent::MouseButtonPress, QPointF(60, 430), Qt::LeftButton, Qt::ControlModifier);
        rig.send(QEvent::MouseMove, QPointF(160, 480), Qt::LeftButton, Qt::ControlModifier);
        rig.send(QEvent::MouseMove, QPointF(260, 530), Qt::LeftButton, Qt::ControlModifier);
        rig.send(QEvent::MouseButtonRelease, QPointF(260, 530), Qt::NoButton, Qt::ControlModifier);
        QCOMPARE(copy.count(), 1);
        const QStringList ids = copy.first().at(0).toStringList();
        QCOMPARE(QSet<QString>(ids.cbegin(), ids.cend()), (QSet<QString>{kA, kC}));
        QCOMPARE(copy.first().at(1).toPointF(), QPointF(200, 100));
        QCOMPARE(rig.scene.node(kC)->pos(), QPointF(0, 400)); // the originals stay put
        // A plain Ctrl+click (no move) still toggles the selection, no copy.
        rig.send(QEvent::MouseButtonPress, QPointF(60, 430), Qt::LeftButton, Qt::ControlModifier);
        rig.send(QEvent::MouseButtonRelease, QPointF(60, 430), Qt::NoButton, Qt::ControlModifier);
        QCOMPARE(copy.count(), 1);
    }

    void inlineEditorKeys()
    {
        QGraphicsScene scene;
        auto* editor = new InlineTextEditor("Core", QRectF(0, 0, 120, 60), QFont(), true);
        scene.addItem(editor);
        QGraphicsView view(&scene);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.setFocus();
        editor->setFocus();
        QSignalSpy ok(editor, &InlineTextEditor::committed);
        QSignalSpy cancel(editor, &InlineTextEditor::cancelled);
        // Everything selected: typing replaces it; Shift+Enter is a line break.
        QTest::keyClicks(view.viewport(), "SW");
        QTest::keyClick(view.viewport(), Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClicks(view.viewport(), "1");
        QCOMPARE(editor->toPlainText(), QString("SW\n1"));
        // Editing keys reach the text: the drawing's shortcuts must not take them.
        QShortcut copyShapes(QKeySequence::Copy, &view);
        QShortcut nudge(QKeySequence(Qt::Key_Left), &view);
        QSignalSpy copied(&copyShapes, &QShortcut::activated);
        QSignalSpy nudged(&nudge, &QShortcut::activated);
        QTest::keyClick(view.viewport(), Qt::Key_Left);
        QTest::keyClick(view.viewport(), Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(copied.count(), 0);
        QCOMPARE(nudged.count(), 0);
        QTest::keyClick(view.viewport(), Qt::Key_Return);
        QCOMPARE(ok.count(), 1);
        QCOMPARE(ok.first().first().toString(), QString("SW\n1"));
        QVERIFY(editor->finished());
        // A second editor: Esc cancels (once, even if the focus then goes away).
        auto* other = new InlineTextEditor("x", QRectF(0, 100, 120, 60), QFont(), false);
        scene.addItem(other);
        other->setFocus();
        QSignalSpy otherCancel(other, &InlineTextEditor::cancelled);
        QSignalSpy otherOk(other, &InlineTextEditor::committed);
        QTest::keyClick(view.viewport(), Qt::Key_Escape);
        other->clearFocus();
        QCOMPARE(otherCancel.count(), 1);
        QCOMPARE(otherOk.count(), 0);
        QCOMPARE(cancel.count(), 0);
    }

    void typingOnTheDrawingStartsEditing()
    {
        Rig rig;
        QSignalSpy typed(&rig.view, &CanvasView::textTyped);
        rig.view.setFocus();
        QTest::keyClick(rig.view.viewport(), Qt::Key_R);
        QCOMPARE(typed.count(), 1);
        QCOMPARE(typed.first().first().toString(), QString("r"));
        QTest::keyClick(rig.view.viewport(), Qt::Key_C, Qt::ControlModifier); // shortcuts are not typing
        QCOMPARE(typed.count(), 1);
    }

    void connectorHandles()
    {
        Rig rig;
        VisioEdgeItem* e = rig.scene.edge(kE);
        const QPolygonF route = e->route();
        QVERIFY2(route.size() >= 4, "an elbowed route (needs inner segments)");
        QCOMPARE(e->handleAt(route.first()), VisioEdgeItem::Handle::None); // not selected
        rig.selectOnly(e);
        QCOMPARE(rig.scene.singleSelection(), kE);
        QCOMPARE(e->handleAt(route.first()), VisioEdgeItem::Handle::Source);
        QCOMPARE(e->handleAt(route.last()), VisioEdgeItem::Handle::Target);
        int seg = -1;
        QCOMPARE(e->handleAt(e->segmentHandle(1), &seg), VisioEdgeItem::Handle::Segment);
        QCOMPARE(seg, 1);
        // The first and last segments (at the ports) have no handle.
        QCOMPARE(e->handleAt(e->segmentHandle(0)), VisioEdgeItem::Handle::None);
    }

    void dragAConnectorEndToAnotherShape()
    {
        Rig rig;
        VisioEdgeItem* e = rig.scene.edge(kE);
        rig.selectOnly(e);
        QSignalSpy reattach(&rig.scene, &VisioScene::reattachRequested);
        QSignalSpy created(&rig.scene, &VisioScene::connectionRequested);
        const QPointF end = e->route().last();
        const QPointF cNorth = rig.scene.node(kC)->portScenePos(core::PortSide::North);
        rig.send(QEvent::MouseButtonPress, end, Qt::LeftButton);
        QVERIFY(rig.scene.isConnecting());
        rig.send(QEvent::MouseMove, (end + cNorth) / 2, Qt::LeftButton);
        rig.send(QEvent::MouseMove, cNorth + QPointF(2, 2), Qt::LeftButton);
        rig.send(QEvent::MouseButtonRelease, cNorth + QPointF(2, 2), Qt::NoButton);
        QCOMPARE(reattach.count(), 1);
        QCOMPARE(created.count(), 0); // not a new connector
        QCOMPARE(reattach.first().at(0).toString(), kE);
        QCOMPARE(reattach.first().at(1).toBool(), false); // the target end moved
        QCOMPARE(reattach.first().at(2).toString(), kC);
        QCOMPARE(reattach.first().at(3).toString(), QString("NORTH"));
        // Dropped on empty canvas: nothing happens.
        rig.send(QEvent::MouseButtonPress, e->route().first(), Qt::LeftButton);
        rig.send(QEvent::MouseMove, QPointF(700, 100), Qt::LeftButton);
        rig.send(QEvent::MouseButtonRelease, QPointF(700, 100), Qt::NoButton);
        QCOMPARE(reattach.count(), 1);
        QVERIFY(!rig.scene.isConnecting());
    }

    void dragAConnectorSegment()
    {
        Rig rig;
        VisioEdgeItem* e = rig.scene.edge(kE);
        rig.selectOnly(e);
        QSignalSpy waypoints(&rig.scene, &VisioScene::waypointsRequested);
        const QPolygonF before = e->route();
        const QPointF handle = e->segmentHandle(1);
        const bool horizontal = std::abs(before[1].y() - before[2].y()) < std::abs(before[1].x() - before[2].x());
        const QPointF drag = horizontal ? QPointF(0, 60) : QPointF(60, 0);
        rig.send(QEvent::MouseButtonPress, handle, Qt::LeftButton);
        rig.send(QEvent::MouseMove, handle + drag / 2, Qt::LeftButton);
        rig.send(QEvent::MouseMove, handle + drag, Qt::LeftButton);
        rig.send(QEvent::MouseButtonRelease, handle + drag, Qt::NoButton);
        QCOMPARE(waypoints.count(), 1);
        const QJsonArray wp = waypoints.first().at(1).toJsonArray();
        QCOMPARE(wp.size(), before.size() - 2); // interior points
        const QJsonObject moved = wp.at(0).toObject(); // route[1], now shifted
        QCOMPARE(QPointF(moved.value("x").toDouble(), moved.value("y").toDouble()), before[1] + drag);
        QCOMPARE(e->route().first(), before.first()); // still attached to the ports
        QCOMPARE(e->route().last(), before.last());
    }

    void reconnectCommandPlan()
    {
        Rig rig;
        auto old = rig.scene.snapshotObject(kE);
        QVERIFY(old.has_value());
        ObjectRecord next = *old;
        next.id = "00000000-0000-0000-0000-0000000000e2";
        next.endpoints.targetNodeId = kC;
        ReplaceObjectsCommand cmd(&rig.scene, {*old}, {next}, "Reconnect");
        const NetPlan doPlan = cmd.plan(NetDirection::Do);
        QVERIFY(doPlan.blockedReason.isEmpty());
        QCOMPARE(doPlan.lockIds, QStringList{kE});                 // the old connector (it is deleted)
        QCOMPARE(doPlan.creates.size(), 1);
        QCOMPARE(doPlan.creates.first().endpoints.targetNodeId, kC);
        QCOMPARE(doPlan.creates.first().properties.value("data").toObject().value("vlan").toString(), QString("10"));
        QCOMPARE(doPlan.deletes, QStringList{kE});
        cmd.redo(); // as after the server confirmed
        QVERIFY(!rig.scene.edge(kE) && rig.scene.edge(next.id));
        const NetPlan undoPlan = cmd.plan(NetDirection::Undo);
        QCOMPARE(undoPlan.creates.first().id, kE); // the original comes back, same id
        QCOMPARE(undoPlan.deletes, QStringList{next.id});
    }
};

QTEST_MAIN(TstEditing)
#include "tst_editing.moc"
