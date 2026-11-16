#include "ui/FormatDialogs.h"

#include "canvas/TextStyle.h"
#include "canvas/VisioEdgeItem.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QVBoxLayout>

namespace visio {

namespace {

const QColor kDefaultText(0x1E, 0x29, 0x3B);
const QColor kDefaultLine(0x33, 0x41, 0x55);

// Keys whose value differs from the initial state (a missing key counts as its default).
QJsonObject diff(const QJsonObject& initial, const QJsonObject& now, const QJsonObject& defaults)
{
    QJsonObject out;
    for (auto it = now.begin(); it != now.end(); ++it) {
        const QJsonValue before = initial.contains(it.key()) ? initial.value(it.key()) : defaults.value(it.key());
        if (before != it.value())
            out.insert(it.key(), it.value());
    }
    return out;
}

QDialogButtonBox* okCancel(QDialog* dlg)
{
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return buttons;
}

void selectData(QComboBox* box, const QString& data)
{
    const int i = box->findData(data);
    box->setCurrentIndex(i >= 0 ? i : 0);
}

} // namespace

// ---------------------------------------------------------------------------
// ColorButton
// ---------------------------------------------------------------------------

ColorButton::ColorButton(const QColor& color, QWidget* parent)
    : QPushButton(parent)
{
    setColor(color);
    connect(this, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(m_color, this, tr("Choose Color"));
        if (c.isValid() && c != m_color) {
            setColor(c);
            emit colorChanged(c);
        }
    });
}

void ColorButton::setColor(const QColor& c)
{
    m_color = c;
    QPixmap pm(36, 14);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(QColor(0x80, 0x80, 0x80));
    p.drawRect(pm.rect().adjusted(0, 0, -1, -1));
    p.end();
    setIcon(QIcon(pm));
    setIconSize(pm.size());
    setText(c.name().toUpper());
}

// ---------------------------------------------------------------------------
// FontDialog
// ---------------------------------------------------------------------------

FontDialog::FontDialog(const QJsonObject& current, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Font"));
    for (const QString& k : fontPropertyKeys())
        if (current.contains(k))
            m_initial.insert(k, current.value(k));

    const QFont f = fontFromProperties(current, font());
    m_family = new QFontComboBox(this);
    m_family->setCurrentFont(f);
    m_size = new QDoubleSpinBox(this);
    m_size->setRange(4.0, 144.0);
    m_size->setDecimals(1);
    m_size->setSuffix(tr(" pt"));
    m_size->setValue(f.pointSizeF() > 0 ? f.pointSizeF() : 9.0);
    m_bold = new QCheckBox(tr("&Bold"), this);
    m_bold->setChecked(f.bold());
    m_italic = new QCheckBox(tr("&Italic"), this);
    m_italic->setChecked(f.italic());
    m_underline = new QCheckBox(tr("&Underline"), this);
    m_underline->setChecked(f.underline());
    m_color = new ColorButton(textColorFromProperties(current, kDefaultText), this);

    auto* styleRow = new QHBoxLayout;
    styleRow->addWidget(m_bold);
    styleRow->addWidget(m_italic);
    styleRow->addWidget(m_underline);
    styleRow->addStretch();

    auto* form = new QFormLayout;
    form->addRow(tr("&Font:"), m_family);
    form->addRow(tr("&Size:"), m_size);
    form->addRow(tr("Style:"), styleRow);
    form->addRow(tr("&Color:"), m_color);

    m_preview = new QLabel(tr("AaBbYyZz 123"), this);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumHeight(64);
    m_preview->setStyleSheet(QStringLiteral("background: white; border: 1px solid #D4D4D4;"));
    auto* previewBox = new QGroupBox(tr("Preview"), this);
    auto* previewLayout = new QVBoxLayout(previewBox);
    previewLayout->addWidget(m_preview);

    auto* root = new QVBoxLayout(this);
    root->addLayout(form);
    root->addWidget(previewBox);
    root->addWidget(okCancel(this));

    connect(m_family, &QFontComboBox::currentFontChanged, this, &FontDialog::updatePreview);
    connect(m_size, &QDoubleSpinBox::valueChanged, this, &FontDialog::updatePreview);
    for (QCheckBox* c : {m_bold, m_italic, m_underline})
        connect(c, &QCheckBox::toggled, this, &FontDialog::updatePreview);
    connect(m_color, &ColorButton::colorChanged, this, &FontDialog::updatePreview);
    updatePreview();
    resize(380, sizeHint().height());
}

QJsonObject FontDialog::values() const
{
    return QJsonObject{{QStringLiteral("font_family"), m_family->currentFont().family()},
                       {QStringLiteral("font_size"), m_size->value()},
                       {QStringLiteral("bold"), m_bold->isChecked()},
                       {QStringLiteral("italic"), m_italic->isChecked()},
                       {QStringLiteral("underline"), m_underline->isChecked()},
                       {QStringLiteral("text_color"), m_color->color().name()}};
}

QJsonObject FontDialog::changes() const
{
    const QFont base = fontFromProperties(QJsonObject(), font());
    const QJsonObject defaults{{QStringLiteral("font_family"), base.family()},
                               {QStringLiteral("font_size"), base.pointSizeF() > 0 ? base.pointSizeF() : 9.0},
                               {QStringLiteral("bold"), false},
                               {QStringLiteral("italic"), false},
                               {QStringLiteral("underline"), false},
                               {QStringLiteral("text_color"), kDefaultText.name()}};
    return diff(m_initial, values(), defaults);
}

