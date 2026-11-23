#include "undo/GraphCommands.h"

#include "canvas/VisioScene.h"
#include "model/Pages.h"
#include "net/SyncClient.h"

#include <QJsonArray>
#include <QSet>

#include <algorithm>

namespace visio {

namespace {
QJsonObject posProps(const QPointF& p)
{
    return QJsonObject{{QStringLiteral("x"), p.x()}, {QStringLiteral("y"), p.y()}};
}
} // namespace

GraphCommand::GraphCommand(VisioScene* scene, const QString& text)
    : m_scene(scene)
{
    setText(text);
}

// ---------------------------------------------------------------------------
// MoveNodeCommand
// ---------------------------------------------------------------------------

MoveNodeCommand::MoveNodeCommand(VisioScene* scene, const QString& id, const QPointF& from, const QPointF& to,
                                 int versionAfter)
    : GraphCommand(scene, QObject::tr("Move"))
    , m_id(id)
    , m_from(from)
    , m_to(to)
    , m_version(versionAfter)
{
}

NetPlan MoveNodeCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (direction == NetDirection::Do)
        return p; // already locked/updated/unlocked by the drag protocol
    if (!m_scene || !m_scene->containsObject(m_id)) {
        p.blockedReason = QObject::tr("the object no longer exists");
        return p;
    }
    p.lockIds = QStringList{m_id};
    p.ownSince.append(qMakePair(m_id, m_version));
    p.updates.append(NetPlan::Update{m_id, posProps(direction == NetDirection::Undo ? m_from : m_to)});
    return p;
}

void MoveNodeCommand::recordVersions(NetDirection, const QHash<QString, int>& versions)
{
    m_version = versions.value(m_id, m_version);
}

void MoveNodeCommand::undo()
{
    if (m_scene)
        m_scene->applyPropertiesLocal(m_id, posProps(m_from), m_version);
}

void MoveNodeCommand::redo()
{
    if (m_scene)
        m_scene->applyPropertiesLocal(m_id, posProps(m_to), m_version);
}

// ---------------------------------------------------------------------------
// MoveNodesCommand
// ---------------------------------------------------------------------------

MoveNodesCommand::MoveNodesCommand(VisioScene* scene, QVector<Move> moves)
    : GraphCommand(scene, QString())
    , m_moves(std::move(moves))
{
    setText(QObject::tr("Move %1 Shapes").arg(m_moves.size()));
}

NetPlan MoveNodesCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (direction == NetDirection::Do)
        return p; // already locked/updated/unlocked by the drag protocol
    if (!m_scene) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    for (const Move& m : m_moves) {
        if (!m_scene->containsObject(m.id)) {
            p.blockedReason = QObject::tr("a shape no longer exists");
            return p;
        }
        p.lockIds.append(m.id);
        p.ownSince.append(qMakePair(m.id, m.version)); // CLAUDE.md rule 3
        p.updates.append(NetPlan::Update{m.id, posProps(direction == NetDirection::Undo ? m.from : m.to)});
    }
    return p;
}

void MoveNodesCommand::recordVersions(NetDirection, const QHash<QString, int>& versions)
{
    for (Move& m : m_moves)
        m.version = versions.value(m.id, m.version);
}

void MoveNodesCommand::undo()
{
    if (m_scene)
        for (const Move& m : m_moves)
            m_scene->applyPropertiesLocal(m.id, posProps(m.from), m.version);
}

void MoveNodesCommand::redo()
{
    if (m_scene)
        for (const Move& m : m_moves)
            m_scene->applyPropertiesLocal(m.id, posProps(m.to), m.version);
}

// ---------------------------------------------------------------------------
// PropertyCommand
// ---------------------------------------------------------------------------

PropertyCommand::PropertyCommand(VisioScene* scene, const QString& id, const QJsonObject& before,
                                 const QJsonObject& after, const QString& text, int appliedVersion)
    : GraphCommand(scene, text)
    , m_id(id)
    , m_before(before)
    , m_after(after)
    , m_version(std::max(0, appliedVersion))
    , m_applied(appliedVersion >= 0)
{
    // Keys absent before must be cleared on undo (server merges with ||).
    for (auto it = m_after.constBegin(); it != m_after.constEnd(); ++it)
        if (!m_before.contains(it.key()))
            m_before.insert(it.key(), QJsonValue(QJsonValue::Null));
}

NetPlan PropertyCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (direction == NetDirection::Do && m_applied)
        return p; // committed by the interaction itself
    if (!m_scene || !m_scene->containsObject(m_id)) {
        p.blockedReason = QObject::tr("the object no longer exists");
        return p;
    }
    p.lockIds = QStringList{m_id};
    if (direction != NetDirection::Do)
        p.ownSince.append(qMakePair(m_id, m_version)); // CLAUDE.md rule 3
    p.updates.append(NetPlan::Update{m_id, direction == NetDirection::Undo ? m_before : m_after});
    return p;
}

