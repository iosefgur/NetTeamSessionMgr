#pragma once
// Help > User Manual: the manual (docs/USER_MANUAL.md + docs/images, compiled into the
// application as :/manual resources, so it always matches the installed version and
// works offline) with a contents tree and full-text search.
//
//   [ Search: [______________] [<] [>]   3 of 12 matches in 4 sections   [Open in Browser] ]
//   [ Contents tree           | manual text (QTextBrowser)                                 ]
//
// Typing in the search box highlights every match and narrows the tree to the sections
// that contain one (with the match count). Enter / F3 = next, Shift+Enter / Shift+F3 =
// previous, Esc clears the search. Links between sections (#anchor) work like on GitHub.

#include <QList>
#include <QString>
#include <QTextCursor>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTextBrowser;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QUrl;

namespace visio {

class HelpWindow : public QWidget {
    Q_OBJECT
public:
    // `source` is a Markdown file; images are resolved relative to its folder.
    explicit HelpWindow(QWidget* parent = nullptr,
                        const QString& source = QStringLiteral(":/manual/USER_MANUAL.md"));

    // Jump to a section by its GitHub-style anchor ("13-databases-sessions-backups-and-restores")
    // or by the start of its heading text ("13." / "Troubleshooting"). False if not found.
    bool showTopic(const QString& anchorOrTitle);
    // Same as typing `text` into the search box (applied immediately).
    void search(const QString& text);
    void findNext();
    void findPrevious();
    void focusSearch();

    // GitHub heading anchor: lower case, punctuation removed, spaces -> '-'.
    static QString slugify(const QString& heading);

    // For tests and callers.
    bool isLoaded() const { return m_loaded; }
    int matchCount() const { return int(m_matches.size()); }
    int currentMatch() const { return m_current; }
    QStringList anchors() const;          // every h2/h3 anchor, in order
    QString currentSection() const;       // anchor of the section at the text cursor
    QTreeWidget* contentsTree() const { return m_tree; }
    QTextBrowser* browser() const { return m_browser; }
    QLineEdit* searchField() const { return m_search; }
    QString statusText() const;

private:
    struct Heading {
        int level = 2;
        int position = 0; // document position of the heading block
        QString text;
        QString anchor;
        QTreeWidgetItem* item = nullptr;
    };

    void load(const QString& source);
    void buildContents();
    void scaleImages(const QString& baseDir);
    void runSearch();
    void updateHighlights();
    void showMatch(int index);
    void scrollToPosition(int position);
    void onAnchorClicked(const QUrl& url);
    void onTreeItemClicked(QTreeWidgetItem* item);
    void updateTreeFilter();
    int sectionIndexAt(int position) const;

    QLineEdit* m_search = nullptr;
    QToolButton* m_prev = nullptr;
    QToolButton* m_next = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_openBrowser = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTextBrowser* m_browser = nullptr;
    QTimer* m_searchTimer = nullptr;

    QList<Heading> m_headings;
    QList<QTextCursor> m_matches;
    QList<int> m_matchesPerHeading;
    QString m_term;
    int m_current = -1;
    bool m_loaded = false;
    QString m_htmlFile; // docs/USER_MANUAL.html next to the installation, if any
};

} // namespace visio