void FontDialog::updatePreview()
{
    QFont f = m_family->currentFont();
    f.setPointSizeF(m_size->value());
    f.setBold(m_bold->isChecked());
    f.setItalic(m_italic->isChecked());
    f.setUnderline(m_underline->isChecked());
    m_preview->setFont(f);
    QPalette pal = m_preview->palette();
    pal.setColor(QPalette::WindowText, m_color->color());
    m_preview->setPalette(pal);
}

// ---------------------------------------------------------------------------
// ConnectorDialog
// ---------------------------------------------------------------------------

QString ConnectorDialog::arrowTitle(const QString& kind)
{
    if (kind == QLatin1String("arrow"))
        return tr("Filled Arrow");
    if (kind == QLatin1String("open"))
        return tr("Open Arrow");
    if (kind == QLatin1String("diamond"))
        return tr("Diamond");
    if (kind == QLatin1String("circle"))
        return tr("Circle");
    return tr("None");
}

QString ConnectorDialog::routingTitle(const QString& style)
{
    if (style == QLatin1String("straight"))
        return tr("Straight");
    if (style == QLatin1String("curved"))
        return tr("Curved");
    return tr("Right-Angle");
}

ConnectorDialog::ConnectorDialog(const QJsonObject& current, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Connector Properties"));
    for (const char* k : {"label", "style", "line_color", "line_width", "line_pattern", "begin_arrow", "end_arrow"})
        if (current.contains(QLatin1String(k)))
            m_initial.insert(QLatin1String(k), current.value(QLatin1String(k)));

    m_label = new QLineEdit(current.value(QStringLiteral("label")).toString(), this);
    m_label->setPlaceholderText(tr("(no text)"));

    m_routing = new QComboBox(this);
    for (const char* s : {"orthogonal", "straight", "curved"})
        m_routing->addItem(routingTitle(QLatin1String(s)), QLatin1String(s));
    selectData(m_routing, current.value(QStringLiteral("style")).toString(QStringLiteral("orthogonal")));

    const QColor line = QColor::fromString(current.value(QStringLiteral("line_color")).toString());
    m_lineColor = new ColorButton(line.isValid() ? line : kDefaultLine, this);
    m_width = new QDoubleSpinBox(this);
    m_width->setRange(0.5, 12.0);
    m_width->setSingleStep(0.25);
    m_width->setSuffix(tr(" px"));
    m_width->setValue(current.value(QStringLiteral("line_width")).toDouble(2.0));
    m_pattern = new QComboBox(this);
    m_pattern->addItem(tr("Solid"), QStringLiteral("solid"));
    m_pattern->addItem(tr("Dash"), QStringLiteral("dash"));
    m_pattern->addItem(tr("Dot"), QStringLiteral("dot"));
    m_pattern->addItem(tr("Dash Dot"), QStringLiteral("dashdot"));
    selectData(m_pattern, current.value(QStringLiteral("line_pattern")).toString(QStringLiteral("solid")));

    m_beginArrow = new QComboBox(this);
    m_endArrow = new QComboBox(this);
    for (const QString& k : VisioEdgeItem::arrowKinds()) {
        m_beginArrow->addItem(arrowTitle(k), k);
        m_endArrow->addItem(arrowTitle(k), k);
    }
    selectData(m_beginArrow, current.value(QStringLiteral("begin_arrow")).toString(QStringLiteral("none")));
    selectData(m_endArrow, current.value(QStringLiteral("end_arrow")).toString(QStringLiteral("arrow")));

    auto* textBox = new QGroupBox(tr("Text"), this);
    auto* textForm = new QFormLayout(textBox);
    textForm->addRow(tr("&Label:"), m_label);

    auto* lineBox = new QGroupBox(tr("Line"), this);
    auto* lineForm = new QFormLayout(lineBox);
    lineForm->addRow(tr("&Routing:"), m_routing);
    lineForm->addRow(tr("&Color:"), m_lineColor);
    lineForm->addRow(tr("&Weight:"), m_width);
    lineForm->addRow(tr("&Dashes:"), m_pattern);

    auto* arrowBox = new QGroupBox(tr("Arrows"), this);
    auto* arrowForm = new QFormLayout(arrowBox);
    arrowForm->addRow(tr("&Begin:"), m_beginArrow);
    arrowForm->addRow(tr("&End:"), m_endArrow);

    auto* root = new QVBoxLayout(this);
    root->addWidget(textBox);
    root->addWidget(lineBox);
    root->addWidget(arrowBox);
    root->addWidget(okCancel(this));
    resize(360, sizeHint().height());
}

QJsonObject ConnectorDialog::values() const
{
    return QJsonObject{{QStringLiteral("label"), m_label->text().trimmed()},
                       {QStringLiteral("style"), m_routing->currentData().toString()},
                       {QStringLiteral("line_color"), m_lineColor->color().name()},
                       {QStringLiteral("line_width"), m_width->value()},
                       {QStringLiteral("line_pattern"), m_pattern->currentData().toString()},
                       {QStringLiteral("begin_arrow"), m_beginArrow->currentData().toString()},
                       {QStringLiteral("end_arrow"), m_endArrow->currentData().toString()}};
}

QJsonObject ConnectorDialog::changes() const
{
    const QJsonObject defaults{{QStringLiteral("label"), QString()},
                               {QStringLiteral("style"), QStringLiteral("orthogonal")},
                               {QStringLiteral("line_color"), kDefaultLine.name()},
                               {QStringLiteral("line_width"), 2.0},
                               {QStringLiteral("line_pattern"), QStringLiteral("solid")},
                               {QStringLiteral("begin_arrow"), QStringLiteral("none")},
                               {QStringLiteral("end_arrow"), QStringLiteral("arrow")}};
    return diff(m_initial, values(), defaults);
}

} // namespace visio
