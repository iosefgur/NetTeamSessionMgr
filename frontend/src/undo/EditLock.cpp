#include "undo/EditLock.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "net/SyncClient.h"

#include <QEventLoop>
#include <memory>
#include <QPointer>
#include <QTimer>

namespace visio {

namespace {
constexpr int kAcquireTimeoutMs = 5000;
constexpr int kHeartbeatMs = 10000; // server lock TTL is 30 s
} // namespace

EditLock::EditLock(VisioScene* scene, SyncClient* sync, QObject* parent)
    : QObject(parent)
    , m_scene(scene)
    , m_sync(sync)
    , m_heartbeat(new QTimer(this))
{
    m_heartbeat->setInterval(kHeartbeatMs);
    connect(m_heartbeat, &QTimer::timeout, this, &EditLock::heartbeat);
}

EditLock::~EditLock() { release(); }

QStringList EditLock::lockSetFor(const VisioScene* scene, const QStringList& targets)
{
    QStringList ids;
    for (const QString& id : targets) {
        if (scene->node(id)) {
            ids.append(id);
            for (const VisioEdgeItem* e : scene->edgesAttachedTo(id))
                ids.append(e->id());
        } else if (const VisioEdgeItem* e = scene->edge(id)) {
            ids.append(id);
            if (scene->node(e->endpoints().sourceNodeId))
                ids.append(e->endpoints().sourceNodeId);
            if (scene->node(e->endpoints().targetNodeId))
                ids.append(e->endpoints().targetNodeId);
        }
    }
    return SyncClient::sortedUnique(ids); // CLAUDE.md rule 1
}

bool EditLock::acquire(const QStringList& targets, QString* error)
{
    release();
    auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    if (!m_scene || !m_sync)
        return fail(tr("not available"));
    if (!m_sync->isConnected())
        return fail(tr("not connected to the server"));
    const QStringList wanted = lockSetFor(m_scene, targets);
    if (wanted.isEmpty())
        return fail(tr("the object no longer exists"));
    for (const QString& id : wanted) {
        const VisioNodeItem* n = m_scene->node(id);
        const VisioEdgeItem* e = m_scene->edge(id);
        // Held by our own drag / undo / another edit: sharing it would let one
        // of us unlock it underneath the other.
        if ((n && n->hasLocalLock()) || (e && e->hasLocalLock()))
            return fail(tr("it is busy with another operation of yours"));
    }

    // State shared with the callback outlives this call: a LOCK_ACK arriving
    // after the timeout must not touch the (then destroyed) local event loop.
    struct Wait {
        QEventLoop* loop = nullptr;
        bool done = false;
        SyncClient::LockResult result;
    };
    const auto wait = std::make_shared<Wait>();
    QPointer<SyncClient> sync(m_sync);
    m_sync->lock(wanted, m_sync, [wait, sync](const SyncClient::LockResult& r) {
        if (!wait->loop) { // too late: we gave up waiting, give the rows back
            if (r.success && sync)
                sync->unlock(r.ids);
            return;
        }
        wait->result = r;
        wait->done = true;
        wait->loop->quit();
    });
    QPointer<EditLock> self(this);
    {
        QEventLoop loop;
        wait->loop = &loop;
        QTimer::singleShot(kAcquireTimeoutMs, &loop, &QEventLoop::quit);
        if (!wait->done)
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        wait->loop = nullptr;
    }
    if (!self)
        return false;
    if (!wait->done)
        return fail(tr("the server did not answer in time"));
    const SyncClient::LockResult& result = wait->result;
    if (!result.success) {
        if (result.reason == QLatin1String("LOCKED"))
            return fail(tr("locked by %1").arg(result.lockedBy.isEmpty() ? tr("another user") : result.lockedBy));
        return fail(tr("could not lock (%1) %2").arg(result.reason, result.message));
    }
    m_ids = result.ids; // includes container descendants added by the server
    m_held = true;
    m_scene->markLocalLocks(m_ids);
    m_heartbeat->start();
    return true;
}

QStringList EditLock::takeIds()
{
    m_heartbeat->stop();
    m_held = false;
    return m_ids;
}

void EditLock::release()
{
    m_heartbeat->stop();
    if (!m_held)
        return;
    m_held = false;
    QStringList remaining;
    for (const QString& id : std::as_const(m_ids))
        if (m_scene && m_scene->containsObject(id))
            remaining.append(id);
    if (m_scene)
        m_scene->unlockObjects(remaining);
}

void EditLock::heartbeat()
{
    if (m_held && m_sync)
        m_sync->lock(m_ids, this, [](const SyncClient::LockResult&) {}); // refreshes the TTL
}

} // namespace visio
