#include "ui/ProblemsPane.h"

#include "ui/Icons.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace visio {

namespace {
enum Role { IdsRole = Qt::UserRole, ObjectRole };
constexpr int kRowsPerRule = 2000;

int rank(const QString& severity)
{
    return severity == QLatin1String("error") ? 0 : severity == QLatin1String("warning") ? 1 : 2;
}

QColor severityColor(const QString& severity)
{
    return severity == QLatin1String("error")     ? QColor(0xDC, 0x26, 0x26)
           : severity == QLatin1String("warning") ? QColor(0xF5, 0x9E, 0x0B)
                                                  : QColor(0x25, 0x63, 0xEB);
}

QIcon severityIcon(const QString& severity)
{
    static QHash<QString, QIcon> cache;
    if (cache.contains(severity))
        return cache.value(severity);
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(severityColor(severity));
    p.drawEllipse(QRectF(4, 4, 24, 24));
    p.setPen(QPen(Qt::white, 3.5, Qt::SolidLine, Qt::RoundCap));
    if (severity == QLatin1String("info")) {
        p.drawLine(QPointF(16, 14), QPointF(16, 23));
        p.drawPoint(QPointF(16, 9.5));
    } else {
        p.drawLine(QPointF(16, 9), QPointF(16, 18));
        p.drawPoint(QPointF(16, 23));
    }
    p.end();
    return cache[severity] = QIcon(pm);
}
} // namespace

ProblemsPane::ProblemsPane(QWidget* parent)
    : QWidget(parent)
    , m_tree(new QTreeWidget(this))
    , m_errors(new QCheckBox(this))
    , m_warnings(new QCheckBox(this))
    , m_infos(new QCheckBox(this))
    , m_summary(new QLabel(this))
    , m_bulk(new QPushButton(tr("Bulk Edit..."), this))
{
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Problem / object"), tr("Details")});
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_tree->setColumnWidth(0, 260);
    m_tree->setToolTip(tr("Select rows (Ctrl/Shift for several) to select the objects; a rule row selects all of "
                          "them. Double-click to show one."));
    for (QCheckBox* c : {m_errors, m_warnings, m_infos})
        c->setChecked(true);

    auto* rules = new QPushButton(tr("Rules..."), this);
    rules->setToolTip(tr("Edit the team's validation rules"));
    auto* recheck = new QPushButton(tr("Re-check"), this);
    m_bulk->setToolTip(tr("Set or clear a Shape/Connector Data value on all selected objects (one undoable step)"));
    auto* filters = new QHBoxLayout;
    filters->addWidget(m_errors);
    filters->addWidget(m_warnings);
    filters->addWidget(m_infos);
    filters->addStretch(1);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_summary, 1);
    buttons->addWidget(m_bulk);
    buttons->addWidget(recheck);
    buttons->addWidget(rules);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addLayout(filters);
    layout->addWidget(m_tree, 1);
    layout->addLayout(buttons);

    for (QCheckBox* c : {m_errors, m_warnings, m_infos})
        connect(c, &QCheckBox::toggled, this, &ProblemsPane::rebuild);
    connect(rules, &QPushButton::clicked, this, &ProblemsPane::rulesRequested);
    connect(recheck, &QPushButton::clicked, this, &ProblemsPane::recheckRequested);
    connect(m_bulk, &QPushButton::clicked, this, &ProblemsPane::bulkEditRequested);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        const QStringList ids = selectedObjectIds();
        if (!ids.isEmpty())
            emit selectRequested(ids, ids.size() == 1);
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it) {
        const QString id = it->data(0, ObjectRole).toString();
        if (!id.isEmpty())
            emit zoomRequested(id);
    });
    rebuild();
}

bool ProblemsPane::shown(const QString& severity) const
{
    return rank(severity) == 0 ? m_errors->isChecked() : rank(severity) == 1 ? m_warnings->isChecked()
                                                                             : m_infos->isChecked();
}

void ProblemsPane::setIssues(const QVector<ValidationIssue>& issues, const QHash<QString, QString>& names)
{
    m_issues = issues;
    m_names = names;
    rebuild();
}

