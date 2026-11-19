#include "ui/RulesDialog.h"

#include "canvas/VisioNodeItem.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>

namespace visio {

namespace {
QString severityTitle(const QString& s)
{
    return s == QLatin1String("error") ? QObject::tr("Error")
           : s == QLatin1String("info") ? QObject::tr("Info")
                                        : QObject::tr("Warning");
}

QString summary(const ValidationRule& r)
{
    const RuleKindInfo* k = ruleKind(r.kind);
    QString s = k ? k->title : r.kind;
    QStringList details;
    for (const char* key : {"property", "link_property", "preset"}) {
        const QString v = r.params.value(QLatin1String(key)).toString();
        if (!v.isEmpty())
            details.append(v);
    }
    const QJsonArray kinds = r.params.value(QStringLiteral("applies_to")).toArray();
    if (!kinds.isEmpty())
        details.append(QObject::tr("%n kind(s)", nullptr, int(kinds.size())));
    if (!details.isEmpty())
        s += QStringLiteral(" (") + details.join(QStringLiteral(", ")) + QLatin1Char(')');
    return s;
}
} // namespace

// ---------------------------------------------------------------------------
// One rule
// ---------------------------------------------------------------------------

RuleEditDialog::RuleEditDialog(const ValidationRule& rule, const QStringList& shapeKeys, const QStringList& linkKeys,
                               QWidget* parent)
    : QDialog(parent)
    , m_rule(rule)
    , m_shapeKeys(shapeKeys)
    , m_linkKeys(linkKeys)
    , m_name(new QLineEdit(rule.name, this))
    , m_kind(new QComboBox(this))
    , m_description(new QLabel(this))
    , m_severity(new QComboBox(this))
    , m_enabled(new QCheckBox(tr("Enabled"), this))
    , m_paramsBox(new QWidget(this))
{
    setWindowTitle(rule.version == 0 ? tr("New Rule") : tr("Edit Rule - %1").arg(rule.name));
    m_name->setMaxLength(128);
    for (const RuleKindInfo& k : ruleKinds())
        m_kind->addItem((k.connection ? tr("Connector: ") : tr("Shape: ")) + k.title, k.kind);
    m_kind->setCurrentIndex(std::max(0, m_kind->findData(rule.kind)));
    for (const char* s : {"error", "warning", "info"})
        m_severity->addItem(severityTitle(QLatin1String(s)), QLatin1String(s));
    m_severity->setCurrentIndex(std::max(0, m_severity->findData(rule.severity)));
    m_enabled->setChecked(rule.enabled);
    m_description->setWordWrap(true);
    m_description->setStyleSheet(QStringLiteral("color: #475569;"));
    m_params = new QFormLayout(m_paramsBox);
    m_params->setContentsMargins(0, 0, 0, 0);

    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Check:"), m_kind);
    form->addRow(QString(), m_description);
    form->addRow(tr("Severity:"), m_severity);
    form->addRow(QString(), m_enabled);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &RuleEditDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_paramsBox);
    layout->addStretch(1);
    layout->addWidget(buttons);
    resize(520, 520);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &RuleEditDialog::rebuildParams);
    rebuildParams();
}

void RuleEditDialog::rebuildParams()
{
    const QString kind = m_kind->currentData().toString();
    const RuleKindInfo* info = ruleKind(kind);
    m_description->setText(info ? info->description : QString());
    while (m_params->rowCount() > 0)
        m_params->removeRow(0);
    m_fields.clear();
    if (!info)
        return;
    const bool sameKind = kind == m_rule.kind;
    for (const RuleParam& p : info->params) {
        const QJsonValue current = sameKind && m_rule.params.contains(p.key) ? m_rule.params.value(p.key) : p.fallback;
        QWidget* w = nullptr;
        if (p.type == QLatin1String("property") || p.type == QLatin1String("link_property")) {
            auto* c = new QComboBox(m_paramsBox);
            c->setEditable(true);
            c->addItems(p.type == QLatin1String("property") ? m_shapeKeys : m_linkKeys);
            c->setCurrentText(current.toString());
            w = c;
        } else if (p.type == QLatin1String("preset")) {
            auto* c = new QComboBox(m_paramsBox);
            c->addItems(patternPresets());
            c->setCurrentText(current.toString(QStringLiteral("ipv4")));
            w = c;
        } else if (p.type == QLatin1String("number")) {
            auto* s = new QSpinBox(m_paramsBox);
            s->setRange(0, 32);
            s->setValue(current.toInt(24));
            w = s;
        } else if (p.type == QLatin1String("bool")) {
            auto* b = new QCheckBox(m_paramsBox);
            b->setChecked(current.toBool());
            w = b;
        } else if (p.type == QLatin1String("shapes")) {
            auto* list = new QListWidget(m_paramsBox);
            QStringList chosen;
            for (const QJsonValue& v : current.toArray())
                chosen.append(v.toString());
            for (const QString& s : VisioNodeItem::knownShapes()) {
                auto* item = new QListWidgetItem(s, list);
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(chosen.contains(s) ? Qt::Checked : Qt::Unchecked);
            }
            list->setMaximumHeight(150);
            w = list;
        } else { // text
            auto* e = new QLineEdit(current.toString(), m_paramsBox);
            w = e;
        }
        w->setToolTip(p.help);
        m_params->addRow(p.label + QLatin1Char(':'), w);
        m_fields.insert(p.key, w);
    }
}

