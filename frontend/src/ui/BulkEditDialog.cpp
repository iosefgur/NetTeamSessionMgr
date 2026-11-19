#include "ui/BulkEditDialog.h"

#include "canvas/VisioScene.h"
#include "model/NodeDefaults.h"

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

namespace visio {

BulkEditDialog::BulkEditDialog(VisioScene* scene, const QStringList& ids, QWidget* parent)
    : QDialog(parent)
    , m_scene(scene)
    , m_ids(ids)
    , m_key(new QComboBox(this))
    , m_set(new QRadioButton(tr("Set to"), this))
    , m_remove(new QRadioButton(tr("Remove the property"), this))
    , m_value(new QLineEdit(this))
    , m_type(new QComboBox(this))
    , m_preview(new QLabel(this))
{
    int shapes = 0, connectors = 0;
    QMap<QString, int> keyCount; // keys present in the selection, most common first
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
    m_key->setEditable(true);
    m_key->addItems(keys);
    m_key->setToolTip(tr("Pick a Shape/Connector Data key or type a new one"));
    m_type->addItems({tr("Text"), tr("Number"), tr("Yes/No")});
    m_set->setChecked(true);

    auto* valueRow = new QHBoxLayout;
    valueRow->addWidget(m_set);
    valueRow->addWidget(m_value, 1);
    valueRow->addWidget(m_type);
    auto* form = new QFormLayout;
    form->addRow(tr("Property:"), m_key);
    form->addRow(tr("Change:"), valueRow);
    form->addRow(QString(), m_remove);
    m_preview->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    connect(buttons, &QDialogButtonBox::accepted, this, &BulkEditDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_preview);
    layout->addWidget(buttons);
    resize(460, 200);

    connect(m_key, &QComboBox::currentTextChanged, this, &BulkEditDialog::updatePreview);
    connect(m_value, &QLineEdit::textChanged, this, &BulkEditDialog::updatePreview);
    connect(m_type, &QComboBox::currentIndexChanged, this, &BulkEditDialog::updatePreview);
    connect(m_set, &QRadioButton::toggled, this, [this](bool on) {
        m_value->setEnabled(on);
        m_type->setEnabled(on);
        updatePreview();
    });
    updatePreview();
    m_value->setFocus();
}

BulkEditDialog::Action BulkEditDialog::action() const { return m_remove->isChecked() ? Action::Remove : Action::Set; }

QString BulkEditDialog::key() const { return m_key->currentText().trimmed(); }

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
    for (const QString& id : m_ids) {
        const QJsonObject values = m_scene->currentProperties(id).value(QStringLiteral("data")).toObject();
        if (applyTo(values, action(), k, value()) != values)
            ++changes;
    }
    m_preview->setText(tr("%1 of %2 object(s) will change. One step: Undo reverts all of them.")
                           .arg(changes)
                           .arg(m_ids.size()));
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
