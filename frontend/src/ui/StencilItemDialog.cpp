#include "ui/StencilItemDialog.h"

#include "canvas/VisioNodeItem.h"
#include "ui/Icons.h"
#include "ui/PropertyTable.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace visio {

QIcon StencilItemDialog::shapeIcon(const QString& shape)
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    VisioNodeItem::paintGlyph(&p, shape, QRectF(4, 4, 56, 56));
    return QIcon(pm);
}

QString StencilItemDialog::shapeTitle(const QString& shape)
{
    QString t = shape;
    t.replace(QLatin1Char('_'), QLatin1Char(' '));
    return t.isEmpty() ? t : t.left(1).toUpper() + t.mid(1);
}

StencilItemDialog::StencilItemDialog(const StencilItem& item, const QVector<StencilCategory>& categories,
                                     QWidget* parent)
    : QDialog(parent)
    , m_item(item)
{
    setWindowTitle(item.version > 0 ? tr("Edit Stencil Item") : tr("New Stencil Item"));
    resize(460, 560);

    m_name = new QLineEdit(item.name, this);
    m_name->setMaxLength(128);

    m_category = new QComboBox(this);
    for (const StencilCategory& c : categories)
        m_category->addItem(c.name, c.id);
    m_category->setCurrentIndex(std::max(0, m_category->findData(item.categoryId)));

    m_shape = new QComboBox(this);
    m_shape->setIconSize(QSize(20, 20));
    QStringList shapes = VisioNodeItem::knownShapes();
    if (!shapes.contains(item.shape))
        shapes.append(item.shape);
    for (const QString& s : shapes)
        m_shape->addItem(shapeIcon(s), shapeTitle(s), s);
    m_shape->setCurrentIndex(m_shape->findData(item.shape));

    m_width = new QDoubleSpinBox(this);
    m_height = new QDoubleSpinBox(this);
    for (QDoubleSpinBox* sb : {m_width, m_height}) {
        sb->setRange(10, 5000);
        sb->setDecimals(0);
        sb->setSingleStep(20);
        sb->setSuffix(tr(" px"));
    }
    m_width->setValue(item.width);
    m_height->setValue(item.height);
    // Picking a shape with an unchanged size adopts that shape's default size.
    connect(m_shape, &QComboBox::currentIndexChanged, this, [this] {
        const QSizeF def = VisioNodeItem::defaultSize(m_shape->currentData().toString());
        if (m_shape->currentData().toString() == QLatin1String("container")) {
            m_width->setValue(def.width());
            m_height->setValue(def.height());
        }
    });

    auto* size = new QHBoxLayout;
    size->addWidget(m_width);
    size->addWidget(new QLabel(QStringLiteral("x"), this));
    size->addWidget(m_height);

    m_fill = new QToolButton(this);
    m_line = new QToolButton(this);
    m_text = new QToolButton(this);
    auto* colors = new QHBoxLayout;
    const struct {
        QToolButton* button;
        const char* key;
        const char* title;
    } colorDefs[] = {{m_fill, "fill", QT_TR_NOOP("Fill")},
                     {m_line, "line_color", QT_TR_NOOP("Line")},
                     {m_text, "text_color", QT_TR_NOOP("Text")}};
    for (const auto& d : colorDefs) {
        d.button->setText(tr(d.title));
        d.button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        d.button->setPopupMode(QToolButton::MenuButtonPopup);
        auto* menu = new QMenu(d.button);
        const char* key = d.key;
        QToolButton* button = d.button;
        menu->addAction(tr("Default (theme)"), this, [this, key, button] {
            m_item.style.remove(QLatin1String(key));
            refreshColorButton(button, key);
        });
        button->setMenu(menu);
        const QString title = tr(d.title);
        connect(button, &QToolButton::clicked, this, [this, button, key, title] { pickColor(button, key, title); });
        refreshColorButton(button, key);
        colors->addWidget(button);
    }
    colors->addStretch(1);

    auto* form = new QFormLayout;
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("&Category:"), m_category);
    form->addRow(tr("&Shape:"), m_shape);
    form->addRow(tr("Default size:"), size);
    form->addRow(tr("Colors:"), colors);

    auto* propsBox = new QGroupBox(tr("Item properties (copied into each shape's Shape Data)"), this);
    m_props = new PropertyTable(propsBox);
    m_props->setProperties(item.properties);
    auto* propsLayout = new QVBoxLayout(propsBox);
    propsLayout->addWidget(m_props);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &StencilItemDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(propsBox, 1);
    layout->addWidget(buttons);
}

void StencilItemDialog::refreshColorButton(QToolButton* button, const char* key)
{
    const QColor c = QColor::fromString(m_item.style.value(QLatin1String(key)).toString());
    const QString name = button == m_fill   ? QStringLiteral("fill")
                         : button == m_line ? QStringLiteral("line_color")
                                            : QStringLiteral("text_color");
    button->setIcon(colorIcon(name, c));
    button->setToolTip(c.isValid() ? c.name() : tr("Default"));
}

void StencilItemDialog::pickColor(QToolButton* button, const char* key, const QString& title)
{
    const QColor current = QColor::fromString(m_item.style.value(QLatin1String(key)).toString());
    const QColor c = QColorDialog::getColor(current.isValid() ? current : Qt::white, this, title);
    if (!c.isValid())
        return;
    m_item.style.insert(QLatin1String(key), c.name());
    refreshColorButton(button, key);
}

void StencilItemDialog::accept()
{
    if (m_name->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Please enter a name."));
        m_name->setFocus();
        return;
    }
    if (m_category->count() == 0) {
        QMessageBox::warning(this, windowTitle(), tr("Create a category first."));
        return;
    }
    QDialog::accept();
}

StencilItem StencilItemDialog::result() const
{
    StencilItem out = m_item;
    out.name = m_name->text().trimmed();
    out.categoryId = m_category->currentData().toString();
    out.shape = m_shape->currentData().toString();
    out.width = m_width->value();
    out.height = m_height->value();
    out.properties = m_props->properties();
    return out;
}

} // namespace visio
