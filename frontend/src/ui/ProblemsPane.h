#pragma once
// Problems pane: the result of network validation, grouped by rule.
//   - rows can be multi-selected; selecting a rule row selects every object with
//     that problem (also beyond the listed ones)
//   - double-click: show and select one object
//   - severity filters, "Bulk Edit..." (shape/connector data of the selection)
//     and "Rules..." (the team's rule editor)

#include "model/Validator.h"

#include <QStringList>
#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace visio {

class ProblemsPane : public QWidget {
    Q_OBJECT
public:
    explicit ProblemsPane(QWidget* parent = nullptr);

    // names: object id -> display name (shape label / "A -> B" for connectors)
    void setIssues(const QVector<ValidationIssue>& issues, const QHash<QString, QString>& names);
    const QVector<ValidationIssue>& issues() const { return m_issues; }
    QStringList selectedObjectIds() const; // of the selected rows (rule rows = all their objects)

signals:
    void selectRequested(const QStringList& ids, bool scrollTo);
    void zoomRequested(const QString& id);
    void bulkEditRequested();
    void rulesRequested();
    void recheckRequested();

private:
    void rebuild();
    bool shown(const QString& severity) const;

    QVector<ValidationIssue> m_issues;
    QHash<QString, QString> m_names;
    QTreeWidget* m_tree = nullptr;
    QCheckBox* m_errors = nullptr;
    QCheckBox* m_warnings = nullptr;
    QCheckBox* m_infos = nullptr;
    QLabel* m_summary = nullptr;
    QPushButton* m_bulk = nullptr;
};

} // namespace visio
