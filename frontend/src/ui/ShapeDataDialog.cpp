#include "ui/ShapeDataDialog.h"

#include "ui/PropertyTable.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>

namespace visio {

ShapeDataDialog::ShapeDataDialog(const QString& title, const QString& objectId, const QJsonObject& data,
                                 const QStringList& keyOrder, const GraphView& graph,
                                 const QVector<ValidationRule>& rules, QWidget* parent)
    : QDialog(parent)
    , m_id(objectId)
    , m_rules(rules)
    , m_shown(data)
{
    setWindowTitle(title);
    if (!rules.isEmpty()) {
        m_graph = graph;
        for (int i = 0; i < m_graph.nodes.size() && m_nodeIndex < 0; ++i)
            if (m_graph.nodes[i].id == objectId)
                m_nodeIndex = i;
        for (int i = 0; i < m_graph.edges.size() && m_edgeIndex < 0 && m_nodeIndex < 0; ++i)
            if (m_graph.edges[i].id == objectId)
                m_edgeIndex = i;
        // Offer a row for a flagged property the object doesn't have yet (e.g. ip_address).
        const QMap<QString, PropertyProblem> problems = problemsWith(data);
        for (auto it = problems.constBegin(); it != problems.constEnd(); ++it)
            if (!it.key().isEmpty() && !m_shown.contains(it.key()))
                m_shown.insert(it.key(), QString());
    }

    auto* layout = new QVBoxLayout(this);
    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("problemSummary"));
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::RichText);
    m_summary->hide();
    layout->addWidget(m_summary);
    m_table = new PropertyTable(this);
    m_table->setProperties(m_shown, keyOrder);
    layout->addWidget(m_table, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(480, 340);

    if (m_nodeIndex >= 0 || m_edgeIndex >= 0) {
        refresh();
        connect(m_table, &PropertyTable::edited, this, &ShapeDataDialog::refresh);
    }
}

QJsonObject ShapeDataDialog::data() const { return m_table->properties(); }

QString ShapeDataDialog::summaryText() const { return m_summary->isVisibleTo(this) ? m_summary->text() : QString(); }

QMap<QString, PropertyProblem> ShapeDataDialog::problemsWith(const QJsonObject& values)
{
    if (m_nodeIndex >= 0)
        m_graph.nodes[m_nodeIndex].data = values;
    else if (m_edgeIndex >= 0)
        m_graph.edges[m_edgeIndex].data = values;
    else
        return {};
    return propertyProblems(validate(m_graph, m_rules), m_id);
}

void ShapeDataDialog::refresh()
{
    const QMap<QString, PropertyProblem> problems = problemsWith(m_table->properties());
    QHash<QString, PropertyTable::RowMarker> markers;
    QStringList general;
    for (auto it = problems.constBegin(); it != problems.constEnd(); ++it) {
        if (it.key().isEmpty()) {
            for (const QString& m : it->messages)
                general.append(m.toHtmlEscaped());
            continue;
        }
        markers.insert(it.key(), {it->severity, it->messages.join(QLatin1Char('\n'))});
    }
    m_table->setRowMarkers(markers);
    QStringList lines;
    if (!markers.isEmpty())
        lines.append(markers.size() == 1
                         ? tr("1 property to fix: hover the marked name for details.")
                         : tr("%1 properties to fix: hover the marked names for details.").arg(markers.size()));
    lines += general;
    m_summary->setText(lines.join(QStringLiteral("<br>")));
    m_summary->setVisible(!lines.isEmpty());
}

} // namespace visio
