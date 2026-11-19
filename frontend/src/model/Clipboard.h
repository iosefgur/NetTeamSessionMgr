#pragma once
// Diagram clipboard (Copy / Cut / Paste / Duplicate) and shape groups.
//
// Clip: a self-contained JSON copy of a selection, put on the system clipboard
// under kClipMime, so it can be pasted into another window, session or user.
//   {"format": "netteam-diagram-clip", "version": 1,
//    "bounds": {"x","y","width","height"},           // scene rect of the copied shapes
//    "objects": [ {id, object_type, parent_id, properties, source_node_id, ...} ]}
//   - selected containers bring their contents
//   - connectors come along when both of their ends are copied
//   - top-level copies hold scene coordinates (a copied child of a container that
//     was not copied becomes a top-level shape at the same place)
// Paste instantiates the clip as new objects: fresh ids, remapped parents,
// connector ends and group ids (a pasted group is a new, separate group).
//
// Groups: property "groups" = [outermost, ..., innermost] group ids. Clicking a
// member selects every member of its outermost group; dragging moves them together.

#include "model/GraphTypes.h"

#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QStringList>
#include <QVector>

namespace visio {

class VisioScene;

inline const QString kClipMime = QStringLiteral("application/x-netteam-diagram+json");
inline const QString kGroupsKey = QStringLiteral("groups");

namespace clip {

// The selection (node / connector ids) as a clip; empty object if nothing copyable.
QJsonObject capture(const VisioScene* scene, const QStringList& selectedIds);
bool isClip(const QJsonObject& clip);
QRectF bounds(const QJsonObject& clip);
int objectCount(const QJsonObject& clip);

// New records for the clip moved by `offset` (scene units): parents before
// children, nodes before connectors. Ready for CreateObjectsCommand.
QVector<ObjectRecord> instantiate(const QJsonObject& clip, const QPointF& offset);

// Group helpers ----------------------------------------------------------------
QStringList groupsOf(const QJsonObject& properties);
QString outermostGroup(const QJsonObject& properties); // "" = not grouped
// Members (node + connector ids) of each outermost group present in the scene.
QHash<QString, QStringList> groupMembers(const VisioScene* scene);
// ids extended by every member of the ids' outermost groups.
QStringList withGroupMembers(const VisioScene* scene, const QStringList& ids);

} // namespace clip
} // namespace visio
