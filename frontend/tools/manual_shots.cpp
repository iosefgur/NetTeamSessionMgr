// Captures the screenshots of docs/USER_MANUAL.md from the real application window.
//
// Usage (a backend on an EMPTY database, e.g. one created for this purpose):
//   manual_shots ws://127.0.0.1:8799 docs/images
// It signs up a user "alice", builds a small sample network (with a few deliberate
// problems for the Problems pane), opens the dialogs / menus one after another and
// saves each as a PNG. Nothing is left open; the sample stays in that database.

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "net/AuthClient.h"
#include "ui/CanvasView.h"
#include "ui/HelpWindow.h"
#include "ui/MainWindow.h"
#include "ui/Ribbon.h"
#include "model/Pages.h"
#include "undo/GraphCommands.h"
#include "undo/PageCommands.h"
#include "undo/UndoCoordinator.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QDockWidget>
#include <QFile>
#include <QJsonArray>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QStyleFactory>
#include <QTabBar>
#include <QTimer>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

#include <functional>

using namespace visio;

namespace {

QString g_out;
int g_failures = 0;

QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

void save(QWidget* w, const QString& name)
{
    if (!w) {
        qWarning("missing widget for %s", qPrintable(name));
        ++g_failures;
        return;
    }
    const QString path = g_out + QLatin1Char('/') + name + QStringLiteral(".png");
    if (!w->grab().save(path)) {
        qWarning("cannot write %s", qPrintable(path));
        ++g_failures;
        return;
    }
    qInfo("saved %s", qPrintable(path));
}

void saveRegion(QWidget* w, const QRect& r, const QString& name)
{
    const QString path = g_out + QLatin1Char('/') + name + QStringLiteral(".png");
    if (!w->grab(r).save(path))
        ++g_failures;
    else
        qInfo("saved %s", qPrintable(path));
}

QWidget* topDialog(QWidget* except)
{
    if (QWidget* m = QApplication::activeModalWidget())
        return m;
    QWidget* found = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w != except && w->isVisible() && qobject_cast<QDialog*>(w))
            found = w;
    return found;
}

void closeWidget(QWidget* w)
{
    if (auto* d = qobject_cast<QDialog*>(w))
        d->reject();
    else if (w)
        w->close();
}

void settle(int ms = 300) { QTest::qWait(ms); }

bool waitFor(const std::function<bool()>& done, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < timeoutMs)
        QTest::qWait(20);
    if (!done()) {
        qWarning("timed out");
        ++g_failures;
    }
    return done();
}

// Opens a dialog with `open` (which may block in exec()), saves it after `delay`
// ms (`prepare` may fill it in first) and closes it.
void shotDialog(QWidget* main, const QString& name, const std::function<void()>& open,
                const std::function<void(QWidget*)>& prepare = {}, int delay = 700)
{
    bool done = false;
    QTimer::singleShot(delay, main, [&] {
        QWidget* d = topDialog(main);
        if (d && prepare) {
            prepare(d);
            QApplication::processEvents();
        }
        save(d, name);
        closeWidget(d);
        done = true;
    });
    open();
    waitFor([&] { return done; }, 10000);
    settle(200);
}

void clickAction(QMenu* menu, const QString& text)
{
    for (QAction* a : menu->actions())
        if (a->text() == text) {
            QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(a).center());
            return;
        }
    qWarning("menu has no %s", qPrintable(text));
    ++g_failures;
}

QAction* actionByText(QWidget* w, const QString& text)
{
    for (QAction* a : w->findChildren<QAction*>())
        if (a->text() == text)
            return a;
    qWarning("no action %s", qPrintable(text));
    ++g_failures;
    return nullptr;
}

QDockWidget* dockTitled(QWidget* w, const QString& prefix)
{
    for (QDockWidget* d : w->findChildren<QDockWidget*>())
        if (d->windowTitle().startsWith(prefix))
            return d;
    return nullptr;
}

