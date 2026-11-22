#pragma once

#include <QJsonObject>
#include <QMainWindow>
#include <QUrl>

#include "core/Arrange.h"
#include "model/GraphTypes.h"

#include <memory>
#include <optional>
#include <vector>

#include <QHash>
#include <QMap>
#include <QPair>
#include <QPointF>
#include <QPointer>

class QAction;
class QLabel;
class QComboBox;
class QFontComboBox;
class QSlider;
class QUndoStack;

namespace visio {

class CanvasView;
struct PropertyProblem;
class FindPane;
class Ribbon;
class VisioNodeItem;
class StencilLibrary;
class StencilPalette;
class SyncClient;
class AuthClient;
class UndoCoordinator;
class VisioScene;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Connects (asynchronously) to <serverBase>/ws/<userId> with a session
    // token obtained by logging in (LoginDialog / AuthClient).
    void connectTo(const QUrl& serverBase, const QString& userId, const QString& token);

    VisioScene* scene() const { return m_scene; }

public slots:
    // Log in (or create an account) and connect. Returns false if cancelled.
    // The user name field is blank unless `prefillUser` is given (command line
    // --user only); `prefillServer` overrides the remembered server.
    bool showLoginDialog(const QString& message = QString(), const QString& prefillUser = QString(),
                         const QUrl& prefillServer = QUrl());
    void logOut();

    // Connect without dragging (shapes far apart / tiny at the current zoom).
    void connectToDialog(const QString& sourceId); // pick the target by name
    void connectSelectedShapes();                  // exactly two shapes selected
    void connectShapes(const QString& sourceId, const QString& targetId);

    // ---- Links: any shape can point at another shape (properties.link_target) ----
    // Follow: switch to the target's page, select it and bring it into view; recorded
    // in the view history, so Previous View (Alt+Left) returns to the linked shape.
    void followLink(const QString& shapeId);
    void changeLinkTarget(const QString& shapeId); // pick the target (Link to... / Change Link...)
    // Set ("" = remove) the link of a shape. Links are two-way pairs: the target links
    // back, and a pair either shape leaves is undone on both sides. One undo step over
    // every shape involved, locked together + version-checked.
    void setLinkTarget(const QString& shapeId, const QString& targetId);
    // shape id -> new link_target for setLinkTarget (only what actually changes).
    QHash<QString, QString> linkPairChanges(const QString& shapeId, const QString& targetId) const;
    VisioNodeItem* selectedShape() const; // exactly one shape selected (no connectors)

    // Network validation (Problems pane, team-wide rules).
    void runValidation();
    void showRulesDialog();
    void bulkEdit(const QStringList& ids); // set/remove one data value on many objects (one undo step)

    // ---- clipboard & groups (one undo step each; see model/Clipboard.h) ----
    void copySelection();      // Ctrl+C: selection -> system clipboard
    void cutSelection();       // Ctrl+X: copy + delete
    void pasteClipboard();     // Ctrl+V: at the mouse (or the window centre)
    void duplicateSelection(); // Ctrl+D: copy next to the original, no clipboard
    void selectAll();          // Ctrl+A
    // Arrow keys: move the selection by dx, dy (one undo step per press).
    void nudgeSelection(qreal dx, qreal dy);
    // A connector end dropped on another shape's port: re-created there (one undo step).
    void reattachConnector(const QString& edgeId, bool source, const QString& nodeId, const QString& port);
    // Edit a shape's / connector's text in place (double-click, F2, typing). `typed`
    // replaces the text (typing on the selection); empty = edit the current text.
    void startInlineEdit(const QString& id, const QString& typed = {});
    // Copies of `ids` moved by `delta` (Ctrl+drag), one undo step.
    void copyObjects(const QStringList& ids, const QPointF& delta);
    void groupSelection();     // Ctrl+G
    // Selects objects (on another page: shows that page first); scrollTo brings them into view.
    void selectObjects(const QStringList& ids, bool scrollTo);

