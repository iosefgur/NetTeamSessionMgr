#include "ui/LayersDialog.h"

#include "ui/Icons.h"

#include <QColorDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>
#include <QToolButton>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>

namespace visio {

namespace {
constexpr int kIdRole = Qt::UserRole;          // layer id (layer rows) / object id (member rows)
constexpr int kMemberRole = Qt::UserRole + 1;  // true on member rows

bool isMemberRow(const QTreeWidgetItem* it) { return it && it->data(LayersDialog::kName, kMemberRole).toBool(); }
} // namespace

QString newLayerId() { return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8); }

LayersDialog::LayersDialog(const Page& page, const QString& activeLayer,
                           const QHash<QString, QVector<LayerMember>>& members, QWidget* parent)
    : QDialog(parent)
    , m_tree(new QTreeWidget(this))
    , m_members(members)
{
    setWindowTitle(tr("Layers - %1").arg(page.name));
    m_tree->setColumnCount(kColumns);
    m_tree->setHeaderLabels(
        {tr("Name"), tr("Visible"), tr("Print"), tr("Lock"), tr("Color"), tr("Active"), tr("Objects")});
    m_tree->header()->setSectionResizeMode(kName, QHeaderView::Stretch);
    for (int c = kVisible; c < kColumns; ++c)
        m_tree->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(false);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection); // Ctrl / Shift: several
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);    // names: double-click / Rename
    m_tree->setUniformRowHeights(true);
    m_tree->setRootIsDecorated(true);
    for (const Layer& l : page.layers)
        addRow(l);
    for (int r = 0; r < m_tree->topLevelItemCount(); ++r)
        if (layerItem(r)->data(kName, kIdRole).toString() == activeLayer)
            if (auto* radio = qobject_cast<QRadioButton*>(m_tree->itemWidget(layerItem(r), kActive)))
                radio->setChecked(true);

    auto* add = new QPushButton(tr("New..."), this);
    m_rename = new QPushButton(tr("Rename..."), this);
    m_remove = new QPushButton(tr("Remove"), this);
    m_remove->setToolTip(tr("Remove the layer; its objects stay on the page (on no layer)"));
    connect(add, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("New Layer"), tr("Layer name:"), QLineEdit::Normal,
                                                   tr("Layer %1").arg(m_tree->topLevelItemCount() + 1), &ok)
                                 .trimmed();
        if (ok && !name.isEmpty())
            addLayer(name.left(64));
    });
    connect(m_rename, &QPushButton::clicked, this, [this] {
        if (QTreeWidgetItem* row = currentLayerRow())
            m_tree->editItem(row, kName);
    });
    connect(m_remove, &QPushButton::clicked, this,
            [this] { removeRow(m_tree->indexOfTopLevelItem(currentLayerRow())); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it, int column) {
        if (!isMemberRow(it) && column == kName)
            m_tree->editItem(it, kName);
    });
    connect(m_tree, &QTreeWidget::itemExpanded, this, &LayersDialog::fillMembers);
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int) {
        if (!isMemberRow(it))
            emit layersEdited(); // a check box or a name (members never change)
    });
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &LayersDialog::onSelectionChanged);

    auto* side = new QVBoxLayout;
    side->addWidget(add);
    side->addWidget(m_rename);
    side->addWidget(m_remove);
    side->addStretch(1);
    auto* body = new QHBoxLayout;
    body->addWidget(m_tree, 1);
    body->addLayout(side);
    auto* hint = new QLabel(tr("Expand a layer to see its shapes and connectors. Selecting a layer highlights all "
                               "of its objects on the drawing; selecting some of them highlights just those "
                               "(Ctrl / Shift for several).\nA shape on several layers is hidden only when all of "
                               "them are hidden, and locked when any of them is locked. New shapes go to the "
                               "active layer."),
                            this);
    hint->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(hint);
    layout->addWidget(buttons);
    resize(680, 440);
    updateButtons();
}

