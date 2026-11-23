#include "ui/MainWindow.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "canvas/CoreAdapters.h"
#include "core/GuideSnap.h"
#include "core/Layout.h"
#include "model/StencilLibrary.h"
#include "net/AuthClient.h"
#include "net/SyncClient.h"
#include "ui/CanvasView.h"
#include "canvas/TextStyle.h"
#include "model/Clipboard.h"
#include "model/LibraryHistory.h"
#include "model/Pages.h"
#include "model/NodeDefaults.h"
#include "model/ObjectSearch.h"
#include "ui/BulkEditDialog.h"
#include "ui/ConnectDialog.h"
#include "ui/DataGraphicsDialog.h"
#include "ui/ProblemsPane.h"
#include "ui/ReportDialog.h"
#include "ui/RulesDialog.h"
#include "model/ValidationRules.h"
#include "model/Validator.h"
#include "ui/FindPane.h"
#include "ui/HelpWindow.h"
#include "ui/InlineTextEditor.h"
#include "io/ImportCommon.h"
#include "ui/FormatDialogs.h"
#include "ui/LayersDialog.h"
#include "ui/LoginDialog.h"
#include "io/CsvFormat.h"
#include "io/DxfFormat.h"
#include "io/EmfFormat.h"
#include "io/SceneCapture.h"
#include "io/SvgFormat.h"
#include "io/VisioFormat.h"
#include "ui/Icons.h"
#include "ui/PropertyTable.h"
#include "ui/ShapeDataDialog.h"
#include "ui/Ribbon.h"
#include "ui/StencilPalette.h"
#include "undo/EditLock.h"
#include "undo/GraphCommands.h"
#include "undo/PageCommands.h"
#include "undo/UndoCoordinator.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCollator>
#include <QCursor>
#include <QJsonDocument>
#include <QMimeData>
#include <QActionGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QFontComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QSlider>
#include <QStatusBar>
#include <QTabBar>
#include <QToolButton>
#include <QToolBar>
#include <QUndoStack>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <tuple>
#include <utility>

namespace visio {

namespace {
QString newUuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// Shape Data as shown/edited: network nodes always offer the default properties
// (vendor, type, ports, port_count, speed, sfp), containers only what they store.
QJsonObject shapeDataOf(const VisioNodeItem* n)
{
    const QJsonObject data = n->properties().value(QStringLiteral("data")).toObject();
    return n->isContainer() ? data : withDefaultNodeData(data);
}

// Shape Data of a shape / Connector Data of a connector, with the default keys.
QJsonObject objectDataOf(const VisioScene* scene, const QString& id)
{
    if (const VisioNodeItem* n = scene->node(id))
        return shapeDataOf(n);
    if (const VisioEdgeItem* e = scene->edge(id))
        return withDefaultConnectorData(e->properties().value(QStringLiteral("data")).toObject());
    return {};
}

QString displayName(const QString& shape)
{
    if (shape.isEmpty())
        return shape;
    return shape.left(1).toUpper() + shape.mid(1);
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_sync(new SyncClient(this))
    , m_undoStack(new QUndoStack(this))
{
    m_scene = new VisioScene(m_sync, this);
    // Central area: drawing page + Visio-style page tabs underneath.
    auto* central = new QWidget(this);
    auto* centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    m_view = new CanvasView(m_scene, central);
    centralLayout->addWidget(m_view, 1);
    // Visio-style page tabs underneath: click to switch, double-click to rename,
    // drag to reorder, right-click for Insert / Rename / Delete / Move; "+" adds a page.
    auto* tabsRow = new QHBoxLayout;
    tabsRow->setContentsMargins(0, 0, 0, 0);
    tabsRow->setSpacing(2);
    m_pageTabs = new QTabBar(central);
    m_pageTabs->setObjectName(QStringLiteral("pageTabs"));
    m_pageTabs->setShape(QTabBar::RoundedSouth);
    m_pageTabs->setDrawBase(false);
    m_pageTabs->setMovable(true);
    m_pageTabs->setExpanding(false);
    m_pageTabs->setContextMenuPolicy(Qt::CustomContextMenu);
    m_pageTabs->addTab(tr("Page-1"));
    auto* addPage = new QToolButton(central);
    addPage->setObjectName(QStringLiteral("addPageButton"));
    addPage->setText(QStringLiteral("+"));
    addPage->setAutoRaise(true);
    addPage->setToolTip(tr("Insert a new page"));
    tabsRow->addWidget(m_pageTabs);
    tabsRow->addWidget(addPage);
    tabsRow->addStretch(1);
    centralLayout->addLayout(tabsRow);
    setCentralWidget(central);
    m_pages = new PageSet(this);
    m_scene->setPages(m_pages);
    m_legend = new LegendWidget(m_view);
    m_legend->setObjectName(QStringLiteral("legend"));
    m_view->setOverlay(m_legend);
    connect(m_scene, &VisioScene::dataGraphicsChanged, this, [this] {
        QVector<LegendWidget::Section> sections;
        for (const VisioScene::LegendSection& s : m_scene->legend())
            sections.append({s.title, s.entries});
        m_legend->setSections(sections);
        m_view->placeOverlay();
    });
    connect(m_sync, &SyncClient::pagesReceived, m_pages, &PageSet::setFromJson);
    connect(m_pages, &PageSet::changed, this, [this] {
        rebuildPageTabs();
        if (!m_showPageWhenCreated.isEmpty() && m_pages->page(m_showPageWhenCreated))
            m_scene->setCurrentPage(std::exchange(m_showPageWhenCreated, {}));
    });
    connect(m_scene, &VisioScene::currentPageChanged, this, [this](const QString& page) {
        rebuildPageTabs();
        // Each page keeps its own zoom and position (like Visio); a page seen for the
        // first time is shown whole.
        if (!m_shownPage.isEmpty() && m_view)
            m_pageViews.insert(m_shownPage, {m_view->zoom(), m_view->viewCenter()});
        m_shownPage = page;
        if (m_view)
            m_view->setPage(page);
        if (m_fitOnLoad || !m_view)
            return; // the first snapshot is fitted when it arrives
        // Previous / Next View or a Link shape sets the view itself (one history entry).
        if (m_view->isNavigatingHistory() || m_quietPageSwitch)
            return;
        const QString name = m_pages->nameOf(page);
        if (m_pageViews.contains(page))
            m_view->restoreView({m_pageViews.value(page).first, m_pageViews.value(page).second, name}, name);
        else {
            m_view->zoomToFit();
            m_view->markView(name);
        }
    });
    connect(m_view, &CanvasView::pageRequested, this, [this](const QString& page) {
        if (m_pages->page(page)) // a deleted page stays where we are
            m_scene->setCurrentPage(page);
    });
    connect(addPage, &QToolButton::clicked, this, &MainWindow::newPage);
    connect(m_pageTabs, &QTabBar::currentChanged, this, [this](int index) {
        if (m_rebuildingTabs || index < 0)
            return;
        m_scene->setCurrentPage(m_pageTabs->tabData(index).toString());
    });
    connect(m_pageTabs, &QTabBar::tabBarDoubleClicked, this, [this](int index) {
        if (index >= 0)
            renamePage(m_pageTabs->tabData(index).toString());
    });
    connect(m_pageTabs, &QTabBar::tabMoved, this, [this] {
        if (m_rebuildingTabs)
            return;
        QStringList order;
        for (int i = 0; i < m_pageTabs->count(); ++i)
            order.append(m_pageTabs->tabData(i).toString());
        // Applied when the mouse is released (the tab bar keeps moving tabs while dragging).
        QTimer::singleShot(0, this, [this, order] { applyPageOrder(order, tr("Reorder Pages")); });
    });
    connect(m_pageTabs, &QTabBar::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int index = m_pageTabs->tabAt(pos);
        const QString id = index >= 0 ? m_pageTabs->tabData(index).toString() : m_scene->currentPage();
        QMenu menu(this);
        QAction* insert = menu.addAction(tr("Insert Page"));
        QAction* rename = menu.addAction(tr("Rename Page..."));
        QAction* remove = menu.addAction(tr("Delete Page"));
        menu.addSeparator();
        QAction* left = menu.addAction(tr("Move Left"));
        QAction* right = menu.addAction(tr("Move Right"));
        const int at = m_pages->indexOf(id);
        remove->setEnabled(m_pages->pages().size() > 1);
        left->setEnabled(at > 0);
        right->setEnabled(at >= 0 && at + 1 < m_pages->pages().size());
        QAction* chosen = menu.exec(m_pageTabs->mapToGlobal(pos));
        if (chosen == insert)
            newPage();
        else if (chosen == rename)
            renamePage(id);
        else if (chosen == remove)
            deletePage(id);
        else if (chosen == left)
            movePage(id, -1);
        else if (chosen == right)
            movePage(id, +1);
    });

    auto* dock = new QDockWidget(tr("Shapes"), this);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    m_library = new StencilLibrary(this);
    m_sharedLibrary = new StencilLibrary(this);
    m_palette = new StencilPalette(m_library, m_sharedLibrary, m_sync, dock);
    dock->setWidget(m_palette);
    addDockWidget(Qt::LeftDockWidgetArea, dock);

    m_findDock = new QDockWidget(tr("Find"), this);
    m_findDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
                            QDockWidget::DockWidgetFloatable);
    m_findPane = new FindPane(m_scene, m_findDock);
    m_findDock->setWidget(m_findPane);
    addDockWidget(Qt::RightDockWidgetArea, m_findDock);
    m_findDock->hide();

    // Problems pane: network validation against the team's rules.
    m_rules = new RuleSet(this);
    m_ruleHistory = new RuleHistory(m_rules, m_sync, this);
    m_problemsDock = new QDockWidget(tr("Problems"), this);
    m_problemsDock->setObjectName(QStringLiteral("problemsDock"));
    m_problemsDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
                                QDockWidget::DockWidgetFloatable);
    m_problems = new ProblemsPane(m_problemsDock);
    m_problemsDock->setWidget(m_problems);
    addDockWidget(Qt::BottomDockWidgetArea, m_problemsDock);
    m_problemsDock->hide();
    m_validateTimer = new QTimer(this);
    m_validateTimer->setSingleShot(true);
    m_validateTimer->setInterval(400);
    connect(m_validateTimer, &QTimer::timeout, this, &MainWindow::runValidation);
    auto scheduleValidation = [this] {
        if (m_problemsDock->isVisible())
            m_validateTimer->start();
    };
    connect(m_scene, &VisioScene::objectChanged, m_validateTimer, scheduleValidation);
    connect(m_scene, &VisioScene::objectsChanged, m_validateTimer, scheduleValidation);
    connect(m_scene, &VisioScene::graphReset, m_validateTimer, scheduleValidation);
    connect(m_rules, &RuleSet::changed, m_validateTimer, scheduleValidation);
    connect(m_sync, &SyncClient::rulesReceived, m_rules, &RuleSet::setFromJson);
    connect(m_ruleHistory, &RuleHistory::statusMessage, this, &MainWindow::showStatus);
    connect(m_problemsDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible)
            runValidation();
        else
            m_scene->setProblemMarkers({});
    });
    connect(m_problems, &ProblemsPane::selectRequested, this, &MainWindow::selectObjects);
    connect(m_problems, &ProblemsPane::zoomRequested, this, [this](const QString& id) {
        selectObjects({id}, false);
        QRectF r;
        if (const VisioNodeItem* n = m_scene->node(id))
            r = n->bodySceneRect();
        else if (const VisioEdgeItem* e = m_scene->edge(id))
            r = e->sceneBoundingRect();
        if (!r.isNull())
            m_view->zoomToRect(r, std::max(r.width(), r.height()) * 1.5 + 120, tr("Zoom to Problem"));
    });
    connect(m_problems, &ProblemsPane::bulkEditRequested, this, [this] {
        QStringList ids = m_problems->selectedObjectIds();
        if (ids.isEmpty())
            ids = selectedIds(ApplyTo::Both);
        bulkEdit(ids);
    });
    connect(m_problems, &ProblemsPane::rulesRequested, this, &MainWindow::showRulesDialog);
    connect(m_problems, &ProblemsPane::recheckRequested, this, &MainWindow::runValidation);
    connect(m_findPane, &FindPane::hitsChanged, m_scene, &VisioScene::setSearchHits);
    connect(m_findPane, &FindPane::selectRequested, this, &MainWindow::selectObjects);
    connect(m_findPane, &FindPane::editRequested, this, &MainWindow::editFoundObject);
    connect(m_findDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        m_scene->setSearchHits(visible ? m_findPane->hitIds() : QStringList());
    });
    // Keep results current while objects change (local edits, undo, other users).
    auto* findRefresh = new QTimer(this);
    findRefresh->setSingleShot(true);
    findRefresh->setInterval(300);
    connect(findRefresh, &QTimer::timeout, m_findPane, &FindPane::refresh);
    // Model signals only: never QGraphicsScene::changed (see VisioScene::objectsChanged).
    auto scheduleFindRefresh = [this, findRefresh] {
        if (m_findDock->isVisible() && !findRefresh->isActive())
            findRefresh->start();
    };
    connect(m_scene, &VisioScene::objectChanged, findRefresh, scheduleFindRefresh);
    connect(m_scene, &VisioScene::objectsChanged, findRefresh, scheduleFindRefresh);
    connect(m_scene, &VisioScene::graphReset, findRefresh, scheduleFindRefresh);

    m_coordinator = new UndoCoordinator(m_undoStack, m_scene, m_sync, this);
    m_auth = new AuthClient(this);

    buildActions();
    buildStatusBar();

    connect(m_view, &CanvasView::stencilDropped, this, &MainWindow::onStencilDropped);
    connect(m_view, &CanvasView::contextMenuRequestedFor, this, &MainWindow::onContextMenu);
    connect(m_view, &CanvasView::objectDoubleClicked, this, &MainWindow::onObjectDoubleClicked);

    connect(m_scene, &VisioScene::statusMessage, this, &MainWindow::showStatus);
    connect(m_scene, &VisioScene::moveCommitted, this, &MainWindow::onMoveCommitted);
    connect(m_scene, &VisioScene::movesCommitted, this, [this](const QVector<NodeMove>& moves) {
        m_coordinator->submit(std::make_unique<MoveNodesCommand>(m_scene, moves));
    });
    // Drop into / out of a container (v1.13): position + parent of every dragged shape
    // in one undo step, under the drag's locks.
    connect(m_scene, &VisioScene::reparentRequested, this,
            [this](const QVector<NodeReparent>& changes, const QStringList& lockIds) {
        QVector<MultiPropertyCommand::Change> c;
        for (const NodeReparent& r : changes)
            c.append({r.id, r.before, r.after});
        auto cmd = std::make_unique<MultiPropertyCommand>(m_scene, std::move(c), tr("Move into Container"));
        cmd->setRevertOnFailedDo(true);
        m_coordinator->submit(std::move(cmd), lockIds);
    });
    // Resize by handles: already written; one undo step.
    connect(m_scene, &VisioScene::propertiesCommitted, this,
            [this](const QString& id, const QJsonObject& before, const QJsonObject& after, int version) {
                m_coordinator->submit(std::make_unique<PropertyCommand>(m_scene, id, before, after, tr("Resize"), version));
            });
    connect(m_scene, &VisioScene::copyDragRequested, this, &MainWindow::copyObjects);
    connect(m_scene, &VisioScene::linkActivated, this, &MainWindow::followLink);
    connect(m_scene, &VisioScene::reattachRequested, this, &MainWindow::reattachConnector);
    connect(m_scene, &VisioScene::waypointsRequested, this, [this](const QString& id, const QJsonArray& waypoints) {
        VisioEdgeItem* e = m_scene->edge(id);
        if (!e)
            return;
        auto lock = beginEdit({id}, tr("the connector"));
        if (!lock || !m_scene->edge(id)) {
            if (VisioEdgeItem* still = m_scene->edge(id))
                m_scene->rerouteEdge(still); // drop the preview
            return;
        }
        const QJsonValue before = m_scene->edge(id)->properties().value(QStringLiteral("waypoints"));
        m_coordinator->submit(std::make_unique<PropertyCommand>(
                                  m_scene, id, QJsonObject{{QStringLiteral("waypoints"), before.isUndefined() ? QJsonValue(QJsonArray()) : before}},
                                  QJsonObject{{QStringLiteral("waypoints"), waypoints}}, tr("Reshape Connector")),
                              lock->takeIds());
        // Until the server confirms, the route shows the new shape; a rejection re-routes it.
        connect(m_coordinator, &UndoCoordinator::busyChanged, this, [this, id](bool busy) {
            if (!busy)
                if (VisioEdgeItem* still = m_scene->edge(id))
                    m_scene->rerouteEdge(still);
        }, Qt::SingleShotConnection);
    });
    connect(m_scene, &VisioScene::objectsChanged, this, [this] {
        if (m_selectWhenCreated.isEmpty())
            return;
        for (const QString& id : std::as_const(m_selectWhenCreated))
            if (!m_scene->containsObject(id))
                return;
        const QStringList ids = std::exchange(m_selectWhenCreated, {});
        selectObjects(ids, false);
    });
    // Group / ungroup / their undo change the "groups" property: refresh the frames.
    connect(m_undoStack, &QUndoStack::indexChanged, m_scene, &VisioScene::applyGroupSelection);
    connect(m_scene, &VisioScene::connectionRequested, this, &MainWindow::onConnectionRequested);
    connect(m_scene, &VisioScene::graphReset, m_coordinator, &UndoCoordinator::reset);
    // Start of a session: show the whole diagram (Fit to Window). Reconnects after a
    // network drop keep the user's current view.
    connect(m_scene, &VisioScene::graphReset, this, [this] {
        if (!m_fitOnLoad)
            return;
        m_fitOnLoad = false;
        // Right away, before control returns to the event loop: the snapshot was loaded
        // synchronously, so the first paint already shows the fitted view (a deferred
        // fit painted the diagram at the old view first and then jumped: flicker).
        if (m_view->viewport()->width() > 1 && m_view->viewport()->height() > 1)
            m_view->zoomToFit();
        else // window not laid out yet: fit once it is
            QTimer::singleShot(0, m_view, &CanvasView::zoomToFit);
    });
    // Selecting N items emits selectionChanged N times; updating the ribbon each
    // time scans the whole selection (O(N^2): minutes for a Find hit list of
    // thousands). Coalesce into one update per event-loop pass.
    auto* actionsTimer = new QTimer(this);
    actionsTimer->setSingleShot(true);
    actionsTimer->setInterval(0);
    connect(actionsTimer, &QTimer::timeout, this, &MainWindow::updateActions);
    connect(m_scene, &QGraphicsScene::selectionChanged, actionsTimer, qOverload<>(&QTimer::start));

    connect(m_coordinator, &UndoCoordinator::statusMessage, this, &MainWindow::showStatus);
    connect(m_coordinator, &UndoCoordinator::availabilityChanged, this, &MainWindow::updateActions);

    connect(m_sync, &SyncClient::libraryReceived, this, [this](const QJsonArray& categories, const QString& scope) {
        (scope == QLatin1String("shared") ? m_sharedLibrary : m_library)->setFromJson(categories);
    });
    connect(m_palette->history(), &LibraryHistory::statusMessage, this, &MainWindow::showStatus);
    connect(m_sync, &SyncClient::connected, this, [this] {
        m_connLabel->setText(tr("Connected as %1").arg(m_userId));
        m_ribbon->setUserText(m_userId);
        m_sync->requestLibrary(QStringLiteral("personal"));
        m_sync->requestLibrary(QStringLiteral("shared"));
        m_sync->requestRules();
        m_palette->history()->clear(); // the library may have changed while we were away
        m_palette->updateActions();
    });
    connect(m_sync, &SyncClient::disconnected, this, [this] {
        m_connLabel->setText(tr("Disconnected (retrying)"));
        m_ribbon->setUserText(tr("%1 (offline)").arg(m_userId));
        m_palette->updateActions();
    });
    connect(m_sync, &SyncClient::authenticationRequired, this, [this](const QString& reason) {
        m_connLabel->setText(tr("Not logged in"));
        m_ribbon->setUserText(tr("%1 (logged out)").arg(m_userId));
        m_token.clear();
        // Queued: never open a modal dialog from inside the socket's signal.
        QTimer::singleShot(0, this, [this, reason] {
            showLoginDialog(tr("Disconnected: %1").arg(reason), QString(), m_serverBase);
        });
    });
    connect(m_sync, &SyncClient::connectionError, this,
            [this](const QString& msg) { showStatus(tr("Connection error: %1").arg(msg), 5000); });
    connect(m_sync, &SyncClient::serverError, this, [this](const QString& code, const QString& msg, const QStringList&) {
        showStatus(tr("Server error %1: %2").arg(code, msg), 6000);
    });

    resize(1280, 800);
    setWindowTitle(tr("Network Designer"));
    m_ribbon->setDocumentTitle(tr("Drawing1 - Network Designer"));
    updateActions();
}

