#include "undo/UndoCoordinator.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "net/SyncClient.h"

#include <QDebug>
#include <QTimer>
#include <QUndoStack>

#include <algorithm>
#include <limits>

namespace visio {

UndoCoordinator::UndoCoordinator(QUndoStack* stack, VisioScene* scene, SyncClient* sync, QObject* parent)
    : QObject(parent)
    , m_stack(stack)
    , m_scene(scene)
    , m_sync(sync)
{
    connect(stack, &QUndoStack::indexChanged, this, &UndoCoordinator::availabilityChanged);
    connect(stack, &QUndoStack::canUndoChanged, this, &UndoCoordinator::availabilityChanged);
    connect(stack, &QUndoStack::canRedoChanged, this, &UndoCoordinator::availabilityChanged);
}

UndoCoordinator::~UndoCoordinator()
{
    ++m_generation;
    m_active.reset();
    m_queue.clear();
}

bool UndoCoordinator::canUndo() const { return m_stack && m_stack->canUndo() && !isBusy(); }
bool UndoCoordinator::canRedo() const { return m_stack && m_stack->canRedo() && !isBusy(); }

void UndoCoordinator::submit(std::unique_ptr<GraphCommand> cmd, const QStringList& adoptedLocks)
{
    if (!cmd) {
        if (m_scene && !adoptedLocks.isEmpty())
            m_scene->unlockObjects(adoptedLocks);
        return;
    }
    Job job;
    job.direction = NetDirection::Do;
    job.owned = std::move(cmd);
    job.adopted = adoptedLocks;
    enqueue(std::move(job));
}

void UndoCoordinator::requestUndo()
{
    Job job;
    job.direction = NetDirection::Undo;
    enqueue(std::move(job));
}

void UndoCoordinator::requestRedo()
{
    Job job;
    job.direction = NetDirection::Redo;
    enqueue(std::move(job));
}

void UndoCoordinator::reset()
{
    ++m_generation;
    m_active.reset();
    m_queue.clear();
    if (m_stack)
        m_stack->clear();
    emit busyChanged(false);
    emit availabilityChanged();
}

void UndoCoordinator::enqueue(Job job)
{
    m_queue.push_back(std::move(job));
    if (!m_pumpScheduled) {
        m_pumpScheduled = true;
        QTimer::singleShot(0, this, [this] {
            m_pumpScheduled = false;
            pump();
        });
    }
}

void UndoCoordinator::pump()
{
    if (m_active || m_queue.empty())
        return;
    Job job = std::move(m_queue.front());
    m_queue.pop_front();
    start(std::move(job));
}

QString UndoCoordinator::verb() const
{
    const QString text = (m_active && m_active->cmd) ? m_active->cmd->text() : tr("Operation");
    if (!m_active)
        return text;
    switch (m_active->direction) {
    case NetDirection::Undo: return tr("Undo %1").arg(text);
    case NetDirection::Redo: return tr("Redo %1").arg(text);
    case NetDirection::Do: break;
    }
    return text;
}

void UndoCoordinator::start(Job job)
{
    if (!m_stack || !m_scene || !m_sync)
        return;

    m_active = std::make_unique<Active>();
    m_active->direction = job.direction;
    m_active->adopted = job.adopted;

    switch (job.direction) {
    case NetDirection::Do:
        m_active->owned = std::move(job.owned);
        m_active->cmd = m_active->owned.get();
        break;
    case NetDirection::Undo:
        if (m_stack->canUndo())
            m_active->cmd = dynamic_cast<GraphCommand*>(
                const_cast<QUndoCommand*>(m_stack->command(m_stack->index() - 1)));
        break;
    case NetDirection::Redo:
        if (m_stack->canRedo())
            m_active->cmd = dynamic_cast<GraphCommand*>(const_cast<QUndoCommand*>(m_stack->command(m_stack->index())));
        break;
    }
    if (!m_active->cmd) {
        m_active.reset();
        QTimer::singleShot(0, this, &UndoCoordinator::pump);
        return;
    }
    emit busyChanged(true);
    emit availabilityChanged();

    if (job.direction != NetDirection::Do && m_scene->hasActiveInteraction()) {
        fail(tr("finish the current drag first"));
        return;
    }

    m_active->plan = m_active->cmd->plan(m_active->direction);
    const NetPlan& plan = m_active->plan;
    if (!plan.blockedReason.isEmpty()) {
        fail(plan.blockedReason);
        return;
    }
    // Do not piggy-back on a lock some other local operation (a drag) holds:
    // our UNLOCK would release it underneath that operation.
    for (const QString& id : plan.lockIds) {
        const VisioNodeItem* n = m_scene->node(id);
        const VisioEdgeItem* e = m_scene->edge(id);
        if (m_active->adopted.contains(id))
            continue; // held for exactly this command by an EditLock
        if ((n && n->hasLocalLock()) || (e && e->hasLocalLock())) {
            fail(tr("the object is busy with another local operation"));
            return;
        }
    }

    if (plan.lockIds.isEmpty() && m_active->adopted.isEmpty()) {
        afterLock();
        return;
    }
    const quint64 gen = m_generation;
    // Lock the command's ids together with the adopted ones (one sorted LOCK;
    // re-locking ids we hold just refreshes them).
    m_sync->lock(plan.lockIds + m_active->adopted, this, [this, gen](const SyncClient::LockResult& r) {
        if (gen != m_generation || !m_active) {
            if (r.success && m_sync)
                m_sync->unlock(r.ids);
            return;
        }
        if (!r.success) {
            if (r.reason == QLatin1String("LOCKED"))
                fail(tr("locked by %1").arg(r.lockedBy.isEmpty() ? tr("another user") : r.lockedBy));
            else
                fail(tr("could not lock (%1) %2").arg(r.reason, r.message));
            return;
        }
        m_active->lockedIds = r.ids;
        m_scene->markLocalLocks(r.ids);
        afterLock();
    });
}

void UndoCoordinator::afterLock()
{
    // Rule 3: refuse if another user wrote an object after this command last
    // touched it. We hold the locks and LOCK_ACK follows every earlier broadcast
    // on this socket, so lastForeignVersion() is complete for these ids now.
    for (const auto& check : m_active->plan.ownSince) {
        const int foreign = m_scene->lastForeignVersion(check.first);
        if (foreign > check.second) {
            fail(tr("%1 was changed by another user (v%2) after this step").arg(check.first).arg(foreign));
            return;
        }
    }
    runNext();
}

void UndoCoordinator::runNext()
{
    Active& a = *m_active;
    const quint64 gen = m_generation;

    if (a.pageBeforeIdx < a.plan.pageOpsBefore.size()) {
        sendPageOp(a.plan.pageOpsBefore.at(a.pageBeforeIdx), true);
        return;
    }

    if (a.createsDone < a.plan.creates.size() && a.plan.creates.size() >= 2) {
        // Several objects (paste, duplicate, import, undo of a delete): one
        // CREATE_BATCH per chunk - one transaction, all or nothing, and one
        // OBJECTS_CREATED that every client applies (and routes) in one pass.
        if (a.createIdx == 0)
            sendCreateBatch(0);
        return;
    }

    if (a.createsDone < a.plan.creates.size()) {
        // Pipelined: the server handles a socket's messages in order, so parents
        // (sent first) still exist before their children; a window keeps large
        // imports from waiting one round trip per object.
        constexpr int kCreateWindow = 200;
        while (a.createIdx < a.plan.creates.size() && a.createsInFlight < kCreateWindow) {
            const ObjectRecord rec = a.plan.creates.at(a.createIdx++);
            ++a.createsInFlight;
            m_sync->create(rec, this, [this, gen, id = rec.id](const SyncClient::OpResult& r) {
                if (gen != m_generation || !m_active)
                    return;
                --m_active->createsInFlight;
                if (!r.success) {
                    fail(tr("create rejected (%1) %2").arg(r.errorCode, r.message));
                    return;
                }
                m_active->versions.insert(id, r.version);
                ++m_active->createsDone;
                runNext();
            });
            if (gen != m_generation || !m_active)
                return; // a synchronous failure (disconnected) ended the job
        }
        return;
    }

    if (a.updatesDone < a.plan.updates.size() && a.plan.updates.size() >= 2 && a.updateIdx == 0 &&
        a.updatesInFlight == 0) {
        // Several objects (Re-Layout, Bulk Edit, align, group, their undo): one
        // UPDATE_BATCH per chunk - one transaction, all or nothing on the server.
        QSet<QString> unique;
        for (const NetPlan::Update& u : a.plan.updates)
            unique.insert(u.id);
        if (unique.size() == a.plan.updates.size()) {
            sendBatch(0);
            return;
        }
    }

    if (a.updatesDone < a.plan.updates.size()) {
        // Pipelined like the creates (each targets its own object; the server
        // answers a socket in order): a 3000-shape re-layout or its undo does not
        // wait one round trip per shape.
        constexpr int kUpdateWindow = 200;
        while (a.updateIdx < a.plan.updates.size() && a.updatesInFlight < kUpdateWindow &&
               !a.updatingIds.contains(a.plan.updates.at(a.updateIdx).id)) {
            const NetPlan::Update u = a.plan.updates.at(a.updateIdx++);
            a.updatingIds.insert(u.id);
            const int version =
                u.expectedVersion == NetPlan::kCurrentVersion ? m_scene->knownVersion(u.id) : u.expectedVersion;
            const std::optional<int> expected = version > 0 ? std::optional<int>(version) : std::nullopt;
            ++a.updatesInFlight;
            m_sync->update(u.id, u.properties, expected, this, [this, gen, id = u.id](const SyncClient::OpResult& r) {
                if (gen != m_generation || !m_active)
                    return;
                --m_active->updatesInFlight;
                m_active->updatingIds.remove(id);
                if (r.conflict) {
                    // Rule 3: never overwrite a newer edit; do not apply locally.
                    fail(tr("%1 was changed by another user (server is at v%2)").arg(id).arg(r.version));
                    return;
                }
                if (!r.success) {
                    fail(tr("update rejected (%1) %2").arg(r.errorCode, r.message));
                    return;
                }
                m_active->versions.insert(id, r.version);
                ++m_active->updatesDone;
                runNext();
            });
            if (gen != m_generation || !m_active)
                return; // a synchronous failure (disconnected) ended the job
        }
        return;
    }

    if (!a.plan.deletes.isEmpty() && !a.deletesDone) {
        sendDelete();
        return;
    }
    if (a.pageAfterIdx < a.plan.pageOpsAfter.size()) {
        sendPageOp(a.plan.pageOpsAfter.at(a.pageAfterIdx), false);
        return;
    }
    succeed();
}

void UndoCoordinator::sendBatch(int from)
{
    constexpr int kBatchSize = 5000;
    Active& a = *m_active;
    QVector<SyncClient::BatchItem> items;
    const int to = std::min(int(a.plan.updates.size()), from + kBatchSize);
    for (int i = from; i < to; ++i) {
        const NetPlan::Update& u = a.plan.updates.at(i);
        const int version =
            u.expectedVersion == NetPlan::kCurrentVersion ? m_scene->knownVersion(u.id) : u.expectedVersion;
        items.append({u.id, u.properties, version > 0 ? std::optional<int>(version) : std::nullopt});
    }
    const quint64 gen = m_generation;
    m_sync->updateBatch(items, this, [this, gen, to](const SyncClient::OpResult& r) {
        if (gen != m_generation || !m_active)
            return;
        if (!r.success) {
            if (r.errorCode == QLatin1String("CONFLICT"))
                fail(tr("%1 was changed by another user").arg(r.errorIds.value(0)));
            else
                fail(tr("update rejected (%1) %2").arg(r.errorCode, r.message));
            return;
        }
        for (auto it = r.versions.constBegin(); it != r.versions.constEnd(); ++it)
            m_active->versions.insert(it.key(), it.value());
        m_active->updatesDone = to;
        m_active->updateIdx = to;
        if (to < m_active->plan.updates.size())
            sendBatch(to);
        else
            runNext();
    });
}

void UndoCoordinator::sendCreateBatch(int from)
{
    constexpr int kBatchSize = 5000;
    Active& a = *m_active;
    if (from == 0) {
        // A chunk may only reference earlier chunks (or itself): shapes by nesting
        // depth inside the batch, connectors last.
        QHash<QString, QString> parentOf;
        for (const ObjectRecord& r : a.plan.creates)
            if (!r.parentId.isEmpty())
                parentOf.insert(r.id, r.parentId);
        auto depth = [&](const ObjectRecord& r) {
            if (r.isEdge())
                return std::numeric_limits<int>::max();
            int d = 0;
            for (QString p = r.parentId; parentOf.contains(p) && d < 64; p = parentOf.value(p))
                ++d;
            return d;
        };
        a.batchCreates = a.plan.creates;
        std::stable_sort(a.batchCreates.begin(), a.batchCreates.end(),
                         [&](const ObjectRecord& x, const ObjectRecord& y) { return depth(x) < depth(y); });
    }
    const int to = std::min(int(a.batchCreates.size()), from + kBatchSize);
    a.createIdx = to;
    const quint64 gen = m_generation;
    m_sync->createBatch(a.batchCreates.mid(from, to - from), this, [this, gen, to](const SyncClient::OpResult& r) {
        if (gen != m_generation || !m_active)
            return;
        if (!r.success) {
            fail(tr("create rejected (%1) %2").arg(r.errorCode, r.message));
            return;
        }
        for (auto it = r.versions.constBegin(); it != r.versions.constEnd(); ++it)
            m_active->versions.insert(it.key(), it.value());
        m_active->createsDone = to;
        if (to < m_active->batchCreates.size())
            sendCreateBatch(to);
        else
            runNext();
    });
}

void UndoCoordinator::sendPageOp(const QJsonObject& op, bool before)
{
    const quint64 gen = m_generation;
    m_sync->sendPageOp(op, this, [this, gen, before](const SyncClient::OpResult& r) {
        if (gen != m_generation || !m_active)
            return;
        if (!r.success) {
            if (r.errorCode == QLatin1String("CONFLICT"))
                fail(tr("the page was changed by another user"));
            else
                fail(tr("page change rejected (%1) %2").arg(r.errorCode, r.message));
            return;
        }
        ++(before ? m_active->pageBeforeIdx : m_active->pageAfterIdx);
        runNext();
    });
}

void UndoCoordinator::sendDelete()
{
    const quint64 gen = m_generation;
    m_sync->remove(m_active->plan.deletes, this, [this, gen](const SyncClient::OpResult& r) {
        if (gen != m_generation || !m_active)
            return;
        if (!r.success) {
            if (r.errorCode == QLatin1String("LOCK_REQUIRED")) {
                // The cascade grew after we computed it (someone attached an
                // edge). Deleting it silently would destroy foreign work that
                // undo could not restore, so abort and let the user retry with
                // the now-updated view.
                fail(tr("the object gained new connections meanwhile; please retry"));
            } else {
                fail(tr("delete rejected (%1) %2").arg(r.errorCode, r.message));
            }
            return;
        }
        m_active->deletesDone = true;
        runNext();
    });
}

void UndoCoordinator::succeed()
{
    Active& a = *m_active;
    a.cmd->recordVersions(a.direction, a.versions);
    switch (a.direction) {
    case NetDirection::Do:
        m_stack->push(a.owned.release()); // push() calls redo(): local application
        break;
    case NetDirection::Undo:
        m_stack->undo();
        break;
    case NetDirection::Redo:
        m_stack->redo();
        break;
    }
    releaseLocks();
    finish();
}

void UndoCoordinator::releaseLocks()
{
    if (!m_active || !m_scene)
        return;
    QStringList remaining;
    for (const QString& id : SyncClient::sortedUnique(m_active->lockedIds + m_active->adopted))
        if (m_scene->containsObject(id))
            remaining.append(id);
    m_scene->unlockObjects(remaining);
    m_active->lockedIds.clear();
    m_active->adopted.clear();
}

void UndoCoordinator::fail(const QString& reason)
{
    const QString message = tr("%1 aborted: %2").arg(verb(), reason);
    qWarning().noquote() << "[undo]" << message;
    if (m_active && m_active->cmd)
        m_active->cmd->onFailed(m_active->direction);
    releaseLocks();
    emit statusMessage(message, 7000);
    finish();
}

void UndoCoordinator::finish()
{
    m_active.reset(); // destroys an un-pushed Do command
    ++m_generation;
    emit busyChanged(false);
    emit availabilityChanged();
    QTimer::singleShot(0, this, &UndoCoordinator::pump);
}

} // namespace visio
