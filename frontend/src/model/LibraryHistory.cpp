#include "model/LibraryHistory.h"

#include "model/StencilLibrary.h"
#include "net/SyncClient.h"

#include <QJsonArray>
#include <QScopeGuard>
#include <QUndoStack>

namespace visio {

LibraryCommand::LibraryCommand(Kind kind, const QString& id, const QJsonObject& before, const QJsonObject& after,
                               const QString& text, const QString& scope)
    : m_kind(kind)
    , m_id(id)
    , m_scope(scope)
    , m_before(before)
    , m_after(after)
{
    setText(text);
}

LibraryHistory::LibraryHistory(StencilLibrary* library, SyncClient* sync, QObject* parent)
    : QObject(parent)
    , m_library(library)
    , m_sync(sync)
    , m_stack(new QUndoStack(this))
{
    connect(m_stack, &QUndoStack::indexChanged, this, &LibraryHistory::availabilityChanged);
}

bool LibraryHistory::canUndo() const { return !m_busy && m_stack->canUndo(); }
bool LibraryHistory::canRedo() const { return !m_busy && m_stack->canRedo(); }

void LibraryHistory::clear()
{
    if (m_busy) { // the in-flight callback still points at a command
        m_clearPending = true;
        return;
    }
    m_stack->clear();
    emit availabilityChanged();
}

StencilLibrary* LibraryHistory::library(const QString& scope) const
{
    return scope == QLatin1String("shared") ? m_shared : m_library;
}

QJsonObject LibraryHistory::categoryState(const QString& id, const QString& scope) const
{
    const StencilLibrary* lib = library(scope);
    const StencilCategory* c = lib ? lib->category(id) : nullptr;
    if (!c)
        return {};
    QJsonObject o = c->toJson(true);
    QJsonArray items;
    for (const QJsonValue& v : o.value(QStringLiteral("items")).toArray()) {
        QJsonObject it = v.toObject();
        it.remove(QStringLiteral("category_id")); // implied by the enclosing category
        items.append(it);
    }
    o.insert(QStringLiteral("items"), items);
    return o;
}

QJsonObject LibraryHistory::itemState(const QString& id, const QString& scope) const
{
    const StencilLibrary* lib = library(scope);
    const StencilItem* it = lib ? lib->item(id) : nullptr;
    return it ? it->toJson() : QJsonObject();
}

QJsonObject LibraryHistory::state(LibraryCommand::Kind kind, const QString& id, const QString& scope) const
{
    return kind == LibraryCommand::Category ? categoryState(id, scope) : itemState(id, scope);
}

QJsonObject LibraryHistory::transitionMessage(const LibraryCommand& cmd, const QJsonObject& from,
                                              const QJsonObject& to) const
{
    const bool category = cmd.kind() == LibraryCommand::Category;
    const QString id = cmd.objectId();
    const StencilLibrary* lib = library(cmd.scope());
    QJsonObject msg{{QStringLiteral("scope"), cmd.scope()}};
    if (to.isEmpty()) { // -> absent
        msg.insert(QStringLiteral("action"), category ? QStringLiteral("CATEGORY_DELETE") : QStringLiteral("ITEM_DELETE"));
        msg.insert(QStringLiteral("id"), id);
        return msg;
    }
    if (category) {
        QJsonObject cat = to;
        msg.insert(QStringLiteral("action"), QStringLiteral("CATEGORY_UPSERT"));
        if (!from.isEmpty()) { // rename / reorder only: the server rejects items on an update
            cat.remove(QStringLiteral("items"));
            if (const StencilCategory* c = lib ? lib->category(id) : nullptr)
                msg.insert(QStringLiteral("expected_version"), c->version);
        }
        msg.insert(QStringLiteral("category"), cat); // from empty: re-create with all of its items
        return msg;
    }
    msg.insert(QStringLiteral("action"), QStringLiteral("ITEM_UPSERT"));
    msg.insert(QStringLiteral("item"), to);
    if (!from.isEmpty())
        if (const StencilItem* it = lib ? lib->item(id) : nullptr)
            msg.insert(QStringLiteral("expected_version"), it->version);
    return msg;
}

void LibraryHistory::submit(LibraryCommand* cmd)
{
    if (!cmd)
        return;
    run(cmd, Step::Do);
}

void LibraryHistory::undo()
{
    if (!canUndo())
        return;
    run(static_cast<LibraryCommand*>(const_cast<QUndoCommand*>(m_stack->command(m_stack->index() - 1))), Step::Undo);
}

void LibraryHistory::redo()
{
    if (!canRedo())
        return;
    run(static_cast<LibraryCommand*>(const_cast<QUndoCommand*>(m_stack->command(m_stack->index()))), Step::Redo);
}

void LibraryHistory::run(LibraryCommand* cmd, Step step)
{
    const QString verb = step == Step::Undo   ? tr("Undo %1").arg(cmd->text())
                         : step == Step::Redo ? tr("Redo %1").arg(cmd->text())
                                              : cmd->text();
    auto abort = [this, cmd, step, verb](const QString& why) {
        emit statusMessage(tr("Not saved: %1 (%2)").arg(verb, why), 7000);
        if (step == Step::Do)
            delete cmd; // never pushed
    };
    if (m_busy) {
        abort(tr("another library change is still in progress"));
        return;
    }
    const QJsonObject from = step == Step::Undo ? cmd->after() : cmd->before();
    const QJsonObject to = step == Step::Undo ? cmd->before() : cmd->after();
    if (!library(cmd->scope())) {
        abort(tr("library not available"));
        return;
    }
    if (state(cmd->kind(), cmd->objectId(), cmd->scope()) != from) {
        abort(step == Step::Do ? tr("the library changed meanwhile; please retry")
                               : tr("it was changed elsewhere after this step"));
        return;
    }
    if (from == to) { // nothing to send (e.g. a dialog closed without changes)
        if (step == Step::Do)
            delete cmd;
        return;
    }

    m_busy = true;
    emit availabilityChanged();
    const int req = m_sync->sendLibraryOp(
        transitionMessage(*cmd, from, to), this,
        [this, cmd, step, abort, verb](const SyncClient::OpResult& r) {
            m_busy = false;
            const auto finishClear = qScopeGuard([this] {
                if (m_clearPending) {
                    m_clearPending = false;
                    clear();
                }
            });
            if (!r.success) {
                abort(r.errorCode == QLatin1String("CONFLICT") ? tr("it was changed elsewhere; library reloaded")
                                                               : QStringLiteral("%1 %2").arg(r.errorCode, r.message));
                emit availabilityChanged();
                return;
            }
            // Re-read the confirmed state (the LIBRARY reply already updated the
            // model), so later checks compare server data with server data.
            const QJsonObject now = state(cmd->kind(), cmd->objectId(), cmd->scope());
            switch (step) {
            case Step::Do:
                cmd->setAfter(now);
                m_stack->push(cmd); // redo() is a no-op
                break;
            case Step::Undo:
                cmd->setBefore(now);
                m_stack->undo();
                break;
            case Step::Redo:
                cmd->setAfter(now);
                m_stack->redo();
                break;
            }
            emit statusMessage(tr("Saved: %1").arg(verb), 4000);
            emit availabilityChanged();
        });
    Q_UNUSED(req); // with a callback a req_id is always returned; failures arrive via the callback
}

} // namespace visio
