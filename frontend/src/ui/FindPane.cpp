#include "ui/FindPane.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/ObjectSearch.h"
#include "ui/Icons.h"

#include <QCheckBox>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace visio {

namespace {

enum Role { IdRole = Qt::UserRole, FieldRole };

QString edgeName(const VisioScene* scene, const VisioEdgeItem* e)
{
    const QString label = e->properties().value(QStringLiteral("label")).toString();
    if (!label.isEmpty())
        return label;
    auto nodeLabel = [scene](const QString& id) {
        const VisioNodeItem* n = scene->node(id);
        return n ? n->label() : QStringLiteral("?");
    };
    return QStringLiteral("%1 → %2").arg(nodeLabel(e->endpoints().sourceNodeId),
                                               nodeLabel(e->endpoints().targetNodeId));
}

} // namespace

FindPane::FindPane(VisioScene* scene, QWidget* parent)
    : QWidget(parent)
    , m_scene(scene)
    , m_debounce(new QTimer(this))
{
    m_query = new QLineEdit(this);
    m_query->setPlaceholderText(tr("Find name or property..."));
    m_query->setClearButtonEnabled(true);
    m_query->addAction(visioIcon(QStringLiteral("find")), QLineEdit::LeadingPosition);

    m_shapes = new QCheckBox(tr("Shapes"), this);
    m_connectors = new QCheckBox(tr("Connectors"), this);
    m_names = new QCheckBox(tr("Names"), this);
    m_properties = new QCheckBox(tr("Properties"), this);
    m_matchCase = new QCheckBox(tr("Match case"), this);
    for (QCheckBox* c : {m_shapes, m_connectors, m_names, m_properties})
        c->setChecked(true);
    auto* options = new QGridLayout;
    options->setContentsMargins(0, 0, 0, 0);
    options->addWidget(m_shapes, 0, 0);
    options->addWidget(m_connectors, 0, 1);
    options->addWidget(m_names, 1, 0);
    options->addWidget(m_properties, 1, 1);
    options->addWidget(m_matchCase, 2, 0);

    m_results = new QTreeWidget(this);
    m_results->setColumnCount(2);
    m_results->setHeaderLabels({tr("Object"), tr("Match")});
    m_results->setRootIsDecorated(true);
    m_results->setUniformRowHeights(true);
    m_results->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_results->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_results->setToolTip(tr("Click to select and show; double-click to edit"));

    m_summary = new QLabel(this);
    auto* selectAll = new QPushButton(tr("Select All"), this);
    selectAll->setToolTip(tr("Select every match, e.g. to format them together"));
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_summary, 1);
    bottom->addWidget(selectAll);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->addWidget(m_query);
    root->addLayout(options);
    root->addWidget(m_results, 1);
    root->addLayout(bottom);

    m_debounce->setSingleShot(true);
    m_debounce->setInterval(200);
    connect(m_debounce, &QTimer::timeout, this, [this] { run(true); });
    connect(m_query, &QLineEdit::textChanged, m_debounce, qOverload<>(&QTimer::start));
    connect(m_query, &QLineEdit::returnPressed, this, [this] {
        m_debounce->stop();
        run(true);
        if (m_results->topLevelItemCount() > 0) {
            m_results->setFocus();
            m_results->setCurrentItem(m_results->topLevelItem(0));
        }
    });
    for (QCheckBox* c : {m_shapes, m_connectors, m_names, m_properties, m_matchCase})
        connect(c, &QCheckBox::toggled, this, [this] { run(true); });
    connect(m_results, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* cur) { onCurrentChanged(cur); });
    connect(m_results, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* it) { onActivated(it); });
    connect(selectAll, &QPushButton::clicked, this, [this] { emit selectRequested(m_hitIds, true); });
}

void FindPane::focusSearch()
{
    m_query->setFocus();
    m_query->selectAll();
}

void FindPane::refresh() { run(false); }

