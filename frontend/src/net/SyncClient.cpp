#include "net/SyncClient.h"

#include <QDebug>
#include <QJsonDocument>
#include <QTimer>

#include <algorithm>

namespace visio {

namespace {
constexpr int kLockTimeoutMs = 8000;
constexpr int kOpTimeoutMs = 10000;
// Server close codes 4000-4999 are final for this session (4401 not logged in,
// 4409 already connected from another client, 4000 replaced): never auto-reconnect.
bool isSessionRefused(int closeCode) { return closeCode >= 4000 && closeCode <= 4999; }
constexpr int kMaxReconnectDelayMs = 15000;
} // namespace

SyncClient::SyncClient(QObject* parent)
    : QObject(parent)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    connect(m_socket, &QWebSocket::connected, this, [this] {
        m_reconnectDelayMs = 1000;
        qInfo().noquote() << "[sync] connected to" << m_url.toString();
        emit connected();
    });
    connect(m_socket, &QWebSocket::disconnected, this, &SyncClient::onSocketDisconnected);
    connect(m_socket, &QWebSocket::textMessageReceived, this, &SyncClient::onTextMessage);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        emit connectionError(m_socket->errorString());
    });
#else
    connect(m_socket, qOverload<QAbstractSocket::SocketError>(&QWebSocket::error), this,
            [this](QAbstractSocket::SocketError) { emit connectionError(m_socket->errorString()); });
#endif
}

SyncClient::~SyncClient()
{
    m_wantOpen = false;
    // Do not invoke callbacks during destruction; receivers may already be gone.
    m_locks.clear();
    m_ops.clear();
}

void SyncClient::open(const QUrl& serverBase, const QString& userId, const QString& token)
{
    m_userId = userId;
    m_token = token;
    QUrl url = serverBase;
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    url.setPath(path + QStringLiteral("/ws/") + userId);
    m_url = url;
    m_wantOpen = true;
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort();
    qInfo().noquote() << "[sync] connecting to" << m_url.toString();
    m_socket->open(request()); // asynchronous
}

