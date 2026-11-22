#include "model/Clipboard.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"

#include <QJsonArray>
#include <QUuid>

namespace visio::clip {

namespace {
const QString kFormat = QStringLiteral("netteam-diagram-clip");

QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QJsonObject recordToJson(const ObjectRecord& r)
{
    QJsonObject o{{QStringLiteral("id"), r.id},
                  {QStringLiteral("object_type"), r.objectType},
                  {QStringLiteral("parent_id"), r.parentId.isEmpty() ? QJsonValue() : QJsonValue(r.parentId)},
                  {QStringLiteral("properties"), r.properties}};
    if (r.isEdge()) {
        o.insert(QStringLiteral("source_node_id"), r.endpoints.sourceNodeId);
        o.insert(QStringLiteral("target_node_id"), r.endpoints.targetNodeId);
        o.insert(QStringLiteral("source_port"), r.endpoints.sourcePort);
        o.insert(QStringLiteral("target_port"), r.endpoints.targetPort);
    }
    return o;
}

ObjectRecord recordFromJson(const QJsonObject& o)
{
    ObjectRecord r = objectRecordFromJson(o);
    r.version = 1;
    r.lockedBy.clear();
    // Pasted on the page being shown (and its active layer): drop the source's.
    r.properties.remove(QStringLiteral("page"));
    r.properties.remove(QStringLiteral("layers"));
    if (r.isEdge())
        r.endpoints = edgeEndpointsFromJson(o);
    return r;
}

QJsonArray shiftedWaypoints(const QJsonArray& in, const QPointF& d)
{
    QJsonArray out;
    for (const QJsonValue& v : in) {
        if (v.isObject()) {
            const QJsonObject o = v.toObject();
            out.append(QJsonObject{{QStringLiteral("x"), o.value(QStringLiteral("x")).toDouble() + d.x()},
                                   {QStringLiteral("y"), o.value(QStringLiteral("y")).toDouble() + d.y()}});
        } else if (v.isArray() && v.toArray().size() >= 2) {
            out.append(QJsonObject{{QStringLiteral("x"), v.toArray().at(0).toDouble() + d.x()},
                                   {QStringLiteral("y"), v.toArray().at(1).toDouble() + d.y()}});
        }
    }
    return out;
}
} // namespace

QJsonObject capture(const VisioScene* scene, const QStringList& selectedIds)
{
    if (!scene)
        return {};
    QSet<QString> nodes;
    QSet<QString> edges;
    for (const QString& id : selectedIds) {
        if (scene->node(id)) {
            nodes.insert(id);
            for (const QString& d : scene->descendantIds(id))
                nodes.insert(d);
        } else if (scene->edge(id)) {
            edges.insert(id);
        }
    }
    // Connectors between copied shapes come along; a connector needs both ends.
    for (const QString& id : std::as_const(nodes))
        for (const VisioEdgeItem* e : scene->edgesAttachedTo(id))
            edges.insert(e->id());
    QStringList ids(nodes.cbegin(), nodes.cend());
    for (const QString& id : std::as_const(edges)) {
        const VisioEdgeItem* e = scene->edge(id);
        if (e && nodes.contains(e->endpoints().sourceNodeId) && nodes.contains(e->endpoints().targetNodeId))
            ids.append(id);
    }
    if (nodes.isEmpty())
        return {};

    QJsonArray objects;
    QRectF bounds;
    for (ObjectRecord r : scene->snapshotObjects(ids)) { // parents first, then connectors
        if (!r.isEdge() && !nodes.contains(r.parentId)) {
            const VisioNodeItem* n = scene->node(r.id);
            // Top level of the clip: scene coordinates.
            r.parentId.clear();
            r.properties.insert(QStringLiteral("x"), n->scenePos().x());
            r.properties.insert(QStringLiteral("y"), n->scenePos().y());
            bounds = bounds.isNull() ? n->bodySceneRect() : bounds.united(n->bodySceneRect());
        }
        objects.append(recordToJson(r));
    }
    return QJsonObject{{QStringLiteral("format"), kFormat},
                       {QStringLiteral("version"), 1},
                       {QStringLiteral("bounds"),
                        QJsonObject{{QStringLiteral("x"), bounds.x()},
                                    {QStringLiteral("y"), bounds.y()},
                                    {QStringLiteral("width"), bounds.width()},
                                    {QStringLiteral("height"), bounds.height()}}},
                       {QStringLiteral("objects"), objects}};
}

bool isClip(const QJsonObject& clip)
{
    return clip.value(QStringLiteral("format")).toString() == kFormat &&
           !clip.value(QStringLiteral("objects")).toArray().isEmpty();
}

QRectF bounds(const QJsonObject& clip)
{
    const QJsonObject b = clip.value(QStringLiteral("bounds")).toObject();
    return QRectF(b.value(QStringLiteral("x")).toDouble(), b.value(QStringLiteral("y")).toDouble(),
                  b.value(QStringLiteral("width")).toDouble(), b.value(QStringLiteral("height")).toDouble());
}

int objectCount(const QJsonObject& clip) { return int(clip.value(QStringLiteral("objects")).toArray().size()); }

QVector<ObjectRecord> instantiate(const QJsonObject& clip, const QPointF& offset)
{
    if (!isClip(clip))
        return {};
    QVector<ObjectRecord> records;
    QHash<QString, QString> ids;    // old -> new object id
    QHash<QString, QString> groups; // old -> new group id
    const QJsonArray objects = clip.value(QStringLiteral("objects")).toArray();
    for (const QJsonValue& v : objects) {
        ObjectRecord r = recordFromJson(v.toObject());
        if (r.id.isEmpty() || ids.contains(r.id))
            continue;
        ids.insert(r.id, newId());
        records.append(r);
    }
    QVector<ObjectRecord> nodes, edges;
    for (ObjectRecord r : std::as_const(records)) {
        r.id = ids.value(r.id);
        // Groups: the copy is a new group of its own.
        QJsonArray newGroups;
        for (const QString& g : groupsOf(r.properties)) {
            if (!groups.contains(g))
                groups.insert(g, newId());
            newGroups.append(groups.value(g));
        }
        if (!newGroups.isEmpty())
            r.properties.insert(kGroupsKey, newGroups);
        // Links are two-way pairs: a pair copied together links the two copies; a shape
        // copied without its partner loses the link (the partner can't link back to both).
        if (const QString t = r.properties.value(kLinkTargetKey).toString(); !t.isEmpty())
            r.properties.insert(kLinkTargetKey, ids.value(t));
        if (r.isEdge()) {
            r.endpoints.sourceNodeId = ids.value(r.endpoints.sourceNodeId);
            r.endpoints.targetNodeId = ids.value(r.endpoints.targetNodeId);
            if (r.endpoints.sourceNodeId.isEmpty() || r.endpoints.targetNodeId.isEmpty())
                continue; // an end is missing from the clip
            if (r.properties.contains(QStringLiteral("waypoints")))
                r.properties.insert(QStringLiteral("waypoints"),
                                    shiftedWaypoints(r.properties.value(QStringLiteral("waypoints")).toArray(), offset));
            edges.append(r);
            continue;
        }
        if (!r.parentId.isEmpty()) {
            r.parentId = ids.value(r.parentId); // inside a copied container: relative position
            if (r.parentId.isEmpty())
                continue;
        } else {
            r.properties.insert(QStringLiteral("x"), r.properties.value(QStringLiteral("x")).toDouble() + offset.x());
            r.properties.insert(QStringLiteral("y"), r.properties.value(QStringLiteral("y")).toDouble() + offset.y());
        }
        nodes.append(r);
    }
    return nodes + edges; // the clip lists parents before children
}

QStringList groupsOf(const QJsonObject& properties)
{
    QStringList out;
    for (const QJsonValue& v : properties.value(kGroupsKey).toArray())
        if (v.isString() && !v.toString().isEmpty())
            out.append(v.toString());
    return out;
}

QString outermostGroup(const QJsonObject& properties)
{
    const QJsonArray a = properties.value(kGroupsKey).toArray();
    return a.isEmpty() ? QString() : a.first().toString();
}

QHash<QString, QStringList> groupMembers(const VisioScene* scene)
{
    QHash<QString, QStringList> out;
    if (!scene)
        return out;
    for (const VisioNodeItem* n : scene->allNodes())
        if (const QString g = outermostGroup(n->properties()); !g.isEmpty())
            out[g].append(n->id());
    for (const VisioEdgeItem* e : scene->allEdges())
        if (const QString g = outermostGroup(e->properties()); !g.isEmpty())
            out[g].append(e->id());
    return out;
}

QStringList withGroupMembers(const VisioScene* scene, const QStringList& ids)
{
    QSet<QString> wanted;
    for (const QString& id : ids)
        if (const QString g = outermostGroup(scene->currentProperties(id)); !g.isEmpty())
            wanted.insert(g);
    if (wanted.isEmpty())
        return ids;
    QStringList out = ids;
    QSet<QString> have(ids.cbegin(), ids.cend());
    const QHash<QString, QStringList> members = groupMembers(scene);
    for (const QString& g : std::as_const(wanted))
        for (const QString& m : members.value(g))
            if (!have.contains(m)) {
                have.insert(m);
                out.append(m);
            }
    return out;
}

} // namespace visio::clip
