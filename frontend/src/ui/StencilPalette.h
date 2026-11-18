#pragma once
// "Shapes" pane: the user's stencil library (categories -> items) loaded from
// the server. Supports add / rename / edit / delete / copy / paste of
// categories and items, search, and drag-and-drop of items onto the canvas.
// Every change is sent to the server (CATEGORY_* / ITEM_*), persisted in
// PostgreSQL as this user's customization, and echoed back as LIBRARY.

#include <QJsonObject>
#include <QSet>
#include <QTreeWidget>
#include <QWidget>

class QAction;
class QLineEdit;
class QTabBar;

namespace visio {

inline constexpr const char* kStencilMimeType = "application/x-visio-stencil";      // JSON StencilItem
inline constexpr const char* kLibraryClipMimeType = "application/x-visio-library";  // clipboard

class LibraryCommand;
class LibraryHistory;
class StencilLibrary;
class SyncClient;
struct StencilItem;

// Tree that exports dragged items as kStencilMimeType JSON.
class StencilTree : public QTreeWidget {
    Q_OBJECT
public:
    explicit StencilTree(QWidget* parent = nullptr);

protected:
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
};

class StencilPalette : public QWidget {
    Q_OBJECT
public:
    enum Role { IdRole = Qt::UserRole, KindRole, ItemJsonRole };
    enum Kind { CategoryKind = 1, ItemKind = 2 };

    // personal: this user's library ("My Shapes"); shared: the team-wide catalog
    // ("Team Shapes"), stored in the same database and visible to every user.
    StencilPalette(StencilLibrary* personal, StencilLibrary* shared, SyncClient* sync, QWidget* parent = nullptr);

    QString currentScope() const; // "personal" | "shared"
    void setCurrentScope(const QString& scope);

    QTreeWidget* tree() const { return m_tree; }
    // Separate undo history for library edits (not the drawing's stack).
    LibraryHistory* history() const { return m_history; }

public slots:
    void newCategory();
    void newItem();
    void editSelected();
    void deleteSelected();
    void copySelected();
    void paste();
    void copyToOtherScope(); // My Shapes -> Team Shapes (publish) or back
    // Visio stencils (.vssx/.vssm) <-> library categories (shown scope).
    void importStencil();  // new category from a stencil (one undoable step)
    void importStencilFile(const QString& path);
    void exportStencil();  // the selected category as a stencil
    void updateActions(); // enabled state depends on connection, selection and clipboard
    void undoLibrary();   // asks first, then undoes the last library change
    void redoLibrary();

private:
    void rebuild();
    void applyFilter();
    QString selectedCategoryId() const; // category itself or the item's category
    LibraryCommand* newCommand(int kind, const QString& id, const QJsonObject& before, const QJsonObject& after,
                               const QString& text) const; // in the current scope
    static QString scopeTitle(const QString& scope);
    // Yes/No confirmation before a library change is sent to the server.
    bool confirm(const QString& title, const QString& question);
    void showContextMenu(const QPoint& pos);

    StencilLibrary* m_personal = nullptr; // not owned
    StencilLibrary* m_shared = nullptr;   // not owned
    StencilLibrary* m_library = nullptr;  // the one shown (m_personal or m_shared)
    QTabBar* m_scopeTabs = nullptr;
    SyncClient* m_sync = nullptr;        // not owned
    LibraryHistory* m_history = nullptr; // child
    StencilTree* m_tree = nullptr;
    QLineEdit* m_search = nullptr;
    QAction* m_newCategory = nullptr;
    QAction* m_newItem = nullptr;
    QAction* m_edit = nullptr;
    QAction* m_delete = nullptr;
    QAction* m_copy = nullptr;
    QAction* m_paste = nullptr;
    QAction* m_copyToOther = nullptr;
    QAction* m_undo = nullptr;
    QAction* m_redo = nullptr;
    QSet<QString> m_collapsed; // category ids the user collapsed (kept across reloads)
};

} // namespace visio
