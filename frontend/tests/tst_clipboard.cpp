// Clipboard model (capture / instantiate), groups (members, selection rules) and
// the multi-shape drag set - all offline on a loaded scene.
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/Clipboard.h"
#include "net/SyncClient.h"

#include <QJsonArray>
#include <QSet>
#include <QtTest>

using namespace visio;

namespace {

const QString kBox = "00000000-0000-0000-0000-0000000000b0";
const QString kA = "00000000-0000-0000-0000-00000000000a";  // inside the box
const QString kB = "00000000-0000-0000-0000-00000000000b";  // top level, group G
const QString kC = "00000000-0000-0000-0000-00000000000c";  // top level, group G (inner H)
const QString kD = "00000000-0000-0000-0000-00000000000d";  // top level, alone
const QString kAB = "00000000-0000-0000-0000-0000000000e1"; // A - B
const QString kBC = "00000000-0000-0000-0000-0000000000e2"; // B - C (group G)
const QString kCD = "00000000-0000-0000-0000-0000000000e3"; // C - D

QJsonObject obj(const QString& id, const QString& type, const QString& parent, const QJsonObject& props)
{
    return {{"id", id}, {"object_type", type}, {"parent_id", parent.isEmpty() ? QJsonValue() : QJsonValue(parent)},
            {"version", 1}, {"locked_by", QJsonValue()}, {"properties", props}};
}

QJsonObject node(int x, int y, const QString& label, const QJsonArray& groups = {})
{
    QJsonObject p{{"x", x}, {"y", y}, {"width", 100}, {"height", 60}, {"label", label}, {"shape", "router"}};
    if (!groups.isEmpty())
        p.insert("groups", groups);
    return p;
}

QJsonObject edge(const QString& id, const QString& s, const QString& t)
{
    return {{"edge_id", id}, {"source_node_id", s}, {"target_node_id", t}, {"source_port", "EAST"}, {"target_port", "WEST"}};
}

void load(VisioScene& scene)
{
    QJsonArray objects{
        obj(kBox, "CONTAINER", {}, {{"x", 0}, {"y", 0}, {"width", 300}, {"height", 200}, {"label", "Site"}, {"shape", "container"}}),
        obj(kA, "NODE", kBox, node(40, 60, "A")),
        obj(kB, "NODE", {}, node(400, 0, "B", {"G"})),
        obj(kC, "NODE", {}, node(600, 0, "C", {"G", "H"})),
        obj(kD, "NODE", {}, node(800, 200, "D")),
        obj(kAB, "EDGE", {}, {{"waypoints", QJsonArray{QJsonObject{{"x", 350}, {"y", 30}}}}, {"style", "orthogonal"}}),
        obj(kBC, "EDGE", {}, {{"waypoints", QJsonArray()}, {"style", "orthogonal"}, {"groups", QJsonArray{"G"}}}),
        obj(kCD, "EDGE", {}, {{"waypoints", QJsonArray()}, {"style", "orthogonal"}}),
    };
    scene.loadSnapshot(objects, QJsonArray{edge(kAB, kA, kB), edge(kBC, kB, kC), edge(kCD, kC, kD)});
}

QSet<QString> idsOf(const QJsonObject& clipData)
{
    QSet<QString> out;
    for (const QJsonValue& v : clipData.value("objects").toArray())
        out.insert(v.toObject().value("id").toString());
    return out;
}

QSet<QString> selected(const VisioScene& scene)
{
    QSet<QString> out;
    for (const VisioNodeItem* n : scene.selectedNodes())
        out.insert(n->id());
    for (const VisioEdgeItem* e : scene.selectedEdges())
        out.insert(e->id());
    return out;
}

} // namespace

class TstClipboard : public QObject {
    Q_OBJECT
private slots:
    void captureBringsContentsAndInnerConnectors()
    {
        SyncClient sync;
        VisioScene scene(&sync);
        load(scene);
        // The box (with A inside) and B: A-B comes along, B-C does not (C not copied).
        const QJsonObject c = clip::capture(&scene, {kBox, kB});
        QVERIFY(clip::isClip(c));
        QCOMPARE(idsOf(c), (QSet<QString>{kBox, kA, kB, kAB}));
        QCOMPARE(clip::objectCount(c), 4);
        const QRectF b = clip::bounds(c);
        QCOMPARE(b.left(), 0.0);
        QCOMPARE(b.right(), 500.0); // B: 400 + 100

        // A child copied without its container becomes top level at its scene position.
        const QJsonObject child = clip::capture(&scene, {kA});
        const QJsonObject a = child.value("objects").toArray().first().toObject();
        QVERIFY(a.value("parent_id").isNull());
        const QPointF scenePos = scene.node(kA)->scenePos();
        QCOMPARE(a.value("properties").toObject().value("x").toDouble(), scenePos.x());
        QCOMPARE(a.value("properties").toObject().value("y").toDouble(), scenePos.y());

        // A connector alone cannot be copied; nothing at all -> empty clip.
        QVERIFY(!clip::isClip(clip::capture(&scene, {kCD})));
        QVERIFY(!clip::isClip(clip::capture(&scene, {})));
    }

