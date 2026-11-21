#include "ui/Ribbon.h"

#include <QAction>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace visio {

namespace {

// Visio brand blue for the title strip / tab row, light grey ribbon body.
const char* kRibbonStyle = R"(
#RibbonTitleStrip, #RibbonTabRow { background: #3955A3; }
#RibbonTitleStrip QLabel { color: white; }
#RibbonDocTitle { font-size: 9pt; }
#RibbonQat QToolButton { border: none; padding: 3px; border-radius: 2px; }
#RibbonQat QToolButton:hover { background: rgba(255,255,255,0.22); }
#RibbonQat QToolButton:pressed { background: rgba(255,255,255,0.35); }
#RibbonQat QToolButton:disabled { background: transparent; }
#RibbonFileButton { color: white; background: #2A4385; border: none; padding: 5px 18px; font-size: 9pt; }
#RibbonFileButton:hover { background: #22386F; }
#RibbonFileButton::menu-indicator { image: none; width: 0; }
#RibbonTabRow QTabBar { background: transparent; }
#RibbonTabRow QTabBar::tab { color: white; background: transparent; border: none; padding: 5px 16px;
                             margin-top: 2px; font-size: 9pt; }
#RibbonTabRow QTabBar::tab:hover:!selected { background: #4B66B0; }
#RibbonTabRow QTabBar::tab:selected { color: #2A4385; background: #F3F3F3; }
#RibbonBody { background: #F3F3F3; border-bottom: 1px solid #D4D4D4; }
#RibbonBody QToolButton { border: 1px solid transparent; border-radius: 2px; padding: 2px; background: transparent; }
#RibbonBody QToolButton:hover { background: #E1E9F7; border-color: #C5D3EE; }
#RibbonBody QToolButton:pressed, #RibbonBody QToolButton:checked { background: #C5D3EE; border-color: #A3B9E3; }
#RibbonBody QToolButton:disabled { color: #A0A0A0; }
#RibbonGroupTitle { color: #666666; font-size: 8pt; }
#RibbonGroupSeparator { color: #D4D4D4; }
)";

QToolButton* makeButton(QAction* action, Qt::ToolButtonStyle style, int iconPx, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setDefaultAction(action);
    b->setToolButtonStyle(style);
    b->setIconSize(QSize(iconPx, iconPx));
    b->setAutoRaise(true);
    return b;
}

} // namespace

// ---------------------------------------------------------------------------
// RibbonGroup
// ---------------------------------------------------------------------------

RibbonGroup::RibbonGroup(const QString& title, QWidget* parent)
    : QWidget(parent)
{
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* column = new QVBoxLayout;
    column->setContentsMargins(4, 2, 4, 1);
    column->setSpacing(0);
    m_content = new QHBoxLayout;
    m_content->setSpacing(2);
    m_content->setContentsMargins(0, 0, 0, 0);
    column->addLayout(m_content, 1);
    auto* caption = new QLabel(title, this);
    caption->setObjectName(QStringLiteral("RibbonGroupTitle"));
    caption->setAlignment(Qt::AlignHCenter | Qt::AlignBottom);
    column->addWidget(caption);
    outer->addLayout(column);

    auto* sep = new QFrame(this);
    sep->setObjectName(QStringLiteral("RibbonGroupSeparator"));
    sep->setFrameShape(QFrame::VLine);
    sep->setFrameShadow(QFrame::Plain);
    outer->addWidget(sep);
}

QToolButton* RibbonGroup::addLargeAction(QAction* action)
{
    QToolButton* b = makeButton(action, Qt::ToolButtonTextUnderIcon, 32, this);
    b->setMinimumWidth(48);
    b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_content->addWidget(b);
    return b;
}

QToolButton* RibbonGroup::addLargeMenu(const QIcon& icon, const QString& text, QMenu* menu)
{
    auto* b = new QToolButton(this);
    b->setIcon(icon);
    b->setText(text);
    b->setMenu(menu);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setIconSize(QSize(32, 32));
    b->setAutoRaise(true);
    b->setMinimumWidth(48);
    b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_content->addWidget(b);
    return b;
}

void RibbonGroup::addSmallActions(const QList<QAction*>& actions)
{
    for (int i = 0; i < actions.size(); i += 3) {
        auto* col = new QVBoxLayout;
        col->setSpacing(0);
        col->setContentsMargins(0, 0, 0, 0);
        for (int j = i; j < qMin(i + 3, int(actions.size())); ++j) {
            QToolButton* b = makeButton(actions[j], Qt::ToolButtonTextBesideIcon, 16, this);
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            col->addWidget(b);
        }
        col->addStretch();
        m_content->addLayout(col);
    }
}

QToolButton* RibbonGroup::iconButton(QAction* action, QWidget* parent)
{
    return makeButton(action, Qt::ToolButtonIconOnly, 20, parent);
}

void RibbonGroup::addRows(const QList<QList<QWidget*>>& rows)
{
    auto* col = new QVBoxLayout;
    col->setContentsMargins(0, 2, 0, 0);
    col->setSpacing(3);
    for (const QList<QWidget*>& r : rows) {
        auto* row = new QHBoxLayout;
        row->setSpacing(1);
        for (QWidget* w : r) {
            w->setParent(this);
            row->addWidget(w);
        }
        row->addStretch();
        col->addLayout(row);
    }
    col->addStretch();
    m_content->addLayout(col);
}

