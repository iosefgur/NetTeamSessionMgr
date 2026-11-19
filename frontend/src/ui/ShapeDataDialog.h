#pragma once
// Shape Data / Connector Data editor: the object's data as an editable table.
// With validation rules, every property a rule complains about gets a severity
// icon (tooltip = the messages) and a summary line above the table; the whole
// diagram is re-checked after each edit, so markers go away as values are fixed.

#include "model/Validator.h"

#include <QDialog>
#include <QJsonObject>

class QLabel;

namespace visio {

class PropertyTable;

class ShapeDataDialog : public QDialog {
    Q_OBJECT
public:
    // graph: the diagram (graphViewOf) with objectId in it; rules: the team's rules
    // (empty = no checking). keyOrder: default keys listed first.
    ShapeDataDialog(const QString& title, const QString& objectId, const QJsonObject& data,
                    const QStringList& keyOrder, const GraphView& graph, const QVector<ValidationRule>& rules,
                    QWidget* parent = nullptr);

    QJsonObject data() const;                    // the edited values
    bool changed() const { return data() != m_shown; }
    PropertyTable* table() const { return m_table; }
    QString summaryText() const;                 // problems summary above the table ("" = none)

private:
    QMap<QString, PropertyProblem> problemsWith(const QJsonObject& values);
    void refresh();

    QString m_id;
    GraphView m_graph;
    QVector<ValidationRule> m_rules;
    int m_nodeIndex = -1;
    int m_edgeIndex = -1;
    QJsonObject m_shown; // what the table started with (incl. offered empty rows)
    QLabel* m_summary = nullptr;
    PropertyTable* m_table = nullptr;
};

} // namespace visio