QTreeWidgetItem* LayersDialog::layerItem(int row) const { return m_tree->topLevelItem(row); }

QTreeWidgetItem* LayersDialog::addRow(const Layer& layer)
{
    auto* row = new QTreeWidgetItem(m_tree);
    row->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
    row->setText(kName, layer.name);
    row->setData(kName, kIdRole, layer.id);
    row->setIcon(kName, visioIcon(QStringLiteral("layers")));
    row->setCheckState(kVisible, layer.visible ? Qt::Checked : Qt::Unchecked);
    row->setCheckState(kPrint, layer.print ? Qt::Checked : Qt::Unchecked);
    row->setCheckState(kLock, layer.locked ? Qt::Checked : Qt::Unchecked);
    const int count = int(m_members.value(layer.id).size());
    row->setText(kCount, QString::number(count));
    row->setTextAlignment(kCount, Qt::AlignRight | Qt::AlignVCenter);
    row->setChildIndicatorPolicy(count > 0 ? QTreeWidgetItem::ShowIndicator
                                           : QTreeWidgetItem::DontShowIndicatorWhenChildless);

    auto* color = new QToolButton(m_tree);
    color->setAutoRaise(true);
    color->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto paint = [color](const QString& c) {
        QPixmap pm(16, 16);
        pm.fill(c.isEmpty() ? QColor(Qt::transparent) : QColor::fromString(c));
        color->setIcon(QIcon(pm));
        color->setText(c.isEmpty() ? tr("None") : c);
    };
    m_colors.insert(row, layer.color);
    paint(layer.color);
    connect(color, &QToolButton::clicked, this, [this, row, paint] {
        const QColor c = QColorDialog::getColor(QColor::fromString(m_colors.value(row)), this, tr("Layer Color"));
        if (!c.isValid())
            return;
        m_colors.insert(row, c.name().toUpper());
        paint(c.name().toUpper());
        emit layersEdited();
    });
    m_tree->setItemWidget(row, kColor, color);

    auto* active = new QRadioButton(m_tree);
    active->setAutoExclusive(false); // exclusivity across rows handled here
    connect(active, &QRadioButton::toggled, this, [this, active](bool on) {
        if (!on)
            return;
        for (int r = 0; r < m_tree->topLevelItemCount(); ++r)
            if (auto* other = qobject_cast<QRadioButton*>(m_tree->itemWidget(layerItem(r), kActive));
                other && other != active)
                other->setChecked(false);
    });
    m_tree->setItemWidget(row, kActive, active);
    return row;
}

void LayersDialog::fillMembers(QTreeWidgetItem* layerRow)
{
    if (!layerRow || isMemberRow(layerRow) || layerRow->childCount() > 0)
        return; // filled on first expand: layers can hold thousands of objects
    const QVector<LayerMember> list = m_members.value(layerRow->data(kName, kIdRole).toString());
    QList<QTreeWidgetItem*> children;
    children.reserve(list.size());
    const QIcon shapeIcon = visioIcon(QStringLiteral("item_add"));
    const QIcon connectorIcon = visioIcon(QStringLiteral("connector"));
    for (const LayerMember& m : list) {
        auto* child = new QTreeWidgetItem;
        child->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        child->setText(kName, m.name);
        child->setToolTip(kName, m.connector ? tr("Connector: %1").arg(m.name) : m.name);
        child->setIcon(kName, m.connector ? connectorIcon : shapeIcon);
        child->setData(kName, kIdRole, m.id);
        child->setData(kName, kMemberRole, true);
        children.append(child);
    }
    layerRow->addChildren(children);
}

QTreeWidgetItem* LayersDialog::currentLayerRow() const
{
    QTreeWidgetItem* it = m_tree->currentItem();
    if (!it || m_tree->selectedItems().isEmpty())
        return nullptr;
    return isMemberRow(it) ? it->parent() : it; // a member row: its layer
}

