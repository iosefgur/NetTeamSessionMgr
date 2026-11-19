#include "ui/LayersDialog.h"

#include <QColorDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

namespace visio {

namespace {
enum Col { kName, kVisible, kPrint, kLock, kColor, kActive, kCount, kColumns };
constexpr int kIdRole = Qt::UserRole;

QTableWidgetItem* checkItem(bool on)
{
    auto* it = new QTableWidgetItem;
    it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    return it;
}
} // namespace

LayersDialog::LayersDialog(const Page& page, const QString& activeLayer, const QHash<QString, int>& counts,
                           QWidget* parent)
    : QDialog(parent)
    , m_table(new QTableWidget(0, kColumns, this))
{
    setWindowTitle(tr("Layers - %1").arg(page.name));
    m_table->setHorizontalHeaderLabels(
        {tr("Name"), tr("Visible"), tr("Print"), tr("Lock"), tr("Color"), tr("Active"), tr("Objects")});
    m_table->horizontalHeader()->setSectionResizeMode(kName, QHeaderView::Stretch);
    for (int c = kVisible; c < kColumns; ++c)
        m_table->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    for (const Layer& l : page.layers)
        addRow(l, counts.value(l.id));
    for (int r = 0; r < m_table->rowCount(); ++r)
        if (m_table->item(r, kName)->data(kIdRole).toString() == activeLayer)
            if (auto* radio = qobject_cast<QRadioButton*>(m_table->cellWidget(r, kActive)))
                radio->setChecked(true);

    auto* add = new QPushButton(tr("New..."), this);
    m_rename = new QPushButton(tr("Rename..."), this);
    m_remove = new QPushButton(tr("Remove"), this);
    m_remove->setToolTip(tr("Remove the layer; its objects stay on the page (on no layer)"));
    connect(add, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("New Layer"), tr("Layer name:"), QLineEdit::Normal,
                                                   tr("Layer %1").arg(m_table->rowCount() + 1), &ok).trimmed();
        if (ok && !name.isEmpty())
            addLayer(name.left(64));
    });
    connect(m_rename, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row >= 0)
            m_table->editItem(m_table->item(row, kName));
    });
    connect(m_remove, &QPushButton::clicked, this, [this] { removeRow(m_table->currentRow()); });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &LayersDialog::updateButtons);

    auto* side = new QVBoxLayout;
    side->addWidget(add);
    side->addWidget(m_rename);
    side->addWidget(m_remove);
    side->addStretch(1);
    auto* body = new QHBoxLayout;
    body->addWidget(m_table, 1);
    body->addLayout(side);
    auto* hint = new QLabel(tr("A shape on several layers is hidden only when all of them are hidden, and "
                               "locked when any of them is locked. New shapes go to the active layer."),
                            this);
    hint->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(hint);
    layout->addWidget(buttons);
    resize(620, 340);
    updateButtons();
}

void LayersDialog::addRow(const Layer& layer, int count)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    auto* name = new QTableWidgetItem(layer.name);
    name->setData(kIdRole, layer.id);
    m_table->setItem(row, kName, name);
    m_table->setItem(row, kVisible, checkItem(layer.visible));
    m_table->setItem(row, kPrint, checkItem(layer.print));
    m_table->setItem(row, kLock, checkItem(layer.locked));
    auto* count_ = new QTableWidgetItem(QString::number(count));
    count_->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    m_table->setItem(row, kCount, count_);

    auto* color = new QToolButton(m_table);
    color->setAutoRaise(true);
    auto paint = [color](const QString& c) {
        QPixmap pm(16, 16);
        pm.fill(c.isEmpty() ? QColor(Qt::transparent) : QColor::fromString(c));
        color->setIcon(QIcon(pm));
        color->setText(c.isEmpty() ? tr("None") : c);
        color->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    };
    m_colors.insert(row, layer.color);
    paint(layer.color);
    connect(color, &QToolButton::clicked, this, [this, color, paint] {
        const int r = m_table->indexAt(color->pos()).row();
        const QColor c = QColorDialog::getColor(QColor::fromString(m_colors.value(r)), this, tr("Layer Color"));
        if (!c.isValid())
            return;
        m_colors.insert(r, c.name().toUpper());
        paint(c.name().toUpper());
    });
    m_table->setCellWidget(row, kColor, color);

    auto* active = new QRadioButton(m_table);
    active->setAutoExclusive(false); // exclusivity across cell widgets handled here
    connect(active, &QRadioButton::toggled, this, [this, active](bool on) {
        if (!on)
            return;
        for (int r = 0; r < m_table->rowCount(); ++r)
            if (auto* other = qobject_cast<QRadioButton*>(m_table->cellWidget(r, kActive)); other && other != active)
                other->setChecked(false);
    });
    m_table->setCellWidget(row, kActive, active);
}