void ProblemsPane::rebuild()
{
    // Keep the user's place: remember selected rule rows / objects.
    QSet<QString> selRules, selObjects;
    for (QTreeWidgetItem* it : m_tree->selectedItems()) {
        if (it->parent())
            selObjects.insert(it->data(0, ObjectRole).toString());
        else
            selRules.insert(it->data(0, Qt::UserRole + 2).toString());
    }
    int errors = 0, warnings = 0, infos = 0;
    struct Group {
        QString ruleId, name, severity;
        QVector<const ValidationIssue*> issues;
    };
    QVector<Group> groups;
    QHash<QString, int> groupOf;
    for (const ValidationIssue& i : std::as_const(m_issues)) {
        (rank(i.severity) == 0 ? errors : rank(i.severity) == 1 ? warnings : infos)++;
        if (!shown(i.severity))
            continue;
        if (!groupOf.contains(i.ruleId)) {
            groupOf.insert(i.ruleId, int(groups.size()));
            groups.append({i.ruleId, i.ruleName, i.severity, {}});
        }
        groups[groupOf.value(i.ruleId)].issues.append(&i);
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return rank(a.severity) != rank(b.severity) ? rank(a.severity) < rank(b.severity) : a.name < b.name;
    });
    m_errors->setText(tr("Errors (%1)").arg(errors));
    m_warnings->setText(tr("Warnings (%1)").arg(warnings));
    m_infos->setText(tr("Info (%1)").arg(infos));

    const QSignalBlocker block(m_tree);
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    for (const Group& g : std::as_const(groups)) {
        auto* top = new QTreeWidgetItem(m_tree);
        top->setIcon(0, severityIcon(g.severity));
        top->setText(0, QStringLiteral("%1 (%2)").arg(g.name).arg(g.issues.size()));
        top->setText(1, tr("select this row to select all %n object(s)", nullptr, int(g.issues.size())));
        QStringList ids;
        for (const ValidationIssue* i : g.issues)
            if (!i->objectId.isEmpty())
                ids.append(i->objectId);
        top->setData(0, IdsRole, ids);
        top->setData(0, Qt::UserRole + 2, g.ruleId);
        QFont bold = top->font(0);
        bold.setBold(true);
        top->setFont(0, bold);
        int rows = 0;
        for (const ValidationIssue* i : g.issues) {
            if (rows++ >= kRowsPerRule) {
                auto* more = new QTreeWidgetItem(top);
                more->setText(0, tr("... %1 more").arg(g.issues.size() - kRowsPerRule));
                more->setData(0, IdsRole, QStringList());
                break;
            }
            auto* row = new QTreeWidgetItem(top);
            const QString name = i->objectId.isEmpty() ? tr("(rule)") : m_names.value(i->objectId, i->objectId);
            row->setText(0, name);
            row->setIcon(0, visioIcon(i->connector ? QStringLiteral("connector") : QStringLiteral("item_add")));
            row->setText(1, i->message);
            row->setToolTip(1, i->message);
            row->setData(0, ObjectRole, i->objectId);
            row->setData(0, IdsRole, i->objectId.isEmpty() ? QStringList() : QStringList{i->objectId});
            if (selObjects.contains(i->objectId))
                row->setSelected(true);
        }
        top->setExpanded(g.issues.size() <= 50);
        if (selRules.contains(g.ruleId))
            top->setSelected(true);
    }
    m_tree->setUpdatesEnabled(true);
    m_summary->setText(m_issues.isEmpty() ? tr("No problems found")
                                          : tr("%n problem(s)", nullptr, int(m_issues.size())));
}

QStringList ProblemsPane::selectedObjectIds() const
{
    QStringList ids;
    QSet<QString> seen;
    for (QTreeWidgetItem* it : m_tree->selectedItems())
        for (const QString& id : it->data(0, IdsRole).toStringList())
            if (!seen.contains(id)) {
                seen.insert(id);
                ids.append(id);
            }
    return ids;
}

} // namespace visio
