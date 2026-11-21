#pragma once
// Serialises all QUndoStack mutations behind asynchronous server round-trips.
//
// QUndoCommand::undo()/redo() are synchronous, so the stack is never driven
// directly by the UI. Instead every job runs:
//
//   1. plan = cmd->plan(direction); abort if plan.blockedReason
//   2. LOCK plan.lockIds (sorted) -> wait for LOCK_ACK (async)
//   3. client-side version preconditions (for DELETE, which has no expected_version)
//   4. CREATE / UPDATE(expected_version) / DELETE, awaiting each confirmation;
//      a DELETE answered with ERROR LOCK_REQUIRED locks the listed ids and retries once
//   5a. success: cmd->recordVersions(); stack->push()/undo()/redo() -> local apply; UNLOCK
//   5b. CONFLICT/ERROR/timeout: UNLOCK, status-bar message, stack untouched
//       (no local application, no global rollback)
//
// Only one job is in flight at a time; later requests queue behind it.

#include "undo/GraphCommands.h"

#include <QObject>
#include <QPointer>
#include <QSet>

#include <deque>
#include <memory>

class QUndoStack;

namespace visio {

class SyncClient;
class VisioScene;

class UndoCoordinator : public QObject {
    Q_OBJECT
public:
    UndoCoordinator(QUndoStack* stack, VisioScene* scene, SyncClient* sync, QObject* parent = nullptr);
    ~UndoCoordinator() override;

    // Executes cmd's Do plan, then pushes it onto the stack (which then owns it).
    // adoptedLocks: ids this client already holds for the command (an EditLock
    // handed over with takeIds()). They are not treated as "busy", are re-locked
    // together with the command's own ids, and are always released when the
    // command finishes or fails.
    void submit(std::unique_ptr<GraphCommand> cmd, const QStringList& adoptedLocks = {});
    void requestUndo();
    void requestRedo();
    // Drops queued jobs, invalidates the in-flight one and clears the stack.
    void reset();

    bool isBusy() const { return m_active != nullptr; }
    bool canUndo() const;
    bool canRedo() const;

signals:
    void busyChanged(bool busy);
    void statusMessage(const QString& message, int timeoutMs);
    void availabilityChanged();

private:
    struct Job {
        NetDirection direction = NetDirection::Do;
        std::unique_ptr<GraphCommand> owned; // Do only, until pushed
        QStringList adopted;                  // locks handed over by an EditLock
    };
    struct Active {
        NetDirection direction = NetDirection::Do;
        std::unique_ptr<GraphCommand> owned;
        GraphCommand* cmd = nullptr;
        NetPlan plan;
        QStringList lockedIds;
        QStringList adopted; // see submit()
        QHash<QString, int> versions;
        int createIdx = 0;      // next create to send
        int createsDone = 0;    // creates acknowledged
        int createsInFlight = 0;
        QVector<ObjectRecord> batchCreates; // CREATE_BATCH: plan.creates, parents before children
        int updateIdx = 0;       // next update to send
        int updatesDone = 0;     // updates acknowledged
        int updatesInFlight = 0;
        QSet<QString> updatingIds; // in flight: a second update of one id waits (its expected_version)
        bool deletesDone = false;
        int pageBeforeIdx = 0;
        int pageAfterIdx = 0;
    };

    void enqueue(Job job);
    void releaseLocks(); // lockedIds + adopted that still exist
    void pump();
    void start(Job job);
    void afterLock();
    void runNext();
    void sendDelete();
    void sendPageOp(const QJsonObject& op, bool before);
    void sendBatch(int from); // UPDATE_BATCH of plan.updates[from, from + chunk)
    void sendCreateBatch(int from); // CREATE_BATCH of batchCreates[from, from + chunk)
    void succeed();
    void fail(const QString& reason);
    void finish();
    QString verb() const;

    QPointer<QUndoStack> m_stack;
    QPointer<VisioScene> m_scene;
    QPointer<SyncClient> m_sync;
    std::deque<Job> m_queue;
    std::unique_ptr<Active> m_active;
    quint64 m_generation = 0; // stale async callbacks compare against this
    bool m_pumpScheduled = false;
};

} // namespace visio