MainWindow::~MainWindow()
{
    // An in-place text edit still holds its lock: release it while the sync client lives.
    if (m_inlineEditor)
        m_inlineEditor->disconnect(this);
    m_inlineLock.reset();
    // Qt would delete our children in creation order (SyncClient first) and only
    // after this destructor has run, so the scene's selectionChanged etc. would call
    // slots on a half-destroyed MainWindow. Cut every signal into this window, then
    // destroy dependents before their dependencies.
    for (QObject* src : {static_cast<QObject*>(m_sync), static_cast<QObject*>(m_scene),
                         static_cast<QObject*>(m_coordinator), static_cast<QObject*>(m_undoStack),
                         static_cast<QObject*>(m_view), static_cast<QObject*>(m_library), static_cast<QObject*>(m_sharedLibrary),
                         static_cast<QObject*>(m_findPane), static_cast<QObject*>(m_findDock),
                         static_cast<QObject*>(m_problems), static_cast<QObject*>(m_problemsDock),
                         static_cast<QObject*>(m_rules), static_cast<QObject*>(m_ruleHistory),
                         static_cast<QObject*>(m_validateTimer)})
        if (src)
            src->disconnect(this);
    if (m_validateTimer)
        m_validateTimer->stop();
    delete m_problemsDock; // its visibility handler touches the scene
    m_problemsDock = nullptr;
    m_problems = nullptr;

    delete m_palette; // references library and sync
    m_palette = nullptr;
    delete m_findDock; // the find pane references the scene
    m_findDock = nullptr;
    m_findPane = nullptr;
    delete m_coordinator; // references stack, scene and sync
    m_coordinator = nullptr;
    if (m_view)
        m_view->setScene(nullptr);
    delete m_scene; // items reference the sync client
    m_scene = nullptr;
    delete m_undoStack;
    m_undoStack = nullptr;
    delete m_sync;
    m_sync = nullptr;
}

QAction* MainWindow::makeAction(const QString& icon, const QString& text, const QString& tip)
{
    auto* a = new QAction(visioIcon(icon), text, this);
    if (!tip.isEmpty())
        a->setToolTip(tip);
    addAction(a); // window-wide shortcuts (there is no menu bar)
    return a;
}