void PropertyCommand::recordVersions(NetDirection, const QHash<QString, int>& versions)
{
    m_version = versions.value(m_id, m_version);
}

void PropertyCommand::undo()
{
    if (m_scene)
        m_scene->applyPropertiesLocal(m_id, m_before, m_version);
}

void PropertyCommand::redo()
{
    if (m_scene)
        m_scene->applyPropertiesLocal(m_id, m_after, m_version);
}

// ---------------------------------------------------------------------------
// MultiPropertyCommand
// ---------------------------------------------------------------------------

MultiPropertyCommand::MultiPropertyCommand(VisioScene* scene, QVector<Change> changes, const QString& text)
    : GraphCommand(scene, text)
    , m_changes(std::move(changes))
{
    for (Change& c : m_changes) {
        // Keys absent before must be cleared on undo (server merges with ||).
        for (auto it = c.after.constBegin(); it != c.after.constEnd(); ++it)
            if (!c.before.contains(it.key()))
                c.before.insert(it.key(), QJsonValue(QJsonValue::Null));
    }
}

NetPlan MultiPropertyCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_scene) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    for (const Change& c : m_changes) {
        if (!m_scene->containsObject(c.id)) {
            p.blockedReason = QObject::tr("an object no longer exists");
            return p;
        }
        p.lockIds.append(c.id);
        if (direction != NetDirection::Do)
            p.ownSince.append(qMakePair(c.id, m_versions.value(c.id))); // CLAUDE.md rule 3
        p.updates.append(NetPlan::Update{c.id, direction == NetDirection::Undo ? c.before : c.after});
    }
    return p;
}

void MultiPropertyCommand::recordVersions(NetDirection, const QHash<QString, int>& versions)
{
    for (const Change& c : m_changes)
        if (versions.contains(c.id))
            m_versions.insert(c.id, versions.value(c.id));
}

void MultiPropertyCommand::onFailed(NetDirection direction)
{
    if (m_scene && m_revertOnFailedDo && direction == NetDirection::Do)
        for (const Change& c : m_changes)
            m_scene->revertToConfirmed(c.id);
}

void MultiPropertyCommand::undo()
{
    if (m_scene)
        for (const Change& c : m_changes)
            m_scene->applyPropertiesLocal(c.id, c.before, m_versions.value(c.id));
}

void MultiPropertyCommand::redo()
{
    if (m_scene)
        for (const Change& c : m_changes)
            m_scene->applyPropertiesLocal(c.id, c.after, m_versions.value(c.id));
}

// ---------------------------------------------------------------------------
// CreateObjectsCommand
// ---------------------------------------------------------------------------

CreateObjectsCommand::CreateObjectsCommand(VisioScene* scene, const QVector<ObjectRecord>& records,
                                           const QString& text)
    : GraphCommand(scene, text)
    , m_records(records)
{
    // New objects go to the page being shown (and its active layer), unless the
    // caller placed them already (undo snapshots, imports of other pages).
    const QString page = scene ? scene->currentPage() : QString();
    const QString layer = scene ? scene->activeLayer() : QString();
    for (ObjectRecord& r : m_records) {
        r.lockedBy.clear();
        if (!page.isEmpty() && r.parentId.isEmpty() && !r.properties.contains(kPageKey))
            r.properties.insert(kPageKey, page);
        if (!layer.isEmpty() && !r.properties.contains(kLayersKey))
            r.properties.insert(kLayersKey, QJsonArray{layer});
    }
}

QStringList CreateObjectsCommand::ids() const
{
    QStringList out;
    for (const ObjectRecord& r : m_records)
        out.append(r.id);
    return out;
}

NetPlan CreateObjectsCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_scene) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    if (direction == NetDirection::Undo) {
        // Undo of a create == DELETE. Refuse if anything foreign now depends on
        // the objects (it would be cascaded away silently).
        const QStringList mine = SyncClient::sortedUnique(ids());
        const QStringList closure = m_scene->deleteClosure(mine);
        if (closure != mine) {
            p.blockedReason = QObject::tr("other objects were attached to it since it was created");
            return p;
        }
        p.lockIds = closure;
        for (const ObjectRecord& r : m_records)
            p.ownSince.append(qMakePair(r.id, r.version)); // DELETE has no expected_version
        p.deletes = mine;
        return p;
    }
    for (const ObjectRecord& r : m_records) {
        if (m_scene->containsObject(r.id)) {
            p.blockedReason = QObject::tr("object %1 already exists").arg(r.id);
            return p;
        }
    }
    p.creates = m_records;
    return p;
}

void CreateObjectsCommand::recordVersions(NetDirection direction, const QHash<QString, int>& versions)
{
    if (direction == NetDirection::Undo)
        return;
    for (ObjectRecord& r : m_records)
        r.version = versions.value(r.id, 1);
}

void CreateObjectsCommand::undo()
{
    if (m_scene)
        m_scene->removeObjectsLocal(ids());
}

void CreateObjectsCommand::redo()
{
    if (!m_scene)
        return;
    m_scene->ensureObjects(m_records, true); // the server's echo usually created them already
}

