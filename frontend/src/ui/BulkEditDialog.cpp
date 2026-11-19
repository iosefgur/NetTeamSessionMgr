#include "ui/BulkEditDialog.h"

#include "canvas/VisioScene.h"
#include "model/NodeDefaults.h"
#include "ui/Icons.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

#include <algorithm>

namespace visio {

namespace {
int rank(const QString& severity)
{
    return severity == QLatin1String("error") ? 0 : severity == QLatin1String("warning") ? 1 : 2;
}
constexpr int kMaxMessages = 4;
} // namespace

BulkEditDialog::BulkEditDialog(VisioScene* scene, const QStringList& ids, const QVector<ValidationRule>& rules,
                               QWidget* parent)
    : QDialog(parent)
    , m_scene(scene)
    , m_ids(ids)
    , m_idSet(ids.cbegin(), ids.cend())
    , m_rules(rules)
    , m_key(new QComboBox(this))
    , m_set(new QRadioButton(tr("Set to"), this))
    , m_remove(new QRadioButton(tr("Remove the property"), this))
    , m_value(new QLineEdit(this))
    , m_type(new QComboBox(this))
    , m_problemLabel(new QLabel(this))
    , m_preview(new QLabel(this))
{
    int shapes = 0, connectors = 0;
    QMap<QString, int> keyCount; // keys present in the selection
    for (const QString& id : ids) {
        (scene->node(id) ? shapes : connectors)++;
        const QJsonObject values = scene->currentProperties(id).value(QStringLiteral("data")).toObject();
        for (auto it = values.constBegin(); it != values.constEnd(); ++it)
            ++keyCount[it.key()];
    }
    setWindowTitle(tr("Bulk Edit - %1 shape(s), %2 connector(s)").arg(shapes).arg(connectors));
    QStringList keys = shapes ? defaultNodeDataKeys() : QStringList();
    if (connectors)
        keys += defaultConnectorDataKeys();
    for (auto it = keyCount.constBegin(); it != keyCount.constEnd(); ++it)
        if (!keys.contains(it.key()))
            keys.append(it.key());

    // Validation: which properties have problems on the selected objects.
    if (!m_rules.isEmpty()) {
        m_graph = graphViewOf(scene);
        for (int i = 0; i < m_graph.nodes.size(); ++i)
            if (m_idSet.contains(m_graph.nodes[i].id))
                m_nodeIndex.insert(m_graph.nodes[i].id, i);
        for (int i = 0; i < m_graph.edges.size(); ++i)
            if (m_idSet.contains(m_graph.edges[i].id))
                m_edgeIndex.insert(m_graph.edges[i].id, i);
        m_problems = collect(validate(m_graph, m_rules));
    }
    QStringList problemKeys; // worst first, then most objects
    for (auto it = m_problems.constBegin(); it != m_problems.constEnd(); ++it)
        if (!it.key().isEmpty())
            problemKeys.append(it.key());
    std::stable_sort(problemKeys.begin(), problemKeys.end(), [this](const QString& a, const QString& b) {
        const KeyProblems& pa = m_problems[a];
        const KeyProblems& pb = m_problems[b];
        if (rank(pa.severity) != rank(pb.severity))
            return rank(pa.severity) < rank(pb.severity);
        return pa.objects.size() > pb.objects.size();
    });
    for (const QString& k : std::as_const(problemKeys))
        keys.removeAll(k);
    keys = problemKeys + keys;

    m_key->setEditable(true);
    for (const QString& k : std::as_const(keys)) {
        const auto p = m_problems.constFind(k);
        if (p == m_problems.constEnd() || k.isEmpty()) {
            m_key->addItem(k);
            continue;
        }
        m_key->addItem(severityIcon(p->severity), k);
        m_key->setItemData(m_key->count() - 1,
                           tr("%1 of %2 selected object(s) have problems with %3:\n%4")
                               .arg(p->objects.size())
                               .arg(ids.size())
                               .arg(k, p->messages.join(QLatin1Char('\n'))),
                           Qt::ToolTipRole);
    }
    m_key->setToolTip(tr("Pick a Shape/Connector Data key or type a new one"));
    m_type->addItems({tr("Text"), tr("Number"), tr("Yes/No")});
    m_set->setChecked(true);

    auto* valueRow = new QHBoxLayout;
    valueRow->addWidget(m_set);
    valueRow->addWidget(m_value, 1);
    valueRow->addWidget(m_type);
    auto* form = new QFormLayout;
    form->addRow(tr("Property:"), m_key);
    form->addRow(QString(), m_problemLabel);
    form->addRow(tr("Change:"), valueRow);
    form->addRow(QString(), m_remove);
    m_problemLabel->setObjectName(QStringLiteral("bulkProblems"));
    m_problemLabel->setWordWrap(true);
    m_problemLabel->setTextFormat(Qt::RichText);
    m_preview->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    connect(buttons, &QDialogButtonBox::accepted, this, &BulkEditDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    // Problems that aren't about one property (e.g. not connected) - Bulk Edit can't fix them.
    if (const auto general = m_problems.constFind(QString()); general != m_problems.constEnd()) {
        auto* note = new QLabel(this);
        note->setObjectName(QStringLiteral("bulkOtherProblems"));
        note->setWordWrap(true);
        note->setText(tr("Also: %1 selected object(s) have problems not tied to a property (%2).")
                          .arg(general->objects.size())
                          .arg(general->messages.join(QStringLiteral("; "))));
        layout->addWidget(note);
    }
    layout->addLayout(form);
    layout->addWidget(m_preview);
    layout->addWidget(buttons);
    resize(500, 240);

    connect(m_key, &QComboBox::currentTextChanged, this, [this] {
        updateProblemText();
        updatePreview();
    });
    connect(m_value, &QLineEdit::textChanged, this, &BulkEditDialog::updatePreview);
    connect(m_type, &QComboBox::currentIndexChanged, this, &BulkEditDialog::updatePreview);
    connect(m_set, &QRadioButton::toggled, this, [this](bool on) {
        m_value->setEnabled(on);
        m_type->setEnabled(on);
        updatePreview();
    });
    m_key->setCurrentIndex(0); // the worst problem property, if any
    updateProblemText();
    updatePreview();
    m_value->setFocus();
}

QMap<QString, BulkEditDialog::KeyProblems> BulkEditDialog::collect(const QVector<ValidationIssue>& issues) const
{
    QMap<QString, KeyProblems> out;
    auto add = [&](const QString& key, const QString& object, const ValidationIssue& i, const QString& text) {
        KeyProblems& p = out[key];
        if (p.severity.isEmpty() || rank(i.severity) < rank(p.severity))
            p.severity = i.severity;
        p.objects.insert(object);
        const QString line = QStringLiteral("%1 (%2)").arg(text, i.ruleName);
        if (p.messages.size() < kMaxMessages && !p.messages.contains(line))
            p.messages.append(line);
    };
    for (const ValidationIssue& i : issues) {
        if (i.objectId.isEmpty())
            continue;
        if (m_idSet.contains(i.objectId))
            add(i.property, i.objectId, i, i.message);
        if (i.connector && !i.relatedProperty.isEmpty())
            for (const QString& r : i.related)
                if (m_idSet.contains(r))
                    add(i.relatedProperty, r, i, tr("connection: %1").arg(i.message));
    }
    return out;
}

BulkEditDialog::Action BulkEditDialog::action() const { return m_remove->isChecked() ? Action::Remove : Action::Set; }

QString BulkEditDialog::key() const { return m_key->currentText().trimmed(); }

void BulkEditDialog::setKey(const QString& key) { m_key->setCurrentText(key); }

QJsonValue BulkEditDialog::value() const
{
    const QString t = m_value->text();
    switch (m_type->currentIndex()) {
    case 1: {
        bool ok = false;
        const double d = t.trimmed().toDouble(&ok);
        return ok ? QJsonValue(d) : QJsonValue(QJsonValue::Undefined);
    }
    case 2: {
        const QString l = t.trimmed().toLower();
        return QJsonValue(l == QLatin1String("yes") || l == QLatin1String("true") || l == QLatin1String("1"));
    }
    default: return QJsonValue(t);
    }
}

QJsonObject BulkEditDialog::applyTo(const QJsonObject& data, Action action, const QString& key,
                                    const QJsonValue& value)
{
    QJsonObject out = data;
    if (action == Action::Remove)
        out.remove(key);
    else
        out.insert(key, value);
    return out;
}

QString BulkEditDialog::problemText() const { return m_problemLabel->isVisibleTo(this) ? m_problemLabel->text() : QString(); }

QString BulkEditDialog::previewText() const { return m_preview->text(); }

void BulkEditDialog::updateProblemText()
{
    const auto p = m_problems.constFind(key());
    if (key().isEmpty() || p == m_problems.constEnd()) {
        m_problemLabel->clear();
        m_problemLabel->hide();
        return;
    }
    QStringList lines;
    for (const QString& m : p->messages)
        lines.append(m.toHtmlEscaped());
    const QString color = severityColor(p->severity).name();
    m_problemLabel->setText(tr("<span style=\"color:%1\"><b>%2 of %3 selected object(s) have problems:</b></span><br>%4")
                                .arg(color)
                                .arg(p->objects.size())
                                .arg(m_ids.size())
                                .arg(lines.join(QStringLiteral("<br>"))));
    m_problemLabel->show();
}

void BulkEditDialog::updatePreview()
{
    const QString k = key();
    if (k.isEmpty()) {
        m_preview->setText(tr("Choose a property."));
        return;
    }
    if (action() == Action::Set && value().isUndefined()) {
        m_preview->setText(tr("\"%1\" is not a number.").arg(m_value->text()));
        return;
    }
    int changes = 0;
    GraphView after;
    const bool checking = m_problems.contains(k);
    if (checking)
        after = m_graph;
    for (const QString& id : m_ids) {
        const QJsonObject values = m_scene->currentProperties(id).value(QStringLiteral("data")).toObject();
        const QJsonObject changed = applyTo(values, action(), k, value());
        if (changed == values)
            continue;
        ++changes;
        if (!checking)
            continue;
        if (const auto n = m_nodeIndex.constFind(id); n != m_nodeIndex.constEnd())
            after.nodes[*n].data = changed;
        else if (const auto e = m_edgeIndex.constFind(id); e != m_edgeIndex.constEnd())
            after.edges[*e].data = changed;
    }
    QString text = tr("%1 of %2 object(s) will change. One step: Undo reverts all of them.")
                       .arg(changes)
                       .arg(m_ids.size());
    if (checking) {
        const int before = int(m_problems.value(k).objects.size());
        const int remaining = changes ? int(collect(validate(after, m_rules)).value(k).objects.size()) : before;
        text += QLatin1Char('\n') + (remaining == 0 ? tr("Fixes the %1 problem(s) with %2.").arg(before).arg(k)
                                                    : tr("%1 of %2 object(s) will still have problems with %3.")
                                                          .arg(remaining)
                                                          .arg(before)
                                                          .arg(k));
    }
    m_preview->setText(text);
}

void BulkEditDialog::accept()
{
    if (key().isEmpty() || key().size() > 64) {
        QMessageBox::warning(this, windowTitle(), tr("Enter a property name (1-64 characters)."));
        return;
    }
    if (action() == Action::Set && value().isUndefined()) {
        QMessageBox::warning(this, windowTitle(), tr("Enter a number, or choose the Text type."));
        return;
    }
    QDialog::accept();
}

} // namespace visio
