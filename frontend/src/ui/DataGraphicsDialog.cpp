#include "ui/DataGraphicsDialog.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace visio {

namespace {
// A guess for common status words, so "Fill from diagram" is useful at once.
QString guessIcon(const QString& value)
{
    const QString v = value.trimmed().toLower();
    if (v == QLatin1String("up") || v == QLatin1String("ok") || v == QLatin1String("online") ||
        v == QLatin1String("active") || v == QLatin1String("yes") || v == QLatin1String("true"))
        return QStringLiteral("ok");
    if (v == QLatin1String("down") || v == QLatin1String("failed") || v == QLatin1String("error") ||
        v == QLatin1String("offline") || v == QLatin1String("critical"))
        return QStringLiteral("error");
    if (v == QLatin1String("degraded") || v == QLatin1String("warning") || v == QLatin1String("maintenance"))
        return QStringLiteral("warning");
    if (v == QLatin1String("off") || v == QLatin1String("disabled") || v == QLatin1String("no") ||
        v == QLatin1String("false") || v == QLatin1String("spare"))
        return QStringLiteral("off");
    return QStringLiteral("info");
}
} // namespace

DataGraphicsDialog::DataGraphicsDialog(const DataGraphics& graphics, const QStringList& keys,
                                       const QHash<QString, QStringList>& values, QWidget* parent)
    : QDialog(parent)
    , m_items(graphics.items)
    , m_values(values)
{
    setWindowTitle(tr("Data Graphics"));
    m_list = new QListWidget(this);
    auto* add = new QPushButton(tr("Add"), this);
    auto* addMenu = new QMenu(add);
    const std::vector<std::pair<QString, GraphicItem::Type>> kinds{
        {tr("Text callout"), GraphicItem::Type::Text},
        {tr("Color by value"), GraphicItem::Type::Color},
        {tr("Icon set"), GraphicItem::Type::Icon},
        {tr("Data bar"), GraphicItem::Type::Bar}};
    for (const auto& [text, type] : kinds)
        connect(addMenu->addAction(text), &QAction::triggered, this,
                [this, type = type] { addItem(type, keysFallback()); });
    add->setMenu(addMenu);
    auto* remove = new QPushButton(tr("Remove"), this);
    auto* up = new QPushButton(tr("Up"), this);
    auto* down = new QPushButton(tr("Down"), this);
    connect(remove, &QPushButton::clicked, this, [this] {
        if (m_current < 0)
            return;
        m_items.removeAt(m_current);
        m_current = -1;
        refreshList();
    });
    auto move = [this](int delta) {
        storeItem();
        const int to = m_current + delta;
        if (m_current < 0 || to < 0 || to >= m_items.size())
            return;
        m_items.move(m_current, to);
        m_current = to;
        refreshList();
    };
    connect(up, &QPushButton::clicked, this, [move] { move(-1); });
    connect(down, &QPushButton::clicked, this, [move] { move(+1); });
    auto* listButtons = new QHBoxLayout;
    for (QPushButton* b : {add, remove, up, down})
        listButtons->addWidget(b);

    // Editor of the selected item.
    m_editor = new QWidget(this);
    m_key = new QComboBox(m_editor);
    m_key->setEditable(true);
    m_key->addItems(keys);
    m_position = new QComboBox(m_editor);
    m_position->addItems({QStringLiteral("below"), QStringLiteral("above"), QStringLiteral("right"),
                          QStringLiteral("inside")});
    m_showLabel = new QCheckBox(tr("Show the property name"), m_editor);
    m_map = new QTableWidget(0, 2, m_editor);
    m_map->setHorizontalHeaderLabels({tr("Value"), tr("Color / Icon")});
    m_map->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_map->verticalHeader()->setVisible(false);
    m_fill = new QPushButton(tr("Fill from diagram"), m_editor);
    m_fill->setToolTip(tr("One row per value found in the diagram (colours / icons suggested)"));
    connect(m_fill, &QPushButton::clicked, this, &DataGraphicsDialog::fillFromDiagram);
    m_min = new QDoubleSpinBox(m_editor);
    m_max = new QDoubleSpinBox(m_editor);
    for (QDoubleSpinBox* s : {m_min, m_max}) {
        s->setRange(-1e9, 1e9);
        s->setDecimals(2);
    }
    auto* form = new QFormLayout(m_editor);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("Property:"), m_key);
    form->addRow(tr("Position:"), m_position);
    form->addRow(QString(), m_showLabel);
    form->addRow(tr("Values:"), m_map);
    form->addRow(QString(), m_fill);
    form->addRow(tr("Minimum:"), m_min);
    form->addRow(tr("Maximum:"), m_max);
    auto hint = new QLabel(tr("Colour by value with an empty table colours every value automatically."), m_editor);
    hint->setWordWrap(true);
    form->addRow(hint);
    // Colour cells: click to pick.
    connect(m_map, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
        if (col != 1 || m_current < 0 || m_items[m_current].type != GraphicItem::Type::Color)
            return;
        QTableWidgetItem* it = m_map->item(row, 1);
        const QColor c = QColorDialog::getColor(QColor::fromString(it ? it->text() : QString()), this);
        if (c.isValid())
            m_map->setItem(row, 1, new QTableWidgetItem(c.name().toUpper()));
    });
    for (QObject* w : std::initializer_list<QObject*>{m_key, m_position})
        connect(qobject_cast<QComboBox*>(w), &QComboBox::currentTextChanged, this, [this] {
            storeItem();
            refreshList();
        });

    m_legend = new QCheckBox(tr("Show a legend (colours and icons)"), this);
    m_legend->setChecked(graphics.legend);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        storeItem();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel(tr("Shown on every shape of this page:"), this));
    left->addWidget(m_list, 1);
    left->addLayout(listButtons);
    auto* body = new QHBoxLayout;
    body->addLayout(left, 1);
    body->addWidget(m_editor, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(m_legend);
    layout->addWidget(buttons);
    resize(760, 420);

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_loading)
            return;
        storeItem();
        showItem(row);
    });
    refreshList();
}