// ---- the sample network ----
struct Sample {
    QVector<ObjectRecord> records;
    QHash<QString, QString> ids; // name -> id
};

ObjectRecord shape(Sample& s, const QString& key, const QString& type, const QString& shapeKind, const QString& label,
                   int x, int y, int w, int h, const QString& parent = {}, const QJsonObject& data = {})
{
    ObjectRecord r;
    r.id = uid();
    r.objectType = type;
    r.parentId = parent.isEmpty() ? QString() : s.ids.value(parent);
    r.properties = QJsonObject{{"x", x}, {"y", y}, {"width", w}, {"height", h}, {"label", label}, {"shape", shapeKind}};
    if (!data.isEmpty())
        r.properties.insert("data", data);
    s.ids.insert(key, r.id);
    s.records.append(r);
    return r;
}

void link(Sample& s, const QString& from, const QString& to, const QString& fromPort, const QString& toPort,
          const QJsonObject& data, const QString& label = {})
{
    ObjectRecord r;
    r.id = uid();
    r.objectType = kTypeEdge;
    r.properties = QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}, {"data", data}};
    if (!label.isEmpty())
        r.properties.insert("label", label);
    r.endpoints = EdgeEndpoints{s.ids.value(from), s.ids.value(to), fromPort, toPort};
    s.ids.insert(from + QStringLiteral("-") + to, r.id);
    s.records.append(r);
}

QJsonObject device(const QString& vendor, const QString& type, const QString& host, const QString& ip, int ports,
                   const QString& speed)
{
    return QJsonObject{{"vendor", vendor}, {"type", type},   {"hostname", host}, {"ip_address", ip},
                       {"port_count", ports}, {"speed", speed}, {"ports", QString()}, {"sfp", QString()}};
}

QJsonObject wire(const QString& a, const QString& b, const QString& speed, const QString& vlan)
{
    return QJsonObject{{"source_interface", a}, {"target_interface", b}, {"speed", speed}, {"vlan", vlan}};
}

const QString kDevicesLayer = QStringLiteral("7a1c0f3e-0000-4000-8000-00000000d001");
const QString kLinksLayer = QStringLiteral("7a1c0f3e-0000-4000-8000-00000000d002");