void MainWindow::buildActions()
{
    m_ribbon = new Ribbon(this);
    setMenuWidget(m_ribbon);

    // ---- File ----
    QMenu* fileMenu = m_ribbon->fileMenu();
    QAction* loginAct = fileMenu->addAction(tr("&Log In / Switch User..."));
    connect(loginAct, &QAction::triggered, this, [this] { showLoginDialog(); });
    QAction* logoutAct = fileMenu->addAction(tr("Log &Out"));
    connect(logoutAct, &QAction::triggered, this, &MainWindow::logOut);
    fileMenu->addSeparator();
    QAction* importAct = fileMenu->addAction(tr("&Import..."));
    importAct->setShortcut(QKeySequence::Open);
    importAct->setToolTip(tr("Add a Visio drawing/template, CSV table, SVG, EMF or DXF drawing to the diagram"));
    addAction(importAct);
    connect(importAct, &QAction::triggered, this, &MainWindow::importDiagram);
    QAction* exportAct = fileMenu->addAction(tr("&Export..."));
    exportAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    addAction(exportAct);
    connect(exportAct, &QAction::triggered, this, &MainWindow::exportDiagram);
    QAction* importStencilAct = fileMenu->addAction(tr("Import Visio &Stencil..."));
    connect(importStencilAct, &QAction::triggered, this, [this] { m_palette->importStencil(); });
    QAction* exportStencilAct = fileMenu->addAction(tr("Export Shapes Category as Stencil..."));
    connect(exportStencilAct, &QAction::triggered, this, [this] { m_palette->exportStencil(); });
    fileMenu->addSeparator();
    QAction* quitAct = fileMenu->addAction(tr("E&xit"));
    quitAct->setShortcut(QKeySequence::Quit);
    addAction(quitAct);
    connect(quitAct, &QAction::triggered, this, &QWidget::close);

    // ---- Quick Access Toolbar: Undo / Redo arrows ----
    // Not QUndoStack::createUndoAction(): that would call undo() synchronously
    // and bypass the lock/version round-trip.
    // The arrows always act on the drawing. The keyboard shortcuts act on the
    // Shapes library instead while the Shapes pane has the focus (its own,
    // separate history).
    m_undoAction = makeAction(QStringLiteral("undo"), tr("Undo"));
    connect(m_undoAction, &QAction::triggered, m_coordinator, &UndoCoordinator::requestUndo);
    m_redoAction = makeAction(QStringLiteral("redo"), tr("Redo"));
    connect(m_redoAction, &QAction::triggered, m_coordinator, &UndoCoordinator::requestRedo);
    auto paletteHasFocus = [this] {
        QWidget* f = QApplication::focusWidget();
        return f && m_palette && (f == m_palette || m_palette->isAncestorOf(f));
    };
    QAction* undoKey = makeAction(QStringLiteral("undo"), tr("Undo"));
    undoKey->setShortcut(QKeySequence::Undo);
    connect(undoKey, &QAction::triggered, this, [this, paletteHasFocus] {
        if (paletteHasFocus())
            m_palette->undoLibrary();
        else if (m_coordinator->canUndo())
            m_coordinator->requestUndo();
    });
    QAction* redoKey = makeAction(QStringLiteral("redo"), tr("Redo"));
    redoKey->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
    connect(redoKey, &QAction::triggered, this, [this, paletteHasFocus] {
        if (paletteHasFocus())
            m_palette->redoLibrary();
        else if (m_coordinator->canRedo())
            m_coordinator->requestRedo();
    });
    m_ribbon->addQuickAccessAction(m_undoAction);
    m_ribbon->addQuickAccessAction(m_redoAction);

    // ================= Home =================
    const int home = m_ribbon->addTab(tr("Home"));

    m_deleteAction = makeAction(QStringLiteral("delete"), tr("Delete"), tr("Delete (Del)"));
    m_deleteAction->setShortcut(QKeySequence::Delete);
    connect(m_deleteAction, &QAction::triggered, this, &MainWindow::deleteSelection);
    QAction* findAct = makeAction(QStringLiteral("find"), tr("Find"), tr("Find shapes and connectors (Ctrl+F)"));
    findAct->setShortcut(QKeySequence::Find);
    connect(findAct, &QAction::triggered, this, &MainWindow::showFind);
    // Clipboard: the keys act on the drawing while the canvas has the focus (the
    // Shapes pane has its own Copy / Paste, and text fields keep theirs).
    auto canvasKey = [this](QAction* a, const QKeySequence& key) {
        removeAction(a);
        a->setShortcut(key);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        m_view->addAction(a);
    };
    m_pasteAction = makeAction(QStringLiteral("paste"), tr("Paste"), tr("Paste shapes (Ctrl+V)"));
    canvasKey(m_pasteAction, QKeySequence::Paste);
    connect(m_pasteAction, &QAction::triggered, this, &MainWindow::pasteClipboard);
    m_cutAction = makeAction(QStringLiteral("cut"), tr("Cut"), tr("Cut (Ctrl+X)"));
    canvasKey(m_cutAction, QKeySequence::Cut);
    connect(m_cutAction, &QAction::triggered, this, &MainWindow::cutSelection);
    m_copyAction = makeAction(QStringLiteral("copy"), tr("Copy"), tr("Copy (Ctrl+C)"));
    canvasKey(m_copyAction, QKeySequence::Copy);
    connect(m_copyAction, &QAction::triggered, this, &MainWindow::copySelection);
    m_duplicateAction = makeAction(QStringLiteral("duplicate"), tr("Duplicate"), tr("Duplicate (Ctrl+D)"));
    canvasKey(m_duplicateAction, QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(m_duplicateAction, &QAction::triggered, this, &MainWindow::duplicateSelection);
    // Arrow keys nudge the selection: one grid step, Shift + arrow one pixel.
    for (const auto& [key, dx, dy] : std::vector<std::tuple<int, int, int>>{
             {Qt::Key_Left, -1, 0}, {Qt::Key_Right, 1, 0}, {Qt::Key_Up, 0, -1}, {Qt::Key_Down, 0, 1}}) {
        for (const bool fine : {false, true}) {
            auto* a = new QAction(this);
            canvasKey(a, QKeySequence(fine ? (Qt::SHIFT | Qt::Key(key)) : QKeyCombination(Qt::Key(key))));
            const qreal step = fine ? 1.0 : VisioScene::kGridSize;
            connect(a, &QAction::triggered, this, [this, dx = dx, dy = dy, step] { nudgeSelection(dx * step, dy * step); });
        }
    }
    // F2: edit the selected shape's / connector's text in place.
    auto* editText = new QAction(this);
    canvasKey(editText, QKeySequence(Qt::Key_F2));
    connect(editText, &QAction::triggered, this, [this] {
        const QStringList ids = selectedIds(ApplyTo::Both);
        if (ids.size() == 1)
            startInlineEdit(ids.first());
    });
    // Typing on a selected shape starts editing its text with that character.
    connect(m_view, &CanvasView::textTyped, this, [this](const QString& text) {
        const QStringList ids = selectedIds(ApplyTo::Both);
        if (ids.size() == 1)
            startInlineEdit(ids.first(), text);
    });
    m_selectAllAction = makeAction(QStringLiteral("select_all"), tr("Select All"), tr("Select All (Ctrl+A)"));
    canvasKey(m_selectAllAction, QKeySequence::SelectAll);
    connect(m_selectAllAction, &QAction::triggered, this, &MainWindow::selectAll);
    m_needsSelection << m_cutAction << m_copyAction << m_duplicateAction;
    RibbonGroup* clipboard = m_ribbon->addGroup(home, tr("Clipboard"));
    clipboard->addLargeAction(m_pasteAction);
    clipboard->addSmallActions({m_cutAction, m_copyAction, m_duplicateAction});
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::updateActions);

    RibbonGroup* editing = m_ribbon->addGroup(home, tr("Editing"));
    editing->addLargeAction(findAct);
    editing->addLargeAction(m_deleteAction);
    editing->addSmallActions({m_selectAllAction});

    // Font: family + size on top, B I U / colour / dialog launcher underneath.
    auto toggleFont = [this](QAction* act, const char* key, const QString& on, const QString& off) {
        act->setCheckable(true);
        connect(act, &QAction::triggered, this, [this, key, on, off](bool checked) {
            applyToSelection(QJsonObject{{QLatin1String(key), checked}}, checked ? on : off);
        });
    };
    m_boldAction = makeAction(QStringLiteral("bold"), tr("Bold"), tr("Bold (Ctrl+B)"));
    m_boldAction->setShortcut(QKeySequence::Bold);
    toggleFont(m_boldAction, "bold", tr("Bold"), tr("Not Bold"));
    m_italicAction = makeAction(QStringLiteral("italic"), tr("Italic"), tr("Italic (Ctrl+I)"));
    m_italicAction->setShortcut(QKeySequence::Italic);
    toggleFont(m_italicAction, "italic", tr("Italic"), tr("Not Italic"));
    m_underlineAction = makeAction(QStringLiteral("underline"), tr("Underline"), tr("Underline (Ctrl+U)"));
    m_underlineAction->setShortcut(QKeySequence::Underline);
    toggleFont(m_underlineAction, "underline", tr("Underline"), tr("No Underline"));
    QAction* textColor = makeAction(QStringLiteral("text_color"), tr("Font Color"));
    connect(textColor, &QAction::triggered, this, [this] { pickSelectionColor("text_color", tr("Font Color")); });
    QAction* fontDialog = makeAction(QStringLiteral("text"), tr("Font..."), tr("Font settings for the selection"));
    connect(fontDialog, &QAction::triggered, this, &MainWindow::showFontDialog);

    m_fontFamily = new QFontComboBox(this);
    m_fontFamily->setFixedWidth(150);
    m_fontFamily->setToolTip(tr("Font"));
    connect(m_fontFamily, &QFontComboBox::activated, this, [this] {
        applyToSelection(QJsonObject{{QStringLiteral("font_family"), m_fontFamily->currentFont().family()}},
                         tr("Font"));
    });
    m_fontSize = new QComboBox(this);
    m_fontSize->setEditable(true);
    m_fontSize->setFixedWidth(56);
    m_fontSize->setToolTip(tr("Font Size"));
    for (int pt : {6, 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72})
        m_fontSize->addItem(QString::number(pt));
    auto applySize = [this] {
        bool ok = false;
        const double pt = m_fontSize->currentText().toDouble(&ok);
        if (ok && pt >= 4.0 && pt <= 144.0)
            applyToSelection(QJsonObject{{QStringLiteral("font_size"), pt}}, tr("Font Size"));
        else
            syncFontControls();
    };
    connect(m_fontSize, &QComboBox::activated, this, applySize);
    connect(m_fontSize->lineEdit(), &QLineEdit::returnPressed, this, applySize);

    RibbonGroup* font = m_ribbon->addGroup(home, tr("Font"));
    font->addRows({{m_fontFamily, m_fontSize},
                   {RibbonGroup::iconButton(m_boldAction, font), RibbonGroup::iconButton(m_italicAction, font),
                    RibbonGroup::iconButton(m_underlineAction, font), RibbonGroup::iconButton(textColor, font),
                    RibbonGroup::iconButton(fontDialog, font)}});
    m_needsSelection << m_boldAction << m_italicAction << m_underlineAction << textColor << fontDialog;
    m_needsSelectionWidgets << m_fontFamily << m_fontSize;

    // Shape Styles
    QAction* fill = makeAction(QStringLiteral("fill"), tr("Fill"));
    connect(fill, &QAction::triggered, this, [this] {
        const QJsonObject first = firstSelectedProperties(ApplyTo::Shapes);
        if (first.isEmpty())
            return;
        auto lock = beginEdit(selectedIds(ApplyTo::Shapes), tr("the fill"));
        if (!lock)
            return;
        const QColor initial = QColor::fromString(first.value(QStringLiteral("fill")).toString());
        const QColor c = QColorDialog::getColor(initial.isValid() ? initial : QColor(Qt::white), this, tr("Fill"));
        if (c.isValid())
            applyToSelection(QJsonObject{{QStringLiteral("fill"), c.name()}}, tr("Fill"), ApplyTo::Shapes,
                             lock.get());
    });
    QAction* line = makeAction(QStringLiteral("line_color"), tr("Line"));
    connect(line, &QAction::triggered, this, [this] { pickSelectionColor("line_color", tr("Line Color")); });
    auto* weightMenu = new QMenu(this);
    for (double w : {0.75, 1.0, 1.5, 2.25, 3.0, 4.5, 6.0})
        connect(weightMenu->addAction(tr("%1 pt").arg(w)), &QAction::triggered, this, [this, w] {
            applyToSelection(QJsonObject{{QStringLiteral("line_width"), w}}, tr("Line Weight"));
        });
    auto* patternMenu = new QMenu(this);
    const QList<QPair<QString, QString>> patterns{{QStringLiteral("solid"), tr("Solid")},
                                                  {QStringLiteral("dash"), tr("Dash")},
                                                  {QStringLiteral("dot"), tr("Dot")},
                                                  {QStringLiteral("dashdot"), tr("Dash Dot")}};
    for (const auto& pat : patterns)
        connect(patternMenu->addAction(pat.second), &QAction::triggered, this, [this, key = pat.first] {
            applyToSelection(QJsonObject{{QStringLiteral("line_pattern"), key}}, tr("Line Pattern"));
        });
    RibbonGroup* styles = m_ribbon->addGroup(home, tr("Shape Styles"));
    styles->addSmallActions({fill, line});
    QToolButton* weightBtn = styles->addLargeMenu(visioIcon(QStringLiteral("line_weight")), tr("Weight"), weightMenu);
    QToolButton* patternBtn =
        styles->addLargeMenu(visioIcon(QStringLiteral("line_pattern")), tr("Dashes"), patternMenu);
    m_needsSelection << fill << line;
    m_needsSelectionWidgets << weightBtn << patternBtn;

    // Tools
    m_pointerAction = makeAction(QStringLiteral("pointer"), tr("Pointer Tool"));
    m_connectorAction = makeAction(QStringLiteral("connector"), tr("Connector"),
                                   tr("Connector: drag from one shape to another to connect them"));
    m_moveAction = makeAction(QStringLiteral("pan"), tr("Move"),
                              tr("Move: drag to pan the page (shapes stay put). With any tool: Ctrl + right-drag"));
    auto* tools = new QActionGroup(this);
    for (QAction* a : {m_pointerAction, m_moveAction, m_connectorAction}) {
        a->setCheckable(true);
        tools->addAction(a);
    }
    m_pointerAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    m_moveAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
    m_connectorAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_3));
    connect(m_pointerAction, &QAction::triggered, this, [this] { setTool(Tool::Pointer); });
    connect(m_moveAction, &QAction::triggered, this, [this] { setTool(Tool::Move); });
    connect(m_connectorAction, &QAction::triggered, this, [this] { setTool(Tool::Connector); });
    m_connectShapesAction = makeAction(QStringLiteral("connect"), tr("Connect Shapes"),
                                       tr("Connect Shapes: connect the two selected shapes (no dragging needed)"));
    connect(m_connectShapesAction, &QAction::triggered, this, &MainWindow::connectSelectedShapes);
    RibbonGroup* toolsGroup = m_ribbon->addGroup(home, tr("Tools"));
    toolsGroup->addLargeAction(m_pointerAction);
    toolsGroup->addLargeAction(m_moveAction);
    toolsGroup->addLargeAction(m_connectorAction);
    toolsGroup->addLargeAction(m_connectShapesAction);

    m_setLinkAction = makeAction(QStringLiteral("link"), tr("Link"),
                                 tr("Link: let the selected shape point at another shape, on this or another page "
                                    "(click its chain badge to go there)"));
    connect(m_setLinkAction, &QAction::triggered, this, [this] {
        if (VisioNodeItem* n = selectedShape())
            changeLinkTarget(n->id());
    });
    m_goToLinkAction = makeAction(QStringLiteral("link_go"), tr("Go to Target"),
                                  tr("Show the selected shape's link target (Previous View returns)"));
    connect(m_goToLinkAction, &QAction::triggered, this, [this] {
        if (VisioNodeItem* n = selectedShape(); n && n->hasLink())
            followLink(n->id());
    });
    m_removeLinkAction = makeAction(QStringLiteral("delete"), tr("Remove Link"),
                                    tr("Remove the selected shape's link (the shape stays)"));
    connect(m_removeLinkAction, &QAction::triggered, this, [this] {
        if (VisioNodeItem* n = selectedShape(); n && n->hasLink())
            setLinkTarget(n->id(), QString());
    });
    RibbonGroup* linksGroup = m_ribbon->addGroup(home, tr("Links"));
    linksGroup->addLargeAction(m_setLinkAction);
    linksGroup->addSmallActions({m_goToLinkAction, m_removeLinkAction});

    QAction* problemsAct = makeAction(QStringLiteral("problems"), tr("Problems"),
                                      tr("Problems (F8): check the network against the team's rules"));
    problemsAct->setCheckable(true);
    problemsAct->setShortcut(QKeySequence(Qt::Key_F8));
    connect(problemsAct, &QAction::toggled, this, [this](bool on) { m_problemsDock->setVisible(on); });
    connect(m_problemsDock, &QDockWidget::visibilityChanged, problemsAct, &QAction::setChecked);
    QAction* rulesAct = makeAction(QStringLiteral("rules"), tr("Rules"), tr("Edit the team's validation rules"));
    connect(rulesAct, &QAction::triggered, this, &MainWindow::showRulesDialog);
    QAction* bulkAct = makeAction(QStringLiteral("bulk_edit"), tr("Bulk Edit"),
                                  tr("Bulk Edit: set or remove a Shape/Connector Data value on all selected objects"));
    connect(bulkAct, &QAction::triggered, this, [this] { bulkEdit(selectedIds(ApplyTo::Both)); });
    m_needsSelection << bulkAct;
    RibbonGroup* validateGroup = m_ribbon->addGroup(home, tr("Validate"));
    validateGroup->addLargeAction(problemsAct);
    validateGroup->addLargeAction(rulesAct);
    validateGroup->addLargeAction(bulkAct);
    setTool(m_scene->connectorTool() ? Tool::Connector : Tool::Pointer);

    // Connector: routing style, arrows, full properties dialog (connectors only).
    auto* routingMenu = new QMenu(this);
    for (const char* style : {"orthogonal", "straight", "curved"}) {
        const QString key = QLatin1String(style);
        QAction* a = routingMenu->addAction(visioIcon(QStringLiteral("route_") + key),
                                            ConnectorDialog::routingTitle(key));
        connect(a, &QAction::triggered, this, [this, key] {
            applyToSelection(QJsonObject{{QStringLiteral("style"), key}}, tr("Routing Style"), ApplyTo::Connectors);
        });
    }
    auto arrowMenu = [this](const char* propKey, const QString& undoText) {
        auto* m = new QMenu(this);
        for (const QString& kind : VisioEdgeItem::arrowKinds())
            connect(m->addAction(ConnectorDialog::arrowTitle(kind)), &QAction::triggered, this,
                    [this, propKey, kind, undoText] {
                        applyToSelection(QJsonObject{{QLatin1String(propKey), kind}}, undoText, ApplyTo::Connectors);
                    });
        return m;
    };
    QAction* connProps = makeAction(QStringLiteral("connect"), tr("Properties"), tr("Connector Properties..."));
    connect(connProps, &QAction::triggered, this, &MainWindow::showConnectorDialog);
    m_needsConnector << connProps;
    RibbonGroup* connGroup = m_ribbon->addGroup(home, tr("Connector"));
    m_needsConnectorWidgets
        << connGroup->addLargeMenu(visioIcon(QStringLiteral("route_orthogonal")), tr("Routing"), routingMenu)
        << connGroup->addLargeMenu(visioIcon(QStringLiteral("arrow_begin")), tr("Begin"),
                                   arrowMenu("begin_arrow", tr("Begin Arrow")))
        << connGroup->addLargeMenu(visioIcon(QStringLiteral("arrow_end")), tr("End"),
                                   arrowMenu("end_arrow", tr("End Arrow")));
    connGroup->addLargeAction(connProps);

    // Arrange
    auto* alignMenu = new QMenu(this);
    const QList<std::tuple<QString, QString, core::Align>> aligns{
        {QStringLiteral("align_left"), tr("Align Left"), core::Align::Left},
        {QStringLiteral("align_center"), tr("Align Center"), core::Align::Center},
        {QStringLiteral("align_right"), tr("Align Right"), core::Align::Right},
        {QStringLiteral("align_top"), tr("Align Top"), core::Align::Top},
        {QStringLiteral("align_middle"), tr("Align Middle"), core::Align::Middle},
        {QStringLiteral("align_bottom"), tr("Align Bottom"), core::Align::Bottom}};
    for (const auto& entry : aligns) {
        const core::Align how = std::get<2>(entry);
        if (how == core::Align::Top)
            alignMenu->addSeparator();
        QAction* a = alignMenu->addAction(visioIcon(std::get<0>(entry)), std::get<1>(entry));
        connect(a, &QAction::triggered, this, [this, how] { alignSelection(how); });
        m_needsTwo << a;
    }
    QAction* distH = makeAction(QStringLiteral("distribute_h"), tr("Distribute Horizontally"));
    connect(distH, &QAction::triggered, this, [this] { distributeSelection(core::Distribute::Horizontal); });
    QAction* distV = makeAction(QStringLiteral("distribute_v"), tr("Distribute Vertically"));
    connect(distV, &QAction::triggered, this, [this] { distributeSelection(core::Distribute::Vertical); });
    auto* positionMenu = new QMenu(this);
    positionMenu->addAction(distH);
    positionMenu->addAction(distV);
    m_needsThree << distH << distV;
    QAction* front = makeAction(QStringLiteral("front"), tr("Bring to Front"), tr("Bring to Front (Ctrl+Shift+F)"));
    front->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    connect(front, &QAction::triggered, this, [this] { reorderSelection(true); });
    QAction* back = makeAction(QStringLiteral("back"), tr("Send to Back"), tr("Send to Back (Ctrl+Shift+B)"));
    back->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
    connect(back, &QAction::triggered, this, [this] { reorderSelection(false); });
    m_needsSelection << front << back;
    RibbonGroup* arrange = m_ribbon->addGroup(home, tr("Arrange"));
    QToolButton* alignBtn = arrange->addLargeMenu(visioIcon(QStringLiteral("align_center")), tr("Align"), alignMenu);
    QToolButton* positionBtn =
        arrange->addLargeMenu(visioIcon(QStringLiteral("distribute_h")), tr("Position"), positionMenu);
    arrange->addSmallActions({front, back});
    m_groupAction = makeAction(QStringLiteral("group"), tr("Group"), tr("Group (Ctrl+G): move and select as one"));
    m_groupAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    connect(m_groupAction, &QAction::triggered, this, &MainWindow::groupSelection);
    m_ungroupAction = makeAction(QStringLiteral("ungroup"), tr("Ungroup"), tr("Ungroup (Ctrl+Shift+U)"));
    m_ungroupAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U));
    connect(m_ungroupAction, &QAction::triggered, this, &MainWindow::ungroupSelection);
    arrange->addSmallActions({m_groupAction, m_ungroupAction});
    m_needsSelectionWidgets << alignBtn << positionBtn;

    // ================= Design =================
    const int design = m_ribbon->addTab(tr("Design"));
    auto* layoutMenu = new QMenu(this);
    const std::vector<std::tuple<QString, QString, core::LayoutStyle>> layoutStyles{
        {QStringLiteral("layout_hierarchy"), tr("Hierarchy - Top to Bottom"), core::LayoutStyle::HierarchyTopDown},
        {QStringLiteral("layout_hierarchy_lr"), tr("Hierarchy - Left to Right"), core::LayoutStyle::HierarchyLeftRight},
        {QStringLiteral("layout_radial"), tr("Radial"), core::LayoutStyle::Radial},
        {QStringLiteral("layout_circular"), tr("Circular"), core::LayoutStyle::Circular},
        {QStringLiteral("layout_grid"), tr("Compact Grid"), core::LayoutStyle::Grid}};
    for (const auto& [icon, text, how] : layoutStyles) {
        QAction* a = layoutMenu->addAction(visioIcon(icon), text);
        a->setObjectName(QStringLiteral("layout_%1").arg(int(how)));
        connect(a, &QAction::triggered, this, [this, how = how] { reLayout(int(how)); });
    }
    layoutMenu->addSeparator();
    auto* spacing = new QActionGroup(this);
    for (const auto& [label, factor] : std::vector<std::pair<QString, double>>{
             {tr("Spacing: Compact"), 0.6}, {tr("Spacing: Normal"), 1.0}, {tr("Spacing: Wide"), 1.6}}) {
        QAction* a = layoutMenu->addAction(label);
        a->setCheckable(true);
        a->setChecked(factor == m_layoutSpacing);
        spacing->addAction(a);
        connect(a, &QAction::triggered, this, [this, f = factor] { m_layoutSpacing = f; });
    }
    m_lineJumpsAction = makeAction(QStringLiteral("line_jumps"), tr("Line Jumps"),
                                   tr("Line Jumps: a small hop where connectors cross"));
    m_lineJumpsAction->setCheckable(true);
    m_lineJumpsAction->setChecked(m_scene->lineJumps());
    connect(m_lineJumpsAction, &QAction::toggled, m_scene, &VisioScene::setLineJumps);
    RibbonGroup* layoutGroup = m_ribbon->addGroup(design, tr("Layout"));
    layoutGroup->addLargeMenu(visioIcon(QStringLiteral("layout_hierarchy")), tr("Re-Layout"), layoutMenu)
        ->setToolTip(tr("Re-Layout the page (or the selected shapes): hierarchy, radial, circular or grid"));
    layoutGroup->addLargeAction(m_lineJumpsAction);
    QAction* graphicsAct = makeAction(QStringLiteral("data_graphics"), tr("Data Graphics"),
                                      tr("Show Shape Data on the shapes of this page: text, colour by value, icons, bars"));
    connect(graphicsAct, &QAction::triggered, this, &MainWindow::showDataGraphicsDialog);
    QAction* reportsAct = makeAction(QStringLiteral("report"), tr("Reports"),
                                     tr("Shape Reports: inventory, connections, counts - export CSV / HTML"));
    connect(reportsAct, &QAction::triggered, this, &MainWindow::showReports);
    RibbonGroup* dataGroup = m_ribbon->addGroup(design, tr("Data"));
    dataGroup->addLargeAction(graphicsAct);
    dataGroup->addLargeAction(reportsAct);

    // ================= View =================
    const int view = m_ribbon->addTab(tr("View"));
    QAction* zoomIn = makeAction(QStringLiteral("zoom_in"), tr("Zoom In"));
    zoomIn->setShortcut(QKeySequence::ZoomIn);
    connect(zoomIn, &QAction::triggered, this, [this] {
        m_view->zoomBy(1.2);
        m_view->markView(tr("Zoom In"));
    });
    QAction* zoomOut = makeAction(QStringLiteral("zoom_out"), tr("Zoom Out"));
    zoomOut->setShortcut(QKeySequence::ZoomOut);
    connect(zoomOut, &QAction::triggered, this, [this] {
        m_view->zoomBy(1 / 1.2);
        m_view->markView(tr("Zoom Out"));
    });
    QAction* zoom100 = makeAction(QStringLiteral("zoom_100"), tr("100%"));
    connect(zoom100, &QAction::triggered, this, [this] {
        m_view->setZoom(1.0);
        m_view->markView(tr("100%"));
    });
    QAction* fit = makeAction(QStringLiteral("zoom_fit"), tr("Fit to Window"), tr("Fit to Window (Ctrl+Shift+W)"));
    fit->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W));
    connect(fit, &QAction::triggered, m_view, &CanvasView::zoomToFit);
    QAction* zoomArea = makeAction(QStringLiteral("zoom_area"), tr("Zoom to Area"),
                                   tr("Zoom to Area (Ctrl+Shift+A): drag a rectangle around what to enlarge"));
    zoomArea->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A));
    zoomArea->setCheckable(true);
    connect(zoomArea, &QAction::triggered, m_view, &CanvasView::setZoomAreaMode);
    connect(m_view, &CanvasView::zoomAreaModeChanged, zoomArea, &QAction::setChecked);
    QAction* zoomSel = makeAction(QStringLiteral("zoom_selection"), tr("Zoom to Selection"),
                                  tr("Zoom to Selection (Ctrl+Shift+S): fit the selected shapes into the window"));
    zoomSel->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    connect(zoomSel, &QAction::triggered, this, [this] {
        QRectF bounds;
        for (QGraphicsItem* it : m_scene->selectedItems())
            bounds |= it->sceneBoundingRect();
        if (!bounds.isNull())
            m_view->zoomToRect(bounds, 40.0, tr("Zoom to Selection"));
    });
    m_needsSelection << zoomSel;
    // Previous / Next View: the view history (not the drawing's Undo / Redo).
    QAction* prevView = makeAction(QStringLiteral("view_back"), tr("Previous View"));
    prevView->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    connect(prevView, &QAction::triggered, m_view, &CanvasView::goBack);
    QAction* nextView = makeAction(QStringLiteral("view_forward"), tr("Next View"));
    nextView->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));
    connect(nextView, &QAction::triggered, m_view, &CanvasView::goForward);
    m_prevViewAction = prevView;
    m_nextViewAction = nextView;
    auto updateViewActions = [this] {
        const bool back = m_view->canGoBack(), forward = m_view->canGoForward();
        m_prevViewAction->setEnabled(back);
        m_nextViewAction->setEnabled(forward);
        m_prevViewAction->setToolTip(back ? tr("Previous View (Alt+Left): %1").arg(m_view->backText())
                                          : tr("Previous View (Alt+Left)"));
        m_nextViewAction->setToolTip(forward ? tr("Next View (Alt+Right): %1").arg(m_view->forwardText())
                                             : tr("Next View (Alt+Right)"));
    };
    connect(m_view, &CanvasView::viewHistoryChanged, this, updateViewActions);
    // A wheel zoom / pan in progress can already be stepped back from.
    connect(m_view, &CanvasView::zoomChanged, this, updateViewActions);
    connect(m_view->horizontalScrollBar(), &QScrollBar::valueChanged, this, updateViewActions);
    connect(m_view->verticalScrollBar(), &QScrollBar::valueChanged, this, updateViewActions);
    updateViewActions();
    RibbonGroup* zoomGroup = m_ribbon->addGroup(view, tr("Zoom"));
    zoomGroup->addLargeAction(fit);
    zoomGroup->addLargeAction(zoomArea);
    zoomGroup->addLargeAction(zoomSel);
    zoomGroup->addSmallActions({zoomIn, zoomOut, zoom100});
    RibbonGroup* navGroup = m_ribbon->addGroup(view, tr("Navigate"));
    navGroup->addLargeAction(prevView);
    navGroup->addLargeAction(nextView);

    QAction* newPageAct = makeAction(QStringLiteral("page_add"), tr("New Page"), tr("Insert a new page after this one"));
    connect(newPageAct, &QAction::triggered, this, &MainWindow::newPage);
    QAction* renamePageAct = makeAction(QStringLiteral("edit"), tr("Rename Page"));
    connect(renamePageAct, &QAction::triggered, this, [this] { renamePage(QString()); });
    QAction* deletePageAct = makeAction(QStringLiteral("delete"), tr("Delete Page"),
                                        tr("Delete this page and everything on it (can be undone)"));
    connect(deletePageAct, &QAction::triggered, this, [this] { deletePage(m_scene->currentPage()); });
    RibbonGroup* pagesGroup = m_ribbon->addGroup(view, tr("Pages"));
    pagesGroup->addLargeAction(newPageAct);
    pagesGroup->addSmallActions({renamePageAct, deletePageAct});
    QAction* layersAct = makeAction(QStringLiteral("layers"), tr("Layers"),
                                    tr("Layer Properties: show, hide, lock and colour the layers of this page"));
    connect(layersAct, &QAction::triggered, this, &MainWindow::showLayersDialog);
    QAction* assignAct = makeAction(QStringLiteral("layer_assign"), tr("Assign to Layer"),
                                    tr("Put the selected shapes and connectors on layers"));
    connect(assignAct, &QAction::triggered, this, &MainWindow::assignLayers);
    m_needsSelection << assignAct;
    RibbonGroup* layersGroup = m_ribbon->addGroup(view, tr("Layers"));
    layersGroup->addLargeAction(layersAct);
    layersGroup->addLargeAction(assignAct);

    QAction* grid = makeAction(QStringLiteral("grid"), tr("Grid"));
    grid->setCheckable(true);
    grid->setChecked(m_scene->showGrid());
    connect(grid, &QAction::toggled, m_scene, &VisioScene::setShowGrid);
    QAction* snap = makeAction(QStringLiteral("snap"), tr("Snap"));
    snap->setCheckable(true);
    snap->setChecked(m_scene->snapToGrid());
    connect(snap, &QAction::toggled, m_scene, &VisioScene::setSnapToGrid);
    QAction* guides = makeAction(QStringLiteral("guides"), tr("Dynamic Grid"), tr("Smart alignment guides while dragging"));
    guides->setCheckable(true);
    guides->setChecked(m_scene->smartGuides());
    connect(guides, &QAction::toggled, m_scene, &VisioScene::setSmartGuides);
    m_ribbon->addGroup(view, tr("Visual Aids"))->addSmallActions({grid, snap, guides});

    // ================= Help =================
    const int helpTab = m_ribbon->addTab(tr("Help"));
    QAction* helpAct = makeAction(QStringLiteral("help"), tr("Help"),
                                  tr("Help (F1): the user manual, with contents and search"));
    helpAct->setShortcut(QKeySequence::HelpContents);
    helpAct->setShortcutContext(Qt::ApplicationShortcut);
    connect(helpAct, &QAction::triggered, this, [this] { showHelp(); });
    QAction* searchHelpAct = makeAction(QStringLiteral("find"), tr("Search Help"),
                                        tr("Search the user manual"));
    connect(searchHelpAct, &QAction::triggered, this, [this] {
        showHelp();
        if (m_help)
            m_help->focusSearch();
    });
    QAction* tourAct = makeAction(QStringLiteral("zoom_fit"), tr("Tour of the Window"));
    connect(tourAct, &QAction::triggered, this, [this] { showHelp(QStringLiteral("4-a-tour-of-the-window")); });
    QAction* keysAct = makeAction(QStringLiteral("text"), tr("Keyboard Shortcuts"));
    connect(keysAct, &QAction::triggered, this,
            [this] { showHelp(QStringLiteral("14-keyboard-and-mouse-reference")); });
    QAction* troubleAct = makeAction(QStringLiteral("problems"), tr("Troubleshooting"));
    connect(troubleAct, &QAction::triggered, this, [this] { showHelp(QStringLiteral("15-troubleshooting")); });
    RibbonGroup* helpGroup = m_ribbon->addGroup(helpTab, tr("Help"));
    helpGroup->addLargeAction(helpAct);
    helpGroup->addLargeAction(searchHelpAct);
    helpGroup->addSmallActions({tourAct, keysAct, troubleAct});
    QAction* aboutAct = makeAction(QStringLiteral("help"), tr("About"));
    connect(aboutAct, &QAction::triggered, this, [this] {
        QMessageBox::about(this, tr("About Network Designer"),
                           tr("<b>Net Team Session Manager: Network Designer</b> %1<br><br>"
                              "A shared, live network diagram for teams.<br>"
                              "Built with Qt %2.<br><br>Press F1 for the user manual.")
                               .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion())));
    });
    m_ribbon->addGroup(helpTab, tr("About"))->addLargeAction(aboutAct);
    // The "?" at the right end of the tab row, as in Office.
    m_ribbon->addTabRowAction(helpAct);
}