ValidationRule RuleEditDialog::rule() const
{
    ValidationRule r = m_rule;
    r.name = m_name->text().trimmed();
    r.kind = m_kind->currentData().toString();
    r.severity = m_severity->currentData().toString();
    r.enabled = m_enabled->isChecked();
    QJsonObject params;
    const RuleKindInfo* info = ruleKind(r.kind);
    for (const RuleParam& p : info ? info->params : QVector<RuleParam>()) {
        QWidget* w = m_fields.value(p.key);
        if (auto* c = qobject_cast<QComboBox*>(w)) {
            params.insert(p.key, c->currentText().trimmed());
        } else if (auto* s = qobject_cast<QSpinBox*>(w)) {
            params.insert(p.key, s->value());
        } else if (auto* b = qobject_cast<QCheckBox*>(w)) {
            params.insert(p.key, b->isChecked());
        } else if (auto* list = qobject_cast<QListWidget*>(w)) {
            QJsonArray kinds;
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->checkState() == Qt::Checked)
                    kinds.append(list->item(i)->text());
            params.insert(p.key, kinds);
        } else if (auto* e = qobject_cast<QLineEdit*>(w)) {
            params.insert(p.key, e->text());
        }
    }
    r.params = params;
    return r;
}

void RuleEditDialog::accept()
{
    const ValidationRule r = rule();
    if (r.name.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Please enter a name."));
        return;
    }
    for (const char* key : {"property", "link_property"})
        if (r.params.contains(QLatin1String(key)) && r.params.value(QLatin1String(key)).toString().isEmpty()) {
            QMessageBox::warning(this, windowTitle(), tr("Please choose the property to check."));
            return;
        }
    if (r.kind == QLatin1String("pattern") && r.params.value(QStringLiteral("preset")).toString() == QLatin1String("custom")) {
        const QRegularExpression re(r.params.value(QStringLiteral("pattern")).toString());
        if (r.params.value(QStringLiteral("pattern")).toString().isEmpty() || !re.isValid()) {
            QMessageBox::warning(this, windowTitle(),
                                 tr("The custom pattern is not a valid regular expression: %1").arg(re.errorString()));
            return;
        }
    }
    QDialog::accept();
}

// ---------------------------------------------------------------------------
// Rule list
// ---------------------------------------------------------------------------

RulesDialog::RulesDialog(RuleSet* rules, RuleHistory* history, const QStringList& shapeKeys,
                         const QStringList& linkKeys, QWidget* parent)
    : QDialog(parent)
    , m_rules(rules)
    , m_history(history)
    , m_shapeKeys(shapeKeys)
    , m_linkKeys(linkKeys)
    , m_list(new QTreeWidget(this))
    , m_status(new QLabel(this))
{
    setWindowTitle(tr("Validation Rules (shared by the whole team)"));
    resize(760, 460);
    m_list->setColumnCount(4);
    m_list->setHeaderLabels({tr("On"), tr("Rule"), tr("Severity"), tr("Checks")});
    m_list->setRootIsDecorated(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_list->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_list->setColumnWidth(1, 240);

    auto* newBtn = new QPushButton(tr("New..."), this);
    m_edit = new QPushButton(tr("Edit..."), this);
    m_duplicate = new QPushButton(tr("Duplicate"), this);
    m_delete = new QPushButton(tr("Delete"), this);
    m_undo = new QPushButton(tr("Undo"), this);
    m_redo = new QPushButton(tr("Redo"), this);
    auto* close = new QPushButton(tr("Close"), this);
    auto* side = new QVBoxLayout;
    for (QPushButton* b : {newBtn, m_edit, m_duplicate, m_delete})
        side->addWidget(b);
    side->addSpacing(12);
    side->addWidget(m_undo);
    side->addWidget(m_redo);
    side->addStretch(1);
    side->addWidget(close);
    auto* top = new QHBoxLayout;
    top->addWidget(m_list, 1);
    top->addLayout(side);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top, 1);
    layout->addWidget(m_status);

    connect(newBtn, &QPushButton::clicked, this, &RulesDialog::newRule);
    connect(m_edit, &QPushButton::clicked, this, &RulesDialog::editRule);
    connect(m_duplicate, &QPushButton::clicked, this, &RulesDialog::duplicateRule);
    connect(m_delete, &QPushButton::clicked, this, &RulesDialog::deleteRule);
    connect(m_undo, &QPushButton::clicked, m_history, &RuleHistory::undo);
    connect(m_redo, &QPushButton::clicked, m_history, &RuleHistory::redo);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, &RulesDialog::editRule);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &RulesDialog::updateButtons);
    connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (m_rebuilding || column != 0)
            return;
        const QString id = item->data(0, Qt::UserRole).toString();
        const ValidationRule* r = m_rules->rule(id);
        if (!r)
            return;
        ValidationRule changed = *r;
        changed.enabled = item->checkState(0) == Qt::Checked;
        if (changed.enabled == r->enabled)
            return;
        m_history->submit(new RuleCommand(id, r->toJson(), changed.toJson(),
                                          (changed.enabled ? tr("Enable rule \"%1\"") : tr("Disable rule \"%1\""))
                                              .arg(r->name)));
    });
    connect(m_rules, &RuleSet::changed, this, &RulesDialog::rebuild);
    connect(m_history, &RuleHistory::availabilityChanged, this, &RulesDialog::updateButtons);
    connect(m_history, &RuleHistory::statusMessage, m_status, [this](const QString& m, int) { m_status->setText(m); });
    rebuild();
}