    // ---- pages & layers (shared; one undo step each) ----
    void newPage();                         // after the current page, then show it
    void renamePage(const QString& pageId); // "" = current page
    void deletePage(const QString& pageId); // with everything on it (undoable)
    void movePage(const QString& pageId, int delta);
    void showLayersDialog();                // Layer Properties of the current page
    // Re-Layout (Design tab): the selected shapes (2+) or the whole current page,
    // in one undoable step; style is a core::LayoutStyle value.
    void reLayout(int style);
    void showDataGraphicsDialog(); // the current page's (shared, one undo step)
    void showReports();
    // Help (F1): the user manual with search; `topic` is a section anchor or heading start.
    void showHelp(const QString& topic = QString());
    void assignLayers();                    // put the selection on layers
    void ungroupSelection();   // Ctrl+Shift+U: removes the outermost group

    // File > Import / Export (Visio drawings & templates, CSV, SVG, EMF, DXF).
    // An import is added to the shared diagram as ONE undoable step.
    void importDiagram();
    bool importFile(const QString& path);
    void exportDiagram();
    bool exportFile(const QString& path, const QStringList& ids); // ids empty: whole diagram

private:
    void clearSessionView();

private slots:
    void onStencilDropped(const QJsonObject& item, const QPointF& scenePos);
    void onConnectionRequested(const QString& sourceId, const QString& sourcePort, const QString& targetId,
                               const QString& targetPort);
    void onMoveCommitted(const QString& id, const QPointF& from, const QPointF& to, int version);
    void onContextMenu(const QString& objectId, const QPoint& globalPos);
    void onObjectDoubleClicked(const QString& objectId);
    void deleteSelection();
    void updateActions();
    void showStatus(const QString& message, int timeoutMs);

private:
    void buildActions();
    void buildStatusBar();
    QAction* makeAction(const QString& icon, const QString& text, const QString& tip = QString());

    // Ribbon "Home" commands on the selected shapes (one locked, undoable step each).
    QList<VisioNodeItem*> arrangeTargets() const; // selected nodes minus those inside a selected container
    enum class ApplyTo { Shapes, Connectors, Both };
    // lock: an EditLock held while a dialog was open; its locks are handed to the command.
    void applyToSelection(const QJsonObject& props, const QString& text, ApplyTo to = ApplyTo::Both,
                          class EditLock* lock = nullptr);
    QStringList selectedIds(ApplyTo to) const;
    // Locks `targets` and their immediate connections for an edit dialog; nullptr
    // (and a status message) if another user holds any of them.
    std::unique_ptr<class EditLock> beginEdit(const QStringList& targets, const QString& what);
    QJsonObject firstSelectedProperties(ApplyTo to) const; // seeds the format dialogs
    void showFontDialog();
    void showConnectorDialog();
    void editConnectorLabel(const QString& edgeId);
    void syncFontControls();

    // Tools (ribbon Home > Tools): Pointer, Move (pan the page), Connector.
    enum class Tool { Pointer, Move, Connector };
    void setTool(Tool tool);

    // Find pane
    void showFind();
    void editFoundObject(const QString& id, const QString& field);
    void pickSelectionColor(const char* key, const QString& title);
    void moveByDeltas(const QList<VisioNodeItem*>& nodes, const std::vector<core::Point>& deltas,
                      const QString& text);
    void alignSelection(core::Align how);
    void distributeSelection(core::Distribute how);
    void reorderSelection(bool toFront);
    void renameObject(const QString& id);
    // Shape Data ("data" property): edit one value, or the whole table.
    void editShapeDataValue(const QString& id, const QString& key);
    // Validation problems of one object's data (key "" = not about one property);
    // empty when the team rules aren't loaded.
    QMap<QString, PropertyProblem> objectProblems(const QString& id) const;
    // Creates `records` as one undoable step and selects them when they exist.
    void createPasted(const QVector<ObjectRecord>& records, const QString& text);
    QPointF pasteTarget() const; // scene point a paste is centred on
    void setShapeDataBool(const QString& id, const QString& key, bool value);
    void editShapeDataTable(const QString& id);
    void submitShapeData(const QString& id, const QJsonObject& newData, const QString& text,
                         class EditLock* lock = nullptr);
    void toggleCollapse(const QString& id);
    void resetRouting(const QString& edgeId);
    void freezeRouting(const QString& edgeId);

