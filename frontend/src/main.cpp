// Usage: visio_designer [--server ws://localhost:8000] [--user User_A]
// A login dialog (log in or create an account) is always shown first;
// --server / --user only pre-fill it. Cancelling it exits the application.

#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFont>
#include <QIcon>
#include <QStyleFactory>
#include <QUrl>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("NetTeamSessionMgr")); // QSettings location
    QApplication::setApplicationName(QStringLiteral("NetTeamSessionMgr"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QIcon appIcon; // every window (login, main, dialogs) and the taskbar
    for (int size : {16, 24, 32, 48, 64, 128, 256})
        appIcon.addFile(QStringLiteral(":/icons/app_%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(appIcon);

    // Office / Visio look: flat Fusion widgets, Segoe UI, light chrome around the page.
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    app.setStyleSheet(QStringLiteral(
        "QMainWindow { background: #E6E6E6; }"
        "QDockWidget { titlebar-close-icon: none; }"
        "QDockWidget::title { background: #F3F3F3; padding: 6px 8px; border-bottom: 1px solid #D4D4D4; }"
        "QStatusBar { background: #F3F3F3; border-top: 1px solid #D4D4D4; color: #444; }"
        "QStatusBar::item { border: none; }"
        "QStatusBar QLabel { padding: 0 8px; }"
        "QTabBar::tab:bottom { background: #FFFFFF; border: 1px solid #D4D4D4; border-top: none;"
        "  padding: 3px 14px; color: #2A4385; }"
        // Page tabs: the current page is white with a blue bar on its outer edge; the
        // others are grey with muted text. Every tab keeps the same 3px bottom border
        // (transparent when not current), so switching pages does not resize the tabs.
        "QTabBar#pageTabs::tab:bottom { background: #E1E1E1; color: #5A5A5A;"
        "  border: 1px solid #C8C8C8; border-top: none; border-bottom: 3px solid transparent;"
        "  padding: 3px 14px 1px 14px; margin-right: -1px; }"
        "QTabBar#pageTabs::tab:bottom:hover:!selected { background: #EDF1F9; color: #2A4385; }"
        "QTabBar#pageTabs::tab:bottom:selected { background: #FFFFFF; color: #1F3A7A;"
        "  border-color: #9AA9CC; border-bottom: 3px solid #2A4385; }"
        "QMenu::item:selected { background: #C5D3EE; color: black; }"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Collaborative network diagram designer"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption serverOpt(QStringList{QStringLiteral("s"), QStringLiteral("server")},
                                       QStringLiteral("WebSocket server base URL (pre-fills the login dialog)."),
                                       QStringLiteral("url"));
    const QCommandLineOption userOpt(QStringList{QStringLiteral("u"), QStringLiteral("user")},
                                     QStringLiteral("User name (pre-fills the login dialog)."), QStringLiteral("id"));
    // --self-test: the QApplication (and so the Qt platform plugin) loaded; exit 0.
    // Used by install.ps1 to check the deployed runtime without opening a window.
    const QCommandLineOption selfTestOpt(QStringLiteral("self-test"),
                                         QStringLiteral("Check that the application and its Qt runtime load, then exit."));
    parser.addOption(serverOpt);
    parser.addOption(userOpt);
    parser.addOption(selfTestOpt);
    parser.process(app);
    if (parser.isSet(selfTestOpt))
        return QGuiApplication::platformName().isEmpty() ? 1 : 0;

    visio::MainWindow window; // stack object; owns everything else via Qt parenting
    window.show();

    const QString user = parser.value(userOpt).trimmed();
    const QString serverText = parser.value(serverOpt).trimmed();
    const QUrl server = serverText.isEmpty() ? QUrl() : QUrl::fromUserInput(serverText);
    if (!window.showLoginDialog(QString(), user, server))
        return 0; // cancelled: nobody logged in

    return app.exec();
}