void LayersDialog::addLayer(const QString& name)
{
    Layer l;
    l.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    l.name = name;
    addRow(l, 0);
    m_table->setCurrentCell(m_table->rowCount() - 1, kName);
}

void LayersDialog::removeRow(int row)
{
    if (row < 0 || row >= m_table->rowCount())
        return;
    // Colours are keyed by row: shift the ones below.
    for (int r = row; r < m_table->rowCount() - 1; ++r)
        m_colors.insert(r, m_colors.value(r + 1));
    m_colors.remove(m_table->rowCount() - 1);
    m_table->removeRow(row);
    updateButtons();
}

void LayersDialog::updateButtons()
{
    const bool any = m_table->currentRow() >= 0 && !m_table->selectedItems().isEmpty();
    m_rename->setEnabled(any);
    m_remove->setEnabled(any);
}

QVector<Layer> LayersDialog::layers() const
{
    QVector<Layer> out;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        Layer l;
        l.id = m_table->item(r, kName)->data(kIdRole).toString();
        l.name = m_table->item(r, kName)->text().trimmed().left(64);
        if (l.name.isEmpty())
            l.name = tr("Layer %1").arg(r + 1);
        l.visible = m_table->item(r, kVisible)->checkState() == Qt::Checked;
        l.print = m_table->item(r, kPrint)->checkState() == Qt::Checked;
        l.locked = m_table->item(r, kLock)->checkState() == Qt::Checked;
        l.color = m_colors.value(r);
        out.append(l);
    }
    return out;
}

QString LayersDialog::activeLayer() const
{
    for (int r = 0; r < m_table->rowCount(); ++r)
        if (auto* radio = qobject_cast<QRadioButton*>(m_table->cellWidget(r, kActive)); radio && radio->isChecked())
            return m_table->item(r, kName)->data(kIdRole).toString();
    return {};
}

// ---------------------------------------------------------------------------

AssignLayerDialog::AssignLayerDialog(const Page& page, const QHash<QString, Qt::CheckState>& state, QWidget* parent)
    : QDialog(parent)
    , m_list(new QListWidget(this))
{
    setWindowTitle(tr("Layer"));
    for (const Layer& l : page.layers) {
        auto* it = new QListWidgetItem(l.name, m_list);
        it->setData(Qt::UserRole, l.id);
        it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled |
                     (state.value(l.id) == Qt::PartiallyChecked ? Qt::ItemIsUserTristate : Qt::NoItemFlags));
        it->setCheckState(state.value(l.id, Qt::Unchecked));
    }
    auto* label = new QLabel(page.layers.isEmpty() ? tr("This page has no layers yet: create them in Layers...")
                                                   : tr("Put the selected objects on these layers:"),
                             this);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(m_list, 1);
    layout->addWidget(buttons);
    resize(320, 300);
}

QHash<QString, Qt::CheckState> AssignLayerDialog::state() const
{
    QHash<QString, Qt::CheckState> out;
    for (int i = 0; i < m_list->count(); ++i)
        out.insert(m_list->item(i)->data(Qt::UserRole).toString(), m_list->item(i)->checkState());
    return out;
}

QStringList AssignLayerDialog::apply(const QStringList& current, const QHash<QString, Qt::CheckState>& state)
{
    QStringList out;
    for (const QString& id : current)
        if (state.value(id, Qt::PartiallyChecked) != Qt::Unchecked)
            out.append(id); // kept: checked, partial, or not a layer of this dialog
    for (auto it = state.constBegin(); it != state.constEnd(); ++it)
        if (it.value() == Qt::Checked && !out.contains(it.key()))
            out.append(it.key());
    return out;
}

} // namespace visio
