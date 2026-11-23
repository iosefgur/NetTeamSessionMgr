#include "ui/ConnectDialog.h"

#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/ObjectSearch.h"
#include "model/Pages.h"
#include "ui/Icons.h"

#include <QCollator>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace visio {

namespace {
constexpr int kListLimit = 500;

QString details(const VisioNodeItem* n)
{
    QStringList parts{n->shapeName()};
    const QJsonObject data = n->properties().value(QStringLiteral("data")).toObject();
    for (const char* key : {"type", "vendor", "ip_address", "hostname"}) {
        const QString v = data.value(QLatin1String(key)).toVariant().toString();
        if (!v.isEmpty() && !parts.contains(v))
            parts.append(v);
    }
    return parts.join(QStringLiteral(" · "));
}
} // namespace

ConnectDialog::ConnectDialog(VisioScene* scene, const QString& sourceId, QWidget* parent, Purpose purpose,
                             const QString& current)
    : QDialog(parent)
    , m_scene(scene)
    , m_source(sourceId)
    , m_purpose(purpose)
    , m_current(current)
    , m_filter(new QLineEdit(this))
    , m_list(new QListWidget(this))
    , m_count(new QLabel(this))
{
    const VisioNodeItem* source = scene->node(sourceId);
    const bool link = purpose == Purpose::LinkTarget;
    if (link)
        setWindowTitle(tr("Link \"%1\" to...").arg(source ? source->label() : QString()));
    else
        setWindowTitle(tr("Connect \"%1\" to...").arg(source ? source->label() : QString()));
    resize(460, 520);
    m_filter->setPlaceholderText(tr("Type a name or a property value (vendor, IP, ...)"));
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(visioIcon(QStringLiteral("find")), QLineEdit::LeadingPosition);
    m_filter->installEventFilter(this);
    m_list->setUniformItemSizes(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(link ? tr("Link") : tr("Connect"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ConnectDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_filter, &QLineEdit::textChanged, this, &ConnectDialog::refill);
    connect(m_list, &QListWidget::itemDoubleClicked, this, &ConnectDialog::accept);
    // Up/Down in the search box move through the list; Enter connects.
    connect(m_filter, &QLineEdit::returnPressed, this, &ConnectDialog::accept);

    auto* layout = new QVBoxLayout(this);
    if (link && scene->pages()) {
        // Page box: "All pages" + every page in display order. Changing a link opens on
        // the present target's page, so the shapes around it are listed.
        m_page = new QComboBox(this);
        m_page->addItem(tr("All pages"), QString());
        for (const Page& p : scene->pages()->pages())
            m_page->addItem(p.name, p.id);
        if (!current.isEmpty())
            setPageFilter(scene->pageOfObject(current));
        auto* pageRow = new QHBoxLayout;
        auto* pageLabel = new QLabel(tr("&Page:"), this);
        pageLabel->setBuddy(m_page);
        pageRow->addWidget(pageLabel);
        pageRow->addWidget(m_page, 1);
        layout->addLayout(pageRow);
        connect(m_page, &QComboBox::currentIndexChanged, this, &ConnectDialog::refill);
    }
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_count);
    layout->addWidget(buttons);
    refill();
    m_filter->setFocus();
}

void ConnectDialog::refill()
{
    const QString q = m_filter->text().trimmed();
    SearchOptions opt;
    QVector<const VisioNodeItem*> matches;
    const bool link = m_purpose == Purpose::LinkTarget;
    const QString page = pageFilter();
    for (const VisioNodeItem* n : m_scene->allNodes()) {
        if (n->id() == m_source)
            continue;
        if (!page.isEmpty() && m_scene->pageOfObject(n->id()) != page)
            continue;
        if (!link && !n->isVisible()) // connectors: the page being shown (no cross-page connectors)
            continue;
        if (q.isEmpty() || !searchObject(n->label(), n->properties(), q, opt).isEmpty())
            matches.append(n);
    }
    QCollator natural; // "SW-2" before "SW-10"
    natural.setNumericMode(true);
    natural.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(matches.begin(), matches.end(), [&natural](const VisioNodeItem* a, const VisioNodeItem* b) {
        return natural.compare(a->label(), b->label()) < 0;
    });
    m_list->setUpdatesEnabled(false);
    m_list->clear();
    for (int i = 0; i < matches.size() && i < kListLimit; ++i) {
        const VisioNodeItem* n = matches[i];
        QString text = details(n);
        if (link && m_scene->pages()) // where the target is
            text += QStringLiteral(" · ") + m_scene->pages()->nameOf(m_scene->pageOfObject(n->id()));
        auto* item = new QListWidgetItem(QStringLiteral("%1    —  %2").arg(n->label(), text), m_list);
        item->setData(Qt::UserRole, n->id());
        item->setIcon(visioIcon(link ? QStringLiteral("link") : QStringLiteral("item_add")));
        if (!m_current.isEmpty() && n->id() == m_current)
            m_list->setCurrentItem(item);
    }
    m_list->setUpdatesEnabled(true);
    if (m_list->count() > 0 && !m_list->currentItem())
        m_list->setCurrentRow(0);
    m_count->setText(matches.size() > kListLimit
                         ? tr("%1 shapes match - first %2 listed; type more to narrow down").arg(matches.size()).arg(kListLimit)
                         : tr("%n shape(s)", nullptr, int(matches.size())));
}

QString ConnectDialog::pageFilter() const { return m_page ? m_page->currentData().toString() : QString(); }

void ConnectDialog::setPageFilter(const QString& pageId)
{
    if (!m_page)
        return;
    const int index = m_page->findData(pageId);
    m_page->setCurrentIndex(index < 0 ? 0 : index); // unknown page: All pages
}

bool ConnectDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
            QCoreApplication::sendEvent(m_list, event);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void ConnectDialog::accept()
{
    const QListWidgetItem* item = m_list->currentItem();
    if (!item)
        return;
    m_target = item->data(Qt::UserRole).toString();
    QDialog::accept();
}

} // namespace visio
