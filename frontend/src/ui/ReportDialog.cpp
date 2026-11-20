#include "ui/ReportDialog.h"

#include "model/DataGraphics.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace visio {

namespace {
constexpr int kPreviewRows = 2000;
}

ReportDialog::ReportDialog(const VisioScene* scene, const PageSet* pages, const QStringList& selection, QWidget* parent)
    : QDialog(parent)
    , m_scene(scene)
    , m_pages(pages)
    , m_selection(selection)
    , m_presets(reportPresets())
{
    setWindowTitle(tr("Reports"));
    m_preset = new QComboBox(this);
    for (const ReportDefinition& d : std::as_const(m_presets))
        m_preset->addItem(d.name);
    m_preset->addItem(tr("Custom"));

    m_scope = new QButtonGroup(this);
    auto* scopeRow = new QHBoxLayout;
    const QStringList scopes{tr("This page"), tr("All pages"), tr("Selection")};
    for (int i = 0; i < scopes.size(); ++i) {
        auto* b = new QRadioButton(scopes[i], this);
        m_scope->addButton(b, i);
        scopeRow->addWidget(b);
    }
    m_scope->button(2)->setEnabled(!selection.isEmpty());
    m_kind = new QButtonGroup(this);
    auto* kindRow = new QHBoxLayout;
    for (const auto& [text, id] : std::vector<std::pair<QString, int>>{{tr("Shapes"), 0}, {tr("Connectors"), 1}}) {
        auto* b = new QRadioButton(text, this);
        m_kind->addButton(b, id);
        kindRow->addWidget(b);
    }
    m_columns = new QListWidget(this);
    m_columns->setDragDropMode(QAbstractItemView::InternalMove); // drag to reorder
    m_columns->setToolTip(tr("Tick the columns; drag to change their order"));
    m_groupBy = new QComboBox(this);
    m_sortBy = new QComboBox(this);
    m_countsOnly = new QCheckBox(tr("Counts only (one row per group)"), this);

    auto* form = new QFormLayout;
    form->addRow(tr("Report:"), m_preset);
    form->addRow(tr("Objects in:"), scopeRow);
    form->addRow(tr("Report on:"), kindRow);
    form->addRow(tr("Columns:"), m_columns);
    form->addRow(tr("Group by:"), m_groupBy);
    form->addRow(QString(), m_countsOnly);
    form->addRow(tr("Sort by:"), m_sortBy);

    m_preview = new QTableWidget(this);
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->verticalHeader()->setVisible(false);
    m_preview->setSortingEnabled(false);
    m_summary = new QLabel(this);

    auto* copy = new QPushButton(tr("Copy"), this);
    copy->setToolTip(tr("Copy the table (paste into Excel / a mail)"));
    auto* csv = new QPushButton(tr("Export CSV..."), this);
    auto* html = new QPushButton(tr("Export HTML..."), this);
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(reportToTsv(m_table)); });
    auto exportAs = [this](const QString& filter, const QString& suffix) {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export Report"),
                                                          m_table.title + QLatin1Char('.') + suffix, filter);
        if (!path.isEmpty() && !exportTo(path))
            QMessageBox::warning(this, tr("Export Report"), tr("Could not write %1").arg(path));
    };
    connect(csv, &QPushButton::clicked, this, [exportAs] { exportAs(tr("CSV (*.csv)"), QStringLiteral("csv")); });
    connect(html, &QPushButton::clicked, this, [exportAs] { exportAs(tr("Web page (*.html)"), QStringLiteral("html")); });
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(copy);
    buttons->addWidget(csv);
    buttons->addWidget(html);
    buttons->addStretch(1);
    buttons->addWidget(close);

    auto* right = new QVBoxLayout;
    right->addWidget(m_preview, 1);
    right->addWidget(m_summary);
    auto* body = new QHBoxLayout;
    body->addLayout(form, 2);
    body->addLayout(right, 3);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addLayout(buttons);
    resize(1100, 560);

    connect(m_preset, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < m_presets.size())
            loadDefinition(m_presets[i]);
    });
    auto custom = [this] {
        if (m_loading)
            return;
        m_preset->blockSignals(true);
        m_preset->setCurrentIndex(m_preset->count() - 1); // edited: "Custom"
        m_preset->blockSignals(false);
        refresh();
    };
    connect(m_scope, &QButtonGroup::idClicked, this, custom);
    connect(m_kind, &QButtonGroup::idClicked, this, [this, custom] {
        if (!m_loading) {
            m_shapeKinds.clear();
            fillColumns({});
        }
        custom();
    });
    connect(m_columns, &QListWidget::itemChanged, this, custom);
    connect(m_columns->model(), &QAbstractItemModel::rowsMoved, this, custom);
    connect(m_groupBy, &QComboBox::currentIndexChanged, this, custom);
    connect(m_sortBy, &QComboBox::currentIndexChanged, this, custom);
    connect(m_countsOnly, &QCheckBox::toggled, this, custom);
    choosePreset(0);
}