void MainWindow::showHelp(const QString& topic)
{
    if (!m_help)
        m_help = new HelpWindow(this); // a separate top-level window owned by the main window
    if (!topic.isEmpty())
        m_help->showTopic(topic);
    m_help->show();
    m_help->raise();
    m_help->activateWindow();
}

void MainWindow::buildStatusBar()
{
    QStatusBar* sb = statusBar();
    sb->addWidget(new QLabel(tr("Page 1 of 1"), sb));
    m_connLabel = new QLabel(tr("Disconnected"), sb);
    sb->addWidget(m_connLabel);

    auto* zoomOutBtn = new QToolButton(sb);
    zoomOutBtn->setText(QStringLiteral("-"));
    zoomOutBtn->setAutoRaise(true);
    m_zoomSlider = new QSlider(Qt::Horizontal, sb);
    m_zoomSlider->setRange(int(CanvasView::kMinZoom * 100), int(CanvasView::kMaxZoom * 100));
    m_zoomSlider->setValue(100);
    m_zoomSlider->setFixedWidth(130);
    auto* zoomInBtn = new QToolButton(sb);
    zoomInBtn->setText(QStringLiteral("+"));
    zoomInBtn->setAutoRaise(true);
    m_zoomLabel = new QLabel(QStringLiteral("100%"), sb);
    m_zoomLabel->setMinimumWidth(40);
    auto* fitBtn = new QToolButton(sb);
    fitBtn->setIcon(visioIcon(QStringLiteral("zoom_fit")));
    fitBtn->setToolTip(tr("Fit page to current window"));
    fitBtn->setAutoRaise(true);
    sb->addPermanentWidget(zoomOutBtn);
    sb->addPermanentWidget(m_zoomSlider);
    sb->addPermanentWidget(zoomInBtn);
    sb->addPermanentWidget(m_zoomLabel);
    sb->addPermanentWidget(fitBtn);

    connect(zoomOutBtn, &QToolButton::clicked, m_view, [this] { m_view->zoomBy(1 / 1.2); });
    connect(zoomInBtn, &QToolButton::clicked, m_view, [this] { m_view->zoomBy(1.2); });
    connect(fitBtn, &QToolButton::clicked, m_view, &CanvasView::zoomToFit);
    connect(m_zoomSlider, &QSlider::valueChanged, m_view, [this](int pct) { m_view->setZoom(pct / 100.0); });
    connect(m_view, &CanvasView::zoomChanged, this, [this](qreal f) {
        const QSignalBlocker block(m_zoomSlider);
        m_zoomSlider->setValue(qRound(f * 100));
        m_zoomLabel->setText(QStringLiteral("%1%").arg(qRound(f * 100)));
    });
}

void MainWindow::connectTo(const QUrl& serverBase, const QString& userId, const QString& token)
{
    m_serverBase = serverBase;
    m_userId = userId;
    m_token = token;
    setWindowTitle(tr("Network Designer - %1 @ %2").arg(userId, serverBase.toString()));
    m_ribbon->setDocumentTitle(tr("%1 - Network Designer").arg(serverBase.toString()));
    m_ribbon->setUserText(userId);
    m_connLabel->setText(tr("Connecting..."));
    m_coordinator->reset();
    m_fitOnLoad = true;
    m_sync->open(serverBase, userId, token);
}

bool MainWindow::showLoginDialog(const QString& message, const QString& prefillUser, const QUrl& prefillServer)
{
    LoginDialog dlg(this);
    dlg.setServer(prefillServer);
    dlg.setUserId(prefillUser);
    dlg.setCurrentSession(m_token);
    if (!message.isEmpty())
        dlg.setMessage(message);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    // Same user again while connected: keep this connection (a second one would be
    // refused as "already connected" until the server noticed the first one closing).
    if (dlg.userId() == m_userId && dlg.server() == m_serverBase && m_sync->isConnected()) {
        m_auth->logout(dlg.server(), dlg.token());
        showStatus(tr("Already logged in as %1").arg(m_userId), 5000);
        return true;
    }
    // Switching user: end the previous session on the server.
    if (!m_token.isEmpty() && m_token != dlg.token())
        m_auth->logout(m_serverBase, m_token);
    if (dlg.userId() != m_userId)
        clearSessionView();
    connectTo(dlg.server(), dlg.userId(), dlg.token());
    return true;
}

void MainWindow::logOut()
{
    if (m_userId.isEmpty())
        return;
    m_sync->close();
    m_auth->logout(m_serverBase, m_token);
    m_token.clear();
    clearSessionView();
    m_connLabel->setText(tr("Logged out"));
    m_ribbon->setUserText(QString());
    setWindowTitle(tr("Network Designer"));
    showStatus(tr("%1 logged out").arg(m_userId), 5000);
    QTimer::singleShot(0, this, [this] { showLoginDialog(QString(), QString(), m_serverBase); });
}

void MainWindow::clearSessionView()
{
    // Nothing of the previous user's session stays on screen or in the undo history.
    m_coordinator->reset();
    m_scene->loadSnapshot({}, {});
    m_library->setFromJson({});
    m_sharedLibrary->setFromJson({});
    m_palette->history()->clear();
    m_rules->setFromJson({});
    m_ruleHistory->stack()->clear();
    m_view->clearViewHistory(); // the next session starts with its own views
    m_pages->clear();
}

// ---------------------------------------------------------------------------
// Import / Export
// ---------------------------------------------------------------------------

namespace {
constexpr int kMaxImportObjects = 20000;

QString importFilters()
{
    return QObject::tr("All supported files (*.vsdx *.vsdm *.vstx *.vstm *.vssx *.vssm *.csv *.svg *.emf *.dxf);;"
                       "Visio drawings (*.vsdx *.vsdm);;Visio templates (*.vstx *.vstm);;"
                       "Visio stencils - to the Shapes library (*.vssx *.vssm);;CSV tables (*.csv);;"
                       "SVG drawings (*.svg);;Enhanced Metafiles (*.emf);;AutoCAD DXF drawings (*.dxf)");
}

struct ExportType {
    const char* filter;
    const char* suffix;
};
const ExportType kExportTypes[] = {
    {QT_TRANSLATE_NOOP("MainWindow", "Visio drawing (*.vsdx)"), "vsdx"},
    {QT_TRANSLATE_NOOP("MainWindow", "Visio macro-enabled drawing (*.vsdm)"), "vsdm"},
    {QT_TRANSLATE_NOOP("MainWindow", "Visio template (*.vstx)"), "vstx"},
    {QT_TRANSLATE_NOOP("MainWindow", "Visio macro-enabled template (*.vstm)"), "vstm"},
    {QT_TRANSLATE_NOOP("MainWindow", "CSV table (*.csv)"), "csv"},
    {QT_TRANSLATE_NOOP("MainWindow", "SVG drawing (*.svg)"), "svg"},
    {QT_TRANSLATE_NOOP("MainWindow", "Enhanced Metafile (*.emf)"), "emf"},
    {QT_TRANSLATE_NOOP("MainWindow", "AutoCAD DXF drawing (*.dxf)"), "dxf"},
};
} // namespace

void MainWindow::importDiagram()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import"), QString(), importFilters());
    if (!path.isEmpty())
        importFile(path);
}

