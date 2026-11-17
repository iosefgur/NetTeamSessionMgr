#pragma once
// HTTP client for the server's account endpoints (see sync-protocol skill,
// "Authentication"):
//   POST <http base>/auth/register  {"user_id","password"} -> {"user_id","token","expires_at"}
//   POST <http base>/auth/login     {"user_id","password"} -> {"user_id","token","expires_at"}
//   POST <http base>/auth/logout    Authorization: Bearer <token>
// Errors: HTTP 4xx with {"code","message"}.
// The http(s) base is derived from the WebSocket base: ws -> http, wss -> https.
// The token is then passed to SyncClient::open(); the password is never stored.

#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;

namespace visio {

class AuthClient : public QObject {
    Q_OBJECT
public:
    struct Result {
        bool ok = false;
        QString userId;
        QString token;
        QString code;    // INVALID_CREDENTIALS, USER_EXISTS, ... or NETWORK_ERROR
        QString message; // user-readable
    };
    using Callback = std::function<void(const Result&)>;

    explicit AuthClient(QObject* parent = nullptr);

    static QUrl httpBase(const QUrl& wsBase);

    // `currentToken`: the session this client is connected with, if any. The server
    // refuses a login while the user is connected from another client (ALREADY_CONNECTED).
    void login(const QUrl& wsBase, const QString& userId, const QString& password, Callback cb,
               const QString& currentToken = QString());
    void signUp(const QUrl& wsBase, const QString& userId, const QString& password, Callback cb);
    void logout(const QUrl& wsBase, const QString& token); // fire and forget

    // Synchronous helper (nested event loop) for tests and scripts.
    static Result loginBlocking(const QUrl& wsBase, const QString& userId, const QString& password,
                                bool signUpIfMissing, int timeoutMs = 10000);

private:
    void post(const QUrl& wsBase, const QString& path, const QString& userId, const QString& password,
              Callback cb, const QString& bearer = QString());

    QNetworkAccessManager* m_net = nullptr; // child
};

} // namespace visio