// ---------------------------------------------------------------------------
// ReplaceObjectsCommand
// ---------------------------------------------------------------------------

ReplaceObjectsCommand::ReplaceObjectsCommand(VisioScene* scene, QVector<ObjectRecord> oldRecords,
                                             QVector<ObjectRecord> newRecords, const QString& text)
    : GraphCommand(scene, text)
    , m_old(std::move(oldRecords))
    , m_new(std::move(newRecords))
{
    for (ObjectRecord& r : m_old)
        r.lockedBy.clear();
    for (ObjectRecord& r : m_new)
        r.lockedBy.clear();
}

QStringList ReplaceObjectsCommand::idsOf(const QVector<ObjectRecord>& records)
{
    QStringList out;
    for (const ObjectRecord& r : records)
        out.append(r.id);
    return SyncClient::sortedUnique(out);
}

NetPlan ReplaceObjectsCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_scene) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    const bool forward = direction != NetDirection::Undo;
    const QVector<ObjectRecord>& gone = forward ? m_old : m_new;
    const QVector<ObjectRecord>& coming = forward ? m_new : m_old;
    for (const ObjectRecord& r : coming)
        if (m_scene->containsObject(r.id)) {
            p.blockedReason = QObject::tr("object %1 already exists").arg(r.id);
            return p;
        }
    for (const ObjectRecord& r : gone)
        if (!m_scene->containsObject(r.id)) {
            p.blockedReason = QObject::tr("the object no longer exists");
            return p;
        }
    const QStringList goneIds = idsOf(gone);
    if (m_scene->deleteClosure(goneIds) != goneIds) {
        p.blockedReason = QObject::tr("other objects were attached to it meanwhile");
        return p;
    }
    p.lockIds = goneIds;
    if (direction != NetDirection::Do)
        for (const ObjectRecord& r : gone)
            p.ownSince.append(qMakePair(r.id, r.version)); // CLAUDE.md rule 3 (DELETE has no expected_version)
    p.creates = coming;
    p.deletes = goneIds;
    return p;
}

void ReplaceObjectsCommand::recordVersions(NetDirection direction, const QHash<QString, int>& versions)
{
    for (ObjectRecord& r : direction == NetDirection::Undo ? m_old : m_new)
        r.version = versions.value(r.id, 1);
}

void ReplaceObjectsCommand::undo()
{
    if (!m_scene)
        return;
    m_scene->removeObjectsLocal(idsOf(m_new));
    m_scene->ensureObjects(m_old, true);
}

void ReplaceObjectsCommand::redo()
{
    if (!m_scene)
        return;
    m_scene->removeObjectsLocal(idsOf(m_old));
    m_scene->ensureObjects(m_new, true);
}

// ---------------------------------------------------------------------------
// DeleteObjectsCommand
// ---------------------------------------------------------------------------

DeleteObjectsCommand::DeleteObjectsCommand(VisioScene* scene, const QStringList& rootIds, const QString& text)
    : GraphCommand(scene, text)
    , m_rootIds(SyncClient::sortedUnique(rootIds))
{
    if (scene)
        m_snapshot = scene->snapshotObjects(scene->deleteClosure(m_rootIds));
    for (ObjectRecord& r : m_snapshot)
        r.lockedBy.clear();
}

QStringList DeleteObjectsCommand::snapshotIds() const
{
    QStringList out;
    for (const ObjectRecord& r : m_snapshot)
        out.append(r.id);
    return SyncClient::sortedUnique(out);
}

NetPlan DeleteObjectsCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_scene) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    if (direction == NetDirection::Undo) {
        for (const ObjectRecord& r : m_snapshot) {
            if (m_scene->containsObject(r.id)) {
                p.blockedReason = QObject::tr("object %1 already exists").arg(r.id);
                return p;
            }
        }
        p.creates = m_snapshot;
        return p;
    }
    // Do / Redo: lock the whole server-side delete closure (sorted).
    const QStringList closure = m_scene->deleteClosure(m_rootIds);
    if (direction == NetDirection::Redo) {
        if (closure != snapshotIds()) {
            p.blockedReason = QObject::tr("other objects were attached since the delete was undone");
            return p;
        }
        for (const ObjectRecord& r : m_snapshot)
            p.ownSince.append(qMakePair(r.id, r.version));
    }
    p.lockIds = closure;
    p.deletes = m_rootIds;
    return p;
}

void DeleteObjectsCommand::recordVersions(NetDirection direction, const QHash<QString, int>& versions)
{
    if (direction != NetDirection::Undo)
        return;
    for (ObjectRecord& r : m_snapshot)
        r.version = versions.value(r.id, 1);
}

void DeleteObjectsCommand::undo()
{
    if (!m_scene)
        return;
    m_scene->ensureObjects(m_snapshot, true);
}

void DeleteObjectsCommand::redo()
{
    if (m_scene)
        m_scene->removeObjectsLocal(m_rootIds);
}

} // namespace visio