bool MainWindow::importFile(const QString& path)
{
    const QFileInfo info(path);
    const QString suffix = info.suffix().toLower();
    const io::VisioKind visio = io::visioKindForSuffix(suffix);
    if (io::isVisioStencil(visio)) { // stencils belong to the Shapes library
        m_palette->importStencilFile(path);
        return true;
    }
    if (!m_sync->isConnected()) {
        QMessageBox::information(this, tr("Import"), tr("Connect to the server first: imports go to the shared diagram."));
        return false;
    }
    io::ImportedDiagram imported;
    QString error;
    bool ok = false;
    if (visio != io::VisioKind::Unknown) {
        ok = io::readVisioDrawing(path, &imported, &error);
    } else if (suffix == QLatin1String("csv")) {
        ok = io::readCsv(path, &imported, &error);
    } else if (suffix == QLatin1String("svg") || suffix == QLatin1String("emf") || suffix == QLatin1String("dxf")) {
        io::VectorDrawing drawing;
        ok = suffix == QLatin1String("svg")   ? io::readSvg(path, &drawing, &error)
             : suffix == QLatin1String("emf") ? io::readEmf(path, &drawing, &error)
                                              : io::readDxf(path, &drawing, &error);
        if (ok) {
            imported.warnings = drawing.warnings;
            imported.records = io::recordsFromDrawing(drawing, kMaxImportObjects, &imported.warnings);
        }
    } else if (suffix == QLatin1String("dwg")) {
        error = tr("DWG is a closed AutoCAD format. Save the drawing as DXF in AutoCAD (or any CAD tool) and import that.");
    } else if (suffix == QLatin1String("vsd") || suffix == QLatin1String("vss") || suffix == QLatin1String("vst")) {
        error = tr("This is a Visio 2003-2010 binary file. Open it in Visio and save it as .vsdx first.");
    } else {
        error = tr("unsupported file type .%1").arg(suffix);
    }
    if (!ok) {
        QMessageBox::warning(this, tr("Import"), tr("Cannot import %1:\n%2").arg(info.fileName(), error));
        return false;
    }
    if (imported.records.isEmpty()) {
        QMessageBox::information(this, tr("Import"),
                                 tr("%1 contains nothing that can be imported.").arg(info.fileName()) +
                                     (imported.warnings.isEmpty() ? QString()
                                                                  : QStringLiteral("\n\n") + imported.warnings.join(QLatin1Char('\n'))));
        return false;
    }
    if (imported.records.size() > kMaxImportObjects) {
        QMessageBox::warning(this, tr("Import"),
                             tr("%1 has %2 objects; at most %3 can be imported at once.")
                                 .arg(info.fileName())
                                 .arg(imported.records.size())
                                 .arg(kMaxImportObjects));
        return false;
    }

    // Place the import to the right of the existing content (grid aligned).
    QSet<QString> importedIds;
    for (const ObjectRecord& r : std::as_const(imported.records))
        importedIds.insert(r.id);
    QRectF incoming;
    for (const ObjectRecord& r : std::as_const(imported.records))
        if (!r.isEdge() && (r.parentId.isEmpty() || !importedIds.contains(r.parentId)))
            incoming |= QRectF(r.properties.value(QStringLiteral("x")).toDouble(),
                               r.properties.value(QStringLiteral("y")).toDouble(),
                               r.properties.value(QStringLiteral("width")).toDouble(),
                               r.properties.value(QStringLiteral("height")).toDouble());
    QRectF existing;
    for (VisioNodeItem* n : m_scene->allNodes())
        if (!n->parentItem())
            existing |= n->bodySceneRect();
    const QPointF target = existing.isNull() ? QPointF(0, 0) : QPointF(existing.right() + 200.0, existing.top());
    QPointF offset = target - incoming.topLeft();
    offset = QPointF(std::round(offset.x() / VisioScene::kGridSize) * VisioScene::kGridSize,
                     std::round(offset.y() / VisioScene::kGridSize) * VisioScene::kGridSize);
    int nodes = 0, edges = 0;
    QStringList ids;
    for (ObjectRecord& r : imported.records) {
        ids.append(r.id);
        if (r.isEdge()) {
            ++edges;
            continue;
        }
        ++nodes;
        if (r.parentId.isEmpty() || !importedIds.contains(r.parentId)) {
            r.parentId.clear();
            r.properties.insert(QStringLiteral("x"), r.properties.value(QStringLiteral("x")).toDouble() + offset.x());
            r.properties.insert(QStringLiteral("y"), r.properties.value(QStringLiteral("y")).toDouble() + offset.y());
        }
    }
    QString question = tr("Add %1 shape(s) and %2 connection(s) from %3 to the shared diagram?\n"
                          "Everyone sees them; Undo removes them again.")
                           .arg(nodes)
                           .arg(edges)
                           .arg(info.fileName());
    if (!imported.warnings.isEmpty())
        question += QStringLiteral("\n\n") + tr("Notes:") + QStringLiteral("\n- ") + imported.warnings.join(QStringLiteral("\n- "));
    if (QMessageBox::question(this, tr("Import"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) !=
        QMessageBox::Yes)
        return false;

    const QRectF placed = incoming.translated(offset);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(m_coordinator, &UndoCoordinator::busyChanged, this, [this, conn, ids, placed](bool busy) {
        if (busy)
            return;
        disconnect(*conn);
        QStringList present;
        for (const QString& id : ids)
            if (m_scene->containsObject(id))
                present.append(id);
        selectObjects(present, false);
        const QSizeF port = m_view->viewport()->size();
        const QRectF t = placed.adjusted(-40, -40, 40, 40);
        if (t.width() > 0 && t.height() > 0)
            m_view->setZoom(std::min({1.0, port.width() / t.width(), port.height() / t.height()}));
        m_view->centerOn(placed.center());
        m_view->markView(tr("Imported Shapes"));
    });
    m_coordinator->submit(std::make_unique<CreateObjectsCommand>(m_scene, imported.records,
                                                                 tr("Import %1").arg(info.fileName())));
    showStatus(tr("Importing %1 object(s) from %2...").arg(ids.size()).arg(info.fileName()), 6000);
    return true;
}

void MainWindow::exportDiagram()
{
    if (m_scene->allNodes().isEmpty()) {
        QMessageBox::information(this, tr("Export"), tr("The diagram is empty."));
        return;
    }
    QStringList ids;
    const QStringList selected = selectedIds(ApplyTo::Both);
    if (!selected.isEmpty()) {
        QMessageBox box(QMessageBox::Question, tr("Export"),
                        tr("Export the %n selected object(s) or the whole diagram?", nullptr, int(selected.size())),
                        QMessageBox::Cancel, this);
        QPushButton* sel = box.addButton(tr("Selection"), QMessageBox::AcceptRole);
        QPushButton* all = box.addButton(tr("Whole Diagram"), QMessageBox::AcceptRole);
        box.setDefaultButton(all);
        box.exec();
        if (box.clickedButton() == sel)
            ids = selected;
        else if (box.clickedButton() != all)
            return;
    }
    QStringList filters;
    for (const ExportType& t : kExportTypes)
        filters.append(tr(t.filter));
    QString chosen;
    QString path = QFileDialog::getSaveFileName(this, tr("Export"), tr("Network diagram.vsdx"),
                                                filters.join(QStringLiteral(";;")), &chosen);
    if (path.isEmpty())
        return;
    bool known = false;
    for (const ExportType& t : kExportTypes)
        known = known || QFileInfo(path).suffix().compare(QLatin1String(t.suffix), Qt::CaseInsensitive) == 0;
    if (!known)
        for (const ExportType& t : kExportTypes)
            if (chosen == tr(t.filter))
                path += QLatin1Char('.') + QLatin1String(t.suffix);
    exportFile(path, ids);
}

bool MainWindow::exportFile(const QString& path, const QStringList& ids)
{
    const QFileInfo info(path);
    const QString suffix = info.suffix().toLower();
    // Objects: the selection + container contents + connectors between them, or everything.
    QStringList all;
    if (ids.isEmpty()) {
        // The page being shown, without objects that are only on non-printing layers.
        for (const QString& id : m_scene->objectsOnPage(m_scene->currentPage()))
            if (m_pages->printable(m_scene->currentProperties(id), m_scene->pageOfObject(id)))
                all.append(id);
    } else {
        QSet<QString> nodeIds;
        for (const QString& id : ids)
            if (m_scene->node(id)) {
                nodeIds.insert(id);
                for (const QString& d : m_scene->descendantIds(id))
                    nodeIds.insert(d);
            }
        all = QStringList(nodeIds.begin(), nodeIds.end());
        for (VisioEdgeItem* e : m_scene->allEdges())
            if (ids.contains(e->id()) || (nodeIds.contains(e->endpoints().sourceNodeId) &&
                                          nodeIds.contains(e->endpoints().targetNodeId)))
                all.append(e->id());
    }
    QVector<ObjectRecord> records = m_scene->snapshotObjects(all);
    // Objects whose container is not exported are placed at their page position.
    const QSet<QString> exported(all.begin(), all.end());
    QHash<QString, QPolygonF> routes;
    for (ObjectRecord& r : records) {
        if (r.isEdge()) {
            if (const VisioEdgeItem* e = m_scene->edge(r.id))
                routes.insert(r.id, e->route());
            continue;
        }
        if (!r.parentId.isEmpty() && !exported.contains(r.parentId)) {
            if (const VisioNodeItem* n = m_scene->node(r.id)) {
                r.properties.insert(QStringLiteral("x"), n->scenePos().x());
                r.properties.insert(QStringLiteral("y"), n->scenePos().y());
            }
            r.parentId.clear();
        }
    }
    QString error;
    QStringList warnings;
    bool ok = false;
    const io::VisioKind visio = io::visioKindForSuffix(suffix);
    if (visio != io::VisioKind::Unknown && !io::isVisioStencil(visio)) {
        ok = io::writeVisioDrawing(path, visio, records, routes, &error);
    } else if (suffix == QLatin1String("csv")) {
        ok = io::writeCsv(path, records, &error);
    } else if (suffix == QLatin1String("svg") || suffix == QLatin1String("emf") || suffix == QLatin1String("dxf")) {
        const io::VectorDrawing drawing = io::captureScene(m_scene, ids.isEmpty() ? QStringList() : all);
        warnings = drawing.warnings;
        ok = suffix == QLatin1String("svg")   ? io::writeSvg(path, drawing, &error)
             : suffix == QLatin1String("emf") ? io::writeEmf(path, drawing, &error)
                                              : io::writeDxf(path, drawing, &error);
    } else {
        error = tr("unsupported file type .%1 (use .vsdx, .vsdm, .vstx, .vstm, .csv, .svg, .emf or .dxf)").arg(suffix);
    }
    if (!ok) {
        QMessageBox::warning(this, tr("Export"), tr("Cannot write %1:\n%2").arg(info.fileName(), error));
        return false;
    }
    showStatus(tr("Exported %1 object(s) to %2").arg(records.size()).arg(info.fileName()) +
                   (warnings.isEmpty() ? QString() : QStringLiteral(" (") + warnings.join(QStringLiteral("; ")) + QLatin1Char(')')),
               8000);
    return true;
}

void MainWindow::showStatus(const QString& message, int timeoutMs) { statusBar()->showMessage(message, timeoutMs); }

void MainWindow::updateActions()
{
    m_undoAction->setEnabled(m_coordinator->canUndo());
    m_redoAction->setEnabled(m_coordinator->canRedo());
    m_undoAction->setText(m_undoStack->canUndo() ? tr("Undo %1").arg(m_undoStack->undoText()) : tr("Undo"));
    m_redoAction->setText(m_undoStack->canRedo() ? tr("Redo %1").arg(m_undoStack->redoText()) : tr("Redo"));
    m_undoAction->setToolTip(tr("%1 (Ctrl+Z)").arg(m_undoAction->text()));
    m_redoAction->setToolTip(tr("%1 (Ctrl+Y)").arg(m_redoAction->text()));
    m_deleteAction->setEnabled(!m_scene->selectedItems().isEmpty());

    const QList<VisioNodeItem*> nodes = m_scene->selectedNodes();
    const bool anyEdge = !m_scene->selectedEdges().isEmpty();
    const bool anything = !nodes.isEmpty() || anyEdge;
    const int targets = int(arrangeTargets().size());
    for (QAction* a : std::as_const(m_needsSelection))
        a->setEnabled(anything);
    for (QWidget* w : std::as_const(m_needsSelectionWidgets))
        w->setEnabled(anything);
    for (QAction* a : std::as_const(m_needsConnector))
        a->setEnabled(anyEdge);
    for (QWidget* w : std::as_const(m_needsConnectorWidgets))
        w->setEnabled(anyEdge);
    for (QAction* a : std::as_const(m_needsTwo))
        a->setEnabled(targets >= 2);
    for (QAction* a : std::as_const(m_needsThree))
        a->setEnabled(targets >= 3);
    if (m_connectShapesAction)
        m_connectShapesAction->setEnabled(nodes.size() == 2 && m_sync->isConnected());
    if (m_goToLinkAction) {
        const VisioNodeItem* one = selectedShape();
        m_setLinkAction->setEnabled(one != nullptr);
        m_setLinkAction->setText(one && one->hasLink() ? tr("Change Link") : tr("Link"));
        m_goToLinkAction->setEnabled(one && one->hasLink());
        m_removeLinkAction->setEnabled(one && one->hasLink());
    }
    if (m_pasteAction) {
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        m_pasteAction->setEnabled(mime && mime->hasFormat(kClipMime));
        m_selectAllAction->setEnabled(!m_scene->allNodes().isEmpty());
        m_groupAction->setEnabled(nodes.size() + m_scene->selectedEdges().size() >= 2);
        bool grouped = false;
        for (const VisioNodeItem* n : nodes)
            if (!clip::outermostGroup(n->properties()).isEmpty()) {
                grouped = true;
                break;
            }
        m_ungroupAction->setEnabled(grouped);
    }
    syncFontControls();
}

// Ribbon font controls show the first selected object's font; B / I / U are
// checked only when every selected object has that style.
void MainWindow::syncFontControls()
{
    QList<QJsonObject> all;
    for (VisioNodeItem* n : m_scene->selectedNodes())
        all.append(n->properties());
    for (VisioEdgeItem* e : m_scene->selectedEdges())
        all.append(e->properties());
    auto allHave = [&all](const char* key) {
        if (all.isEmpty())
            return false;
        for (const QJsonObject& o : std::as_const(all))
            if (!o.value(QLatin1String(key)).toBool(false))
                return false;
        return true;
    };
    m_boldAction->setChecked(allHave("bold"));
    m_italicAction->setChecked(allHave("italic"));
    m_underlineAction->setChecked(allHave("underline"));

    const QFont f = fontFromProperties(all.isEmpty() ? QJsonObject() : all.first(), font());
    const QSignalBlocker b1(m_fontFamily);
    const QSignalBlocker b2(m_fontSize);
    m_fontFamily->setCurrentFont(f);
    m_fontSize->setEditText(QString::number(f.pointSizeF() > 0 ? f.pointSizeF() : 9.0));
}

QJsonObject MainWindow::firstSelectedProperties(ApplyTo to) const
{
    if (to != ApplyTo::Connectors) {
        const QList<VisioNodeItem*> nodes = m_scene->selectedNodes();
        if (!nodes.isEmpty())
            return nodes.first()->properties();
    }
    if (to != ApplyTo::Shapes) {
        const QList<VisioEdgeItem*> edges = m_scene->selectedEdges();
        if (!edges.isEmpty())
            return edges.first()->properties();
    }
    return {};
}

QStringList MainWindow::selectedIds(ApplyTo to) const
{
    QStringList ids;
    if (to != ApplyTo::Connectors)
        for (VisioNodeItem* n : m_scene->selectedNodes())
            ids.append(n->id());
    if (to != ApplyTo::Shapes)
        for (VisioEdgeItem* e : m_scene->selectedEdges())
            ids.append(e->id());
    return ids;
}

std::unique_ptr<EditLock> MainWindow::beginEdit(const QStringList& targets, const QString& what)
{
    auto lock = std::make_unique<EditLock>(m_scene, m_sync);
    QString why;
    if (!lock->acquire(targets, &why)) {
        showStatus(tr("Cannot edit %1: %2").arg(what, why), 6000);
        return nullptr;
    }
    return lock;
}

void MainWindow::showFontDialog()
{
    if (m_scene->selectedNodes().isEmpty() && m_scene->selectedEdges().isEmpty())
        return;
    auto lock = beginEdit(selectedIds(ApplyTo::Both), tr("the font"));
    if (!lock)
        return;
    FontDialog dlg(firstSelectedProperties(ApplyTo::Both), this);
    if (dlg.exec() != QDialog::Accepted)
        return; // lock released
    const QJsonObject changes = dlg.changes();
    if (!changes.isEmpty()) // the selection is re-read after the modal dialog
        applyToSelection(changes, tr("Font"), ApplyTo::Both, lock.get());
}

void MainWindow::showConnectorDialog()
{
    if (m_scene->selectedEdges().isEmpty())
        return;
    auto lock = beginEdit(selectedIds(ApplyTo::Connectors), tr("the connector"));
    if (!lock)
        return;
    ConnectorDialog dlg(firstSelectedProperties(ApplyTo::Connectors), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QJsonObject changes = dlg.changes();
    if (!changes.isEmpty())
        applyToSelection(changes, tr("Connector Properties"), ApplyTo::Connectors, lock.get());
}

void MainWindow::setTool(Tool tool)
{
    m_scene->setConnectorTool(tool == Tool::Connector);
    // Move pans the page with the hand cursor; items ignore the mouse meanwhile.
    m_view->setInteractive(tool != Tool::Move);
    m_view->setDragMode(tool == Tool::Move ? QGraphicsView::ScrollHandDrag : QGraphicsView::RubberBandDrag);
    QAction* act = tool == Tool::Move ? m_moveAction : (tool == Tool::Connector ? m_connectorAction : m_pointerAction);
    act->setChecked(true);
}

void MainWindow::showFind()
{
    m_findDock->show();
    m_findDock->raise();
    m_findPane->focusSearch();
}

void MainWindow::selectObjects(const QStringList& ids, bool scrollTo)
{
    QList<QGraphicsItem*> items;
    for (const QString& id : ids) {
        if (VisioNodeItem* n = m_scene->node(id))
            items.append(n);
        else if (VisioEdgeItem* e = m_scene->edge(id))
            items.append(e);
    }
    if (items.isEmpty())
        return;
    // Find / Problems / paste can point at another page: show it first.
    if (const QString page = m_scene->pageOfObject(ids.first()); !page.isEmpty() && page != m_scene->currentPage())
        m_scene->setCurrentPage(page);
    if (m_moveAction->isChecked())
        setTool(Tool::Pointer); // selected objects are meant to be edited
    m_scene->clearSelection();
    for (QGraphicsItem* it : std::as_const(items))
        it->setSelected(true);
    if (scrollTo) {
        QRectF bounds;
        for (QGraphicsItem* it : std::as_const(items))
            if (it->isVisible())
                bounds = bounds.united(it->sceneBoundingRect());
        if (!bounds.isEmpty())
            m_view->ensureVisible(bounds, 40, 40);
    }
}

void MainWindow::editFoundObject(const QString& id, const QString& field)
{
    selectObjects({id}, true);
    const SearchMatch match{field, QString()};
    const bool fontField = fontPropertyKeys().contains(field);
    if (VisioNodeItem* n = m_scene->node(id)) {
        if (match.isName()) {
            renameObject(id);
        } else if (fontField) {
            showFontDialog();
        } else if (const QString key = match.shapeDataKey(); !key.isEmpty()) {
            const QJsonValue v = n->properties().value(QStringLiteral("data")).toObject().value(key);
            if (v.isString() || v.isDouble())
                editShapeDataValue(id, key); // one value
            else
                editShapeDataTable(id); // booleans / nested values
        } else {
            editShapeDataTable(id);
        }
    } else if (m_scene->edge(id)) {
        if (match.isName() || field == QLatin1String("label"))
            editConnectorLabel(id);
        else if (fontField)
            showFontDialog();
        else
            showConnectorDialog();
    }
}

void MainWindow::editConnectorLabel(const QString& edgeId) { startInlineEdit(edgeId); }

// ---------------------------------------------------------------------------
// Ribbon: format / arrange the selection. Each is one MultiPropertyCommand,
// which locks all ids (sorted) and checks versions before applying.
// ---------------------------------------------------------------------------

QList<VisioNodeItem*> MainWindow::arrangeTargets() const
{
    const QList<VisioNodeItem*> selected = m_scene->selectedNodes();
    QList<VisioNodeItem*> out;
    for (VisioNodeItem* n : selected) {
        bool insideSelected = false;
        for (VisioNodeItem* other : selected)
            insideSelected = insideSelected || (other != n && other->isAncestorOf(n));
        if (!insideSelected) // moving the container already moves its children
            out.append(n);
    }
    return out;
}

void MainWindow::applyToSelection(const QJsonObject& props, const QString& text, ApplyTo to, EditLock* lock)
{
    QVector<QPair<QString, QJsonObject>> targets; // id -> current properties
    if (to != ApplyTo::Connectors)
        for (VisioNodeItem* n : m_scene->selectedNodes())
            targets.append({n->id(), n->properties()});
    if (to != ApplyTo::Shapes)
        for (VisioEdgeItem* e : m_scene->selectedEdges())
            targets.append({e->id(), e->properties()});

    QVector<MultiPropertyCommand::Change> changes;
    for (const auto& [id, current] : std::as_const(targets)) {
        QJsonObject before;
        QJsonObject after;
        for (auto it = props.begin(); it != props.end(); ++it) {
            if (current.value(it.key()) == it.value())
                continue;
            // A key the shape never had is restored as null (= default look) on undo.
            before.insert(it.key(), current.contains(it.key()) ? current.value(it.key()) : QJsonValue());
            after.insert(it.key(), it.value());
        }
        if (!after.isEmpty())
            changes.append({id, before, after});
    }
    if (changes.isEmpty()) {
        updateActions(); // resync checkable buttons / font combos
        return;
    }
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, text),
                          lock ? lock->takeIds() : QStringList());
}

void MainWindow::pickSelectionColor(const char* key, const QString& title)
{
    const QJsonObject first = firstSelectedProperties(ApplyTo::Both);
    if (first.isEmpty())
        return;
    auto lock = beginEdit(selectedIds(ApplyTo::Both), title.toLower());
    if (!lock)
        return;
    const QColor initial = QColor::fromString(first.value(QLatin1String(key)).toString());
    const QColor c = QColorDialog::getColor(initial.isValid() ? initial : QColor(Qt::white), this, title);
    if (c.isValid()) // the selection is re-read after the modal dialog
        applyToSelection(QJsonObject{{QLatin1String(key), c.name()}}, title, ApplyTo::Both, lock.get());
}

void MainWindow::moveByDeltas(const QList<VisioNodeItem*>& nodes, const std::vector<core::Point>& deltas,
                              const QString& text)
{
    QVector<MultiPropertyCommand::Change> changes;
    for (int i = 0; i < nodes.size() && size_t(i) < deltas.size(); ++i) {
        const core::Point d = deltas[size_t(i)];
        if (core::nearlyEqual(d.x, 0.0) && core::nearlyEqual(d.y, 0.0))
            continue;
        // x / y are container-relative, but a translation is the same in both spaces.
        const QJsonObject p = nodes[i]->properties();
        const double x = p.value(QStringLiteral("x")).toDouble();
        const double y = p.value(QStringLiteral("y")).toDouble();
        changes.append({nodes[i]->id(), QJsonObject{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}},
                        QJsonObject{{QStringLiteral("x"), x + d.x}, {QStringLiteral("y"), y + d.y}}});
    }
    if (!changes.isEmpty())
        m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, text));
}

void MainWindow::alignSelection(core::Align how)
{
    const QList<VisioNodeItem*> nodes = arrangeTargets();
    if (nodes.size() < 2)
        return;
    std::vector<core::Rect> rects;
    for (VisioNodeItem* n : nodes)
        rects.push_back(toCore(n->bodySceneRect()));
    moveByDeltas(nodes, core::alignDeltas(rects, how), tr("Align Shapes"));
}

void MainWindow::distributeSelection(core::Distribute how)
{
    const QList<VisioNodeItem*> nodes = arrangeTargets();
    if (nodes.size() < 3)
        return;
    std::vector<core::Rect> rects;
    for (VisioNodeItem* n : nodes)
        rects.push_back(toCore(n->bodySceneRect()));
    moveByDeltas(nodes, core::distributeDeltas(rects, how), tr("Distribute Shapes"));
}

void MainWindow::reorderSelection(bool toFront)
{
    const QList<VisioNodeItem*> selected = m_scene->selectedNodes();
    if (selected.isEmpty())
        return;
    auto zOf = [](const VisioNodeItem* n) { return n->properties().value(QStringLiteral("z_index")).toDouble(0.0); };
    // New z just beyond every other shape's, keeping the selection's own relative order.
    double extreme = 0.0;
    const QList<QGraphicsItem*> all = m_scene->items();
    for (QGraphicsItem* it : all) {
        if (it->type() != VisioNodeItem::Type || it->isSelected())
            continue;
        const double z = zOf(static_cast<VisioNodeItem*>(it));
        extreme = toFront ? qMax(extreme, z) : qMin(extreme, z);
    }
    QList<VisioNodeItem*> ordered = selected;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [&zOf](const VisioNodeItem* a, const VisioNodeItem* b) { return zOf(a) < zOf(b); });
    QVector<MultiPropertyCommand::Change> changes;
    for (int i = 0; i < ordered.size(); ++i) {
        const double z = toFront ? extreme + 1 + i : extreme - ordered.size() + i;
        if (qFuzzyCompare(z + 1.0, zOf(ordered[i]) + 1.0))
            continue;
        changes.append({ordered[i]->id(), QJsonObject{{QStringLiteral("z_index"), zOf(ordered[i])}},
                        QJsonObject{{QStringLiteral("z_index"), z}}});
    }
    if (!changes.isEmpty())
        m_coordinator->submit(std::make_unique<MultiPropertyCommand>(
            m_scene, changes, toFront ? tr("Bring to Front") : tr("Send to Back")));
}

// ---------------------------------------------------------------------------
// Creation
// ---------------------------------------------------------------------------

void MainWindow::onStencilDropped(const QJsonObject& item, const QPointF& scenePos)
{
    const QString shape = item.value(QStringLiteral("shape")).toString(QStringLiteral("rectangle"));
    const bool isContainer = shape == QLatin1String("container");
    const QSizeF fallback = VisioNodeItem::defaultSize(shape);
    const double w = item.value(QStringLiteral("width")).toDouble(0.0);
    const double h = item.value(QStringLiteral("height")).toDouble(0.0);
    const QSizeF size(w > 0.0 ? w : fallback.width(), h > 0.0 ? h : fallback.height());
    QString label = item.value(QStringLiteral("name")).toString().trimmed();
    if (label.isEmpty())
        label = displayName(shape);
    QPointF topLeft = scenePos - QPointF(size.width() / 2.0, size.height() / 2.0);

    ObjectRecord rec;
    rec.id = newUuid();
    rec.objectType = isContainer ? kTypeContainer : kTypeNode;
    if (!isContainer) {
        if (VisioNodeItem* container = m_scene->containerAt(scenePos)) {
            rec.parentId = container->id();
            topLeft -= container->scenePos(); // child coordinates are container-relative
        }
    }
    topLeft = QPointF(core::snapToGrid(topLeft.x(), VisioScene::kGridSize),
                      core::snapToGrid(topLeft.y(), VisioScene::kGridSize));
    rec.properties = QJsonObject{{QStringLiteral("x"), topLeft.x()},
                                 {QStringLiteral("y"), topLeft.y()},
                                 {QStringLiteral("width"), size.width()},
                                 {QStringLiteral("height"), size.height()},
                                 {QStringLiteral("label"), label},
                                 {QStringLiteral("shape"), shape}};
    // Default style keys (fill, line_color, ...) are flat node properties.
    const QJsonObject style = item.value(QStringLiteral("style")).toObject();
    for (auto it = style.begin(); it != style.end(); ++it)
        rec.properties.insert(it.key(), it.value());
    // The item's custom properties become the shape's Shape Data.
    // Network nodes also get the default properties (vendor, ports, ...).
    QJsonObject shapeData = item.value(QStringLiteral("properties")).toObject();
    if (!isContainer)
        shapeData = withDefaultNodeData(shapeData);
    if (!shapeData.isEmpty())
        rec.properties.insert(QStringLiteral("data"), shapeData);
    m_coordinator->submit(std::make_unique<CreateObjectsCommand>(m_scene, QVector<ObjectRecord>{rec},
                                                                 tr("Add %1").arg(label)));
}

void MainWindow::runValidation()
{
    const GraphView graph = graphViewOf(m_scene);
    const QVector<ValidationIssue> issues = validate(graph, m_rules->rules());
    QHash<QString, QString> names;
    QHash<QString, QString> nodeName;
    for (const GraphView::Node& n : graph.nodes)
        nodeName.insert(n.id, n.label.isEmpty() ? n.shape : n.label);
    QHash<QString, QString> markers;
    auto rank = [](const QString& s) { return s == QLatin1String("error") ? 0 : s == QLatin1String("warning") ? 1 : 2; };
    QHash<QString, const GraphView::Edge*> edgeById;
    for (const GraphView::Edge& e : graph.edges)
        edgeById.insert(e.id, &e);
    for (const ValidationIssue& i : issues) {
        if (i.objectId.isEmpty())
            continue;
        if (!names.contains(i.objectId)) {
            if (const GraphView::Edge* e = edgeById.value(i.objectId))
                names.insert(i.objectId, e->label.isEmpty() ? QStringLiteral("%1 → %2").arg(
                                                                  nodeName.value(e->source), nodeName.value(e->target))
                                                            : e->label);
            else
                names.insert(i.objectId, nodeName.value(i.objectId));
        }
        const QString worst = markers.value(i.objectId);
        if (worst.isEmpty() || rank(i.severity) < rank(worst))
            markers.insert(i.objectId, i.severity);
    }
    m_problems->setIssues(issues, names);
    if (!m_problemsDock->isVisible()) {
        m_scene->setProblemMarkers({});
        return;
    }
    m_scene->setProblemMarkers(markers, problemTips(issues, names));
}

