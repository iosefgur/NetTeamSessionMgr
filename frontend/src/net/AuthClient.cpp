#include "net/AuthClient.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <memory>

namespace visio {

namespace {
constexpr int kRequestTimeoutMs = 15000;
}

AuthClient::AuthClient(QObject* parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
}

QUrl AuthClient::httpBase(const QUrl& wsBase)
{
    QUrl url = wsBase;
    if (url.scheme() == QLatin1String("wss"))
        url.setScheme(QStringLiteral("https"));
    else if (url.scheme() == QLatin1String("ws") || url.scheme().isEmpty())
        url.setScheme(QStringLiteral("http"));
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    url.setPath(path);
    url.setQuery(QString());
    url.setFragment(QString());
    return url;
}

void AuthClient::login(const QUrl& wsBase, const QString& userId, const QString& password, Callback cb,
                       const QString& currentToken)
{
    post(wsBase, QStringLiteral("/auth/login"), userId, password, std::move(cb), currentToken);
}

void AuthClient::signUp(const QUrl& wsBase, const QString& userId, const QString& password, Callback cb)
{
    post(wsBase, QStringLiteral("/auth/register"), userId, password, std::move(cb));
}

void AuthClient::post(const QUrl& wsBase, const QString& path, const QString& userId, const QString& password,
                      Callback cb, const QString& bearer)
{
    QUrl url = httpBase(wsBase);
    url.setPath(url.path() + path);
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(kRequestTimeoutMs);
    if (!bearer.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + bearer.toUtf8());
    const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("user_id"), userId},
                                                      {QStringLiteral("password"), password}})
                                .toJson(QJsonDocument::Compact);
    QNetworkReply* reply = m_net->post(req, body); // child of m_net until deleteLater
    connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(cb)] {
        reply->deleteLater();
        Result r;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
        if (status == 200) {
            r.ok = true;
            r.userId = json.value(QStringLiteral("user_id")).toString();
            r.token = json.value(QStringLiteral("token")).toString();
            if (r.token.isEmpty()) {
                r.ok = false;
                r.code = QStringLiteral("BAD_RESPONSE");
                r.message = tr("the server sent no session token");
            }
        } else if (status == 0) {
            r.code = QStringLiteral("NETWORK_ERROR");
            r.message = tr("cannot reach the server (%1)").arg(reply->errorString());
        } else {
            r.code = json.value(QStringLiteral("code")).toString(QStringLiteral("HTTP_%1").arg(status));
            r.message = json.value(QStringLiteral("message")).toString();
            if (r.message.isEmpty())
                r.message = status == 404 ? tr("this server does not support logins (update it)")
                                          : tr("request rejected (HTTP %1)").arg(status);
        }
        if (cb)
            cb(r);
    });
}

void AuthClient::logout(const QUrl& wsBase, const QString& token)
{
    if (token.isEmpty())
        return;
    QUrl url = httpBase(wsBase);
    url.setPath(url.path() + QStringLiteral("/auth/logout"));
    QNetworkRequest req(url);
    req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(kRequestTimeoutMs);
    QNetworkReply* reply = m_net->post(req, QByteArray("{}"));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

AuthClient::Result AuthClient::loginBlocking(const QUrl& wsBase, const QString& userId, const QString& password,
                                             bool signUpIfMissing, int timeoutMs)
{
    AuthClient client;
    auto run = [&](bool signUp) {
        Result result;
        result.code = QStringLiteral("TIMEOUT");
        result.message = tr("the server did not answer in time");
        QEventLoop loop;
        auto done = [&](const Result& r) {
            result = r;
            loop.quit();
        };
        if (signUp)
            client.signUp(wsBase, userId, password, done);
        else
            client.login(wsBase, userId, password, done);
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
        loop.exec();
        return result;
    };
    if (!signUpIfMissing)
        return run(false);
    const Result r = run(true);
    return r.code == QLatin1String("USER_EXISTS") ? run(false) : r;
}

} // namespace visio