void FindPane::run(bool selectHits)
{
    const QString current = m_results->currentItem() ? m_results->currentItem()->data(0, IdRole).toString() : QString();
    SearchOptions opt;
    opt.names = m_names->isChecked();
    opt.properties = m_properties->isChecked();
    opt.caseSensitivity = m_matchCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const QString q = m_query->text();

    struct Hit {
        QString id;
        QString name;
        bool connector;
        QList<SearchMatch> matches;
    };
    QList<Hit> hits;
    if (m_shapes->isChecked())
        for (VisioNodeItem* n : m_scene->allNodes()) {
            const auto m = searchObject(n->label(), n->properties(), q, opt);
            if (!m.isEmpty())
                hits.append({n->id(), n->label(), false, m});
        }
    if (m_connectors->isChecked())
        for (VisioEdgeItem* e : m_scene->allEdges()) {
            const QString name = edgeName(m_scene, e);
            // Only a real label counts as the connector's name for matching.
            const auto m = searchObject(e->properties().value(QStringLiteral("label")).toString(), e->properties(), q, opt);
            if (!m.isEmpty())
                hits.append({e->id(), name, true, m});
        }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        return a.connector != b.connector ? !a.connector : a.name.localeAwareCompare(b.name) < 0;
    });

    QStringList ids;
    for (const Hit& h : std::as_const(hits))
        ids.append(h.id);
    // The list shows the first kListLimit hits (a one-letter query can match every
    // object); highlighting and Select All still cover all of them.
    constexpr int kListLimit = 1000;
    QTreeWidgetItem* restore = nullptr;
    {
        const QSignalBlocker block(m_results);
        m_results->setUpdatesEnabled(false);
        m_results->clear();
        int listed = 0;
        for (const Hit& h : std::as_const(hits)) {
            if (listed++ >= kListLimit)
                break;
            auto* top = new QTreeWidgetItem(m_results);
            top->setText(0, h.name);
            top->setIcon(0, visioIcon(h.connector ? QStringLiteral("connector") : QStringLiteral("item_add")));
            top->setText(1, h.matches.size() == 1 ? h.matches.first().field
                                                  : tr("%n match(es)", nullptr, int(h.matches.size())));
            top->setData(0, IdRole, h.id);
            top->setData(0, FieldRole, h.matches.first().field);
            top->setToolTip(0, h.connector ? tr("Connector") : tr("Shape"));
            for (const SearchMatch& m : h.matches) {
                auto* child = new QTreeWidgetItem(top);
                child->setText(0, m.isName() ? tr("Name") : m.field);
                child->setText(1, m.value);
                child->setToolTip(1, m.value);
                child->setData(0, IdRole, h.id);
                child->setData(0, FieldRole, m.field);
            }
            top->setExpanded(h.matches.size() > 1 && hits.size() <= 20);
            if (h.id == current)
                restore = top;
        }
        if (restore)
            m_results->setCurrentItem(restore);
        m_results->setUpdatesEnabled(true);
    }

    if (q.trimmed().isEmpty())
        m_summary->clear();
    else if (ids.size() > kListLimit)
        m_summary->setText(tr("%1 objects found (first %2 listed)").arg(ids.size()).arg(kListLimit));
    else
        m_summary->setText(tr("%n object(s) found", nullptr, int(ids.size())));
    if (ids != m_hitIds) {
        m_hitIds = ids;
        emit hitsChanged(ids);
    }
    if (selectHits && !ids.isEmpty())
        emit selectRequested(ids, true);
}

void FindPane::onCurrentChanged(QTreeWidgetItem* item)
{
    if (item)
        emit selectRequested({item->data(0, IdRole).toString()}, true);
}

void FindPane::onActivated(QTreeWidgetItem* item)
{
    if (item)
        emit editRequested(item->data(0, IdRole).toString(), item->data(0, FieldRole).toString());
}

} // namespace visio