void MainWindow::showRulesDialog()
{
    if (!m_rules->loaded()) {
        if (!m_sync->isConnected()) {
            showStatus(tr("Connect to the server first: the rules are shared by the team"), 5000);
            return;
        }
        m_sync->requestRules();
    }
    // Keys offered in the property pickers: defaults + everything used in the diagram.
    QStringList shapeKeys = defaultNodeDataKeys(), linkKeys = defaultConnectorDataKeys();
    for (const VisioNodeItem* n : m_scene->allNodes())
        for (const QString& k : n->properties().value(QStringLiteral("data")).toObject().keys())
            if (!shapeKeys.contains(k))
                shapeKeys.append(k);
    for (const VisioEdgeItem* e : m_scene->allEdges())
        for (const QString& k : e->properties().value(QStringLiteral("data")).toObject().keys())
            if (!linkKeys.contains(k))
                linkKeys.append(k);
    RulesDialog dlg(m_rules, m_ruleHistory, shapeKeys, linkKeys, this);
    dlg.exec();
}

void MainWindow::bulkEdit(const QStringList& requested)
{
    QStringList ids;
    for (const QString& id : requested)
        if (m_scene->containsObject(id))
            ids.append(id);
    if (ids.isEmpty()) {
        showStatus(tr("Select the shapes / connectors to edit first (e.g. a rule in the Problems pane)"), 5000);
        return;
    }
    BulkEditDialog dlg(m_scene, ids, m_rules->loaded() ? m_rules->rules() : QVector<ValidationRule>(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto lock = beginEdit(ids, tr("the selected objects"));
    if (!lock)
        return;
    QVector<MultiPropertyCommand::Change> changes;
    for (const QString& id : std::as_const(ids)) {
        if (!m_scene->containsObject(id)) // deleted while the dialog was open
            continue;
        const QJsonObject before = m_scene->currentProperties(id).value(QStringLiteral("data")).toObject();
        const QJsonObject after = BulkEditDialog::applyTo(before, dlg.action(), dlg.key(), dlg.value());
        if (after != before)
            changes.append({id, QJsonObject{{QStringLiteral("data"), before}}, QJsonObject{{QStringLiteral("data"), after}}});
    }
    if (changes.isEmpty()) {
        showStatus(tr("Nothing to change"), 4000);
        return;
    }
    const QString text = dlg.action() == BulkEditDialog::Action::Remove
                             ? tr("Remove %1 from %2 objects").arg(dlg.key()).arg(changes.size())
                             : tr("Set %1 on %2 objects").arg(dlg.key()).arg(changes.size());
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, text), lock->takeIds());
}

void MainWindow::connectToDialog(const QString& sourceId)
{
    if (!m_scene->node(sourceId))
        return;
    ConnectDialog dlg(m_scene, sourceId, this);
    if (dlg.exec() != QDialog::Accepted || dlg.targetId().isEmpty())
        return;
    connectShapes(sourceId, dlg.targetId());
}

// ---------------------------------------------------------------------------
// Links (properties.link_target on any shape)
// ---------------------------------------------------------------------------

VisioNodeItem* MainWindow::selectedShape() const
{
    const QList<VisioNodeItem*> nodes = m_scene->selectedNodes();
    return nodes.size() == 1 && m_scene->selectedEdges().isEmpty() ? nodes.first() : nullptr;
}

void MainWindow::followLink(const QString& shapeId)
{
    const VisioNodeItem* link = m_scene->node(shapeId);
    if (!link || !link->hasLink())
        return;
    VisioNodeItem* target = m_scene->node(link->linkTarget());
    if (!target) {
        showStatus(tr("The link's target was deleted: right-click \"%1\" > Change Link... or Remove Link")
                       .arg(link->label()),
                   6000);
        return;
    }
    const QString targetId = target->id();
    m_view->commitPendingView(); // so Previous View returns exactly to the Link
    const QString page = m_scene->pageOfObject(targetId);
    if (!page.isEmpty() && page != m_scene->currentPage() && m_pages->page(page)) {
        m_quietPageSwitch = true; // one history entry: the target, not "page shown" first
        m_scene->setCurrentPage(page);
        m_quietPageSwitch = false;
    }
    target = m_scene->node(targetId);
    if (!target)
        return;
    if (m_moveAction->isChecked())
        setTool(Tool::Pointer);
    m_scene->clearSelection();
    target->setSelected(true);
    const QString label = tr("Link to %1").arg(target->label());
    const QRectF r = target->bodySceneRect();
    const QRectF visible = m_view->mapToScene(m_view->viewport()->rect()).boundingRect();
    if (r.width() + 80.0 / m_view->zoom() > visible.width() || r.height() + 80.0 / m_view->zoom() > visible.height()) {
        m_view->zoomToRect(r, 40.0, label); // bigger than the window (e.g. a container)
    } else {
        m_view->centerOn(r.center());
        m_view->markView(label);
    }
    if (!target->isVisible())
        showStatus(tr("\"%1\" is hidden (collapsed container or hidden layer)").arg(target->label()), 6000);
    else
        showStatus(tr("Showing \"%1\" on %2. Previous View (Alt+Left) goes back.")
                       .arg(target->label(), m_pages->nameOf(m_scene->currentPage())),
                   6000);
}

void MainWindow::changeLinkTarget(const QString& shapeId)
{
    const VisioNodeItem* shape = m_scene->node(shapeId);
    if (!shape)
        return;
    ConnectDialog dlg(m_scene, shapeId, this, ConnectDialog::Purpose::LinkTarget, shape->linkTarget());
    if (dlg.exec() != QDialog::Accepted || dlg.targetId().isEmpty())
        return;
    setLinkTarget(shapeId, dlg.targetId());
}

QHash<QString, QString> MainWindow::linkPairChanges(const QString& shapeId, const QString& targetId) const
{
    // Links are pairs: A -> B always comes with B -> A. Linking A to B (or "" = unlinking
    // A) also sets B's side, and clears the far side of any pair A or B leaves.
    QHash<QString, QString> want; // shape id -> its new link_target
    want.insert(shapeId, targetId);
    if (!targetId.isEmpty())
        want.insert(targetId, shapeId);
    auto releasePartner = [&](const QString& id) { // id's old partner: unlinked if it points back
        const VisioNodeItem* n = m_scene->node(id);
        const QString partner = n ? n->linkTarget() : QString();
        if (partner.isEmpty() || want.contains(partner))
            return;
        if (const VisioNodeItem* p = m_scene->node(partner); p && p->linkTarget() == id)
            want.insert(partner, QString());
    };
    releasePartner(shapeId);
    if (!targetId.isEmpty())
        releasePartner(targetId);
    for (auto it = want.begin(); it != want.end();) { // drop what is already so
        const VisioNodeItem* n = m_scene->node(it.key());
        if (!n || n->linkTarget() == it.value())
            it = want.erase(it);
        else
            ++it;
    }
    return want;
}

void MainWindow::setLinkTarget(const QString& shapeId, const QString& targetId)
{
    const VisioNodeItem* shape = m_scene->node(shapeId);
    if (!shape || targetId == shapeId)
        return;
    const VisioNodeItem* target = targetId.isEmpty() ? nullptr : m_scene->node(targetId);
    if (!targetId.isEmpty() && !target)
        return;
    const QHash<QString, QString> want = linkPairChanges(shapeId, targetId);
    if (want.isEmpty())
        return;
    auto nameOf = [this](const QString& id) {
        const VisioNodeItem* n = m_scene->node(id);
        return n && !n->label().isEmpty() ? n->label() : tr("Shape");
    };
    const QString name = nameOf(shapeId);
    const QString text = targetId.isEmpty()
                             ? (shape->hasLink() && m_scene->node(shape->linkTarget())
                                    ? tr("Remove Link between %1 and %2").arg(name, nameOf(shape->linkTarget()))
                                    : tr("Remove Link from %1").arg(name))
                         : shape->hasLink() && shape->linkTarget() != targetId
                             ? tr("Change Link of %1 to %2").arg(name, target->label())
                             : tr("Link %1 and %2").arg(name, target->label());
    // One undo step over every shape involved, locked together (sorted) and version
    // checked. "" = no link (set to "" rather than removed: the server keeps null values).
    QVector<MultiPropertyCommand::Change> changes;
    QStringList ids = want.keys();
    ids.sort();
    for (const QString& id : std::as_const(ids))
        changes.append({id, QJsonObject{{kLinkTargetKey, m_scene->node(id)->linkTarget()}},
                        QJsonObject{{kLinkTargetKey, want.value(id)}}});
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, text));
}

void MainWindow::connectSelectedShapes()
{
    QList<VisioNodeItem*> nodes = m_scene->selectedNodes();
    if (nodes.size() != 2) {
        showStatus(tr("Select exactly two shapes to connect"), 4000);
        return;
    }
    // Reading order: the left (or upper) shape is the source.
    std::sort(nodes.begin(), nodes.end(), [](const VisioNodeItem* a, const VisioNodeItem* b) {
        const QPointF pa = a->bodySceneRect().center(), pb = b->bodySceneRect().center();
        return std::abs(pa.x() - pb.x()) > 1.0 ? pa.x() < pb.x() : pa.y() < pb.y();
    });
    connectShapes(nodes[0]->id(), nodes[1]->id());
}

void MainWindow::connectShapes(const QString& sourceId, const QString& targetId)
{
    const VisioNodeItem* s = m_scene->node(sourceId);
    const VisioNodeItem* t = m_scene->node(targetId);
    if (!s || !t || s == t)
        return;
    if (!m_sync->isConnected()) {
        showStatus(tr("Not connected to the server"), 4000);
        return;
    }
    QString sp, tp;
    io::choosePorts(s->bodySceneRect(), t->bodySceneRect(), &sp, &tp);
    onConnectionRequested(sourceId, sp, targetId, tp);
    showStatus(tr("Connected \"%1\" to \"%2\"").arg(s->label(), t->label()), 4000);
}

void MainWindow::onConnectionRequested(const QString& sourceId, const QString& sourcePort, const QString& targetId,
                                       const QString& targetPort)
{
    ObjectRecord rec;
    rec.id = newUuid();
    rec.objectType = kTypeEdge;
    rec.properties = QJsonObject{{QStringLiteral("waypoints"), QJsonArray()},
                                 {QStringLiteral("style"), QStringLiteral("orthogonal")},
                                 {QStringLiteral("data"), defaultConnectorData()}};
    rec.endpoints.sourceNodeId = sourceId;
    rec.endpoints.targetNodeId = targetId;
    rec.endpoints.sourcePort = sourcePort;
    rec.endpoints.targetPort = targetPort;
    m_coordinator->submit(
        std::make_unique<CreateObjectsCommand>(m_scene, QVector<ObjectRecord>{rec}, tr("Connect")));
}

void MainWindow::onMoveCommitted(const QString& id, const QPointF& from, const QPointF& to, int version)
{
    m_coordinator->submit(std::make_unique<MoveNodeCommand>(m_scene, id, from, to, version));
}

// ---------------------------------------------------------------------------
// Editing
// ---------------------------------------------------------------------------

void MainWindow::deleteSelection()
{
    QStringList ids;
    const QList<QGraphicsItem*> selected = m_scene->selectedItems();
    for (QGraphicsItem* it : selected) {
        if (it->type() == VisioNodeItem::Type)
            ids.append(static_cast<VisioNodeItem*>(it)->id());
        else if (it->type() == VisioEdgeItem::Type)
            ids.append(static_cast<VisioEdgeItem*>(it)->id());
    }
    if (ids.isEmpty())
        return;
    auto cmd = std::make_unique<DeleteObjectsCommand>(m_scene, ids, tr("Delete"));
    if (!cmd->isValid())
        return;
    m_coordinator->submit(std::move(cmd));
}

void MainWindow::onContextMenu(const QString& objectId, const QPoint& globalPos)
{
    m_pasteHint = m_view->mapToScene(m_view->viewport()->mapFromGlobal(globalPos));
    const auto clearHint = qScopeGuard([this] { m_pasteHint.reset(); });
    if (!objectId.isEmpty() && m_scene->isLayerLocked(objectId)) {
        showStatus(tr("That object is on a locked layer (View > Layers)"), 4000);
        return;
    }
    if (objectId.isEmpty()) { // empty canvas
        QMenu menu(this);
        menu.addAction(m_pasteAction);
        menu.addAction(m_selectAllAction);
        menu.addSeparator();
        menu.addAction(m_prevViewAction);
        menu.addAction(m_nextViewAction);
        menu.exec(globalPos);
        return;
    }
    QMenu menu(this);
    QAction* renameAct = nullptr;
    QAction* connectToAct = nullptr;
    QAction* collapseAct = nullptr;
    QAction* resetAct = nullptr;
    QAction* freezeAct = nullptr;
    QAction* editDataAct = nullptr;
    QAction* fontAct = nullptr;
    QAction* connPropsAct = nullptr;
    QAction* connDataAct = nullptr;
    QAction* connTextAct = nullptr;
    QAction* followAct = nullptr;
    QAction* changeTargetAct = nullptr;
    QAction* removeLinkAct = nullptr;
    QHash<QAction*, QString> dataValueActs; // action -> property key

    // Like Visio, right-clicking an unselected object makes it the selection,
    // so Font... / Connector Properties... act on what the user clicked.
    QGraphicsItem* clicked = nullptr;
    if (VisioNodeItem* n = m_scene->node(objectId))
        clicked = n;
    else if (VisioEdgeItem* e = m_scene->edge(objectId))
        clicked = e;
    if (clicked && !clicked->isSelected()) {
        m_scene->clearSelection();
        clicked->setSelected(true);
    }

    if (VisioNodeItem* n = m_scene->node(objectId)) {
        if (n->hasLink()) { // a linked shape: following it comes first, like Visio's hyperlinks
            const VisioNodeItem* target = m_scene->node(n->linkTarget());
            followAct = menu.addAction(visioIcon(QStringLiteral("link_go")),
                                       target ? tr("Go to \"%1\"").arg(target->label()) : tr("Go to Target (deleted)"));
            followAct->setEnabled(target != nullptr);
            QFont bold = followAct->font();
            bold.setBold(true);
            followAct->setFont(bold);
            changeTargetAct = menu.addAction(visioIcon(QStringLiteral("link")), tr("Change Link..."));
            removeLinkAct = menu.addAction(tr("Remove Link"));
            menu.addSeparator();
        }
        renameAct = menu.addAction(tr("Rename..."));
        connectToAct = menu.addAction(visioIcon(QStringLiteral("connect")), tr("Connect to..."));
        if (!n->hasLink())
            changeTargetAct = menu.addAction(visioIcon(QStringLiteral("link")), tr("Link to..."));
        if (n->isContainer())
            collapseAct = menu.addAction(n->isCollapsed() ? tr("Expand") : tr("Collapse"));

        QMenu* dataMenu = menu.addMenu(tr("Shape Data"));
        dataMenu->setObjectName(QStringLiteral("shapeDataMenu"));
        dataMenu->setToolTipsVisible(true);
        // Properties a team rule complains about get a severity icon + the messages as tooltip.
        const QMap<QString, PropertyProblem> problems = objectProblems(objectId);
        QJsonObject shapeData = shapeDataOf(n);
        for (auto it = problems.constBegin(); it != problems.constEnd(); ++it)
            if (!it.key().isEmpty() && !shapeData.contains(it.key()))
                shapeData.insert(it.key(), QString()); // e.g. a required property the shape lacks
        QString worst;
        for (const PropertyProblem& p : problems)
            if (worst.isEmpty() || p.severity == QLatin1String("error") ||
                (p.severity == QLatin1String("warning") && worst == QLatin1String("info")))
                worst = p.severity;
        if (!worst.isEmpty())
            dataMenu->setIcon(severityIcon(worst));
        for (const QString& key : problems.value(QString()).messages) // e.g. "not connected"
            dataMenu->addAction(severityIcon(problems.value(QString()).severity), key)->setEnabled(false);
        if (problems.contains(QString()))
            dataMenu->addSeparator();
        for (const QString& key : orderedDataKeys(shapeData)) {
            const QJsonValue value = shapeData.value(key);
            QAction* a = nullptr;
            if (value.isBool()) {
                a = dataMenu->addAction(key);
                a->setCheckable(true);
                a->setChecked(value.toBool());
            } else {
                QString shown = value.isDouble() ? QString::number(value.toDouble()) : value.toVariant().toString();
                if (shown.size() > 40)
                    shown = shown.left(37) + QStringLiteral("...");
                a = dataMenu->addAction(tr("%1: %2...").arg(key, shown));
            }
            if (problems.contains(key)) {
                a->setIcon(severityIcon(problems.value(key).severity));
                a->setToolTip(problems.value(key).messages.join(QLatin1Char('\n')));
            }
            dataValueActs.insert(a, key);
        }
        if (shapeData.isEmpty())
            dataMenu->addAction(tr("(no properties)"))->setEnabled(false);
        dataMenu->addSeparator();
        editDataAct = dataMenu->addAction(tr("Edit All..."));
        fontAct = menu.addAction(visioIcon(QStringLiteral("text")), tr("Font..."));
    } else if (VisioEdgeItem* e = m_scene->edge(objectId)) {
        connTextAct = menu.addAction(tr("Edit Text..."));
        fontAct = menu.addAction(visioIcon(QStringLiteral("text")), tr("Font..."));
        connPropsAct = menu.addAction(visioIcon(QStringLiteral("connect")), tr("Connector Properties..."));
        connDataAct = menu.addAction(tr("Connector Data..."));
        const QMap<QString, PropertyProblem> problems = objectProblems(objectId);
        QString worst;
        QStringList lines;
        for (const PropertyProblem& p : problems) {
            if (worst.isEmpty() || p.severity == QLatin1String("error") ||
                (p.severity == QLatin1String("warning") && worst == QLatin1String("info")))
                worst = p.severity;
            lines += p.messages;
        }
        if (!worst.isEmpty()) {
            menu.setToolTipsVisible(true);
            connDataAct->setIcon(severityIcon(worst));
            connDataAct->setToolTip(lines.join(QLatin1Char('\n')));
        }
        menu.addSeparator();
        resetAct = menu.addAction(tr("Reset Routing"));
        resetAct->setEnabled(e->hasManualWaypoints());
        freezeAct = menu.addAction(tr("Freeze Route as Waypoints"));
        freezeAct->setEnabled(!e->hasManualWaypoints());
    } else {
        return;
    }
    menu.addSeparator();
    menu.addAction(m_cutAction);
    menu.addAction(m_copyAction);
    menu.addAction(m_pasteAction);
    menu.addAction(m_duplicateAction);
    if (m_groupAction->isEnabled() || m_ungroupAction->isEnabled()) {
        menu.addSeparator();
        if (m_groupAction->isEnabled())
            menu.addAction(m_groupAction);
        if (m_ungroupAction->isEnabled())
            menu.addAction(m_ungroupAction);
    }
    menu.addSeparator();
    QAction* deleteAct = menu.addAction(tr("Delete"));

    QAction* chosen = menu.exec(globalPos); // nested loop: re-resolve ids afterwards
    if (!chosen || !m_scene->containsObject(objectId))
        return;
    if (chosen && chosen == followAct) {
        followLink(objectId);
    } else if (chosen && chosen == changeTargetAct) {
        changeLinkTarget(objectId);
    } else if (chosen && chosen == removeLinkAct) {
        setLinkTarget(objectId, QString());
    } else if (chosen == renameAct) {
        renameObject(objectId);
    } else if (chosen && chosen == connectToAct) {
        connectToDialog(objectId);
    } else if (dataValueActs.contains(chosen)) {
        if (chosen->isCheckable())
            setShapeDataBool(objectId, dataValueActs.value(chosen), chosen->isChecked());
        else
            editShapeDataValue(objectId, dataValueActs.value(chosen));
    } else if (chosen == editDataAct) {
        editShapeDataTable(objectId);
    } else if (chosen == fontAct) {
        showFontDialog();
    } else if (chosen == connPropsAct) {
        showConnectorDialog();
    } else if (chosen && chosen == connDataAct) {
        editShapeDataTable(objectId);
    } else if (chosen == connTextAct) {
        editConnectorLabel(objectId);
    } else if (chosen == collapseAct) {
        toggleCollapse(objectId);
    } else if (chosen == resetAct) {
        resetRouting(objectId);
    } else if (chosen == freezeAct) {
        freezeRouting(objectId);
    } else if (chosen == deleteAct) {
        auto cmd = std::make_unique<DeleteObjectsCommand>(m_scene, QStringList{objectId}, tr("Delete"));
        if (cmd->isValid())
            m_coordinator->submit(std::move(cmd));
    }
}

