#pragma once
// Log in / create account dialog shown at start-up (and after Log Out or an
// expired session). On success it holds the server URL, user name and session
// token for MainWindow::connectTo(). The password is only sent to the server
// and never stored; the server URL and last user name are remembered.

#include "net/AuthClient.h"

#include <QDialog>
#include <QUrl>

class QLabel;
class QLineEdit;
class QPushButton;

namespace visio {

class LoginDialog : public QDialog {
    Q_OBJECT
public:
    explicit LoginDialog(QWidget* parent = nullptr);

    // Pre-fill. The user name starts blank unless given (only --user on the command
    // line does); an empty server keeps the remembered one.
    void setServer(const QUrl& server);
    void setUserId(const QString& userId);
    void setMessage(const QString& message); // e.g. "Your session expired"
    // Session of this window (if connected): lets it log in again as the same user
    // although that user is "already connected" (one client per user).
    void setCurrentSession(const QString& token) { m_currentToken = token; }

    QUrl server() const { return m_resultServer; }
    QString userId() const { return m_resultUser; }
    QString token() const { return m_resultToken; }

    void accept() override; // submits; closes only after the server accepted

private:
    void setSignUpMode(bool signUp);
    void setBusy(bool busy);
    void showError(const QString& message);
    void finished(const AuthClient::Result& result, const QUrl& server);

    AuthClient* m_auth = nullptr;
    QLineEdit* m_server = nullptr;
    QLineEdit* m_user = nullptr;
    QLineEdit* m_password = nullptr;
    QLineEdit* m_confirm = nullptr;
    QLabel* m_confirmLabel = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_error = nullptr;
    QPushButton* m_submit = nullptr;
    QPushButton* m_switchMode = nullptr;
    bool m_signUp = false;
    bool m_busy = false;

    QString m_currentToken;
    QUrl m_resultServer;
    QString m_resultUser;
    QString m_resultToken;
};

} // namespace visio