Sample buildSample()
{
    Sample s;
    shape(s, "isp", kTypeNode, "cloud", "Internet", 520, -300, 160, 100);
    shape(s, "hq", kTypeContainer, "container", "Head Office", 0, -120, 840, 560);
    shape(s, "fw", kTypeNode, "firewall", "FW-01", 360, 40, 140, 80, "hq",
          device("Palo Alto", "PA-3220", "fw-01", "10.0.0.1", 8, "10 Gbps"));
    shape(s, "core", kTypeNode, "router", "Core-RTR", 360, 200, 140, 80, "hq",
          device("Cisco", "ASR 1001-X", "core-rtr", "10.0.0.2", 6, "10 Gbps"));
    shape(s, "sw1", kTypeNode, "switch", "SW-Access-1", 80, 380, 140, 80, "hq",
          device("Cisco", "C9300-48P", "sw-access-1", "10.0.1.2", 48, "1 Gbps"));
    shape(s, "sw2", kTypeNode, "switch", "SW-Access-2", 640, 380, 140, 80, "hq",
          device("Cisco", "C9300-48P", "sw-access-2", "10.0.1.2", 48, "1 Gbps")); // duplicate IP
    shape(s, "srv", kTypeNode, "server", "File Server", 360, 380, 140, 80, "hq",
          device("Dell", "PowerEdge R650", "files-01", "10.0.2.10", 4, "10 Gbps"));
    shape(s, "br", kTypeContainer, "container", "Branch Office", 1000, -120, 420, 560);
    shape(s, "brtr", kTypeNode, "router", "BR-RTR", 140, 40, 140, 80, "br",
          device("Juniper", "SRX340", "br-rtr", "10.0.300.1", 8, "1 Gbps")); // invalid IP
    shape(s, "brsw", kTypeNode, "switch", "BR-SW", 140, 220, 140, 80, "br",
          device("", "", "br-sw", "10.1.1.2", 24, "1 Gbps")); // vendor missing
    shape(s, "ap", kTypeNode, "access_point", "AP-Lobby", 140, 400, 140, 80, "br",
          device("Aruba", "AP-515", "ap-lobby", "10.1.1.20", 2, "1 Gbps")); // not connected
    link(s, "isp", "fw", "SOUTH", "NORTH", wire("", "eth1/1", "1 Gbps", ""), "ISP uplink");
    link(s, "fw", "core", "SOUTH", "NORTH", wire("eth1/2", "Te0/0/0", "10 Gbps", "10"));
    link(s, "core", "sw1", "SOUTH", "NORTH", wire("Te0/0/1", "Te1/1/1", "10 Gbps", "20"));
    link(s, "core", "srv", "SOUTH", "NORTH", wire("Te0/0/2", "eth0", "10 Gbps", "30"));
    link(s, "core", "sw2", "SOUTH", "NORTH", wire("Te0/0/3", "Te1/1/1", "10 Gbps", "20"));
    link(s, "core", "brtr", "EAST", "WEST", wire("Gi0/0/0", "ge-0/0/0", "1 Gbps", ""), "WAN");
    link(s, "brtr", "brsw", "SOUTH", "NORTH", wire("ge-0/0/1", "Gi1/0/1", "1 Gbps", "100"));
    // A link (Home > Link), two-way: SW-Access-2's chain badge jumps to the branch
    // router, and BR-RTR's back to the switch.
    for (ObjectRecord& r : s.records) {
        if (r.id == s.ids.value("sw2"))
            r.properties.insert(kLinkTargetKey, s.ids.value("brtr"));
        else if (r.id == s.ids.value("brtr"))
            r.properties.insert(kLinkTargetKey, s.ids.value("sw2"));
    }
    for (ObjectRecord& r : s.records)
        if (!r.isContainer())
            r.properties.insert(kLayersKey, QJsonArray{r.isEdge() ? kLinksLayer : kDevicesLayer});
    return s;
}

} // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("NetTeamSessionMgrShots")); // own settings
    QApplication::setApplicationName(QStringLiteral("NetTeamSessionMgrShots"));
    // Same look as the application (main.cpp).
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
    if (argc < 3) {
        qWarning("usage: manual_shots <ws://server> <output dir>");
        return 2;
    }
    const QUrl server(QString::fromLocal8Bit(argv[1]));
    g_out = QDir(QString::fromLocal8Bit(argv[2])).absolutePath();
    QDir().mkpath(g_out);

    MainWindow w;
    w.resize(1500, 900);
    w.show();
    if (!QTest::qWaitForWindowExposed(&w))
        qWarning("window not exposed");

    // ---- 1. Login dialog (log in, then create account)
    shotDialog(&w, QStringLiteral("login"), [&] { w.showLoginDialog(QString(), QStringLiteral("alice"), server); },
               [](QWidget* d) {
                   const auto edits = d->findChildren<QLineEdit*>();
                   for (QLineEdit* e : edits)
                       if (e->echoMode() == QLineEdit::Password)
                           e->setText(QStringLiteral("secret-pass"));
               });
    shotDialog(&w, QStringLiteral("login_signup"), [&] { w.showLoginDialog(QString(), QStringLiteral("bob"), server); },
               [](QWidget* d) {
                   for (QAbstractButton* b : d->findChildren<QAbstractButton*>())
                       if (b->text().startsWith(QStringLiteral("New user")))
                           b->click();
               });

    const QString user = QStringLiteral("alice");
    auto login = AuthClient::loginBlocking(server, user, QStringLiteral("alice-password-1"), true);
    if (!login.ok)
        login = AuthClient::loginBlocking(server, user, QStringLiteral("alice-password-1"), false);
    if (!login.ok) {
        qWarning("login failed: %s", qPrintable(login.message));
        return 1;
    }
    w.connectTo(server, user, login.token);
    VisioScene* scene = w.scene();
    auto* coord = w.findChild<UndoCoordinator*>();
    auto* view = w.findChild<CanvasView*>();
    waitFor([&] { return coord && view; }, 5000);
    QTest::qWait(1500); // INIT_GRAPH, pages, rules, library

    // ---- 2. The sample network (the database must be empty: see the usage note)
    if (!scene->allNodes().isEmpty()) {
        qWarning("the database is not empty: create a fresh one (python backend/db_tool.py create <name>)");
        return 1;
    }
    Sample sample = buildSample();
    coord->submit(std::make_unique<CreateObjectsCommand>(scene, sample.records, QStringLiteral("Sample network")));
    waitFor([&] { return !coord->isBusy() && scene->node(sample.ids.value("ap")); }, 15000);
    const auto id = [&](const char* key) { return sample.ids.value(QLatin1String(key)); };
    QTest::qWait(1200);
    view->zoomToFit();
    QTest::qWait(600);

    // ---- 3. Main window with the Problems pane
    if (QAction* problems = actionByText(&w, QStringLiteral("Problems")))
        if (!problems->isChecked())
            problems->trigger();
    QTest::qWait(1200);
    view->zoomToFit();
    w.selectObjects({id("core")}, false);
    QTest::qWait(500);
    save(&w, QStringLiteral("main_window"));
    save(dockTitled(&w, QStringLiteral("Problems")), QStringLiteral("problems_pane"));
    save(dockTitled(&w, QStringLiteral("Shapes")), QStringLiteral("shapes_pane"));

    // ---- 4. Ribbon tabs and the File menu
    auto* ribbon = w.findChild<Ribbon*>();
    if (QTabBar* tabs = ribbon ? ribbon->findChild<QTabBar*>() : nullptr) {
        const QStringList names{QStringLiteral("ribbon_home"), QStringLiteral("ribbon_design"), QStringLiteral("ribbon_view"),
                                QStringLiteral("ribbon_help")};
        for (int i = 0; i < tabs->count() && i < names.size(); ++i) {
            tabs->setCurrentIndex(i);
            settle(300);
            save(ribbon, names.at(i));
        }
        tabs->setCurrentIndex(0);
    }
    if (ribbon && ribbon->fileMenu()) {
        QMenu* file = ribbon->fileMenu();
        file->popup(w.mapToGlobal(QPoint(10, 40)));
        settle(400);
        save(file, QStringLiteral("file_menu"));
        file->close();
    }

    // ---- 5. Right-click menus and the Shape Data dialog
    auto contextMenu = [&](const QString& objectId) {
        QMetaObject::invokeMethod(&w, "onContextMenu", Qt::DirectConnection, Q_ARG(QString, objectId),
                                  Q_ARG(QPoint, w.mapToGlobal(QPoint(700, 400))));
    };
    {
        bool done = false;
        QTimer::singleShot(500, &w, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            save(menu, QStringLiteral("context_shape"));
            if (menu)
                clickAction(menu, QStringLiteral("Shape Data"));
            QTimer::singleShot(600, &w, [&] {
                auto* sub = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                save(sub, QStringLiteral("context_shape_data"));
                if (sub)
                    clickAction(sub, QStringLiteral("Edit All..."));
                else if (menu)
                    menu->close();
                QTimer::singleShot(900, &w, [&] {
                    QWidget* d = topDialog(&w);
                    save(d, QStringLiteral("shape_data"));
                    closeWidget(d);
                    done = true;
                });
            });
        });
        w.selectObjects({id("brtr")}, false); // the invalid IP shows its marker
        settle();
        contextMenu(id("brtr"));
        waitFor([&] { return done; }, 10000);
        settle();
    }
    {
        const QString edgeId = id("core-brtr");
        w.selectObjects({edgeId}, false);
        settle();
        bool done = false;
        QTimer::singleShot(500, &w, [&] {
            QWidget* menu = QApplication::activePopupWidget();
            save(menu, QStringLiteral("context_connector"));
            if (menu)
                menu->close();
            done = true;
        });
        contextMenu(edgeId);
        waitFor([&] { return done; }, 5000);
        settle();
        if (QAction* props = actionByText(&w, QStringLiteral("Properties")))
            shotDialog(&w, QStringLiteral("connector_properties"), [&] { props->trigger(); });
        // A selected connector: end handles (re-attach) and segment handles (reshape).
        VisioEdgeItem* e = scene->edge(edgeId);
        view->zoomToRect(e->sceneBoundingRect().adjusted(-200, -150, 200, 150), 20.0, QString());
        settle(500);
        save(view->viewport(), QStringLiteral("connector_handles"));
    }

    // ---- 6. Shape editing: handles, in-place text, Font, Connect to
    w.selectObjects({id("core")}, false);
    view->zoomToRect(scene->node(id("core"))->sceneBoundingRect().adjusted(-260, -160, 260, 160), 20.0, QString());
    settle(500);
    save(view->viewport(), QStringLiteral("shape_handles"));
    w.startInlineEdit(id("core"));
    settle(600);
    save(view->viewport(), QStringLiteral("inline_edit"));
    if (QGraphicsItem* f = scene->focusItem()) {
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        scene->sendEvent(f, &esc);
    }
    settle();
    if (QAction* font = actionByText(&w, QStringLiteral("Font...")))
        shotDialog(&w, QStringLiteral("font_dialog"), [&] { font->trigger(); });
    shotDialog(&w, QStringLiteral("connect_to"), [&] { w.connectToDialog(id("ap")); });

    // ---- 6b. Links: a linked shape with its badge, its menu, the target picker
    {
        const QString lnk = id("sw2");
        scene->clearSelection();
        view->zoomToRect(scene->node(lnk)->sceneBoundingRect().adjusted(-140, -50, 140, 50), 20.0, QString());
        settle(500);
        save(view->viewport(), QStringLiteral("link_shape"));
        bool done = false;
        QTimer::singleShot(500, &w, [&] {
            QWidget* menu = QApplication::activePopupWidget();
            save(menu, QStringLiteral("context_link"));
            if (menu)
                menu->close();
            done = true;
        });
        contextMenu(lnk);
        waitFor([&] { return done; }, 5000);
        settle();
        shotDialog(&w, QStringLiteral("link_picker"), [&] { w.changeLinkTarget(lnk); });
    }
    view->zoomToFit();
    settle(400);

    // ---- 7. Find
    if (QAction* find = actionByText(&w, QStringLiteral("Find"))) {
        find->trigger();
        settle(400);
        if (QDockWidget* dock = dockTitled(&w, QStringLiteral("Find"))) {
            if (auto* edit = dock->findChild<QLineEdit*>()) {
                edit->setText(QStringLiteral("SW"));
                QTest::keyClick(edit, Qt::Key_Return);
            }
            settle(1000);
            save(dock, QStringLiteral("find_pane"));
            dock->close();
        }
    }

    // ---- 8. Validation: Rules, Bulk Edit
    shotDialog(&w, QStringLiteral("rules"), [&] { w.showRulesDialog(); }, {}, 900);
    w.selectObjects({id("sw1"), id("sw2"), id("brsw")}, false);
    settle();
    shotDialog(&w, QStringLiteral("bulk_edit"), [&] { w.bulkEdit({id("sw1"), id("sw2"), id("brsw")}); });

    // ---- 9. Pages & layers, Data Graphics, Reports
    // The page gets two layers and Data Graphics (one shared, undoable page change).
    if (auto* pages = w.findChild<PageSet*>()) {
        if (const Page* page = pages->page(scene->currentPage())) {
            Page after = *page;
            after.layers = {Layer{kDevicesLayer, QStringLiteral("Devices"), true, false, true, QStringLiteral("#2563EB")},
                            Layer{kLinksLayer, QStringLiteral("Links"), true, false, true, QString()},
                            Layer{uid(), QStringLiteral("Notes"), false, false, false, QString()}};
            after.graphics = QJsonObject{
                {"items", QJsonArray{QJsonObject{{"type", "color"}, {"key", "vendor"}},
                                     QJsonObject{{"type", "text"}, {"key", "ip_address"}, {"position", "below"}}}},
                {"legend", true}};
            coord->submit(std::make_unique<PageCommand>(scene, pages,
                                                        QVector<PageCommand::Change>{{page->id, page->toJson(), after.toJson()}},
                                                        QStringLiteral("Layers and Data Graphics")));
            waitFor([&] { return !coord->isBusy(); }, 10000);
            settle(1200);
        }
    }
    scene->clearSelection();
    view->zoomToFit();
    settle(800);
    save(&w, QStringLiteral("data_graphics_window"));
    // Layers: the Devices layer expanded, two of its shapes picked (highlighted behind).
    shotDialog(&w, QStringLiteral("layers"), [&] { w.showLayersDialog(); }, [&](QWidget* d) {
        if (auto* tree = d->findChild<QTreeWidget*>()) {
            if (QTreeWidgetItem* devices = tree->topLevelItem(0)) {
                devices->setExpanded(true);
                QApplication::processEvents();
                tree->clearSelection();
                for (int i = 0; i < devices->childCount() && i < 2; ++i)
                    devices->child(i)->setSelected(true);
            }
        }
        settle(400);
        save(&w, QStringLiteral("layers_highlight"));
    });
    w.selectObjects({id("core"), id("fw")}, false);
    settle();
    shotDialog(&w, QStringLiteral("assign_layer"), [&] { w.assignLayers(); });
    shotDialog(&w, QStringLiteral("data_graphics"), [&] { w.showDataGraphicsDialog(); }, {}, 900);
    shotDialog(&w, QStringLiteral("reports"), [&] { w.showReports(); }, {}, 1200);

    // ---- 10. Import (confirmation) and Export (selection or whole diagram)
    const QString csv = g_out + QStringLiteral("/../sample_import.csv");
    {
        QFile f(csv);
        if (f.open(QIODevice::WriteOnly)) {
            f.write("label,type,vendor,ip_address,source_id,target_id\n"
                    "DC-Core,switch,Arista,10.9.0.1,,\n"
                    "DC-Leaf-1,switch,Arista,10.9.0.11,,\n"
                    "DC-Leaf-2,switch,Arista,10.9.0.12,,\n"
                    ",,,,DC-Core,DC-Leaf-1\n"
                    ",,,,DC-Core,DC-Leaf-2\n");
        }
    }
    shotDialog(&w, QStringLiteral("import_confirm"), [&] { w.importFile(csv); });
    QFile::remove(csv);
    w.selectObjects({id("core"), id("fw")}, false);
    settle();
    {
        bool done = false;
        QTimer::singleShot(600, &w, [&] {
            auto* box = qobject_cast<QMessageBox*>(topDialog(&w));
            save(box, QStringLiteral("export_choice"));
            if (box)
                box->reject();
            done = true;
        });
        w.exportDiagram();
        waitFor([&] { return done; }, 5000);
    }
    scene->clearSelection();
    view->zoomToFit();
    settle(500);
    save(&w, QStringLiteral("overview"));

    // ---- Help (F1): the manual with a search for "backup"
    w.showHelp(QStringLiteral("13-databases-sessions-backups-and-restores"));
    if (auto* help = w.findChild<HelpWindow*>()) {
        help->resize(1100, 700);
        settle(400);
        help->search(QStringLiteral("backup"));
        help->findNext();
        settle(400);
        save(help, QStringLiteral("help_window"));
        help->close();
    } else {
        save(nullptr, QStringLiteral("help_window"));
    }

    qInfo("%d screenshot problem(s)", g_failures);
    return g_failures == 0 ? 0 : 1;
}
