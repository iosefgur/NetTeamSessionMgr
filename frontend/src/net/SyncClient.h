#pragma once
// Asynchronous WebSocket client for the sync protocol
// (.claude/skills/sync-protocol/SKILL.md incl. Protocol Additions v1.1).
//
// Everything is signal/slot driven on the GUI thread; nothing here blocks.
// Requests that expect an answer take a callback which is invoked exactly once
// (success, failure, conflict, timeout or disconnect). Correlation rules:
//   LOCK   -> LOCK_ACK.req_id
//   CREATE -> OBJECT_CREATED.req_id (or ERROR.req_id)
//   CREATE_BATCH -> OBJECTS_CREATED.req_id (or ERROR.req_id)
//   UPDATE -> CONFLICT/ERROR.req_id, otherwise the next OBJECT_UPDATED for that
//             id with updated_by == me (server handles one connection's
//             messages strictly in order, so a per-id FIFO is exact)
//   DELETE -> ERROR.req_id, otherwise the next OBJECT_DELETED with deleted_by == me
// A callback whose `context` QObject has been destroyed is skipped; a successful
// LOCK_ACK for a dead/expired request is answered with UNLOCK.

#include "model/GraphTypes.h"

#include <QHash>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QtWebSockets/QWebSocket>

#include <functional>
#include <optional>

namespace visio {

class SyncClient : public QObject {
    Q_OBJECT
public:
    struct LockResult {
        bool success = false;
        QStringList ids;  // full expanded set on success (incl. container descendants)
        QString lockedBy; // holder on failure (may be empty)
        QString reason;   // LOCKED | NOT_FOUND | BUSY | TIMEOUT | DISCONNECTED
        QString message;
    };

    struct OpResult {
        bool success = false;
        bool conflict = false;   // CONFLICT (UPDATE with stale expected_version)
        int version = 0;         // new version on success / current_version on conflict
        QJsonObject properties;  // merged properties (success) / current_properties (conflict)
        QString errorCode;       // ERROR.code, TIMEOUT or DISCONNECTED
        QString message;
        QStringList errorIds;    // ERROR.ids (e.g. ids still missing a lock on DELETE)
        QHash<QString, int> versions; // UPDATE_BATCH: new version per object
    };
    struct BatchItem {
        QString id;
        QJsonObject properties;
        std::optional<int> expectedVersion;
    };

    using LockCallback = std::function<void(const LockResult&)>;
    using OpCallback = std::function<void(const OpResult&)>;

    explicit SyncClient(QObject* parent = nullptr);
    ~SyncClient() override;

    // serverBase e.g. ws://localhost:8000 ; connects to <base>/ws/<userId>
    // authenticated with a session token from AuthClient (Authorization: Bearer).
    void open(const QUrl& serverBase, const QString& userId, const QString& token);
    void close();
    bool isConnected() const;
    QString userId() const { return m_userId; }

    int lock(QStringList ids, QObject* context, LockCallback cb);
    int create(const ObjectRecord& record, QObject* context, OpCallback cb);
    // v1.11: many CREATEs in one server transaction, all or nothing. Everyone (we
    // too) gets one OBJECTS_CREATED (objectsCreated(), emitted before cb succeeds,
    // with the versions); a rejection is one ERROR (ALREADY_EXISTS / INVALID_REFERENCE).
    int createBatch(const QVector<ObjectRecord>& records, QObject* context, OpCallback cb);
    int update(const QString& id, const QJsonObject& properties, std::optional<int> expectedVersion,
               QObject* context = nullptr, OpCallback cb = {});
    // v1.9: many UPDATEs in one server transaction, all or nothing. Every object's
    // OBJECT_UPDATED arrives as usual (pendingUpdateCount() counts them until then);
    // cb gets UPDATE_BATCH_ACK (versions) or the ERROR (CONFLICT / LOCK_REQUIRED / ...).
    int updateBatch(const QVector<BatchItem>& items, QObject* context, OpCallback cb);
    int remove(QStringList ids, QObject* context, OpCallback cb);
    void unlock(QStringList ids);

