#pragma once
// Visio-style ribbon:
//   [ title strip: Quick Access Toolbar (Undo / Redo arrows) | document title | user ]
//   [ tab row:     File | Home | View ...                                            ]
//   [ tab page:    group | group | group   (each group captioned at the bottom)       ]
// Buttons are plain QActions owned by the caller, so shortcuts, enabled and
// checked state stay in one place (MainWindow::updateActions).

#include <QIcon>
#include <QList>
#include <QWidget>

class QAction;
class QHBoxLayout;
class QLabel;
class QMenu;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QVBoxLayout;

namespace visio {

class RibbonGroup : public QWidget {
    Q_OBJECT
public:
    RibbonGroup(const QString& title, QWidget* parent = nullptr);

    // 32px icon above its text, full ribbon height.
    QToolButton* addLargeAction(QAction* action);
    // Large button that only opens a drop-down menu (e.g. Align, Line Weight).
    QToolButton* addLargeMenu(const QIcon& icon, const QString& text, QMenu* menu);
    // Up to three 16px icon+text buttons stacked in a column.
    void addSmallActions(const QList<QAction*>& actions);
    // Small icon-only buttons in one row (e.g. Bold, colours).
    void addIconRow(const QList<QAction*>& actions);
    // A column of rows of arbitrary widgets (e.g. font combo + size / B I U).
    void addRows(const QList<QList<QWidget*>>& rows);
    // 20px icon-only button for use inside addRows().
    static QToolButton* iconButton(QAction* action, QWidget* parent);

private:
    QHBoxLayout* m_content = nullptr;
};

class Ribbon : public QWidget {
    Q_OBJECT
public:
    explicit Ribbon(QWidget* parent = nullptr);

    QMenu* fileMenu() const { return m_fileMenu; }
    void addQuickAccessAction(QAction* action); // white glyph on the title strip
    void setDocumentTitle(const QString& title);
    void setUserText(const QString& text);

    int addTab(const QString& title);
    // Icon button at the right end of the tab row (e.g. Help), like Office's "?".
    QToolButton* addTabRowAction(QAction* action);
    RibbonGroup* addGroup(int tab, const QString& title);

    // Recolours an icon's opaque pixels (used for the white QAT arrows).
    static QIcon tinted(const QIcon& icon, const QColor& color);

private:
    QHBoxLayout* m_quickAccess = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_user = nullptr;
    QToolButton* m_fileButton = nullptr;
    QMenu* m_fileMenu = nullptr;
    QTabBar* m_tabs = nullptr;
    QHBoxLayout* m_tabRowLayout = nullptr;
    QStackedWidget* m_pages = nullptr;
};

} // namespace visio