void ReportDialog::choosePreset(int index)
{
    m_preset->setCurrentIndex(index);
    if (index >= 0 && index < m_presets.size())
        loadDefinition(m_presets[index]);
}

void ReportDialog::fillColumns(const QStringList& checked)
{
    const auto kind = m_kind->checkedId() == 1 ? ReportDefinition::Kind::Connectors : ReportDefinition::Kind::Shapes;
    QStringList all = availableColumns(m_scene, kind);
    // The checked ones first, in their order; then the rest.
    QStringList order = checked;
    for (const QString& c : all)
        if (!order.contains(c))
            order.append(c);
    m_columns->clear();
    for (const QString& c : order) {
        auto* it = new QListWidgetItem(columnTitle(c), m_columns);
        it->setData(Qt::UserRole, c);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
        it->setCheckState(checked.contains(c) ? Qt::Checked : Qt::Unchecked);
    }
}

void ReportDialog::loadDefinition(const ReportDefinition& def)
{
    m_loading = true;
    m_shapeKinds = def.shapeKinds;
    int scope = def.scope == ReportDefinition::Scope::Page ? 0 : def.scope == ReportDefinition::Scope::AllPages ? 1 : 2;
    if (scope == 2 && m_selection.isEmpty())
        scope = 1;
    m_scope->button(scope)->setChecked(true);
    m_kind->button(def.kind == ReportDefinition::Kind::Connectors ? 1 : 0)->setChecked(true);
    fillColumns(def.columns);
    m_countsOnly->setChecked(def.countsOnly);
    m_loading = false;
    refresh();
    // Group / sort choices follow the columns.
    m_loading = true;
    m_groupBy->setCurrentIndex(std::max(0, m_groupBy->findData(def.groupBy)));
    m_sortBy->setCurrentIndex(std::max(0, m_sortBy->findData(def.sortBy)));
    m_loading = false;
    refresh();
}

ReportDefinition ReportDialog::definition() const
{
    ReportDefinition d;
    d.name = m_preset->currentIndex() < m_presets.size() ? m_presets[m_preset->currentIndex()].name : tr("Report");
    d.scope = m_scope->checkedId() == 0   ? ReportDefinition::Scope::Page
              : m_scope->checkedId() == 2 ? ReportDefinition::Scope::Selection
                                          : ReportDefinition::Scope::AllPages;
    d.kind = m_kind->checkedId() == 1 ? ReportDefinition::Kind::Connectors : ReportDefinition::Kind::Shapes;
    d.shapeKinds = d.kind == ReportDefinition::Kind::Shapes ? m_shapeKinds : QStringList();
    for (int i = 0; i < m_columns->count(); ++i)
        if (m_columns->item(i)->checkState() == Qt::Checked)
            d.columns.append(m_columns->item(i)->data(Qt::UserRole).toString());
    d.groupBy = m_groupBy->currentData().toString();
    d.sortBy = m_sortBy->currentData().toString();
    d.countsOnly = m_countsOnly->isChecked() && !d.groupBy.isEmpty();
    return d;
}