QString DataGraphicsDialog::keysFallback() const
{
    return m_key->count() > 0 ? m_key->itemText(0) : QStringLiteral("ip_address");
}

void DataGraphicsDialog::addItem(GraphicItem::Type type, const QString& key)
{
    storeItem();
    GraphicItem g;
    g.type = type;
    g.key = key;
    g.position = type == GraphicItem::Type::Bar ? QStringLiteral("right") : QStringLiteral("below");
    m_items.append(g);
    m_current = int(m_items.size()) - 1;
    refreshList();
}

void DataGraphicsDialog::refreshList()
{
    m_loading = true;
    m_list->clear();
    for (const GraphicItem& g : std::as_const(m_items))
        m_list->addItem(g.describe());
    if (m_current >= m_items.size())
        m_current = int(m_items.size()) - 1;
    m_list->setCurrentRow(m_current);
    m_loading = false;
    showItem(m_current);
}

void DataGraphicsDialog::showItem(int row)
{
    m_current = row;
    m_editor->setEnabled(row >= 0);
    if (row < 0)
        return;
    const bool wasLoading = m_loading;
    m_loading = true;
    const GraphicItem& g = m_items[row];
    m_key->setCurrentText(g.key);
    m_position->setCurrentText(g.position);
    m_showLabel->setChecked(g.showLabel);
    m_min->setValue(g.min);
    m_max->setValue(g.max);
    const bool mapped = g.type == GraphicItem::Type::Color || g.type == GraphicItem::Type::Icon;
    m_position->setEnabled(g.type == GraphicItem::Type::Text || g.type == GraphicItem::Type::Bar);
    m_showLabel->setEnabled(g.type == GraphicItem::Type::Text);
    m_map->setEnabled(mapped);
    m_fill->setEnabled(mapped);
    m_min->setEnabled(g.type == GraphicItem::Type::Bar);
    m_max->setEnabled(g.type == GraphicItem::Type::Bar);
    m_map->setRowCount(0);
    for (auto it = g.map.constBegin(); it != g.map.constEnd(); ++it) {
        const int r = m_map->rowCount();
        m_map->insertRow(r);
        m_map->setItem(r, 0, new QTableWidgetItem(it.key()));
        m_map->setItem(r, 1, new QTableWidgetItem(it.value()));
    }
    m_loading = wasLoading;
}

void DataGraphicsDialog::storeItem()
{
    if (m_loading || m_current < 0 || m_current >= m_items.size())
        return;
    GraphicItem& g = m_items[m_current];
    g.key = m_key->currentText().trimmed();
    g.position = m_position->currentText();
    g.showLabel = m_showLabel->isChecked();
    g.min = m_min->value();
    g.max = m_max->value();
    g.map.clear();
    for (int r = 0; r < m_map->rowCount(); ++r) {
        const QString value = m_map->item(r, 0) ? m_map->item(r, 0)->text().trimmed() : QString();
        const QString target = m_map->item(r, 1) ? m_map->item(r, 1)->text().trimmed() : QString();
        if (!value.isEmpty() && !target.isEmpty())
            g.map.insert(value, target);
    }
}

void DataGraphicsDialog::fillFromDiagram()
{
    storeItem();
    if (m_current < 0)
        return;
    GraphicItem& g = m_items[m_current];
    const QStringList values = m_values.value(g.key);
    const QMap<QString, QString> palette = autoPalette(values);
    for (const QString& v : values) {
        bool known = false;
        for (auto it = g.map.constBegin(); it != g.map.constEnd(); ++it)
            known = known || it.key().compare(v, Qt::CaseInsensitive) == 0;
        if (!known && !v.trimmed().isEmpty())
            g.map.insert(v, g.type == GraphicItem::Type::Color ? palette.value(v.trimmed().toLower()) : guessIcon(v));
    }
    refreshList();
}

DataGraphics DataGraphicsDialog::graphics() const
{
    DataGraphics d;
    for (const GraphicItem& g : m_items)
        if (!g.key.isEmpty())
            d.items.append(g);
    d.legend = m_legend->isChecked();
    return d;
}

} // namespace visio
