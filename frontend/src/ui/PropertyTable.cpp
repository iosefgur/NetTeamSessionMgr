#include "ui/PropertyTable.h"

#include "ui/Icons.h"

#include <QComboBox>
#include <QHash>
#include <QPixmap>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSet>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace visio {

namespace {
enum Column { kName = 0, kType = 1, kValue = 2 };
constexpr int kSeverityRole = Qt::UserRole + 1;

QIcon blankIcon()
{
    static const QIcon icon = [] {
        QPixmap pm(32, 32);
        pm.fill(Qt::transparent);
        return QIcon(pm);
    }();
    return icon;
}
enum class Kind { Text, Number, Bool };

Kind kindOf(const QJsonValue& v)
{
    if (v.isDouble())
        return Kind::Number;
    if (v.isBool())
        return Kind::Bool;
    return Kind::Text;
}

QString displayValue(const QJsonValue& v)
{
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 15);
    if (v.isBool())
        return v.toBool() ? QStringLiteral("Yes") : QStringLiteral("No");
    return v.toString();
}

QJsonValue parseValue(const QString& text, Kind kind)
{
    switch (kind) {
    case Kind::Number: {
        bool ok = false;
        const double d = text.trimmed().toDouble(&ok);
        return ok ? QJsonValue(d) : QJsonValue(0.0);
    }
    case Kind::Bool: {
        const QString t = text.trimmed().toLower();
        return QJsonValue(t == QLatin1String("yes") || t == QLatin1String("true") || t == QLatin1String("1"));
    }
    case Kind::Text:
        break;
    }
    return QJsonValue(text);
}
} // namespace

PropertyTable::PropertyTable(QWidget* parent)
    : QWidget(parent)
    , m_table(new QTableWidget(0, 3, this))
    , m_add(new QToolButton(this))
    , m_remove(new QToolButton(this))
{
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Type"), tr("Value")});
    m_table->horizontalHeader()->setSectionResizeMode(kName, QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(kType, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(kValue, QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(24);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                             QAbstractItemView::AnyKeyPressed);
    m_table->setColumnWidth(kName, 110);

    m_add->setIcon(visioIcon(QStringLiteral("item_add")));
    m_add->setToolTip(tr("Add property"));
    m_add->setAutoRaise(true);
    m_remove->setIcon(visioIcon(QStringLiteral("delete")));
    m_remove->setToolTip(tr("Remove selected properties"));
    m_remove->setAutoRaise(true);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addStretch(1);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addLayout(buttons);
    layout->addWidget(m_table, 1);

    connect(m_add, &QToolButton::clicked, this, &PropertyTable::addEmptyRow);
    connect(m_remove, &QToolButton::clicked, this, &PropertyTable::removeSelectedRows);
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_loading)
            return;
        if (item && item->column() == kName)
            applyMarkers(); // a renamed row gets the marker of its new name
        emitEdited();
    });
}

void PropertyTable::setReadOnly(bool readOnly)
{
    m_readOnly = readOnly;
    m_add->setEnabled(!readOnly);
    m_remove->setEnabled(!readOnly);
    m_table->setEditTriggers(readOnly ? QAbstractItemView::NoEditTriggers
                                      : QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                                            QAbstractItemView::AnyKeyPressed);
    for (int r = 0; r < m_table->rowCount(); ++r)
        if (QWidget* w = m_table->cellWidget(r, kType))
            w->setEnabled(!readOnly);
}

void PropertyTable::setProperties(const QJsonObject& props, const QStringList& keyOrder)
{
    m_loading = true;
    m_table->setRowCount(0);
    QStringList keys;
    for (const QString& k : keyOrder)
        if (props.contains(k) && !keys.contains(k))
            keys.append(k);
    for (auto it = props.constBegin(); it != props.constEnd(); ++it) // QJsonObject iterates A-Z
        if (!keys.contains(it.key()))
            keys.append(it.key());
    for (const QString& k : std::as_const(keys))
        if (!props.value(k).isNull())
            addRow(k, props.value(k));
    m_loading = false;
    applyMarkers();
}