void RulesDialog::rebuild()
{
    const QString keep = currentId();
    m_rebuilding = true;
    m_list->clear();
    QVector<ValidationRule> sorted = m_rules->rules();
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ValidationRule& a, const ValidationRule& b) { return a.sortOrder < b.sortOrder; });
    for (const ValidationRule& r : sorted) {
        auto* item = new QTreeWidgetItem(m_list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, r.enabled ? Qt::Checked : Qt::Unchecked);
        item->setText(1, r.name);
        item->setText(2, severityTitle(r.severity));
        item->setText(3, summary(r));
        item->setToolTip(3, ruleKind(r.kind) ? ruleKind(r.kind)->description : r.kind);
        item->setData(0, Qt::UserRole, r.id);
        if (r.id == keep)
            m_list->setCurrentItem(item);
    }
    m_rebuilding = false;
    updateButtons();
}

QString RulesDialog::currentId() const
{
    const QTreeWidgetItem* it = m_list->currentItem();
    return it ? it->data(0, Qt::UserRole).toString() : QString();
}

void RulesDialog::updateButtons()
{
    const bool has = m_rules->rule(currentId()) != nullptr;
    const bool idle = !m_history->busy();
    m_edit->setEnabled(has && idle);
    m_duplicate->setEnabled(has && idle);
    m_delete->setEnabled(has && idle);
    m_undo->setEnabled(m_history->canUndo());
    m_redo->setEnabled(m_history->canRedo());
    m_undo->setToolTip(m_history->canUndo() ? tr("Undo %1").arg(m_history->undoText()) : QString());
    m_redo->setToolTip(m_history->canRedo() ? tr("Redo %1").arg(m_history->redoText()) : QString());
}

void RulesDialog::newRule()
{
    ValidationRule r;
    r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    r.name = tr("New rule");
    r.kind = QStringLiteral("required");
    r.sortOrder = m_rules->nextSortOrder();
    RuleEditDialog dlg(r, m_shapeKeys, m_linkKeys, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const ValidationRule created = dlg.rule();
    m_history->submit(new RuleCommand(created.id, {}, created.toJson(), tr("Add rule \"%1\"").arg(created.name)));
}

void RulesDialog::editRule()
{
    const ValidationRule* r = m_rules->rule(currentId());
    if (!r)
        return;
    const QJsonObject before = r->toJson();
    RuleEditDialog dlg(*r, m_shapeKeys, m_linkKeys, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const ValidationRule edited = dlg.rule();
    m_history->submit(new RuleCommand(edited.id, before, edited.toJson(), tr("Edit rule \"%1\"").arg(edited.name)));
}

void RulesDialog::duplicateRule()
{
    const ValidationRule* r = m_rules->rule(currentId());
    if (!r)
        return;
    ValidationRule copy = *r;
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    copy.name = tr("%1 (copy)").arg(r->name).left(128);
    copy.sortOrder = m_rules->nextSortOrder();
    copy.version = 0;
    m_history->submit(new RuleCommand(copy.id, {}, copy.toJson(), tr("Duplicate rule \"%1\"").arg(r->name)));
}

void RulesDialog::deleteRule()
{
    const ValidationRule* r = m_rules->rule(currentId());
    if (!r)
        return;
    if (QMessageBox::question(this, tr("Delete Rule"),
                              tr("Delete the rule \"%1\" for the whole team?\n(Undo restores it.)").arg(r->name),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes)
        return;
    m_history->submit(new RuleCommand(r->id, r->toJson(), {}, tr("Delete rule \"%1\"").arg(r->name)));
}

} // namespace visio