void RibbonGroup::addIconRow(const QList<QAction*>& actions)
{
    auto* col = new QVBoxLayout;
    col->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->setSpacing(1);
    for (QAction* a : actions)
        row->addWidget(makeButton(a, Qt::ToolButtonIconOnly, 20, this));
    col->addLayout(row);
    col->addStretch();
    m_content->addLayout(col);
}

// ---------------------------------------------------------------------------
// Ribbon
// ---------------------------------------------------------------------------

Ribbon::Ribbon(QWidget* parent)
    : QWidget(parent)
{
    setStyleSheet(QString::fromLatin1(kRibbonStyle));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Title strip with the Quick Access Toolbar.
    auto* strip = new QWidget(this);
    strip->setObjectName(QStringLiteral("RibbonTitleStrip"));
    strip->setAttribute(Qt::WA_StyledBackground);
    auto* stripLayout = new QHBoxLayout(strip);
    stripLayout->setContentsMargins(6, 2, 10, 2);
    auto* qat = new QWidget(strip);
    qat->setObjectName(QStringLiteral("RibbonQat"));
    m_quickAccess = new QHBoxLayout(qat);
    m_quickAccess->setContentsMargins(0, 0, 0, 0);
    m_quickAccess->setSpacing(2);
    stripLayout->addWidget(qat);
    stripLayout->addStretch(1);
    m_title = new QLabel(strip);
    m_title->setObjectName(QStringLiteral("RibbonDocTitle"));
    stripLayout->addWidget(m_title);
    stripLayout->addStretch(1);
    m_user = new QLabel(strip);
    stripLayout->addWidget(m_user);
    root->addWidget(strip);

    // Tab row: File (drop-down) + page tabs.
    auto* tabRow = new QWidget(this);
    tabRow->setObjectName(QStringLiteral("RibbonTabRow"));
    tabRow->setAttribute(Qt::WA_StyledBackground);
    auto* tabLayout = new QHBoxLayout(tabRow);
    tabLayout->setContentsMargins(0, 0, 0, 0);
    tabLayout->setSpacing(0);
    m_fileButton = new QToolButton(tabRow);
    m_fileButton->setObjectName(QStringLiteral("RibbonFileButton"));
    m_fileButton->setText(tr("File"));
    m_fileMenu = new QMenu(m_fileButton);
    m_fileButton->setMenu(m_fileMenu);
    m_fileButton->setPopupMode(QToolButton::InstantPopup);
    tabLayout->addWidget(m_fileButton, 0, Qt::AlignBottom);
    m_tabs = new QTabBar(tabRow);
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    tabLayout->addWidget(m_tabs, 0, Qt::AlignBottom);
    tabLayout->addStretch(1);
    m_tabRowLayout = tabLayout;
    root->addWidget(tabRow);

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("RibbonBody"));
    m_pages->setAttribute(Qt::WA_StyledBackground);
    m_pages->setFixedHeight(92);
    root->addWidget(m_pages);
    connect(m_tabs, &QTabBar::currentChanged, m_pages, &QStackedWidget::setCurrentIndex);
}

void Ribbon::addQuickAccessAction(QAction* action)
{
    auto* b = new QToolButton(m_quickAccess->parentWidget());
    b->setDefaultAction(action);
    b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    b->setIconSize(QSize(18, 18));
    b->setAutoRaise(true);
    // The QAT sits on the blue strip: show a white glyph, dimmed when disabled.
    const QIcon white = tinted(action->icon(), Qt::white);
    const QIcon dim = tinted(action->icon(), QColor(255, 255, 255, 110));
    QIcon icon;
    for (const QSize& s : white.availableSizes()) {
        icon.addPixmap(white.pixmap(s), QIcon::Normal);
        icon.addPixmap(dim.pixmap(s), QIcon::Disabled);
    }
    b->setIcon(icon);
    // setDefaultAction resets the icon whenever the action changes; keep ours.
    connect(action, &QAction::changed, b, [b, icon] { b->setIcon(icon); });
    m_quickAccess->addWidget(b);
}

void Ribbon::setDocumentTitle(const QString& title) { m_title->setText(title); }
void Ribbon::setUserText(const QString& text) { m_user->setText(text); }

int Ribbon::addTab(const QString& title)
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QHBoxLayout(page);
    layout->setContentsMargins(4, 2, 4, 0);
    layout->setSpacing(0);
    layout->addStretch(1);
    m_pages->addWidget(page);
    return m_tabs->addTab(title);
}

QToolButton* Ribbon::addTabRowAction(QAction* action)
{
    auto* b = new QToolButton(m_tabRowLayout->parentWidget());
    b->setDefaultAction(action);
    b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    b->setIconSize(QSize(18, 18));
    b->setAutoRaise(true);
    m_tabRowLayout->addWidget(b, 0, Qt::AlignVCenter);
    m_tabRowLayout->addSpacing(6);
    return b;
}

RibbonGroup* Ribbon::addGroup(int tab, const QString& title)
{
    QWidget* page = m_pages->widget(tab);
    auto* layout = static_cast<QHBoxLayout*>(page->layout());
    auto* group = new RibbonGroup(title, page);
    layout->insertWidget(layout->count() - 1, group); // before the trailing stretch
    return group;
}

QIcon Ribbon::tinted(const QIcon& icon, const QColor& color)
{
    QIcon out;
    QList<QSize> sizes = icon.availableSizes();
    if (sizes.isEmpty())
        sizes << QSize(48, 48);
    for (const QSize& s : sizes) {
        QPixmap pm = icon.pixmap(s);
        QPainter p(&pm);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(pm.rect(), color);
        p.end();
        out.addPixmap(pm);
    }
    return out;
}

} // namespace visio
