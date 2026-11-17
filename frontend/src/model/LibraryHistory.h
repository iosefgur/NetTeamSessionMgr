#pragma once
// Undo/redo for the per-user stencil library (Shapes pane), kept separate from
// the drawing's undo stack.
//
// Every library edit is a LibraryCommand: one category or item with its state
// before and after (an empty object = does not exist). Do / Undo / Redo send the
// CATEGORY_* / ITEM_* message that moves the server from one state to the other
// and only touch the QUndoStack after the server confirmed it (LIBRARY reply).
//
// Safety (the library analogue of CLAUDE.md rule 3): a step is applied only if
// the object still looks exactly like that step left it; otherwise it was
// changed elsewhere (another window / session of this user) and is refused.
// Updates also carry expected_version from the current library snapshot.

#include <QJsonObject>
#include <QObject>
#include <QUndoCommand>

class QUndoStack;

namespace visio {

class StencilLibrary;
class SyncClient;

class LibraryCommand : public QUndoCommand {
public:
    enum Kind { Category, Item };
    // scope: "personal" or "shared" (team-wide catalog).
    LibraryCommand(Kind kind, const QString& id, const QJsonObject& before, const QJsonObject& after,
                   const QString& text, const QString& scope = QStringLiteral("personal"));

    Kind kind() const { return m_kind; }
    QString objectId() const { return m_id; }
    QString scope() const { return m_scope; }
    QJsonObject before() const { return m_before; }
    QJsonObject after() const { return m_after; }
    void setBefore(const QJsonObject& s) { m_before = s; }
    void setAfter(const QJsonObject& s) { m_after = s; }

    // The server is the source of truth: the library model follows its LIBRARY
    // replies, so there is nothing to apply locally.
    void undo() override {}
    void redo() override {}

private:
    Kind m_kind;
    QString m_id;
    QString m_scope;
    QJsonObject m_before;
    QJsonObject m_after;
};

class LibraryHistory : public QObject {
    Q_OBJECT
public:
    LibraryHistory(StencilLibrary* library, SyncClient* sync, QObject* parent = nullptr);
    void setSharedLibrary(StencilLibrary* shared) { m_shared = shared; }
    StencilLibrary* library(const QString& scope) const;

    QUndoStack* stack() const { return m_stack; }
    bool isBusy() const { return m_busy; }
    bool canUndo() const;
    bool canRedo() const;

    // Comparable state of a category (with its items) or item; {} if absent.
    QJsonObject categoryState(const QString& id, const QString& scope = QStringLiteral("personal")) const;
    QJsonObject itemState(const QString& id, const QString& scope = QStringLiteral("personal")) const;
    QJsonObject state(LibraryCommand::Kind kind, const QString& id,
                      const QString& scope = QStringLiteral("personal")) const;

    // Takes ownership. Sends the change; pushes it on success, deletes it otherwise.
    void submit(LibraryCommand* cmd);

public slots:
    void undo();
    void redo();
    void clear(); // e.g. after reconnecting: the history no longer matches

signals:
    void statusMessage(const QString& message, int timeoutMs);
    void availabilityChanged();

private:
    enum class Step { Do, Undo, Redo };
    void run(LibraryCommand* cmd, Step step);
    QJsonObject transitionMessage(const LibraryCommand& cmd, const QJsonObject& from, const QJsonObject& to) const;

    StencilLibrary* m_library = nullptr; // personal, not owned
    StencilLibrary* m_shared = nullptr;  // team-wide, not owned
    SyncClient* m_sync = nullptr;        // not owned
    QUndoStack* m_stack = nullptr;       // child
    bool m_busy = false;
    bool m_clearPending = false; // clear() while a request referenced a command
};

} // namespace visio