// ---------------------------------------------------------------------------
// Clipboard & groups
// ---------------------------------------------------------------------------

void MainWindow::copySelection()
{
    const QJsonObject clipData = clip::capture(m_scene, selectedIds(ApplyTo::Both));
    if (!clip::isClip(clipData)) {
        showStatus(tr("Select shapes to copy (connectors are copied with both of their shapes)"), 5000);
        return;
    }
    auto* mime = new QMimeData; // the clipboard takes ownership
    mime->setData(kClipMime, QJsonDocument(clipData).toJson(QJsonDocument::Compact));
    QStringList labels;
    for (const QJsonValue& v : clipData.value(QStringLiteral("objects")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString label = o.value(QStringLiteral("properties")).toObject().value(QStringLiteral("label")).toString();
        if (o.value(QStringLiteral("object_type")).toString() != kTypeEdge && !label.isEmpty())
            labels.append(label);
    }
    mime->setText(labels.join(QLatin1Char('\n'))); // plain text for other applications
    QApplication::clipboard()->setMimeData(mime);
    showStatus(tr("Copied %n object(s)", nullptr, clip::objectCount(clipData)), 3000);
}

void MainWindow::cutSelection()
{
    const QStringList ids = selectedIds(ApplyTo::Both);
    if (ids.isEmpty())
        return;
    copySelection();
    if (QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasFormat(kClipMime))
        deleteSelection(); // one undo step; the clipboard keeps the copy
}

QPointF MainWindow::pasteTarget() const
{
    if (m_pasteHint)
        return *m_pasteHint;
    const QPoint cursor = m_view->viewport()->mapFromGlobal(QCursor::pos());
    if (m_view->viewport()->rect().contains(cursor))
        return m_view->mapToScene(cursor);
    return m_view->mapToScene(m_view->viewport()->rect().center());
}

void MainWindow::createPasted(const QVector<ObjectRecord>& records, const QString& text)
{
    if (records.isEmpty())
        return;
    if (!m_sync->isConnected()) {
        showStatus(tr("Connect to the server first"), 5000);
        return;
    }
    QStringList ids;
    for (const ObjectRecord& r : records)
        ids.append(r.id);
    m_selectWhenCreated = ids;
    m_coordinator->submit(std::make_unique<CreateObjectsCommand>(m_scene, records, text));
}

void MainWindow::pasteClipboard()
{
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    const QJsonObject clipData =
        mime ? QJsonDocument::fromJson(mime->data(kClipMime)).object() : QJsonObject();
    if (!clip::isClip(clipData)) {
        showStatus(tr("The clipboard has no shapes to paste"), 4000);
        return;
    }
    // Centre the copy on the mouse (or the window), on the grid so it stays aligned.
    const QPointF d = pasteTarget() - clip::bounds(clipData).center();
    const qreal g = VisioScene::kGridSize;
    const QPointF offset(std::round(d.x() / g) * g, std::round(d.y() / g) * g);
    const QVector<ObjectRecord> records = clip::instantiate(clipData, offset);
    createPasted(records, tr("Paste %n object(s)", nullptr, int(records.size())));
}

void MainWindow::duplicateSelection()
{
    const QJsonObject clipData = clip::capture(m_scene, selectedIds(ApplyTo::Both));
    if (!clip::isClip(clipData)) {
        showStatus(tr("Select shapes to duplicate"), 4000);
        return;
    }
    const qreal g = VisioScene::kGridSize;
    const QVector<ObjectRecord> records = clip::instantiate(clipData, QPointF(g, g));
    createPasted(records, tr("Duplicate %n object(s)", nullptr, int(records.size())));
}

void MainWindow::startInlineEdit(const QString& id, const QString& typed)
{
    if (m_inlineEditor && !m_inlineEditor->finished())
        return; // one at a time
    VisioNodeItem* n = m_scene->node(id);
    VisioEdgeItem* e = n ? nullptr : m_scene->edge(id);
    if (!n && !e)
        return;
    if (m_scene->isLayerLocked(id)) {
        showStatus(tr("That object is on a locked layer (View > Layers)"), 4000);
        return;
    }
    auto lock = beginEdit({id}, tr("the text"));
    if (!lock)
        return;
    n = m_scene->node(id); // re-resolve: the LOCK round trip ran the event loop
    e = n ? nullptr : m_scene->edge(id);
    if (!n && !e)
        return;
    const QJsonObject props = m_scene->currentProperties(id);
    const QString oldText = props.value(QStringLiteral("label")).toString();
    QRectF rect;
    if (n) {
        rect = n->bodySceneRect();
    } else {
        const QPointF mid = e->path().pointAtPercent(0.5);
        rect = QRectF(mid.x() - 90, mid.y() - 14, 180, 28);
    }
    m_inlineLock = std::move(lock);
    m_inlineId = id;
    const bool replace = !typed.isEmpty(); // typing on a selected shape replaces its text
    auto* editor = new InlineTextEditor(replace ? typed : oldText, rect, fontFromProperties(props, m_view->font()),
                                        !replace);
    m_scene->addItem(editor); // the scene owns it until it is removed below
    m_inlineEditor = editor;
    auto done = [this, editor](bool commit, const QString& text) {
        const QString target = m_inlineId;
        std::unique_ptr<EditLock> lockHeld = std::move(m_inlineLock);
        m_inlineId.clear();
        m_scene->removeItem(editor);
        editor->deleteLater();
        m_view->setFocus();
        if (!commit || !lockHeld || !m_scene->containsObject(target))
            return; // the lock is released with lockHeld
        const QString oldLabel = m_scene->currentProperties(target).value(QStringLiteral("label")).toString();
        const QString newLabel = text.trimmed();
        if (newLabel == oldLabel)
            return;
        m_coordinator->submit(std::make_unique<PropertyCommand>(
                                  m_scene, target, QJsonObject{{QStringLiteral("label"), oldLabel}},
                                  QJsonObject{{QStringLiteral("label"), newLabel}},
                                  m_scene->node(target) ? tr("Edit Text") : tr("Edit Connector Text")),
                              lockHeld->takeIds());
    };
    connect(editor, &InlineTextEditor::committed, this, [done](const QString& text) { done(true, text); });
    connect(editor, &InlineTextEditor::cancelled, this, [done] { done(false, {}); });
    m_view->setFocus();
    editor->setFocus();
}

void MainWindow::reattachConnector(const QString& edgeId, bool source, const QString& nodeId, const QString& port)
{
    VisioEdgeItem* e = m_scene->edge(edgeId);
    if (!e || !m_scene->node(nodeId))
        return;
    auto oldRec = m_scene->snapshotObject(edgeId);
    if (!oldRec)
        return;
    ObjectRecord next = *oldRec;
    next.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    next.version = 1;
    if (source) {
        next.endpoints.sourceNodeId = nodeId;
        next.endpoints.sourcePort = port;
    } else {
        next.endpoints.targetNodeId = nodeId;
        next.endpoints.targetPort = port;
    }
    if (next.endpoints.sourceNodeId == oldRec->endpoints.sourceNodeId &&
        next.endpoints.targetNodeId == oldRec->endpoints.targetNodeId &&
        next.endpoints.sourcePort == oldRec->endpoints.sourcePort &&
        next.endpoints.targetPort == oldRec->endpoints.targetPort)
        return; // dropped where it was
    if (next.endpoints.sourceNodeId == next.endpoints.targetNodeId)
        return;
    next.properties.remove(QStringLiteral("waypoints")); // manual elbows belonged to the old ends
    m_selectWhenCreated = {next.id};
    m_coordinator->submit(std::make_unique<ReplaceObjectsCommand>(m_scene, QVector<ObjectRecord>{*oldRec},
                                                                  QVector<ObjectRecord>{next}, tr("Reconnect")));
}

void MainWindow::nudgeSelection(qreal dx, qreal dy)
{
    // Shapes whose container is not selected too (contents move with it).
    QStringList ids;
    const QList<VisioNodeItem*> nodes = m_scene->selectedNodes();
    const QSet<const VisioNodeItem*> selected(nodes.cbegin(), nodes.cend());
    for (VisioNodeItem* n : nodes) {
        bool insideSelected = false;
        for (const QGraphicsItem* p = n->parentItem(); p && !insideSelected; p = p->parentItem())
            insideSelected = p->type() == VisioNodeItem::Type && selected.contains(static_cast<const VisioNodeItem*>(p));
        if (!insideSelected)
            ids.append(n->id());
    }
    if (ids.isEmpty())
        return;
    auto lock = beginEdit(ids, tr("the selection"));
    if (!lock)
        return;
    QVector<MultiPropertyCommand::Change> changes;
    for (const QString& id : std::as_const(ids)) {
        const VisioNodeItem* n = m_scene->node(id);
        if (!n)
            continue;
        const QPointF p = n->pos();
        changes.append({id, QJsonObject{{QStringLiteral("x"), p.x()}, {QStringLiteral("y"), p.y()}},
                        QJsonObject{{QStringLiteral("x"), p.x() + dx}, {QStringLiteral("y"), p.y() + dy}}});
    }
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, tr("Nudge")), lock->takeIds());
}

void MainWindow::copyObjects(const QStringList& ids, const QPointF& delta)
{
    const QJsonObject clipData = clip::capture(m_scene, ids);
    if (!clip::isClip(clipData))
        return;
    const qreal g = m_scene->snapToGrid() ? VisioScene::kGridSize : 1.0;
    const QPointF offset(std::round(delta.x() / g) * g, std::round(delta.y() / g) * g);
    const QVector<ObjectRecord> records = clip::instantiate(clipData, offset);
    createPasted(records, tr("Copy %n object(s)", nullptr, int(records.size())));
}

void MainWindow::selectAll()
{
    QStringList ids;
    for (const VisioNodeItem* n : m_scene->allNodes())
        if (n->isVisible())
            ids.append(n->id());
    for (const VisioEdgeItem* e : m_scene->allEdges())
        if (e->isVisible())
            ids.append(e->id());
    selectObjects(ids, false);
}

void MainWindow::groupSelection()
{
    const QStringList ids = selectedIds(ApplyTo::Both);
    if (ids.size() < 2) {
        showStatus(tr("Select two or more objects to group"), 4000);
        return;
    }
    auto lock = beginEdit(ids, tr("the selection"));
    if (!lock)
        return;
    const QString group = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVector<MultiPropertyCommand::Change> changes;
    for (const QString& id : ids) {
        if (!m_scene->containsObject(id))
            continue;
        const QJsonArray before = m_scene->currentProperties(id).value(kGroupsKey).toArray();
        QJsonArray after = before;
        after.prepend(group); // the new group is the outermost one
        changes.append({id, QJsonObject{{kGroupsKey, before}}, QJsonObject{{kGroupsKey, after}}});
    }
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes,
                                                                 tr("Group %1 Objects").arg(changes.size())),
                          lock->takeIds());
}

void MainWindow::ungroupSelection()
{
    QStringList ids;
    for (const QString& id : selectedIds(ApplyTo::Both))
        if (!clip::outermostGroup(m_scene->currentProperties(id)).isEmpty())
            ids.append(id);
    if (ids.isEmpty()) {
        showStatus(tr("The selection is not grouped"), 4000);
        return;
    }
    auto lock = beginEdit(ids, tr("the selection"));
    if (!lock)
        return;
    QVector<MultiPropertyCommand::Change> changes;
    for (const QString& id : std::as_const(ids)) {
        if (!m_scene->containsObject(id))
            continue;
        const QJsonArray before = m_scene->currentProperties(id).value(kGroupsKey).toArray();
        QJsonArray after = before;
        after.removeFirst(); // inner groups stay
        changes.append({id, QJsonObject{{kGroupsKey, before}}, QJsonObject{{kGroupsKey, after}}});
    }
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, tr("Ungroup")), lock->takeIds());
}

// ---------------------------------------------------------------------------
// Pages & layers
// ---------------------------------------------------------------------------

void MainWindow::rebuildPageTabs()
{
    m_rebuildingTabs = true;
    while (m_pageTabs->count() > 0)
        m_pageTabs->removeTab(0);
    const QString current = m_scene->currentPage();
    for (const Page& p : m_pages->pages()) {
        const int i = m_pageTabs->addTab(p.name);
        m_pageTabs->setTabData(i, p.id);
        m_pageTabs->setTabToolTip(i, tr("%1 - double-click to rename, right-click for more").arg(p.name));
        if (p.id == current)
            m_pageTabs->setCurrentIndex(i);
    }
    if (m_pageTabs->count() == 0)
        m_pageTabs->addTab(tr("Page-1")); // not connected yet
    m_rebuildingTabs = false;
}

void MainWindow::newPage()
{
    if (!m_pages->loaded() || !m_sync->isConnected()) {
        showStatus(tr("Connect to the server first: pages are shared by the team"), 5000);
        return;
    }
    // After the current page: later pages move one place right (one undo step).
    QStringList order;
    for (const Page& p : m_pages->pages())
        order.append(p.id);
    Page page;
    page.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    page.name = m_pages->uniqueName();
    const int at = std::max(0, m_pages->indexOf(m_scene->currentPage())) + 1;
    order.insert(std::min(at, int(order.size())), page.id);
    QVector<PageCommand::Change> changes;
    for (int i = 0; i < order.size(); ++i) {
        if (order[i] == page.id) {
            page.sortOrder = i;
            changes.append({page.id, {}, page.toJson()});
        } else if (const Page* p = m_pages->page(order[i]); p && p->sortOrder != i) {
            Page moved = *p;
            moved.sortOrder = i;
            changes.append({p->id, p->toJson(), moved.toJson()});
        }
    }
    m_showPageWhenCreated = page.id;
    m_coordinator->submit(std::make_unique<PageCommand>(m_scene, m_pages, changes, tr("New Page %1").arg(page.name)));
}

void MainWindow::renamePage(const QString& pageId)
{
    const Page* p = m_pages->page(pageId.isEmpty() ? m_scene->currentPage() : pageId);
    if (!p)
        return;
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, tr("Rename Page"), tr("Page name:"), QLineEdit::Normal, p->name, &ok).trimmed();
    p = m_pages->page(pageId.isEmpty() ? m_scene->currentPage() : pageId); // re-resolve after the dialog
    if (!ok || !p || name.isEmpty() || name == p->name)
        return;
    Page renamed = *p;
    renamed.name = name.left(128);
    m_coordinator->submit(std::make_unique<PageCommand>(
        m_scene, m_pages, QVector<PageCommand::Change>{{p->id, p->toJson(), renamed.toJson()}},
        tr("Rename Page to %1").arg(renamed.name)));
}

void MainWindow::deletePage(const QString& pageId)
{
    const Page* p = m_pages->page(pageId);
    if (!p)
        return;
    if (m_pages->pages().size() <= 1) {
        showStatus(tr("A drawing needs at least one page"), 4000);
        return;
    }
    auto cmd = std::make_unique<DeletePageCommand>(m_scene, m_pages, p->id, tr("Delete Page %1").arg(p->name));
    if (!cmd->isValid())
        return;
    if (cmd->objectCount() > 0 &&
        QMessageBox::question(this, tr("Delete Page"),
                              tr("Delete page \"%1\" and the %n object(s) on it?\nYou can undo this.", nullptr,
                                 cmd->objectCount())
                                  .arg(p->name)) != QMessageBox::Yes)
        return;
    m_coordinator->submit(std::move(cmd));
}

void MainWindow::applyPageOrder(const QStringList& orderedIds, const QString& text)
{
    QVector<PageCommand::Change> changes;
    for (int i = 0; i < orderedIds.size(); ++i)
        if (const Page* p = m_pages->page(orderedIds[i]); p && p->sortOrder != i) {
            Page moved = *p;
            moved.sortOrder = i;
            changes.append({p->id, p->toJson(), moved.toJson()});
        }
    if (changes.isEmpty())
        return;
    m_coordinator->submit(std::make_unique<PageCommand>(m_scene, m_pages, changes, text));
}

void MainWindow::movePage(const QString& pageId, int delta)
{
    QStringList order;
    for (const Page& p : m_pages->pages())
        order.append(p.id);
    const int from = order.indexOf(pageId);
    const int to = from + delta;
    if (from < 0 || to < 0 || to >= order.size())
        return;
    order.move(from, to);
    applyPageOrder(order, delta < 0 ? tr("Move Page Left") : tr("Move Page Right"));
}