    void instantiateMakesFreshLinkedCopies()
    {
        SyncClient sync;
        VisioScene scene(&sync);
        load(scene);
        const QJsonObject c = clip::capture(&scene, {kBox, kB, kC});
        const QVector<ObjectRecord> recs = clip::instantiate(c, QPointF(1000, 500));
        QCOMPARE(recs.size(), 6); // box, A, B, C, A-B, B-C
        QHash<QString, const ObjectRecord*> byLabel;
        QSet<QString> newIds;
        for (const ObjectRecord& r : recs) {
            QVERIFY(!scene.containsObject(r.id)); // fresh ids
            newIds.insert(r.id);
            if (!r.isEdge())
                byLabel.insert(r.properties.value("label").toString(), &r);
        }
        QCOMPARE(newIds.size(), 6);
        // Parents before children, nodes before connectors.
        int siteAt = -1, aAt = -1, firstEdge = -1, lastNode = -1;
        for (int i = 0; i < recs.size(); ++i) {
            const QString label = recs[i].properties.value("label").toString();
            siteAt = label == "Site" ? i : siteAt;
            aAt = label == "A" ? i : aAt;
            if (recs[i].isEdge() && firstEdge < 0)
                firstEdge = i;
            if (!recs[i].isEdge())
                lastNode = i;
        }
        QVERIFY(siteAt < aAt);         // the parent is created before its child
        QVERIFY(lastNode < firstEdge); // connectors after all shapes
        // Top level moves by the offset; the box's child keeps its relative position.
        QCOMPARE(byLabel["Site"]->properties.value("x").toDouble(), 1000.0);
        QCOMPARE(byLabel["B"]->properties.value("x").toDouble(), 1400.0);
        QCOMPARE(byLabel["A"]->parentId, byLabel["Site"]->id);
        QCOMPARE(byLabel["A"]->properties.value("x").toDouble(), 40.0);
        // Connectors join the copies; waypoints move along.
        for (const ObjectRecord& r : recs) {
            if (!r.isEdge())
                continue;
            QVERIFY(newIds.contains(r.endpoints.sourceNodeId));
            QVERIFY(newIds.contains(r.endpoints.targetNodeId));
            if (r.endpoints.sourceNodeId == byLabel["A"]->id) {
                const QJsonObject wp = r.properties.value("waypoints").toArray().first().toObject();
                QCOMPARE(wp.value("x").toDouble(), 1350.0);
                QCOMPARE(wp.value("y").toDouble(), 530.0);
            }
        }
        // Groups: same structure, new ids (the copy is a group of its own).
        const QStringList gb = clip::groupsOf(byLabel["B"]->properties);
        const QStringList gc = clip::groupsOf(byLabel["C"]->properties);
        QCOMPARE(gb.size(), 1);
        QCOMPARE(gc.size(), 2);
        QCOMPARE(gb.first(), gc.first());
        QVERIFY(gb.first() != "G" && gc.last() != "H");
        // Pasting twice gives different ids again.
        QVERIFY(clip::instantiate(c, {}).first().id != recs.first().id);
    }

    void groupMembership()
    {
        SyncClient sync;
        VisioScene scene(&sync);
        load(scene);
        const auto members = clip::groupMembers(&scene);
        QCOMPARE(members.size(), 1); // only outermost groups: G
        QCOMPARE(QSet<QString>(members["G"].cbegin(), members["G"].cend()), (QSet<QString>{kB, kC, kBC}));
        QCOMPARE(clip::outermostGroup(scene.currentProperties(kC)), QString("G"));
        const QStringList with = clip::withGroupMembers(&scene, {kB, kD});
        QCOMPARE(QSet<QString>(with.cbegin(), with.cend()), (QSet<QString>{kB, kC, kBC, kD}));
    }

    void selectingAMemberSelectsTheGroup()
    {
        SyncClient sync;
        VisioScene scene(&sync);
        load(scene);
        scene.node(kB)->setSelected(true);
        QTRY_COMPARE(selected(scene), (QSet<QString>{kB, kC, kBC}));
        QVERIFY(scene.selectedGroups().contains("G"));
        QVERIFY(scene.groupFrame("G").contains(scene.node(kC)->bodySceneRect()));

        // A plain click on a member: Qt keeps only that item; the group stays selected.
        scene.clearSelection();
        scene.node(kB)->setSelected(true);
        QTRY_COMPARE(selected(scene).size(), 3);
        scene.node(kB)->setSelected(false); // what Qt does for "click C" (others cleared)
        scene.edge(kBC)->setSelected(false);
        QTRY_COMPARE(selected(scene), (QSet<QString>{kB, kC, kBC}));

        // Ctrl+click on one member of the selected group deselects the group.
        scene.node(kC)->setSelected(false);
        QTRY_VERIFY(selected(scene).isEmpty());
        QTRY_VERIFY(scene.selectedGroups().isEmpty());

        // An ungrouped shape is unaffected.
        scene.node(kD)->setSelected(true);
        QTest::qWait(20);
        QCOMPARE(selected(scene), (QSet<QString>{kD}));
    }

    void dragFollowersOfSelectionAndGroups()
    {
        SyncClient sync;
        VisioScene scene(&sync);
        load(scene);
        auto set = [](const QStringList& l) { return QSet<QString>(l.cbegin(), l.cend()); };
        // Dragging an unselected group member moves the rest of the group (nodes only).
        QCOMPARE(set(scene.dragFollowers(scene.node(kB))), (QSet<QString>{kC}));
        // Dragging one of several selected shapes: the others follow; the box's child
        // moves with the box, not on its own.
        scene.node(kBox)->setSelected(true);
        scene.node(kA)->setSelected(true);
        scene.node(kD)->setSelected(true);
        QCOMPARE(set(scene.dragFollowers(scene.node(kD))), (QSet<QString>{kBox}));
        // Dragging the child of a selected container: only that child.
        QVERIFY(scene.dragFollowers(scene.node(kA)).isEmpty());
        // Alone: nothing follows.
        scene.clearSelection();
        QVERIFY(scene.dragFollowers(scene.node(kD)).isEmpty());
    }
};

QTEST_MAIN(TstClipboard)
#include "tst_clipboard.moc"