QNetworkRequest SyncClient::request() const
{
    QNetworkRequest req(m_url);
    if (!m_token.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    return req;
}

void SyncClient::close()
{
    m_wantOpen = false;
    m_socket->close();
}

bool SyncClient::isConnected() const { return m_socket->state() == QAbstractSocket::ConnectedState; }

QStringList SyncClient::sortedUnique(QStringList ids)
{
    // CLAUDE.md rule 1 / skill: lock lists are sorted lexicographically (server
    // sorts again; ids are canonical lowercase UUID strings).
    for (QString& id : ids)
        id = id.toLower();
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

void SyncClient::requestLibrary(const QString& scope)
{
    send(QJsonObject{{QStringLiteral("action"), QStringLiteral("LIBRARY_GET")},
                     {QStringLiteral("req_id"), nextReqId()},
                     {QStringLiteral("scope"), scope}});
}

void SyncClient::requestRules()
{
    send(QJsonObject{{QStringLiteral("action"), QStringLiteral("RULES_GET")}, {QStringLiteral("req_id"), nextReqId()}});
}

void SyncClient::requestPages()
{
    send(QJsonObject{{QStringLiteral("action"), QStringLiteral("PAGES_GET")}, {QStringLiteral("req_id"), nextReqId()}});
}

int SyncClient::sendPageOp(QJsonObject msg, QObject* context, OpCallback cb)
{
    return sendLibraryOp(std::move(msg), context, std::move(cb)); // same request/reply handling
}

int SyncClient::sendRuleOp(QJsonObject msg, QObject* context, OpCallback cb)
{
    return sendLibraryOp(std::move(msg), context, std::move(cb)); // same request/reply handling
}

int SyncClient::sendLibraryOp(QJsonObject msg, QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    msg.insert(QStringLiteral("req_id"), reqId);
    if (cb)
        m_ops.insert(reqId, PendingOp{OpKind::Library, context, context != nullptr, std::move(cb), QString()});
    if (!send(msg)) {
        if (!m_ops.contains(reqId)) {
            emit serverError(QStringLiteral("DISCONNECTED"), tr("not connected; change not saved"), {});
            return 0;
        }
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("not connected; change not saved");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    if (m_ops.contains(reqId))
        armTimeout(reqId, kOpTimeoutMs);
    return reqId;
}

bool SyncClient::send(const QJsonObject& msg)
{
    if (!isConnected())
        return false;
    m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
    return true;
}

void SyncClient::armTimeout(int reqId, int ms)
{
    QTimer::singleShot(ms, this, [this, reqId] { onTimeout(reqId); });
}

int SyncClient::lock(QStringList ids, QObject* context, LockCallback cb)
{
    const int reqId = nextReqId();
    ids = sortedUnique(ids);
    m_locks.insert(reqId, PendingLock{context, context != nullptr, std::move(cb)});
    QJsonObject msg{{QStringLiteral("action"), QStringLiteral("LOCK")},
                    {QStringLiteral("req_id"), reqId},
                    {QStringLiteral("ids"), QJsonArray::fromStringList(ids)}};
    if (ids.isEmpty() || !send(msg)) {
        // Deliver the failure asynchronously so callers see uniform behaviour.
        QTimer::singleShot(0, this, [this, reqId, ids] {
            LockResult r;
            r.ids = ids;
            r.reason = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveLock(reqId, r);
        });
        return reqId;
    }
    armTimeout(reqId, kLockTimeoutMs);
    return reqId;
}

QJsonObject SyncClient::createFields(const ObjectRecord& record)
{
    QJsonObject o{{QStringLiteral("id"), record.id},
                  {QStringLiteral("object_type"), record.objectType},
                  {QStringLiteral("parent_id"),
                   record.parentId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(record.parentId)},
                  {QStringLiteral("properties"), record.properties}};
    if (record.isEdge()) {
        o.insert(QStringLiteral("source_node_id"), record.endpoints.sourceNodeId);
        o.insert(QStringLiteral("target_node_id"), record.endpoints.targetNodeId);
        o.insert(QStringLiteral("source_port"), record.endpoints.sourcePort);
        o.insert(QStringLiteral("target_port"), record.endpoints.targetPort);
    }
    return o;
}

int SyncClient::create(const ObjectRecord& record, QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    PendingOp op{OpKind::Create, context, context != nullptr, std::move(cb), record.id};
    m_ops.insert(reqId, op);

    QJsonObject msg = createFields(record);
    msg.insert(QStringLiteral("action"), QStringLiteral("CREATE"));
    msg.insert(QStringLiteral("req_id"), reqId);
    if (!send(msg)) {
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    armTimeout(reqId, kOpTimeoutMs);
    return reqId;
}

int SyncClient::createBatch(const QVector<ObjectRecord>& records, QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    m_ops.insert(reqId, PendingOp{OpKind::CreateBatch, context, context != nullptr, std::move(cb), QString()});
    QJsonArray items;
    for (const ObjectRecord& record : records)
        items.append(createFields(record));
    const QJsonObject msg{{QStringLiteral("action"), QStringLiteral("CREATE_BATCH")},
                          {QStringLiteral("req_id"), reqId},
                          {QStringLiteral("items"), items}};
    if (records.isEmpty() || !send(msg)) {
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    armTimeout(reqId, kOpTimeoutMs + int(records.size()) * 5); // big batches take a little longer
    return reqId;
}

// v1.13: the client-only "@parent" key becomes the message's "parent_id" ("" -> null).
static void putPropertiesAndParent(QJsonObject& msg, QJsonObject properties)
{
    if (properties.contains(kParentKey)) {
        const QString parent = properties.take(kParentKey).toString();
        msg.insert(QStringLiteral("parent_id"), parent.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(parent));
    }
    msg.insert(QStringLiteral("properties"), properties);
}

int SyncClient::update(const QString& id, const QJsonObject& properties, std::optional<int> expectedVersion,
                       QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    m_ops.insert(reqId, PendingOp{OpKind::Update, context, context != nullptr, std::move(cb), id});

    QJsonObject msg{{QStringLiteral("action"), QStringLiteral("UPDATE")},
                    {QStringLiteral("req_id"), reqId},
                    {QStringLiteral("id"), id}};
    putPropertiesAndParent(msg, properties);
    if (expectedVersion)
        msg.insert(QStringLiteral("expected_version"), *expectedVersion);
    if (!send(msg)) {
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    m_updateFifo[id].append(reqId);
    armTimeout(reqId, kOpTimeoutMs);
    return reqId;
}

int SyncClient::updateBatch(const QVector<BatchItem>& items, QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    PendingOp op{OpKind::Batch, context, context != nullptr, std::move(cb), QString()};
    QJsonArray arr;
    for (const BatchItem& item : items) {
        QJsonObject o{{QStringLiteral("id"), item.id}};
        putPropertiesAndParent(o, item.properties);
        if (item.expectedVersion)
            o.insert(QStringLiteral("expected_version"), *item.expectedVersion);
        arr.append(o);
        op.batchIds.append(item.id);
    }
    m_ops.insert(reqId, op);
    const QJsonObject msg{{QStringLiteral("action"), QStringLiteral("UPDATE_BATCH")},
                          {QStringLiteral("req_id"), reqId},
                          {QStringLiteral("items"), arr}};
    if (!send(msg)) {
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    for (const BatchItem& item : items) // own echoes are recognised like single UPDATEs
        m_updateFifo[item.id].append(reqId);
    armTimeout(reqId, kOpTimeoutMs + int(items.size()) * 5); // big batches take a little longer
    return reqId;
}

int SyncClient::remove(QStringList ids, QObject* context, OpCallback cb)
{
    const int reqId = nextReqId();
    ids = sortedUnique(ids);
    m_ops.insert(reqId, PendingOp{OpKind::Delete, context, context != nullptr, std::move(cb), QString()});
    QJsonObject msg{{QStringLiteral("action"), QStringLiteral("DELETE")},
                    {QStringLiteral("req_id"), reqId},
                    {QStringLiteral("ids"), QJsonArray::fromStringList(ids)}};
    if (ids.isEmpty() || !send(msg)) {
        QTimer::singleShot(0, this, [this, reqId] {
            OpResult r;
            r.errorCode = QStringLiteral("DISCONNECTED");
            r.message = tr("Not connected to the server");
            resolveOp(reqId, r);
        });
        return reqId;
    }
    m_deleteFifo.append(reqId);
    armTimeout(reqId, kOpTimeoutMs);
    return reqId;
}

void SyncClient::unlock(QStringList ids)
{
    ids = sortedUnique(ids);
    if (ids.isEmpty())
        return;
    send(QJsonObject{{QStringLiteral("action"), QStringLiteral("UNLOCK")},
                     {QStringLiteral("req_id"), nextReqId()},
                     {QStringLiteral("ids"), QJsonArray::fromStringList(ids)}});
}

int SyncClient::pendingUpdateCount(const QString& id) const
{
    const auto it = m_updateFifo.constFind(id);
    return it == m_updateFifo.constEnd() ? 0 : static_cast<int>(it->size());
}

// ---------------------------------------------------------------------------
// Resolution helpers
// ---------------------------------------------------------------------------

void SyncClient::resolveLock(int reqId, const LockResult& result)
{
    const auto it = m_locks.find(reqId);
    if (it == m_locks.end()) {
        // Late success for an abandoned request: give the locks back.
        if (result.success && !result.ids.isEmpty())
            unlock(result.ids);
        return;
    }
    PendingLock pending = it.value();
    m_locks.erase(it);
    if (pending.hadContext && pending.context.isNull()) {
        if (result.success)
            unlock(result.ids);
        return;
    }
    if (pending.cb)
        pending.cb(result);
}

void SyncClient::dropFromQueues(int reqId, const PendingOp& op)
{
    if (op.kind == OpKind::Batch) {
        for (const QString& id : op.batchIds) {
            auto it = m_updateFifo.find(id);
            if (it != m_updateFifo.end()) {
                it->removeAll(reqId);
                if (it->isEmpty())
                    m_updateFifo.erase(it);
            }
        }
    } else if (op.kind == OpKind::Update) {
        auto it = m_updateFifo.find(op.id);
        if (it != m_updateFifo.end()) {
            it->removeAll(reqId);
            if (it->isEmpty())
                m_updateFifo.erase(it);
        }
    } else if (op.kind == OpKind::Delete) {
        m_deleteFifo.removeAll(reqId);
    }
}

bool SyncClient::resolveOp(int reqId, const OpResult& result)
{
    const auto it = m_ops.find(reqId);
    if (it == m_ops.end())
        return false;
    PendingOp op = it.value();
    m_ops.erase(it);
    dropFromQueues(reqId, op);
    if (!result.success && !op.cb && !result.conflict && !result.errorCode.isEmpty()) {
        // Fire-and-forget request (e.g. throttled drag UPDATE) failed: surface it.
        emit serverError(result.errorCode, result.message, result.errorIds);
    }
    if (op.hadContext && op.context.isNull())
        return true;
    if (op.cb)
        op.cb(result);
    return true;
}

void SyncClient::onTimeout(int reqId)
{
    if (m_locks.contains(reqId)) {
        LockResult r;
        r.reason = QStringLiteral("TIMEOUT");
        r.message = tr("Timed out waiting for LOCK_ACK");
        resolveLock(reqId, r);
        return;
    }
    if (m_ops.contains(reqId)) {
        OpResult r;
        r.errorCode = QStringLiteral("TIMEOUT");
        r.message = tr("Timed out waiting for the server");
        resolveOp(reqId, r);
    }
}

void SyncClient::failAllPending(const QString& code, const QString& message)
{
    const QList<int> lockIds = m_locks.keys();
    for (int id : lockIds) {
        LockResult r;
        r.reason = code;
        r.message = message;
        resolveLock(id, r);
    }
    const QList<int> opIds = m_ops.keys();
    for (int id : opIds) {
        OpResult r;
        r.errorCode = code;
        r.message = message;
        resolveOp(id, r);
    }
    m_updateFifo.clear();
    m_deleteFifo.clear();
}

void SyncClient::onSocketDisconnected()
{
    qInfo().noquote() << "[sync] disconnected:" << m_socket->closeReason();
    failAllPending(QStringLiteral("DISCONNECTED"), tr("Connection to the server was lost"));
    const bool authRefused = isSessionRefused(static_cast<int>(m_socket->closeCode()));
    if (authRefused)
        m_wantOpen = false; // retrying with the same token cannot succeed
    emit disconnected();
    if (authRefused) {
        const QString reason = m_socket->closeReason();
        emit authenticationRequired(reason.isEmpty() ? tr("login required") : reason);
    } else if (m_wantOpen) {
        scheduleReconnect();
    }
}

void SyncClient::scheduleReconnect()
{
    const int delay = m_reconnectDelayMs;
    m_reconnectDelayMs = std::min(m_reconnectDelayMs * 2, kMaxReconnectDelayMs);
    QTimer::singleShot(delay, this, [this] {
        if (m_wantOpen && m_socket->state() == QAbstractSocket::UnconnectedState) {
            qInfo().noquote() << "[sync] reconnecting to" << m_url.toString();
            m_socket->open(request());
        }
    });
}

// ---------------------------------------------------------------------------
// Incoming events
// ---------------------------------------------------------------------------

std::optional<int> SyncClient::reqIdOf(const QJsonObject& msg)
{
    const QJsonValue v = msg.value(QStringLiteral("req_id"));
    if (v.isDouble())
        return v.toInt();
    if (v.isString()) {
        bool ok = false;
        const int n = v.toString().toInt(&ok);
        if (ok)
            return n;
    }
    return std::nullopt;
}

QStringList SyncClient::stringList(const QJsonValue& v)
{
    QStringList out;
    const QJsonArray arr = v.toArray();
    out.reserve(arr.size());
    for (const QJsonValue& e : arr)
        if (e.isString())
            out.append(e.toString());
    return out;
}

void SyncClient::onTextMessage(const QString& text)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning().noquote() << "[sync] malformed message ignored:" << err.errorString();
        return;
    }
    const QJsonObject msg = doc.object();
    const QString event = msg.value(QStringLiteral("event")).toString();

    if (event == QLatin1String("INIT_GRAPH")) {
        if (msg.contains(QStringLiteral("pages"))) // v1.8: pages first, so objects land on their page
            emit pagesReceived(msg.value(QStringLiteral("pages")).toArray());
        emit initGraph(msg.value(QStringLiteral("objects")).toArray(), msg.value(QStringLiteral("edges")).toArray());
    } else if (event == QLatin1String("LOCK_ACK")) {
        handleLockAck(msg);
    } else if (event == QLatin1String("OBJECT_LOCKED")) {
        emit objectsLocked(stringList(msg.value(QStringLiteral("ids"))),
                           jsonString(msg.value(QStringLiteral("locked_by"))));
    } else if (event == QLatin1String("OBJECT_UNLOCKED")) {
        emit objectsUnlocked(stringList(msg.value(QStringLiteral("ids"))));
    } else if (event == QLatin1String("OBJECT_UPDATED")) {
        handleUpdated(msg);
    } else if (event == QLatin1String("UPDATE_BATCH_ACK")) {
        if (const auto reqId = reqIdOf(msg)) {
            OpResult r;
            r.success = true;
            const QJsonObject versions = msg.value(QStringLiteral("versions")).toObject();
            for (auto it = versions.constBegin(); it != versions.constEnd(); ++it)
                r.versions.insert(it.key(), it.value().toInt());
            resolveOp(*reqId, r);
        }
    } else if (event == QLatin1String("CONFLICT")) {
        handleConflict(msg);
    } else if (event == QLatin1String("OBJECT_CREATED")) {
        handleCreated(msg);
    } else if (event == QLatin1String("OBJECTS_CREATED")) {
        handleObjectsCreated(msg);
    } else if (event == QLatin1String("OBJECT_DELETED")) {
        handleDeleted(msg);
    } else if (event == QLatin1String("LIBRARY")) {
        emit libraryReceived(msg.value(QStringLiteral("categories")).toArray(),
                             msg.value(QStringLiteral("scope")).toString(QStringLiteral("personal")));
        // Resolve after the model was updated. After a CONFLICT the ERROR (same
        // req_id) already resolved the op, so this reload finds nothing.
        if (const auto reqId = reqIdOf(msg)) {
            OpResult r;
            r.success = true;
            resolveOp(*reqId, r);
        }
    } else if (event == QLatin1String("PAGES")) {
        emit pagesReceived(msg.value(QStringLiteral("pages")).toArray());
        if (const auto reqId = reqIdOf(msg)) {
            OpResult r;
            r.success = true;
            resolveOp(*reqId, r);
        }
    } else if (event == QLatin1String("RULES")) {
        emit rulesReceived(msg.value(QStringLiteral("rules")).toArray());
        if (const auto reqId = reqIdOf(msg)) {
            OpResult r;
            r.success = true;
            resolveOp(*reqId, r);
        }
    } else if (event == QLatin1String("ERROR")) {
        handleError(msg);
    } else {
        qInfo().noquote() << "[sync] ignoring unknown event" << event;
    }
}

void SyncClient::handleLockAck(const QJsonObject& msg)
{
    LockResult r;
    r.success = msg.value(QStringLiteral("success")).toBool();
    r.ids = stringList(msg.value(QStringLiteral("ids")));
    r.lockedBy = jsonString(msg.value(QStringLiteral("locked_by")));
    r.reason = jsonString(msg.value(QStringLiteral("reason")));
    r.message = jsonString(msg.value(QStringLiteral("message")));
    const auto reqId = reqIdOf(msg);
    if (!reqId) {
        qWarning() << "[sync] LOCK_ACK without req_id";
        if (r.success)
            unlock(r.ids);
        return;
    }
    resolveLock(*reqId, r);
}

void SyncClient::handleUpdated(const QJsonObject& msg)
{
    const QString id = jsonString(msg.value(QStringLiteral("id")));
    QJsonObject props = msg.value(QStringLiteral("properties")).toObject();
    if (msg.contains(QStringLiteral("parent_id"))) // v1.13: the scene re-parents on a change
        props.insert(kParentKey, jsonString(msg.value(QStringLiteral("parent_id"))));
    const int version = msg.value(QStringLiteral("version")).toInt();
    const QString by = jsonString(msg.value(QStringLiteral("updated_by")));

    // Pop our own oldest outstanding UPDATE for this id *before* emitting so
    // listeners see an accurate pendingUpdateCount().
    if (!by.isEmpty() && by == m_userId) {
        auto it = m_updateFifo.find(id);
        if (it != m_updateFifo.end() && !it->isEmpty()) {
            const int reqId = it->first();
            const auto op = m_ops.find(reqId);
            if (op != m_ops.end() && op->kind == OpKind::Batch) {
                // One object of a batch: listeners still see it pending (the undo
                // command applies the whole batch locally on the ACK), then it is not.
                emit objectUpdated(id, props, version, by);
                auto again = m_updateFifo.find(id);
                if (again != m_updateFifo.end()) {
                    again->removeAll(reqId);
                    if (again->isEmpty())
                        m_updateFifo.erase(again);
                }
                if (const auto stillOp = m_ops.find(reqId); stillOp != m_ops.end())
                    stillOp->batchIds.removeOne(id);
                return;
            } else {
                OpResult r;
                r.success = true;
                r.version = version;
                r.properties = props;
                resolveOp(reqId, r);
            }
        }
    }
    emit objectUpdated(id, props, version, by);
}

void SyncClient::handleConflict(const QJsonObject& msg)
{
    const QString id = jsonString(msg.value(QStringLiteral("id")));
    const int current = msg.value(QStringLiteral("current_version")).toInt();
    const QJsonObject props = msg.value(QStringLiteral("current_properties")).toObject();
    if (const auto reqId = reqIdOf(msg)) {
        OpResult r;
        r.conflict = true;
        r.version = current;
        r.properties = props;
        r.errorCode = QStringLiteral("CONFLICT");
        r.message = tr("Version conflict on %1: expected v%2, server has v%3")
                        .arg(id)
                        .arg(msg.value(QStringLiteral("expected_version")).toInt())
                        .arg(current);
        resolveOp(*reqId, r);
    }
    emit conflictReceived(id, current, props);
}

void SyncClient::handleCreated(const QJsonObject& msg)
{
    const QJsonObject object = msg.value(QStringLiteral("object")).toObject();
    const QJsonValue edgeVal = msg.value(QStringLiteral("edge"));
    const QJsonObject edge = edgeVal.isObject() ? edgeVal.toObject() : QJsonObject();
    const QString by = jsonString(msg.value(QStringLiteral("created_by")));
    if (by == m_userId) {
        if (const auto reqId = reqIdOf(msg)) {
            OpResult r;
            r.success = true;
            r.version = object.value(QStringLiteral("version")).toInt(1);
            r.properties = object.value(QStringLiteral("properties")).toObject();
            resolveOp(*reqId, r);
        }
    }
    emit objectCreated(object, edge, by);
}

void SyncClient::handleObjectsCreated(const QJsonObject& msg)
{
    const QJsonArray objects = msg.value(QStringLiteral("objects")).toArray();
    const QString by = jsonString(msg.value(QStringLiteral("created_by")));
    // Applied first (the whole batch at once), then the request resolves: the
    // undo step's local application then finds everything in place.
    emit objectsCreated(objects, by);
    if (by != m_userId)
        return;
    if (const auto reqId = reqIdOf(msg)) {
        OpResult r;
        r.success = true;
        for (const QJsonValue& v : objects) {
            const QJsonObject o = v.toObject().value(QStringLiteral("object")).toObject();
            r.versions.insert(jsonString(o.value(QStringLiteral("id"))), o.value(QStringLiteral("version")).toInt(1));
        }
        resolveOp(*reqId, r);
    }
}

void SyncClient::handleDeleted(const QJsonObject& msg)
{
    const QStringList ids = stringList(msg.value(QStringLiteral("ids")));
    const QString by = jsonString(msg.value(QStringLiteral("deleted_by")));
    if (by == m_userId && !m_deleteFifo.isEmpty()) {
        OpResult r;
        r.success = true;
        resolveOp(m_deleteFifo.first(), r);
    }
    emit objectsDeleted(ids, by);
}

void SyncClient::handleError(const QJsonObject& msg)
{
    const QString code = jsonString(msg.value(QStringLiteral("code")));
    const QString message = jsonString(msg.value(QStringLiteral("message")));
    const QStringList ids = stringList(msg.value(QStringLiteral("ids")));
    qWarning().noquote() << "[sync] ERROR" << code << jsonString(msg.value(QStringLiteral("action"))) << message;

    if (const auto reqId = reqIdOf(msg)) {
        if (m_locks.contains(*reqId)) {
            LockResult r;
            r.reason = code;
            r.message = message;
            resolveLock(*reqId, r);
            return;
        }
        OpResult r;
        r.errorCode = code;
        r.message = message;
        r.errorIds = ids;
        if (resolveOp(*reqId, r))
            return;
    }
    emit serverError(code, message, ids);
}

} // namespace visio