    SyncClient* m_sync = nullptr;           // child of this
    VisioScene* m_scene = nullptr;          // child of this
    CanvasView* m_view = nullptr;           // central widget
    StencilLibrary* m_library = nullptr;    // child of this: personal "My Shapes"
    StencilLibrary* m_sharedLibrary = nullptr; // child of this: team-wide "Team Shapes"
    StencilPalette* m_palette = nullptr;    // inside a dock
    QUndoStack* m_undoStack = nullptr;      // child of this
    UndoCoordinator* m_coordinator = nullptr; // child of this
    QLabel* m_connLabel = nullptr;
    Ribbon* m_ribbon = nullptr;             // menu widget
    QSlider* m_zoomSlider = nullptr;        // status bar
    QLabel* m_zoomLabel = nullptr;          // status bar

    QAction* m_undoAction = nullptr;
    QAction* m_redoAction = nullptr;
    QAction* m_deleteAction = nullptr;
    QAction* m_cutAction = nullptr;
    QAction* m_copyAction = nullptr;
    QAction* m_pasteAction = nullptr;
    QAction* m_duplicateAction = nullptr;
    QAction* m_selectAllAction = nullptr;
    QAction* m_groupAction = nullptr;
    QAction* m_lineJumpsAction = nullptr;
    QAction* m_prevViewAction = nullptr; // view history (CanvasView), not the drawing's undo
    QAction* m_nextViewAction = nullptr;
    QAction* m_ungroupAction = nullptr;
    std::optional<QPointF> m_pasteHint; // scene position of a right click (paste there)
    QStringList m_selectWhenCreated;    // pasted objects: select them once they exist
    QAction* m_boldAction = nullptr;
    QAction* m_italicAction = nullptr;
    QAction* m_underlineAction = nullptr;
    QFontComboBox* m_fontFamily = nullptr; // ribbon Font group
    QComboBox* m_fontSize = nullptr;       // ribbon Font group (editable)
    QList<QAction*> m_needsConnector;        // enabled when >= 1 connector is selected
    QList<QWidget*> m_needsConnectorWidgets;
    QAction* m_pointerAction = nullptr;
    QAction* m_connectorAction = nullptr;
    QAction* m_connectShapesAction = nullptr; // enabled with exactly two shapes selected
    QAction* m_setLinkAction = nullptr;       // Link / Change Link: one shape selected
    QAction* m_goToLinkAction = nullptr;      // ... and it has a link
    QAction* m_removeLinkAction = nullptr;
    class RuleSet* m_rules = nullptr;          // child
    class PageSet* m_pages = nullptr;          // child
    class QTabBar* m_pageTabs = nullptr;
    bool m_rebuildingTabs = false;
    QString m_shownPage;                       // page whose view is on screen
    QHash<QString, QPair<qreal, QPointF>> m_pageViews; // page -> zoom, centre
    QString m_showPageWhenCreated;             // a new page: switch to it once it exists
    double m_layoutSpacing = 1.0;
    class LegendWidget* m_legend = nullptr;   // Data Graphics legend (child of the view)
    QPointer<class InlineTextEditor> m_inlineEditor;
    QPointer<class HelpWindow> m_help;
    bool m_quietPageSwitch = false; // followLink: no per-page view record
    std::unique_ptr<class EditLock> m_inlineLock; // held while the text is edited
    QString m_inlineId;              // Re-Layout gaps: 0.6 compact, 1 normal, 1.6 wide
    void rebuildPageTabs();
    void applyPageOrder(const QStringList& orderedIds, const QString& text);
    class RuleHistory* m_ruleHistory = nullptr; // child
    class ProblemsPane* m_problems = nullptr;
    class QDockWidget* m_problemsDock = nullptr;
    class QTimer* m_validateTimer = nullptr;   // child: debounced re-check
    QAction* m_moveAction = nullptr;
    FindPane* m_findPane = nullptr;       // inside a dock
    class QDockWidget* m_findDock = nullptr;
    QList<QAction*> m_needsSelection;        // enabled when >= 1 shape is selected
    QList<QAction*> m_needsTwo;              // align: >= 2 shapes
    QList<QAction*> m_needsThree;            // distribute: >= 3 shapes
    QList<QWidget*> m_needsSelectionWidgets; // drop-down buttons (Align, Weight, ...)

    QUrl m_serverBase;
    QString m_userId;
    QString m_token;              // current session (bearer); not persisted
    bool m_fitOnLoad = false;     // fit the whole diagram once the first snapshot after a login arrives
    AuthClient* m_auth = nullptr; // child of this
};

} // namespace visio
