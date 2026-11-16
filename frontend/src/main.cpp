// Usage: visio_designer [--server ws://localhost:8000] [--user User_A]
// Without --user a connect dialog is shown.

#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFont>
#include <QStyleFactory>
#include <QTimer>
#include <QUrl>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("NetTeamSessionMgr"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));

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
        "QMenu::item:selected { background: #C5D3EE; color: black; }"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Collaborative network diagram designer"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption serverOpt(QStringList{QStringLiteral("s"), QStringLiteral("server")},
                                       QStringLiteral("WebSocket server base URL."), QStringLiteral("url"),
                                       QStringLiteral("ws://localhost:8000"));
    const QCommandLineOption userOpt(QStringList{QStringLiteral("u"), QStringLiteral("user")},
                                     QStringLiteral("User id (1-64 chars)."), QStringLiteral("id"));
    parser.addOption(serverOpt);
    parser.addOption(userOpt);
    parser.process(app);

    visio::MainWindow window; // stack object; owns everything else via Qt parenting
    window.show();

    const QString user = parser.value(userOpt).trimmed();
    const QUrl server = QUrl::fromUserInput(parser.value(serverOpt));
    if (!user.isEmpty())
        window.connectTo(server, user);
    else
        QTimer::singleShot(0, &window, &visio::MainWindow::showConnectDialog);

    return app.exec();
}