void MainWindow::showLayersDialog()
{
    const Page* p = m_pages->page(m_scene->currentPage());
    if (!p) {
        showStatus(tr("Connect to the server first: pages and layers are shared by the team"), 5000);
        return;
    }
    // Each layer's members (shapes first, then connectors; by name) for the expandable rows.
    QHash<QString, QVector<LayerMember>> members;
    for (const QString& id : m_scene->objectsOnPage(p->id)) {
        const QJsonArray layers = m_scene->currentProperties(id).value(kLayersKey).toArray();
        if (layers.isEmpty())
            continue;
        LayerMember m{id, QString(), false};
        if (const VisioNodeItem* n = m_scene->node(id)) {
            m.name = n->label().isEmpty() ? displayName(n->shapeName()) : n->label();
        } else if (const VisioEdgeItem* e = m_scene->edge(id)) {
            m.connector = true;
            const VisioNodeItem* s = m_scene->node(e->endpoints().sourceNodeId);
            const VisioNodeItem* t = m_scene->node(e->endpoints().targetNodeId);
            const QString ends = tr("%1 - %2").arg(s ? s->label() : QStringLiteral("?"), t ? t->label() : QStringLiteral("?"));
            const QString label = e->properties().value(QStringLiteral("label")).toString();
            m.name = label.isEmpty() ? ends : tr("%1 (%2)").arg(label, ends);
        } else {
            continue;
        }
        for (const QJsonValue& v : layers)
            members[v.toString()].append(m);
    }
    QCollator natural; // "SW-2" before "SW-10"
    natural.setNumericMode(true);
    natural.setCaseSensitivity(Qt::CaseInsensitive);
    for (QVector<LayerMember>& list : members)
        std::sort(list.begin(), list.end(), [&natural](const LayerMember& a, const LayerMember& b) {
            return a.connector != b.connector ? !a.connector : natural.compare(a.name, b.name) < 0;
        });
    LayersDialog dlg(*p, m_scene->activeLayer(), members, this);
    // Picking a layer (all its objects) or some members selects them on the drawing.
    connect(&dlg, &LayersDialog::highlightRequested, this, [this](const QStringList& ids) {
        QStringList present;
        for (const QString& id : ids)
            if (m_scene->containsObject(id))
                present.append(id);
        if (present.isEmpty())
            m_scene->clearSelection();
        else
            selectObjects(present, true);
        showStatus(present.isEmpty() ? QString() : tr("%n object(s) highlighted", nullptr, int(present.size())), 4000);
    });
    // Every change shows on the drawing at once (only here, not sent); Cancel restores.
    const QString pageId = p->id;
    connect(&dlg, &LayersDialog::layersEdited, this,
            [this, pageId, &dlg] { m_pages->previewLayers(pageId, dlg.layers()); });
    auto endPreview = qScopeGuard([this] { m_pages->endPreview(); });
    if (dlg.exec() != QDialog::Accepted)
        return; // the guard restores the stored layers
    m_scene->setActiveLayer(dlg.activeLayer()); // local, per user
    const QJsonObject stored = m_pages->storedPageJson(pageId); // re-resolved, without the preview
    if (stored.isEmpty())
        return;
    Page changed = Page::fromJson(stored);
    changed.layers = dlg.layers();
    if (changed.layers == Page::fromJson(stored).layers)
        return;
    // Keep the preview on screen until the server's echo replaces it (no flicker);
    // if the change is refused, the preview is taken back when the command ends.
    endPreview.dismiss();
    m_coordinator->submit(std::make_unique<PageCommand>(
        m_scene, m_pages, QVector<PageCommand::Change>{{pageId, stored, changed.toJson()}}, tr("Layers")));
    // The job starts from the event loop (it may queue behind another): the preview ends
    // when OUR job goes idle (busy -> idle), a no-op once the echo arrived. A job that is
    // dropped without ever running ends it after a while instead.
    if (m_pages->inPreview()) {
        auto* once = new QObject(this);
        auto sawBusy = std::make_shared<bool>(false);
        connect(m_coordinator, &UndoCoordinator::busyChanged, once, [this, once, sawBusy](bool busy) {
            if (busy) {
                *sawBusy = true;
                return;
            }
            if (!*sawBusy)
                return; // the end of an earlier job
            m_pages->endPreview(); // no-op after the echo; restores after a refusal
            once->deleteLater();
        });
        QTimer::singleShot(15000, once, [this, once] {
            m_pages->endPreview();
            once->deleteLater();
        });
    }
}

void MainWindow::assignLayers()
{
    const Page* p = m_pages->page(m_scene->currentPage());
    const QStringList ids = selectedIds(ApplyTo::Both);
    if (!p || ids.isEmpty())
        return;
    QHash<QString, Qt::CheckState> state;
    for (const Layer& l : p->layers) {
        int on = 0;
        for (const QString& id : ids)
            on += m_scene->currentProperties(id).value(kLayersKey).toArray().contains(QJsonValue(l.id));
        state.insert(l.id, on == 0 ? Qt::Unchecked : on == ids.size() ? Qt::Checked : Qt::PartiallyChecked);
    }
    AssignLayerDialog dlg(*p, state, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    p = m_pages->page(m_scene->currentPage()); // re-resolve after the dialog
    if (!p)
        return;
    auto lock = beginEdit(ids, tr("the selection"));
    if (!lock)
        return;
    // New Layer... in the dialog: add those layers to the page first (its own undo step).
    if (!dlg.newLayers().isEmpty()) {
        Page changed = *p;
        changed.layers += dlg.newLayers();
        m_coordinator->submit(std::make_unique<PageCommand>(
            m_scene, m_pages, QVector<PageCommand::Change>{{p->id, p->toJson(), changed.toJson()}},
            dlg.newLayers().size() == 1 ? tr("New Layer %1").arg(dlg.newLayers().first().name) : tr("New Layers")));
    }
    QVector<MultiPropertyCommand::Change> changes;
    for (const QString& id : ids) {
        if (!m_scene->containsObject(id))
            continue;
        const QJsonArray before = m_scene->currentProperties(id).value(kLayersKey).toArray();
        QStringList current;
        for (const QJsonValue& v : before)
            current.append(v.toString());
        const QStringList next = AssignLayerDialog::apply(current, dlg.state());
        if (next == current)
            continue;
        changes.append({id, QJsonObject{{kLayersKey, before}}, QJsonObject{{kLayersKey, QJsonArray::fromStringList(next)}}});
    }
    if (changes.isEmpty())
        return;
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, tr("Assign to Layer")),
                          lock->takeIds());
}

// ---------------------------------------------------------------------------
// Re-Layout
// ---------------------------------------------------------------------------

void MainWindow::reLayout(int styleValue)
{
    const auto style = core::LayoutStyle(styleValue);
    // Targets: the selected top-level shapes (2+), or every shape on the page.
    // Container contents move with their container (laid out as one block).
    auto topLevel = [](VisioNodeItem* n) {
        while (n && n->parentItem() && n->parentItem()->type() == VisioNodeItem::Type)
            n = static_cast<VisioNodeItem*>(n->parentItem());
        return n;
    };
    QVector<VisioNodeItem*> targets;
    QSet<VisioNodeItem*> chosen;
    for (VisioNodeItem* n : m_scene->selectedNodes())
        if (VisioNodeItem* t = topLevel(n); t && t->isVisible() && !chosen.contains(t)) {
            chosen.insert(t);
            targets.append(t);
        }
    const bool selectionOnly = targets.size() >= 2;
    if (!selectionOnly) {
        targets.clear();
        chosen.clear();
        for (VisioNodeItem* n : m_scene->allNodes())
            if (!n->parentItem() && n->isVisible() && !m_scene->isLayerLocked(n->id())) {
                chosen.insert(n);
                targets.append(n);
            }
    }
    if (targets.size() < 2) {
        showStatus(tr("Nothing to lay out: the page needs at least two shapes"), 4000);
        return;
    }
    std::sort(targets.begin(), targets.end(),
              [](const VisioNodeItem* a, const VisioNodeItem* b) { return a->id() < b->id(); }); // deterministic
    QHash<VisioNodeItem*, int> index;
    std::vector<core::LayoutNode> nodes;
    QRectF before;
    for (VisioNodeItem* n : std::as_const(targets)) {
        index.insert(n, int(nodes.size()));
        const QRectF r = n->bodySceneRect();
        nodes.push_back({r.width(), r.height()});
        before = before.isNull() ? r : before.united(r);
    }
    std::vector<std::pair<int, int>> links;
    QStringList resetRoutes; // connectors among the moved shapes with manual elbows
    for (VisioEdgeItem* e : m_scene->allEdges()) {
        VisioNodeItem* s = topLevel(m_scene->node(e->endpoints().sourceNodeId));
        VisioNodeItem* t = topLevel(m_scene->node(e->endpoints().targetNodeId));
        if (!s || !t || s == t || !index.contains(s) || !index.contains(t))
            continue;
        links.push_back({index.value(s), index.value(t)});
        if (e->hasManualWaypoints())
            resetRoutes.append(e->id());
    }
    core::LayoutOptions opt;
    opt.style = style;
    opt.gapX = 60.0 * m_layoutSpacing;
    opt.gapY = 100.0 * m_layoutSpacing;
    opt.grid = m_scene->snapToGrid() ? VisioScene::kGridSize : 0.0;
    opt.origin = {before.left(), before.top()}; // the layout stays where the shapes were
    const std::vector<core::Point> placed = core::layoutGraph(nodes, links, opt);

    QVector<MultiPropertyCommand::Change> changes;
    QStringList ids;
    for (VisioNodeItem* n : std::as_const(targets)) {
        const core::Point p = placed[size_t(index.value(n))];
        // x / y are the top-left of the node in its parent's frame (top level: scene).
        const QPointF offset = n->bodySceneRect().topLeft() - n->scenePos();
        const QPointF to(p.x - offset.x(), p.y - offset.y());
        if (QLineF(to, n->pos()).length() < 0.5)
            continue;
        changes.append({n->id(), QJsonObject{{QStringLiteral("x"), n->pos().x()}, {QStringLiteral("y"), n->pos().y()}},
                        QJsonObject{{QStringLiteral("x"), to.x()}, {QStringLiteral("y"), to.y()}}});
        ids.append(n->id());
    }
    for (const QString& id : std::as_const(resetRoutes)) {
        changes.append({id, QJsonObject{{QStringLiteral("waypoints"), m_scene->edge(id)->properties().value(QStringLiteral("waypoints"))}},
                        QJsonObject{{QStringLiteral("waypoints"), QJsonArray()}}});
        ids.append(id);
    }
    if (changes.isEmpty()) {
        showStatus(tr("Already laid out"), 3000);
        return;
    }
    auto lock = beginEdit(ids, selectionOnly ? tr("the selection") : tr("the page"));
    if (!lock)
        return;
    QString name;
    switch (style) {
    case core::LayoutStyle::HierarchyTopDown:
    case core::LayoutStyle::HierarchyLeftRight: name = tr("Hierarchy"); break;
    case core::LayoutStyle::Radial: name = tr("Radial"); break;
    case core::LayoutStyle::Circular: name = tr("Circular"); break;
    case core::LayoutStyle::Grid: name = tr("Compact Grid"); break;
    }
    // Show the result once the server confirmed it.
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(m_coordinator, &UndoCoordinator::busyChanged, this, [this, conn](bool busy) {
        if (busy)
            return;
        disconnect(*conn);
        m_view->zoomToFit();
    });
    m_coordinator->submit(std::make_unique<MultiPropertyCommand>(m_scene, changes, tr("Re-Layout: %1").arg(name)),
                          lock->takeIds());
}

// ---------------------------------------------------------------------------
// Data Graphics & Reports
// ---------------------------------------------------------------------------

void MainWindow::showDataGraphicsDialog()
{
    const Page* p = m_pages->page(m_scene->currentPage());
    if (!p) {
        showStatus(tr("Connect to the server first: data graphics are shared by the team"), 5000);
        return;
    }
    // Keys used in the diagram, and each key's values on this page ("Fill from diagram").
    QSet<QString> keySet;
    QHash<QString, QStringList> values;
    for (const VisioNodeItem* n : m_scene->allNodes()) {
        const QJsonObject shapeData = n->properties().value(QStringLiteral("data")).toObject();
        const bool here = m_scene->pageOfObject(n->id()) == p->id;
        for (auto it = shapeData.constBegin(); it != shapeData.constEnd(); ++it) {
            keySet.insert(it.key());
            const QString v = dataText(shapeData, it.key());
            if (here && !v.isEmpty() && !values[it.key()].contains(v))
                values[it.key()].append(v);
        }
    }
    QStringList keys(keySet.cbegin(), keySet.cend());
    std::sort(keys.begin(), keys.end());
    for (QStringList& list : values)
        std::sort(list.begin(), list.end());
    DataGraphicsDialog dlg(DataGraphics::fromJson(p->graphics), keys, values, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    p = m_pages->page(m_scene->currentPage()); // re-resolve after the dialog
    if (!p)
        return;
    Page changed = *p;
    changed.graphics = dlg.graphics().toJson();
    if (changed.graphics == p->graphics)
        return;
    m_coordinator->submit(std::make_unique<PageCommand>(
        m_scene, m_pages, QVector<PageCommand::Change>{{p->id, p->toJson(), changed.toJson()}}, tr("Data Graphics")));
}

void MainWindow::showReports()
{
    ReportDialog dlg(m_scene, m_pages, selectedIds(ApplyTo::Both), this);
    dlg.exec();
}

void MainWindow::onObjectDoubleClicked(const QString& objectId)
{
    if (VisioNodeItem* n = m_scene->node(objectId)) {
        if (n->isContainer())
            toggleCollapse(objectId);
        else
            renameObject(objectId);
    } else if (m_scene->edge(objectId)) {
        editConnectorLabel(objectId);
    }
}

void MainWindow::renameObject(const QString& id) { startInlineEdit(id); }

void MainWindow::submitShapeData(const QString& id, const QJsonObject& newData, const QString& text, EditLock* lock)
{
    if (!m_scene->containsObject(id)) // may have been deleted while a dialog was open
        return;
    const QJsonObject before = m_scene->currentProperties(id).value(QStringLiteral("data")).toObject();
    // Unchanged, or only the not-yet-stored default properties were filled in.
    if (before == newData || newData == objectDataOf(m_scene, id))
        return;
    // Properties merge shallowly (client applyProperties and server `properties || delta`),
    // so the whole "data" object is the delta. Always send an object, never null: the
    // server's || would store a JSON null while the client would drop the key.
    const QJsonObject& after = newData;
    m_coordinator->submit(std::make_unique<PropertyCommand>(m_scene, id, QJsonObject{{QStringLiteral("data"), before}},
                                                            QJsonObject{{QStringLiteral("data"), after}}, text),
                          lock ? lock->takeIds() : QStringList());
}

void MainWindow::setShapeDataBool(const QString& id, const QString& key, bool value)
{
    VisioNodeItem* n = m_scene->node(id);
    if (!n)
        return;
    QJsonObject shapeData = shapeDataOf(n);
    shapeData.insert(key, value);
    submitShapeData(id, shapeData, tr("Set %1").arg(key));
}

void MainWindow::editShapeDataValue(const QString& id, const QString& key)
{
    if (!m_scene->node(id))
        return;
    auto lock = beginEdit({id}, tr("\"%1\"").arg(key));
    if (!lock)
        return;
    VisioNodeItem* n = m_scene->node(id);
    if (!n)
        return;
    const QJsonValue oldValue = shapeDataOf(n).value(key);
    QString prompt = tr("%1:").arg(key);
    if (const QStringList issues = objectProblems(id).value(key).messages; !issues.isEmpty())
        prompt = tr("To fix:\n%1\n\n%2").arg(issues.join(QLatin1Char('\n')), prompt);
    bool ok = false;
    QJsonValue newValue;
    if (oldValue.isDouble() && key == kDataPortCount) {
        newValue = QInputDialog::getInt(this, tr("Shape Data"), prompt, oldValue.toInt(), 0, 100000, 1, &ok);
    } else if (oldValue.isDouble()) {
        const double v = QInputDialog::getDouble(this, tr("Shape Data"), prompt, oldValue.toDouble(), -1e12, 1e12, 6,
                                                 &ok);
        newValue = v;
    } else {
        const QString v = QInputDialog::getText(this, tr("Shape Data"), prompt, QLineEdit::Normal,
                                                oldValue.toVariant().toString(), &ok);
        newValue = v;
    }
    if (!ok || newValue == oldValue)
        return;
    n = m_scene->node(id); // re-resolve after the modal dialog
    if (!n)
        return;
    QJsonObject shapeData = shapeDataOf(n);
    shapeData.insert(key, newValue);
    submitShapeData(id, shapeData, tr("Set %1").arg(key), lock.get());
}

QMap<QString, PropertyProblem> MainWindow::objectProblems(const QString& id) const
{
    if (!m_rules->loaded() || m_rules->rules().isEmpty() || !m_scene->containsObject(id))
        return {};
    return propertyProblems(validate(graphViewOf(m_scene), m_rules->rules()), id);
}

void MainWindow::editShapeDataTable(const QString& id)
{
    const bool connector = m_scene->edge(id) != nullptr;
    if (!m_scene->containsObject(id))
        return;
    auto lock = beginEdit({id}, connector ? tr("the Connector Data") : tr("the Shape Data"));
    if (!lock)
        return;
    if (!m_scene->containsObject(id))
        return;
    const QString label = m_scene->currentProperties(id).value(QStringLiteral("label")).toString();
    // Properties a team rule complains about are marked (re-checked as values change).
    const bool checking = m_rules->loaded() && !m_rules->rules().isEmpty();
    ShapeDataDialog dlg(connector ? tr("Connector Data - %1").arg(label) : tr("Shape Data - %1").arg(label), id,
                        objectDataOf(m_scene, id), connector ? defaultConnectorDataKeys() : defaultNodeDataKeys(),
                        checking ? graphViewOf(m_scene) : GraphView(),
                        checking ? m_rules->rules() : QVector<ValidationRule>(), this);
    if (dlg.exec() != QDialog::Accepted || !dlg.changed()) // an offered empty row alone isn't a change
        return;
    submitShapeData(id, dlg.data(), connector ? tr("Edit Connector Data") : tr("Edit Shape Data"), lock.get());
}

void MainWindow::toggleCollapse(const QString& id)
{
    VisioNodeItem* n = m_scene->node(id);
    if (!n || !n->isContainer())
        return;
    const bool collapsed = n->isCollapsed();
    m_coordinator->submit(std::make_unique<PropertyCommand>(
        m_scene, id, QJsonObject{{QStringLiteral("collapsed"), collapsed}},
        QJsonObject{{QStringLiteral("collapsed"), !collapsed}}, collapsed ? tr("Expand") : tr("Collapse")));
}

void MainWindow::resetRouting(const QString& edgeId)
{
    VisioEdgeItem* e = m_scene->edge(edgeId);
    if (!e)
        return;
    m_coordinator->submit(std::make_unique<PropertyCommand>(
        m_scene, edgeId, QJsonObject{{QStringLiteral("waypoints"), e->properties().value(QStringLiteral("waypoints"))}},
        QJsonObject{{QStringLiteral("waypoints"), QJsonArray()}}, tr("Reset Routing")));
}

void MainWindow::freezeRouting(const QString& edgeId)
{
    VisioEdgeItem* e = m_scene->edge(edgeId);
    if (!e)
        return;
    const QPolygonF interior = e->currentInteriorPoints();
    if (interior.isEmpty())
        return;
    m_coordinator->submit(std::make_unique<PropertyCommand>(
        m_scene, edgeId, QJsonObject{{QStringLiteral("waypoints"), e->properties().value(QStringLiteral("waypoints"))}},
        QJsonObject{{QStringLiteral("waypoints"), VisioEdgeItem::waypointsToJson(interior)}},
        tr("Freeze Routing")));
}

} // namespace visio
