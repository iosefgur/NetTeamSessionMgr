#include "ui/HelpWindow.h"

#include "ui/Icons.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

namespace visio {

namespace {

constexpr int kMaxImageWidth = 760; // screenshots wider than this are scaled down
constexpr int kSectionRole = Qt::UserRole + 1;

// Enter / Shift+Enter / Esc in the search box.
class SearchKeys : public QObject {
public:
    SearchKeys(HelpWindow* w, QObject* parent) : QObject(parent), m_w(w) {}

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override
    {
        if (ev->type() == QEvent::KeyPress) {
            auto* k = static_cast<QKeyEvent*>(ev);
            if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) {
                if (k->modifiers() & Qt::ShiftModifier)
                    m_w->findPrevious();
                else
                    m_w->findNext();
                return true;
            }
            if (k->key() == Qt::Key_Escape) {
                if (auto* le = qobject_cast<QLineEdit*>(obj); le && !le->text().isEmpty()) {
                    le->clear();
                    return true;
                }
            }
        }
        return QObject::eventFilter(obj, ev);
    }

private:
    HelpWindow* m_w;
};

// docs/USER_MANUAL.html of the checkout this client was built from (frontend/build/...).
QString findHtmlManual()
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int up = 0; up < 5; ++up) {
        const QString candidate = dir.filePath(QStringLiteral("docs/USER_MANUAL.html"));
        if (QFileInfo::exists(candidate))
            return candidate;
        if (!dir.cdUp())
            break;
    }
    return {};
}

} // namespace

HelpWindow::HelpWindow(QWidget* parent, const QString& source)
    : QWidget(parent, Qt::Window)
{
    setWindowTitle(tr("Network Designer Help: User Manual"));
    setWindowIcon(visioIcon(QStringLiteral("help")));
    resize(1150, 800);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // ---- search bar
    auto* bar = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search the manual (Ctrl+F)"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(visioIcon(QStringLiteral("find")), QLineEdit::LeadingPosition);
    m_search->setMinimumWidth(320);
    m_search->installEventFilter(new SearchKeys(this, m_search));
    m_prev = new QToolButton(this);
    m_prev->setArrowType(Qt::UpArrow);
    m_prev->setToolTip(tr("Previous match (Shift+Enter, Shift+F3)"));
    m_next = new QToolButton(this);
    m_next->setArrowType(Qt::DownArrow);
    m_next->setToolTip(tr("Next match (Enter, F3)"));
    m_status = new QLabel(this);
    m_status->setMinimumWidth(240);
    m_openBrowser = new QPushButton(tr("Open in Browser"), this);
    m_openBrowser->setToolTip(tr("Open the manual as a web page (to print it or save it as PDF)"));
    m_htmlFile = findHtmlManual();
    m_openBrowser->setVisible(!m_htmlFile.isEmpty());
    bar->addWidget(m_search, 1);
    bar->addWidget(m_prev);
    bar->addWidget(m_next);
    bar->addWidget(m_status, 1);
    bar->addWidget(m_openBrowser);
    root->addLayout(bar);

    // ---- contents | text
    auto* split = new QSplitter(Qt::Horizontal, this);
    m_tree = new QTreeWidget(split);
    m_tree->setHeaderHidden(true);
    m_tree->setColumnCount(1);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(true);
    m_browser = new QTextBrowser(split);
    m_browser->setOpenLinks(false);
    m_browser->setReadOnly(true);
    QFont f = m_browser->font();
    f.setPointSizeF(qMax(10.0, f.pointSizeF() + 1));
    m_browser->setFont(f);
    m_browser->document()->setDocumentMargin(18);
    split->addWidget(m_tree);
    split->addWidget(m_browser);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({290, 860});
    root->addWidget(split, 1);

    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(250);

    connect(m_search, &QLineEdit::textChanged, m_searchTimer, qOverload<>(&QTimer::start));
    connect(m_searchTimer, &QTimer::timeout, this, &HelpWindow::runSearch);
    connect(m_prev, &QToolButton::clicked, this, &HelpWindow::findPrevious);
    connect(m_next, &QToolButton::clicked, this, &HelpWindow::findNext);
    connect(m_browser, &QTextBrowser::anchorClicked, this, &HelpWindow::onAnchorClicked);
    connect(m_tree, &QTreeWidget::itemClicked, this, &HelpWindow::onTreeItemClicked);
    connect(m_tree, &QTreeWidget::itemActivated, this, &HelpWindow::onTreeItemClicked);
    connect(m_openBrowser, &QPushButton::clicked, this,
            [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_htmlFile)); });

    auto* findKey = new QShortcut(QKeySequence::Find, this);
    connect(findKey, &QShortcut::activated, this, &HelpWindow::focusSearch);
    auto* nextKey = new QShortcut(QKeySequence::FindNext, this);
    connect(nextKey, &QShortcut::activated, this, &HelpWindow::findNext);
    auto* prevKey = new QShortcut(QKeySequence::FindPrevious, this);
    connect(prevKey, &QShortcut::activated, this, &HelpWindow::findPrevious);

    load(source);
    updateHighlights();
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

