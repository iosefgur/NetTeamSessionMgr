#pragma once
// Wire-level records shared by SyncClient, VisioScene and the undo commands.
// Shapes follow .claude/skills/sync-protocol/SKILL.md (incl. "Protocol Additions v1.1").

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointF>
#include <QString>

namespace visio {

inline const QString kTypeNode = QStringLiteral("NODE");
inline const QString kTypeContainer = QStringLiteral("CONTAINER");
inline const QString kTypeEdge = QStringLiteral("EDGE");
// Link of any shape / container: id of the shape it points at, on any page ("" = none).
inline const QString kLinkTargetKey = QStringLiteral("link_target");
// Client-only pseudo-property (protocol v1.13): a property patch carrying it moves the
// object to another container ("" = top level). SyncClient sends it as the message's
// "parent_id" field (never inside "properties") and adds it to OBJECT_UPDATED
// properties; VisioScene strips it before storing properties.
inline const QString kParentKey = QStringLiteral("@parent");

struct EdgeEndpoints {
    QString sourceNodeId;
    QString targetNodeId;
    QString sourcePort = QStringLiteral("EAST");
    QString targetPort = QStringLiteral("WEST");
};

// One row of graph_objects (+ graph_edges for EDGE rows).
struct ObjectRecord {
    QString id;
    QString objectType; // NODE | CONTAINER | EDGE
    QString parentId;   // empty == null
    QJsonObject properties;
    int version = 1;
    QString lockedBy; // empty == unlocked
    EdgeEndpoints endpoints; // EDGE only

    bool isEdge() const { return objectType == kTypeEdge; }
    bool isContainer() const { return objectType == kTypeContainer; }
};

// One shape dropped into / out of a container by a drag: the full step (position
// in the old frame + old parent -> position in the new frame + new parent).
struct NodeReparent {
    QString id;
    QJsonObject before; // x, y, @parent (+ page)
    QJsonObject after;
};

// One shape moved by a (multi-shape) drag, confirmed by the server at `version`.
struct NodeMove {
    QString id;
    QPointF from;
    QPointF to;
    int version = 0;
};

inline QString jsonString(const QJsonValue& v) { return v.isString() ? v.toString() : QString(); }

// Object JSON: {"id","object_type","parent_id","properties","locked_by","lock_expires_at","version"}
inline ObjectRecord objectRecordFromJson(const QJsonObject& o)
{
    ObjectRecord r;
    r.id = jsonString(o.value(QStringLiteral("id")));
    r.objectType = jsonString(o.value(QStringLiteral("object_type")));
    r.parentId = jsonString(o.value(QStringLiteral("parent_id")));
    r.properties = o.value(QStringLiteral("properties")).toObject();
    r.version = o.value(QStringLiteral("version")).toInt(1);
    r.lockedBy = jsonString(o.value(QStringLiteral("locked_by")));
    return r;
}

// Edge JSON: {"edge_id","source_node_id","target_node_id","source_port","target_port"}
// ("id" accepted as a tolerant alias for "edge_id").
inline QString edgeIdFromJson(const QJsonObject& e)
{
    const QString id = jsonString(e.value(QStringLiteral("edge_id")));
    return id.isEmpty() ? jsonString(e.value(QStringLiteral("id"))) : id;
}

inline EdgeEndpoints edgeEndpointsFromJson(const QJsonObject& e)
{
    EdgeEndpoints ep;
    ep.sourceNodeId = jsonString(e.value(QStringLiteral("source_node_id")));
    ep.targetNodeId = jsonString(e.value(QStringLiteral("target_node_id")));
    const QString sp = jsonString(e.value(QStringLiteral("source_port")));
    const QString tp = jsonString(e.value(QStringLiteral("target_port")));
    if (!sp.isEmpty())
        ep.sourcePort = sp;
    if (!tp.isEmpty())
        ep.targetPort = tp;
    return ep;
}

} // namespace visio
