#include "ui/LoginDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QVBoxLayout>

namespace visio {

namespace {
const QString kDefaultServer = QStringLiteral("ws://localhost:8000");
constexpr int kMinPasswordLen = 8; // server rule (backend/auth.py)
} // namespace

LoginDialog::LoginDialog(QWidget* parent)
    : QDialog(parent)
    , m_auth(new AuthClient(this))
    , m_server(new QLineEdit(this))
    , m_user(new QLineEdit(this))
    , m_password(new QLineEdit(this))
    , m_confirm(new QLineEdit(this))
    , m_confirmLabel(new QLabel(tr("Confirm password:"), this))
    , m_title(new QLabel(this))
    , m_error(new QLabel(this))
    , m_submit(new QPushButton(this))
    , m_switchMode(new QPushButton(this))
{
    setWindowTitle(tr("Network Designer - Log In"));
    setMinimumWidth(380);

    const QSettings settings;
    m_server->setText(settings.value(QStringLiteral("login/server"), kDefaultServer).toString());
    m_user->setText(settings.value(QStringLiteral("login/user")).toString());

    m_user->setMaxLength(64);
    m_user->setPlaceholderText(tr("e.g. User_A"));
    m_user->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[A-Za-z0-9_.@-]{0,64}")),
                                                         m_user));
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setMaxLength(256);
    m_confirm->setEchoMode(QLineEdit::Password);
    m_confirm->setMaxLength(256);

    QFont titleFont = m_title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.4);
    m_title->setFont(titleFont);
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral("color: #B00020;"));
    m_error->hide();

    auto* form = new QFormLayout;
    form->addRow(tr("Server:"), m_server);
    form->addRow(tr("User name:"), m_user);
    form->addRow(tr("Password:"), m_password);
    form->addRow(m_confirmLabel, m_confirm);

    m_submit->setDefault(true);
    m_switchMode->setFlat(true);
    m_switchMode->setCursor(Qt::PointingHandCursor);
    m_switchMode->setStyleSheet(QStringLiteral("color: #2A4385; text-decoration: underline; border: none;"));
    auto* buttons = new QDialogButtonBox(this);
    buttons->addButton(m_submit, QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &LoginDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_switchMode, &QPushButton::clicked, this, [this] { setSignUpMode(!m_signUp); });

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_title);
    layout->addLayout(form);
    layout->addWidget(m_error);
    layout->addWidget(m_switchMode, 0, Qt::AlignLeft);
    layout->addWidget(buttons);

    setSignUpMode(false);
    (m_user->text().isEmpty() ? m_user : m_password)->setFocus();
}

void LoginDialog::setServer(const QUrl& server)
{
    if (server.isValid() && !server.isEmpty())
        m_server->setText(server.toString());
}

void LoginDialog::setUserId(const QString& userId)
{
    if (userId.isEmpty())
        return;
    m_user->setText(userId);
    m_password->setFocus();
}

void LoginDialog::setMessage(const QString& message) { showError(message); }

void LoginDialog::setSignUpMode(bool signUp)
{
    m_signUp = signUp;
    m_title->setText(signUp ? tr("Create an account") : tr("Log in"));
    m_submit->setText(signUp ? tr("Create Account") : tr("Log In"));
    m_switchMode->setText(signUp ? tr("I already have an account - log in")
                                 : tr("New user? Create an account"));
    m_confirm->setVisible(signUp);
    m_confirmLabel->setVisible(signUp);
    m_password->setPlaceholderText(signUp ? tr("at least %1 characters").arg(kMinPasswordLen) : QString());
    m_confirm->clear();
    m_error->hide();
}

void LoginDialog::setBusy(bool busy)
{
    m_busy = busy;
    for (QWidget* w : {static_cast<QWidget*>(m_server), static_cast<QWidget*>(m_user),
                       static_cast<QWidget*>(m_password), static_cast<QWidget*>(m_confirm),
                       static_cast<QWidget*>(m_submit), static_cast<QWidget*>(m_switchMode)})
        w->setEnabled(!busy);
    if (busy)
        m_submit->setText(m_signUp ? tr("Creating...") : tr("Logging in..."));
    else
        m_submit->setText(m_signUp ? tr("Create Account") : tr("Log In"));
}

void LoginDialog::showError(const QString& message)
{
    m_error->setText(message);
    m_error->setVisible(!message.isEmpty());
}

void LoginDialog::accept()
{
    if (m_busy)
        return;
    const QUrl server = QUrl::fromUserInput(m_server->text().trimmed());
    const QString user = m_user->text().trimmed();
    const QString password = m_password->text();
    if (!server.isValid() || server.host().isEmpty())
        return showError(tr("Enter the server address, e.g. %1").arg(kDefaultServer));
    if (user.isEmpty()) {
        m_user->setFocus();
        return showError(tr("Enter your user name."));
    }
    if (password.isEmpty()) {
        m_password->setFocus();
        return showError(tr("Enter your password."));
    }
    if (m_signUp) {
        if (password.size() < kMinPasswordLen) {
            m_password->setFocus();
            return showError(tr("The password must be at least %1 characters.").arg(kMinPasswordLen));
        }
        if (password != m_confirm->text()) {
            m_confirm->setFocus();
            m_confirm->selectAll();
            return showError(tr("The passwords do not match."));
        }
    }
    showError(QString());
    setBusy(true);
    QPointer<LoginDialog> self(this);
    auto done = [self, server](const AuthClient::Result& r) {
        if (self)
            self->finished(r, server);
    };
    if (m_signUp)
        m_auth->signUp(server, user, password, done);
    else
        m_auth->login(server, user, password, done, m_currentToken);
}

void LoginDialog::finished(const AuthClient::Result& result, const QUrl& server)
{
    setBusy(false);
    if (!result.ok) {
        showError(result.message.isEmpty() ? result.code : result.message);
        m_password->setFocus();
        m_password->selectAll();
        return;
    }
    m_password->clear();
    m_confirm->clear();
    m_resultServer = server;
    m_resultUser = result.userId;
    m_resultToken = result.token;
    QSettings settings;
    settings.setValue(QStringLiteral("login/server"), server.toString());
    settings.setValue(QStringLiteral("login/user"), result.userId);
    QDialog::accept();
}

} // namespace visio