    // ---- per-user stencil library (fire-and-forget; reply is a LIBRARY event) ----
    // scope: "personal" (this user's library) or "shared" (team-wide catalog).
    void requestLibrary(const QString& scope = QStringLiteral("personal"));
    // Team-wide validation rules (v1.6): RULES_GET; RULE_UPSERT / RULE_DELETE
    // resolve `cb` on the RULES (or ERROR) reply carrying their req_id.
    void requestRules();
    // Pages & layers (v1.8): PAGES_GET; PAGE_UPSERT / PAGE_DELETE resolve `cb` on
    // the PAGES (or ERROR) reply carrying their req_id (the page list is updated first).
    void requestPages();
    int sendPageOp(QJsonObject msg, QObject* context, OpCallback cb);
    int sendRuleOp(QJsonObject msg, QObject* context, OpCallback cb);
    // msg must contain "action" (CATEGORY_UPSERT/DELETE, ITEM_UPSERT/DELETE).
    // Without cb: fire-and-forget, returns req_id or 0 if offline.
    // With cb: always returns a req_id; cb gets success when the LIBRARY reply
    // with that req_id arrived (the model is already updated), or the ERROR /
    // DISCONNECTED / TIMEOUT failure.
    int sendLibraryOp(QJsonObject msg, QObject* context = nullptr, OpCallback cb = {});

    // Own UPDATEs for `id` whose OBJECT_UPDATED echo has not arrived yet.
    int pendingUpdateCount(const QString& id) const;

    static QStringList sortedUnique(QStringList ids);

signals:
    void connected();
    void disconnected();
    void connectionError(const QString& message);
    // The server refused the session: 4401 not logged in / expired, 4409 the user is
    // already connected from another client, 4000 replaced by a newer connection of
    // this login. Log in again; no auto-reconnect. `reason` is user-readable.
    void authenticationRequired(const QString& reason);

    void initGraph(const QJsonArray& objects, const QJsonArray& edges);
    void objectsLocked(const QStringList& ids, const QString& lockedBy);
    void objectsUnlocked(const QStringList& ids);
    void objectUpdated(const QString& id, const QJsonObject& properties, int version, const QString& updatedBy);
    void objectCreated(const QJsonObject& object, const QJsonObject& edge, const QString& createdBy); // edge empty unless EDGE
    void objectsCreated(const QJsonArray& objects, const QString& createdBy); // [{object, edge}] (OBJECTS_CREATED)
    void objectsDeleted(const QStringList& ids, const QString& deletedBy);
    void conflictReceived(const QString& id, int currentVersion, const QJsonObject& currentProperties);
    void libraryReceived(const QJsonArray& categories, const QString& scope); // "personal" | "shared"
    void rulesReceived(const QJsonArray& rules);
    // The page list (PAGES event, or the "pages" of INIT_GRAPH - emitted before initGraph).
    void pagesReceived(const QJsonArray& pages);
    // ERRORs that no pending callback consumed (or fire-and-forget requests).
    void serverError(const QString& code, const QString& message, const QStringList& ids);

private:
    QNetworkRequest request() const; // m_url + Authorization header
    enum class OpKind { Create, Update, Delete, Library, Batch, CreateBatch };
    struct PendingLock {
        QPointer<QObject> context;
        bool hadContext = false;
        LockCallback cb;
    };
    struct PendingOp {
        OpKind kind = OpKind::Update;
        QPointer<QObject> context;
        bool hadContext = false;
        OpCallback cb;
        QString id; // UPDATE/CREATE target
        QStringList batchIds; // OpKind::Batch: objects still waiting for their echo
    };

    int nextReqId() { return m_nextReqId++; }
    bool send(const QJsonObject& msg);
    void armTimeout(int reqId, int ms);
    void onTimeout(int reqId);
    void onTextMessage(const QString& text);
    void onSocketDisconnected();
    void failAllPending(const QString& code, const QString& message);
    void scheduleReconnect();

    void handleLockAck(const QJsonObject& msg);
    void handleUpdated(const QJsonObject& msg);
    void handleCreated(const QJsonObject& msg);
    void handleObjectsCreated(const QJsonObject& msg);
    static QJsonObject createFields(const ObjectRecord& record); // CREATE / CREATE_BATCH item
    void handleDeleted(const QJsonObject& msg);
    void handleConflict(const QJsonObject& msg);
    void handleError(const QJsonObject& msg);

    void resolveLock(int reqId, const LockResult& result);
    // Returns false if no pending op had this id.
    bool resolveOp(int reqId, const OpResult& result);
    void dropFromQueues(int reqId, const PendingOp& op);

    static std::optional<int> reqIdOf(const QJsonObject& msg);
    static QStringList stringList(const QJsonValue& v);

    QWebSocket* m_socket = nullptr; // child of this
    QUrl m_url;
    QString m_userId;
    QString m_token; // session token (bearer); never logged
    bool m_wantOpen = false;
    int m_reconnectDelayMs = 1000;
    int m_nextReqId = 1;

    QHash<int, PendingLock> m_locks;
    QHash<int, PendingOp> m_ops;
    QHash<QString, QList<int>> m_updateFifo; // per object id
    QList<int> m_deleteFifo;
};

} // namespace visio