void HelpWindow::load(const QString& source)
{
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) {
        m_browser->setPlainText(tr("The user manual could not be loaded (%1).").arg(source));
        m_search->setEnabled(false);
        return;
    }
    const QString baseDir = QFileInfo(source).path();
    m_browser->setSearchPaths({baseDir});
    m_browser->setMarkdown(QString::fromUtf8(file.readAll()));
    scaleImages(baseDir);
    buildContents();
    m_loaded = true;
}

void HelpWindow::scaleImages(const QString& baseDir)
{
    QTextDocument* doc = m_browser->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || !frag.charFormat().isImageFormat())
                continue;
            QTextImageFormat fmt = frag.charFormat().toImageFormat();
            const QSize size = QImageReader(QDir(baseDir).filePath(fmt.name())).size();
            if (!size.isValid() || size.width() <= kMaxImageWidth)
                continue;
            fmt.setWidth(kMaxImageWidth);
            fmt.setHeight(double(size.height()) * kMaxImageWidth / size.width());
            QTextCursor c(doc);
            c.setPosition(frag.position());
            c.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
            c.setCharFormat(fmt);
        }
    }
}

QString HelpWindow::slugify(const QString& heading)
{
    static const QRegularExpression notWord(QStringLiteral("[^\\w\\- ]"),
                                            QRegularExpression::UseUnicodePropertiesOption);
    QString s = heading.trimmed().toLower();
    s.remove(notWord);
    s.replace(QLatin1Char(' '), QLatin1Char('-'));
    return s;
}

void HelpWindow::buildContents()
{
    m_tree->clear();
    m_headings.clear();
    QTreeWidgetItem* lastTop = nullptr;
    for (QTextBlock b = m_browser->document()->begin(); b.isValid(); b = b.next()) {
        const int level = b.blockFormat().headingLevel();
        if (level != 2 && level != 3)
            continue;
        Heading h;
        h.level = level;
        h.position = b.position();
        h.text = b.text().trimmed();
        h.anchor = slugify(h.text);
        // The manual's own "Contents" list duplicates the tree: keep it navigable, not listed.
        if (h.anchor != QLatin1String("contents")) {
            QTreeWidgetItem* parentItem = (level == 3 && lastTop) ? lastTop : nullptr;
            h.item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_tree);
            h.item->setText(0, h.text);
            h.item->setToolTip(0, h.text);
            h.item->setData(0, kSectionRole, int(m_headings.size()));
            if (level == 2)
                lastTop = h.item;
        }
        m_headings.append(h);
    }
}

QStringList HelpWindow::anchors() const
{
    QStringList out;
    for (const Heading& h : m_headings)
        out << h.anchor;
    return out;
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

int HelpWindow::sectionIndexAt(int position) const
{
    auto it = std::upper_bound(m_headings.cbegin(), m_headings.cend(), position,
                               [](int pos, const Heading& h) { return pos < h.position; });
    return int(it - m_headings.cbegin()) - 1; // -1: before the first heading
}

QString HelpWindow::currentSection() const
{
    const int i = sectionIndexAt(m_browser->textCursor().position());
    return i >= 0 ? m_headings[i].anchor : QString();
}

void HelpWindow::scrollToPosition(int position)
{
    QTextCursor c(m_browser->document());
    c.setPosition(position);
    m_browser->setTextCursor(c);
    const QRectF r = m_browser->document()->documentLayout()->blockBoundingRect(c.block());
    m_browser->verticalScrollBar()->setValue(int(r.top()));
}

bool HelpWindow::showTopic(const QString& anchorOrTitle)
{
    const QString key = anchorOrTitle.startsWith(QLatin1Char('#')) ? anchorOrTitle.mid(1) : anchorOrTitle;
    const QString slug = slugify(key);
    const Heading* found = nullptr;
    for (const Heading& h : m_headings)
        if (h.anchor == key || h.anchor == slug) {
            found = &h;
            break;
        }
    if (!found)
        for (const Heading& h : m_headings)
            if (h.text.startsWith(key, Qt::CaseInsensitive)) {
                found = &h;
                break;
            }
    if (!found)
        return false;
    scrollToPosition(found->position);
    if (found->item) {
        m_tree->setCurrentItem(found->item);
        m_tree->scrollToItem(found->item);
    }
    return true;
}

void HelpWindow::onAnchorClicked(const QUrl& url)
{
    if (url.scheme().isEmpty() && url.path().isEmpty() && url.hasFragment()) {
        showTopic(url.fragment());
        return;
    }
    if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")
        || url.scheme() == QLatin1String("mailto"))
        QDesktopServices::openUrl(url);
}