void PropertyTable::setRowMarkers(const QHash<QString, RowMarker>& markers)
{
    m_markers = markers;
    applyMarkers();
}

void PropertyTable::applyMarkers()
{
    const bool wasLoading = m_loading;
    m_loading = true; // icon / tooltip changes are not user edits
    for (int r = 0; r < m_table->rowCount(); ++r) {
        QTableWidgetItem* item = m_table->item(r, kName);
        if (!item)
            continue;
        const auto it = m_markers.constFind(item->text().trimmed());
        if (it == m_markers.constEnd()) {
            // While any row is marked, unmarked names keep an empty icon slot so they line up.
            item->setIcon(m_markers.isEmpty() ? QIcon() : blankIcon());
            item->setToolTip(QString());
            item->setData(kSeverityRole, QString());
            continue;
        }
        if (item->data(kSeverityRole).toString() != it->severity)
            item->setIcon(severityIcon(it->severity));
        item->setData(kSeverityRole, it->severity);
        item->setToolTip(it->tip);
    }
    m_loading = wasLoading;
}

QString PropertyTable::rowMarkerSeverity(const QString& key) const
{
    for (int r = 0; r < m_table->rowCount(); ++r)
        if (const QTableWidgetItem* item = m_table->item(r, kName); item && item->text().trimmed() == key)
            return item->data(kSeverityRole).toString();
    return {};
}

void PropertyTable::addRow(const QString& name, const QJsonValue& value)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    m_table->setItem(row, kName, new QTableWidgetItem(name)); // table takes ownership
    m_table->item(row, kName)->setData(kSeverityRole, QString());
    m_table->setItem(row, kValue, new QTableWidgetItem(displayValue(value)));
    auto* type = new QComboBox(m_table); // cell widget, owned by the table
    type->addItems({tr("Text"), tr("Number"), tr("Yes/No")});
    type->setCurrentIndex(static_cast<int>(kindOf(value)));
    type->setEnabled(!m_readOnly);
    type->setFrame(false);
    connect(type, &QComboBox::currentIndexChanged, this, [this] { emitEdited(); });
    m_table->setCellWidget(row, kType, type);
}

void PropertyTable::addEmptyRow()
{
    // Unique default name so the row is immediately valid.
    QSet<QString> used;
    for (int r = 0; r < m_table->rowCount(); ++r)
        if (const QTableWidgetItem* it = m_table->item(r, kName))
            used.insert(it->text());
    QString name = QStringLiteral("property");
    for (int i = 2; used.contains(name); ++i)
        name = QStringLiteral("property_%1").arg(i);
    m_loading = true;
    addRow(name, QJsonValue(QString()));
    m_loading = false;
    const int row = m_table->rowCount() - 1;
    m_table->setCurrentCell(row, kName);
    m_table->editItem(m_table->item(row, kName));
    emitEdited();
}

void PropertyTable::removeSelectedRows()
{
    QList<int> rows;
    for (const QModelIndex& idx : m_table->selectionModel()->selectedRows())
        rows.append(idx.row());
    if (rows.isEmpty() && m_table->currentRow() >= 0)
        rows.append(m_table->currentRow());
    if (rows.isEmpty())
        return;
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int r : rows)
        m_table->removeRow(r);
    emitEdited();
}

QJsonObject PropertyTable::properties() const
{
    QJsonObject out;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        const QTableWidgetItem* nameItem = m_table->item(r, kName);
        const QString name = nameItem ? nameItem->text().trimmed() : QString();
        if (name.isEmpty())
            continue;
        const auto* type = qobject_cast<const QComboBox*>(m_table->cellWidget(r, kType));
        const Kind kind = type ? static_cast<Kind>(type->currentIndex()) : Kind::Text;
        const QTableWidgetItem* valueItem = m_table->item(r, kValue);
        out.insert(name, parseValue(valueItem ? valueItem->text() : QString(), kind));
    }
    return out;
}

void PropertyTable::emitEdited()
{
    if (!m_loading)
        emit edited();
}

} // namespace visio