void ReportDialog::refresh()
{
    if (m_loading)
        return;
    const ReportDefinition def = definition();
    // Group-by / sort-by offer the chosen columns.
    m_loading = true;
    const QString group = m_groupBy->currentData().toString(), sort = m_sortBy->currentData().toString();
    m_groupBy->clear();
    m_sortBy->clear();
    m_groupBy->addItem(tr("(none)"), QString());
    for (const QString& c : def.columns) {
        m_groupBy->addItem(columnTitle(c), c);
        m_sortBy->addItem(columnTitle(c), c);
    }
    m_groupBy->setCurrentIndex(std::max(0, m_groupBy->findData(group)));
    m_sortBy->setCurrentIndex(std::max(0, m_sortBy->findData(sort)));
    m_countsOnly->setEnabled(!m_groupBy->currentData().toString().isEmpty());
    m_loading = false;

    m_table = runReport(m_scene, m_pages, definition(), m_selection);
    m_preview->clear();
    m_preview->setColumnCount(int(m_table.headers.size()));
    m_preview->setHorizontalHeaderLabels(m_table.headers);
    const int shown = std::min(int(m_table.rows.size()), kPreviewRows);
    m_preview->setRowCount(shown);
    for (int r = 0; r < shown; ++r)
        for (int c = 0; c < m_table.rows[r].size(); ++c)
            m_preview->setItem(r, c, new QTableWidgetItem(m_table.rows[r][c]));
    m_preview->resizeColumnsToContents();
    QString text = tr("%1 object(s)").arg(m_table.objects);
    if (!m_table.groups.isEmpty())
        text += tr(" in %1 group(s)").arg(m_table.groups.size());
    if (shown < m_table.rows.size())
        text += tr(" - preview shows the first %1 rows; exports contain all").arg(shown);
    m_summary->setText(text);
}

bool ReportDialog::exportTo(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    const QString text = suffix == QLatin1String("csv") ? reportToCsv(m_table) : reportToHtml(m_table);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QByteArray bytes = text.toUtf8();
    if (suffix == QLatin1String("csv"))
        bytes.prepend("\xEF\xBB\xBF"); // UTF-8 BOM: Excel opens non-ASCII names correctly
    return f.write(bytes) == bytes.size();
}

// ---------------------------------------------------------------------------

LegendWidget::LegendWidget(QWidget* parent)
    : QFrame(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    hide();
}

void LegendWidget::setSections(const QVector<Section>& sections)
{
    m_sections = sections;
    if (sections.isEmpty()) {
        hide();
        return;
    }
    const QFontMetrics fm(font());
    int rows = 0, width = 120;
    for (const Section& s : sections) {
        rows += 1 + int(std::min<qsizetype>(s.entries.size(), 12));
        width = std::max(width, fm.horizontalAdvance(s.title) + 24);
        for (const auto& e : s.entries)
            width = std::max(width, fm.horizontalAdvance(e.first) + 44);
    }
    resize(std::min(width, 280), rows * (fm.height() + 3) + 14);
    show();
    raise();
    update();
}

void LegendWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QColor(0xCB, 0xD5, 0xE1));
    p.setBrush(QColor(255, 255, 255, 235));
    p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 6, 6);
    const QFontMetrics fm(font());
    const int lh = fm.height() + 3;
    int y = 7;
    for (const Section& s : std::as_const(m_sections)) {
        QFont bold = font();
        bold.setBold(true);
        p.setFont(bold);
        p.setPen(QColor(0x1E, 0x29, 0x3B));
        p.drawText(QRect(10, y, width() - 20, lh), Qt::AlignVCenter, s.title);
        p.setFont(font());
        y += lh;
        int n = 0;
        for (const auto& [value, look] : s.entries) {
            if (++n > 12)
                break;
            const QRect swatch(12, y + (lh - 12) / 2, 12, 12);
            if (look.startsWith(QLatin1String("icon:"))) {
                p.setPen(Qt::NoPen);
                p.setBrush(iconColor(look.mid(5)));
                p.drawEllipse(swatch);
            } else {
                p.setPen(QColor(0x94, 0xA3, 0xB8));
                p.setBrush(QColor::fromString(look));
                p.drawRect(swatch);
            }
            p.setPen(QColor(0x33, 0x41, 0x55));
            p.drawText(QRect(32, y, width() - 40, lh), Qt::AlignVCenter, fm.elidedText(value, Qt::ElideRight, width() - 40));
            y += lh;
        }
    }
}

} // namespace visio
