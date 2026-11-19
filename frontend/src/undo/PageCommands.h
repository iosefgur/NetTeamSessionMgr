#pragma once
// Undoable page operations (protocol v1.8), on the drawing's undo stack:
//   PageCommand       - page records: add, rename, reorder, layer changes (one or
//                       more pages in one step; {} = page absent)
//   DeletePageCommand - a page with everything on it: locked DELETE of its objects,
//                       then PAGE_DELETE; undo re-creates the page, then the objects
// Rule 3: undo / redo are refused when another user changed the page (or its
// objects) after this command last applied it.

#include "undo/GraphCommands.h"

#include <QPointer>

namespace visio {

class PageSet;

class PageCommand : public GraphCommand {
public:
    struct Change {
        QString pageId;
        QJsonObject before; // Page::toJson(), {} = did not exist
        QJsonObject after;  // {} = deleted (only for empty pages)
    };
    PageCommand(VisioScene* scene, PageSet* pages, QVector<Change> changes, const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override {} // the server's PAGES event updates the page list
    void redo() override {}

private:
    QPointer<PageSet> m_pages;
    QVector<Change> m_changes;
    quint64 m_seq = 0; // PageSet::seq() after our last application (rule 3)
};

class DeletePageCommand : public GraphCommand {
public:
    DeletePageCommand(VisioScene* scene, PageSet* pages, const QString& pageId, const QString& text);
    NetPlan plan(NetDirection direction) const override;
    void recordVersions(NetDirection direction, const QHash<QString, int>& versions) override;
    void undo() override;
    void redo() override;
    bool isValid() const { return !m_page.isEmpty(); }
    int objectCount() const { return int(m_snapshot.size()); }

private:
    QStringList snapshotIds() const;
    QPointer<PageSet> m_pages;
    QString m_pageId;
    QJsonObject m_page;               // Page::toJson() at deletion time
    QStringList m_rootIds;            // top-level objects of the page
    QVector<ObjectRecord> m_snapshot; // the page's objects (closure)
    quint64 m_seq = 0;                // PageSet::seq() after our last application (rule 3)
};

} // namespace visio
