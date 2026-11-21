#include "undo/PageCommands.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/Pages.h"
#include "net/SyncClient.h"

namespace visio {

namespace {
QJsonObject upsertOp(const QJsonObject& page, int expectedVersion)
{
    return QJsonObject{{QStringLiteral("action"), QStringLiteral("PAGE_UPSERT")},
                       {QStringLiteral("page"), page},
                       {QStringLiteral("expected_version"), expectedVersion}};
}

QJsonObject deleteOp(const QString& pageId, int expectedVersion)
{
    return QJsonObject{{QStringLiteral("action"), QStringLiteral("PAGE_DELETE")},
                       {QStringLiteral("id"), pageId},
                       {QStringLiteral("expected_version"), expectedVersion}};
}
} // namespace

// ---------------------------------------------------------------------------
// PageCommand
// ---------------------------------------------------------------------------

PageCommand::PageCommand(VisioScene* scene, PageSet* pages, QVector<Change> changes, const QString& text)
    : GraphCommand(scene, text)
    , m_pages(pages)
    , m_changes(std::move(changes))
{
}

NetPlan PageCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_pages) {
        p.blockedReason = QObject::tr("pages unavailable");
        return p;
    }
    for (const Change& c : m_changes) {
        const int now = m_pages->version(c.pageId);
        // Rule 3: nobody else changed the page since this command last applied it.
        if (direction != NetDirection::Do && m_pages->foreignChange(c.pageId) > m_seq)
            p.blockedReason = QObject::tr("page \"%1\" was changed by another user")
                                  .arg(c.after.value(QStringLiteral("name")).toString(
                                      c.before.value(QStringLiteral("name")).toString()));
        if (!p.blockedReason.isEmpty())
            return p;
        const QJsonObject& target = direction == NetDirection::Undo ? c.before : c.after;
        if (target.isEmpty())
            p.pageOpsAfter.append(deleteOp(c.pageId, now));
        else
            p.pageOpsAfter.append(upsertOp(target, now)); // now == 0: must not exist yet
    }
    return p;
}

void PageCommand::recordVersions(NetDirection, const QHash<QString, int>&)
{
    // The PAGES reply updated the page list before the op resolved.
    m_seq = m_pages ? m_pages->seq() : 0;
}

// ---------------------------------------------------------------------------
// DeletePageCommand
// ---------------------------------------------------------------------------

DeletePageCommand::DeletePageCommand(VisioScene* scene, PageSet* pages, const QString& pageId, const QString& text)
    : GraphCommand(scene, text)
    , m_pages(pages)
    , m_pageId(pageId)
{
    if (!scene || !pages || !pages->page(pageId))
        return;
    m_page = pages->page(pageId)->toJson();
    for (const VisioNodeItem* n : scene->allNodes())
        if (n->parentObjectId().isEmpty() && pages->pageOf(n->properties()) == pageId)
            m_rootIds.append(n->id());
    m_rootIds = SyncClient::sortedUnique(m_rootIds);
    m_snapshot = scene->snapshotObjects(scene->deleteClosure(m_rootIds));
    for (ObjectRecord& r : m_snapshot)
        r.lockedBy.clear();
}

QStringList DeletePageCommand::snapshotIds() const
{
    QStringList out;
    for (const ObjectRecord& r : m_snapshot)
        out.append(r.id);
    return SyncClient::sortedUnique(out);
}

NetPlan DeletePageCommand::plan(NetDirection direction) const
{
    NetPlan p;
    if (!m_scene || !m_pages) {
        p.blockedReason = QObject::tr("scene unavailable");
        return p;
    }
    if (direction == NetDirection::Undo) {
        if (m_pages->page(m_pageId)) {
            p.blockedReason = QObject::tr("the page exists again");
            return p;
        }
        for (const ObjectRecord& r : m_snapshot)
            if (m_scene->containsObject(r.id)) {
                p.blockedReason = QObject::tr("object %1 already exists").arg(r.id);
                return p;
            }
        p.pageOpsBefore.append(upsertOp(m_page, 0)); // the page first, then its objects
        p.creates = m_snapshot;
        return p;
    }
    const int pageVersion = m_pages->version(m_pageId);
    if (pageVersion == 0) {
        p.blockedReason = QObject::tr("the page no longer exists");
        return p;
    }
    const QStringList closure = m_scene->deleteClosure(m_rootIds);
    if (direction == NetDirection::Redo) {
        if (m_pages->foreignChange(m_pageId) > m_seq) {
            p.blockedReason = QObject::tr("the page was changed by another user");
            return p;
        }
        if (closure != snapshotIds()) {
            p.blockedReason = QObject::tr("objects were added to the page since the delete was undone");
            return p;
        }
        for (const ObjectRecord& r : m_snapshot)
            p.ownSince.append(qMakePair(r.id, r.version));
    }
    p.lockIds = closure;
    p.deletes = m_rootIds;
    p.pageOpsAfter.append(deleteOp(m_pageId, pageVersion));
    return p;
}

void DeletePageCommand::recordVersions(NetDirection direction, const QHash<QString, int>& versions)
{
    m_seq = m_pages ? m_pages->seq() : 0;
    if (direction == NetDirection::Undo)
        for (ObjectRecord& r : m_snapshot)
            r.version = versions.value(r.id, 1);
}

void DeletePageCommand::undo()
{
    if (!m_scene)
        return;
    m_scene->ensureObjects(m_snapshot, true); // the server's echo usually created them already
}

void DeletePageCommand::redo()
{
    if (m_scene && !m_rootIds.isEmpty())
        m_scene->removeObjectsLocal(m_rootIds);
}

} // namespace visio
