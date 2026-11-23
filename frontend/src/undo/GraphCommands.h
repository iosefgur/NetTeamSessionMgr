#pragma once
// QUndoCommand deltas (CLAUDE.md rule 3). Each command is split in two halves:
//  - plan(direction): the network work (ids to LOCK, CREATE/UPDATE/DELETE
//    messages, expected versions). Executed asynchronously by UndoCoordinator.
//  - undo()/redo(): purely local, idempotent application of the delta. Only
//    called by UndoCoordinator (through QUndoStack) AFTER the server confirmed
//    the plan, so a CONFLICT never touches local state.

#include "model/GraphTypes.h"

#include <QHash>
#include <QPointF>
#include <QPointer>
#include <QStringList>
#include <QUndoCommand>
#include <QVector>

namespace visio {

class VisioScene;

enum class NetDirection { Do, Undo, Redo };

struct NetPlan {
    struct Update {
        QString id;
        QJsonObject properties;
        int expectedVersion = kCurrentVersion; // 0: omit expected_version
    };
    // expected_version = the version this client knows when the UPDATE is sent
    // (after LOCK_ACK), so the server still rejects writes we have not seen yet.
    static constexpr int kCurrentVersion = -1;
    QString blockedReason;                  // non-empty: abort before touching the server
    QStringList lockIds;                    // sorted before LOCK
    // Rule 3 precondition, checked after LOCK_ACK: (id, version this command
    // produced). Fails if another user wrote `id` after that version. Our own
    // later writes (other commands, their undo, drags) do not block.
    QVector<QPair<QString, int>> ownSince;
    QVector<ObjectRecord> creates;          // sent in order, each awaited
    QVector<Update> updates;                // sent in order, each awaited
    QStringList deletes;                    // one DELETE message
    // Page messages (PAGE_UPSERT / PAGE_DELETE with req_id added by the coordinator):
    // "before" ones run first (re-create a page before its objects), "after" ones
    // last (delete a page once its objects are gone). Each is awaited.
    QVector<QJsonObject> pageOpsBefore;
    QVector<QJsonObject> pageOpsAfter;

    bool isEmpty() const
    {
        return lockIds.isEmpty() && creates.isEmpty() && updates.isEmpty() && deletes.isEmpty() &&
               pageOpsBefore.isEmpty() && pageOpsAfter.isEmpty();
    }
};

class GraphCommand : public QUndoCommand {
public:
    GraphCommand(VisioScene* scene, const QString& text);
    virtual NetPlan plan(NetDirection direction) const = 0;
    // Called with the server-assigned versions after a successful plan.
    virtual void recordVersions(NetDirection direction, const QHash<QString, int>& versions) = 0;
    // The plan was refused or aborted (nothing was applied locally by the command).
    virtual void onFailed(NetDirection) {}

protected:
    QPointer<VisioScene> m_scene;
};

// Node moved by a drag. Do is already committed by the drag protocol.
class MoveNodeCommand : public GraphCommand {
public:
    MoveNodeCommand(VisioScene* scene, const QString& id, const QPointF& from, const QPointF& to, int versionAfter);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;

private:
    QString m_id;
    QPointF m_from;
    QPointF m_to;
    int m_version; // version produced by this command's most recent application
};

// Several nodes moved together by one drag (selection / group). Do is already
// committed by the drag protocol; undo / redo lock all of them (sorted) together.
class MoveNodesCommand : public GraphCommand {
public:
    using Move = NodeMove; // version: produced by the most recent application
    MoveNodesCommand(VisioScene* scene, QVector<Move> moves);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;

private:
    QVector<Move> m_moves;
};

// Generic property delta (rename, collapse, waypoints / reset routing).
class PropertyCommand : public GraphCommand {
public:
    // appliedVersion >= 0: the Do was already committed (e.g. a resize drag) at that version.
    PropertyCommand(VisioScene* scene, const QString& id, const QJsonObject& before, const QJsonObject& after,
                    const QString& text, int appliedVersion = -1);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;

private:
    QString m_id;
    QJsonObject m_before;
    QJsonObject m_after;
    int m_version = 0;
    bool m_applied = false; // Do already committed
};

// Property deltas on several objects in one undo step (align, distribute,
// z-order, style). All ids are locked together (sorted) before the UPDATEs.
class MultiPropertyCommand : public GraphCommand {
public:
    struct Change {
        QString id;
        QJsonObject before;
        QJsonObject after;
    };
    MultiPropertyCommand(VisioScene* scene, QVector<Change> changes, const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void onFailed(NetDirection direction) override;
    void undo() override;
    void redo() override;
    bool isEmpty() const { return m_changes.isEmpty(); }
    // The objects already show the Do state (a drop into a container): a refused Do
    // shows the server-confirmed properties again.
    void setRevertOnFailedDo(bool on) { m_revertOnFailedDo = on; }

private:
    QVector<Change> m_changes;
    QHash<QString, int> m_versions;
    bool m_revertOnFailedDo = false;
};

// Creation of one or more objects (stencil drop, new connector).
class CreateObjectsCommand : public GraphCommand {
public:
    CreateObjectsCommand(VisioScene* scene, const QVector<ObjectRecord>& records, const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;

private:
    QStringList ids() const;
    QVector<ObjectRecord> m_records; // parents before children, nodes before edges
};

// Objects replaced by others in one step: the new ones are created, then the old
// ones deleted (undo: the reverse). Used to re-attach a connector end - the server
// keeps a connector's ends fixed, so the connector is re-created with new ends and
// the same properties.
class ReplaceObjectsCommand : public GraphCommand {
public:
    ReplaceObjectsCommand(VisioScene* scene, QVector<ObjectRecord> oldRecords, QVector<ObjectRecord> newRecords,
                          const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;

private:
    static QStringList idsOf(const QVector<ObjectRecord>& records);
    QVector<ObjectRecord> m_old;
    QVector<ObjectRecord> m_new;
};

// Deletion of objects (+ server cascade). Undo re-creates the snapshot.
class DeleteObjectsCommand : public GraphCommand {
public:
    DeleteObjectsCommand(VisioScene* scene, const QStringList& rootIds, const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;
    bool isValid() const { return !m_snapshot.isEmpty(); }

private:
    QStringList snapshotIds() const;
    QStringList m_rootIds;
    QVector<ObjectRecord> m_snapshot; // full closure at deletion time
};

} // namespace visio