QStringList LayersDialog::highlighted() const
{
    QStringList ids;
    QSet<QString> seen;
    auto add = [&](const QString& id) {
        if (!seen.contains(id)) {
            seen.insert(id);
            ids.append(id);
        }
    };
    for (const QTreeWidgetItem* it : m_tree->selectedItems()) {
        if (isMemberRow(it))
            add(it->data(kName, kIdRole).toString());
        else // a whole layer
            for (const LayerMember& m : m_members.value(it->data(kName, kIdRole).toString()))
                add(m.id);
    }
    return ids;
}

void LayersDialog::onSelectionChanged()
{
    updateButtons();
    emit highlightRequested(highlighted());
}

void LayersDialog::addLayer(const QString& name)
{
    Layer l;
    l.id = newLayerId();
    l.name = name;
    QTreeWidgetItem* row = addRow(l);
    m_tree->setCurrentItem(row, kName);
    emit layersEdited();
}

void LayersDialog::removeRow(int row)
{
    QTreeWidgetItem* it = layerItem(row);
    if (!it)
        return;
    m_colors.remove(it);
    delete m_tree->takeTopLevelItem(row); // its member rows go with it
    updateButtons();
    emit layersEdited();
}

void LayersDialog::updateButtons()
{
    const bool any = currentLayerRow() != nullptr;
    m_rename->setEnabled(any);
    m_remove->setEnabled(any);
}

QVector<Layer> LayersDialog::layers() const
{
    QVector<Layer> out;
    for (int r = 0; r < m_tree->topLevelItemCount(); ++r) {
        const QTreeWidgetItem* it = layerItem(r);
        Layer l;
        l.id = it->data(kName, kIdRole).toString();
        l.name = it->text(kName).trimmed().left(64);
        if (l.name.isEmpty())
            l.name = tr("Layer %1").arg(r + 1);
        l.visible = it->checkState(kVisible) == Qt::Checked;
        l.print = it->checkState(kPrint) == Qt::Checked;
        l.locked = it->checkState(kLock) == Qt::Checked;
        l.color = m_colors.value(const_cast<QTreeWidgetItem*>(it));
        out.append(l);
    }
    return out;
}

QString LayersDialog::activeLayer() const
{
    for (int r = 0; r < m_tree->topLevelItemCount(); ++r)
        if (auto* radio = qobject_cast<QRadioButton*>(m_tree->itemWidget(layerItem(r), kActive)); radio && radio->isChecked())
            return layerItem(r)->data(kName, kIdRole).toString();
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
        m_names.append(l.name);
    }
    auto* label = new QLabel(page.layers.isEmpty() ? tr("This page has no layers yet: create one with New Layer...")
                                                   : tr("Put the selected objects on these layers:"),
                             this);
    auto* newLayer = new QPushButton(visioIcon(QStringLiteral("layers")), tr("New Layer..."), this);
    newLayer->setToolTip(tr("Add a layer to this page and put the selected objects on it"));
    connect(newLayer, &QPushButton::clicked, this, [this, label] {
        int n = int(m_names.size()) + 1;
        while (m_names.contains(tr("Layer %1").arg(n)))
            ++n;
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("New Layer"), tr("Layer name:"), QLineEdit::Normal,
                                                   tr("Layer %1").arg(n), &ok)
                                 .trimmed();
        if (!ok || name.isEmpty())
            return;
        addNewLayer(name.left(64));
        label->setText(tr("Put the selected objects on these layers:"));
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->addButton(newLayer, QDialogButtonBox::ActionRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(m_list, 1);
    layout->addWidget(buttons);
    resize(360, 320);
}

void AssignLayerDialog::addNewLayer(const QString& name)
{
    Layer l;
    l.id = newLayerId();
    l.name = name;
    m_new.append(l);
    m_names.append(name);
    auto* it = new QListWidgetItem(tr("%1 (new)").arg(name), m_list);
    it->setData(Qt::UserRole, l.id);
    it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    it->setCheckState(Qt::Checked); // made for the selection: put it there
    m_list->setCurrentItem(it);
    m_list->scrollToItem(it);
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
