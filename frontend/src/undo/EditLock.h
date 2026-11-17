#pragma once
// Pessimistic lock held for the whole time a user edits objects in a dialog
// (rename, Font..., Shape Data, Connector Properties, colours, ...).
//
// Locked set = the edited objects + their immediate connections:
//   shape     -> the shape and every connector attached to it
//               (the server adds a container's descendants)
//   connector -> the connector and the two shapes it joins
// Other users see these objects as "Locked: <user>" and cannot edit, move or
// delete them until the edit ends. One LOCK message (ids sorted, CLAUDE.md
// rule 1), refreshed every 10 s (< 30 s server TTL) while the dialog is open.
//
// Ending the edit:
//   - cancel / no change: the destructor (or release()) unlocks everything;
//   - save: pass takeIds() to UndoCoordinator::submit(cmd, adoptedLocks) so
//     the command reuses the held locks without a gap and releases them when
//     it finishes (successfully or not).

#include <QObject>
#include <QStringList>

class QTimer;

namespace visio {

class SyncClient;
class VisioScene;

class EditLock : public QObject {
    Q_OBJECT
public:
    EditLock(VisioScene* scene, SyncClient* sync, QObject* parent = nullptr);
    ~EditLock() override;

    // Objects to lock for editing `targets` (targets + immediate connections, sorted).
    static QStringList lockSetFor(const VisioScene* scene, const QStringList& targets);

    // Blocks (nested event loop, max ~5 s) until the server answered. On failure
    // returns false and a user-readable reason (e.g. "locked by User_B").
    bool acquire(const QStringList& targets, QString* error);

    bool isHeld() const { return m_held; }
    QStringList ids() const { return m_ids; }

    // Hand the locks over to an UndoCoordinator command: stops the heartbeat
    // and makes this object forget them (no unlock on destruction).
    QStringList takeIds();
    void release(); // unlock now (idempotent)

private:
    void heartbeat();

    VisioScene* m_scene = nullptr; // not owned
    SyncClient* m_sync = nullptr;  // not owned
    QTimer* m_heartbeat = nullptr; // child
    QStringList m_ids;
    bool m_held = false;
};

} // namespace visio