void HelpWindow::onTreeItemClicked(QTreeWidgetItem* item)
{
    if (!item)
        return;
    const int index = item->data(0, kSectionRole).toInt();
    if (index < 0 || index >= m_headings.size())
        return;
    // While searching, jump to the first match in that section; otherwise to its heading.
    if (!m_matches.isEmpty()) {
        const int start = m_headings[index].position;
        const int end = index + 1 < m_headings.size() ? m_headings[index + 1].position : INT_MAX;
        for (int i = 0; i < m_matches.size(); ++i) {
            const int p = m_matches[i].selectionStart();
            if (p >= start && p < end) {
                showMatch(i);
                return;
            }
        }
    }
    scrollToPosition(m_headings[index].position);
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

void HelpWindow::focusSearch()
{
    m_search->setFocus();
    m_search->selectAll();
}

void HelpWindow::search(const QString& text)
{
    m_search->blockSignals(true);
    m_search->setText(text);
    m_search->blockSignals(false);
    m_searchTimer->stop();
    runSearch();
}

void HelpWindow::runSearch()
{
    const QString term = m_search->text().simplified();
    m_term = term;
    m_matches.clear();
    m_matchesPerHeading = QList<int>(m_headings.size(), 0);
    m_current = -1;
    if (!term.isEmpty()) {
        QTextDocument* doc = m_browser->document();
        QTextCursor c = doc->find(term, 0);
        while (!c.isNull()) {
            m_matches.append(c);
            const int s = sectionIndexAt(c.selectionStart());
            if (s >= 0)
                ++m_matchesPerHeading[s];
            c = doc->find(term, c);
        }
    }
    updateTreeFilter();
    if (!m_matches.isEmpty()) {
        // Start at the first match after the current reading position.
        const int from = m_browser->textCursor().selectionStart();
        int first = 0;
        for (int i = 0; i < m_matches.size(); ++i)
            if (m_matches[i].selectionStart() >= from) {
                first = i;
                break;
            }
        showMatch(first);
    } else {
        updateHighlights();
    }
}

void HelpWindow::findNext()
{
    if (m_search->text().simplified() != m_term) {
        m_searchTimer->stop();
        runSearch();
        return;
    }
    if (!m_matches.isEmpty())
        showMatch((m_current + 1) % int(m_matches.size()));
}

void HelpWindow::findPrevious()
{
    if (m_search->text().simplified() != m_term) {
        m_searchTimer->stop();
        runSearch();
        return;
    }
    if (!m_matches.isEmpty())
        showMatch((m_current - 1 + int(m_matches.size())) % int(m_matches.size()));
}

void HelpWindow::showMatch(int index)
{
    m_current = index;
    QTextCursor c = m_matches[index];
    m_browser->setTextCursor(c);
    m_browser->ensureCursorVisible();
    const int s = sectionIndexAt(c.selectionStart());
    if (s >= 0 && m_headings[s].item) {
        m_tree->setCurrentItem(m_headings[s].item);
        m_tree->scrollToItem(m_headings[s].item);
    }
    updateHighlights();
}

void HelpWindow::updateHighlights()
{
    QList<QTextEdit::ExtraSelection> sels;
    sels.reserve(m_matches.size());
    for (int i = 0; i < m_matches.size(); ++i) {
        QTextEdit::ExtraSelection sel;
        sel.cursor = m_matches[i];
        sel.format.setBackground(i == m_current ? QColor(0xF9, 0x73, 0x16) : QColor(0xFD, 0xE0, 0x47));
        if (i == m_current)
            sel.format.setForeground(Qt::white);
        sels.append(sel);
    }
    m_browser->setExtraSelections(sels);

    const bool any = !m_matches.isEmpty();
    m_prev->setEnabled(any);
    m_next->setEnabled(any);
    m_status->setText(statusText());
    m_search->setStyleSheet(!m_term.isEmpty() && !any
                                ? QStringLiteral("QLineEdit { background: #FEE2E2; }")
                                : QString());
}

QString HelpWindow::statusText() const
{
    if (m_term.isEmpty())
        return {};
    if (m_matches.isEmpty())
        return tr("No matches");
    const int sections = int(std::count_if(m_matchesPerHeading.cbegin(), m_matchesPerHeading.cend(),
                                           [](int n) { return n > 0; }));
    return tr("%1 of %2 matches in %3 section(s)").arg(m_current + 1).arg(m_matches.size()).arg(sections);
}

void HelpWindow::updateTreeFilter()
{
    const bool filtering = !m_term.isEmpty();
    for (int i = 0; i < m_headings.size(); ++i) {
        QTreeWidgetItem* item = m_headings[i].item;
        if (!item)
            continue;
        const int own = filtering ? m_matchesPerHeading.value(i) : 0;
        int total = own;
        if (filtering && m_headings[i].level == 2)
            for (int j = i + 1; j < m_headings.size() && m_headings[j].level > 2; ++j)
                total += m_matchesPerHeading.value(j);
        item->setText(0, filtering && total > 0
                             ? tr("%1  (%2)").arg(m_headings[i].text).arg(total)
                             : m_headings[i].text);
        item->setHidden(filtering && total == 0);
        QFont f = item->font(0);
        f.setBold(filtering && own > 0);
        item->setFont(0, f);
    }
    if (filtering)
        m_tree->expandAll();
    else
        m_tree->collapseAll();
}

} // namespace visio
