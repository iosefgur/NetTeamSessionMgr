#include "ui/StencilPalette.h"

#include "model/LibraryHistory.h"
#include "model/StencilLibrary.h"
#include "net/SyncClient.h"
#include "ui/Icons.h"
#include "ui/StencilItemDialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QToolBar>
#include <QUndoStack>
#include <QUuid>
#include <QVBoxLayout>

namespace visio {

namespace {
QString newUuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QJsonObject clipboardPayload()
{
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasFormat(QString::fromLatin1(kLibraryClipMimeType)))
        return {};
    return QJsonDocument::fromJson(mime->data(QString::fromLatin1(kLibraryClipMimeType))).object();
}
} // namespace

// ---------------------------------------------------------------------------
// StencilTree
// ---------------------------------------------------------------------------

StencilTree::StencilTree(QWidget* parent)
    : QTreeWidget(parent)
{
    setHeaderHidden(true);
    setColumnCount(1);
    setIconSize(QSize(32, 32));
    setIndentation(12);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setAnimated(true);
    setUniformRowHeights(false);
    setContextMenuPolicy(Qt::CustomContextMenu);
}

QStringList StencilTree::mimeTypes() const { return {QString::fromLatin1(kStencilMimeType)}; }

QMimeData* StencilTree::mimeData(const QList<QTreeWidgetItem*>& items) const
{
    if (items.isEmpty() || items.first()->data(0, StencilPalette::KindRole).toInt() != StencilPalette::ItemKind)
        return nullptr;
    auto* mime = new QMimeData(); // ownership passes to QDrag
    mime->setData(QString::fromLatin1(kStencilMimeType),
                  items.first()->data(0, StencilPalette::ItemJsonRole).toByteArray());
    return mime;
}

// ---------------------------------------------------------------------------
// StencilPalette
// ---------------------------------------------------------------------------

StencilPalette::StencilPalette(StencilLibrary* library, SyncClient* sync, QWidget* parent)
    : QWidget(parent)
    , m_library(library)
    , m_sync(sync)
    , m_history(new LibraryHistory(library, sync, this))
    , m_tree(new StencilTree(this))
    , m_search(new QLineEdit(this))
{
    m_search->setPlaceholderText(tr("Search shapes"));
    m_search->setClearButtonEnabled(true);

    auto* bar = new QToolBar(this);
    bar->setIconSize(QSize(18, 18));
    auto mk = [this, bar](const QString& icon, const QString& text, const QKeySequence& key, auto slot) {
        auto* a = new QAction(visioIcon(icon), text, this);
        if (!key.isEmpty()) {
            a->setShortcut(key);
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut); // don't steal canvas shortcuts
        }
        connect(a, &QAction::triggered, this, slot);
        addAction(a);
        bar->addAction(a);
        return a;
    };
    m_newCategory = mk(QStringLiteral("category_add"), tr("New Category"), QKeySequence(), &StencilPalette::newCategory);
    m_newItem = mk(QStringLiteral("item_add"), tr("New Item"), QKeySequence(Qt::Key_Insert), &StencilPalette::newItem);
    m_edit = mk(QStringLiteral("edit"), tr("Rename / Edit"), QKeySequence(Qt::Key_F2), &StencilPalette::editSelected);
    m_delete = mk(QStringLiteral("delete"), tr("Delete"), QKeySequence::Delete, &StencilPalette::deleteSelected);
    bar->addSeparator();
    m_copy = mk(QStringLiteral("copy"), tr("Copy"), QKeySequence::Copy, &StencilPalette::copySelected);
    m_paste = mk(QStringLiteral("paste"), tr("Paste"), QKeySequence::Paste, &StencilPalette::paste);
    bar->addSeparator();
    // No shortcuts here: Ctrl+Z / Ctrl+Y are routed by MainWindow to whichever
    // history has the focus (two actions on one key would be ambiguous).
    m_undo = mk(QStringLiteral("undo"), tr("Undo Library Change"), QKeySequence(), &StencilPalette::undoLibrary);
    m_redo = mk(QStringLiteral("redo"), tr("Redo Library Change"), QKeySequence(), &StencilPalette::redoLibrary);
    connect(m_history, &LibraryHistory::availabilityChanged, this, &StencilPalette::updateActions);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_search);
    layout->addWidget(bar);
    layout->addWidget(m_tree, 1);
    setMinimumWidth(200);

    connect(m_library, &StencilLibrary::changed, this, &StencilPalette::rebuild);
    connect(m_search, &QLineEdit::textChanged, this, &StencilPalette::applyFilter);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &StencilPalette::updateActions);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it) {
        if (it && it->data(0, KindRole).toInt() == ItemKind)
            editSelected();
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this,
            [this](QTreeWidgetItem* it) { m_collapsed.insert(it->data(0, IdRole).toString()); });
    connect(m_tree, &QTreeWidget::itemExpanded, this,
            [this](QTreeWidgetItem* it) { m_collapsed.remove(it->data(0, IdRole).toString()); });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &StencilPalette::showContextMenu);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &StencilPalette::updateActions);

    rebuild();
}

void StencilPalette::rebuild()
{
    QString selectedId;
    if (QTreeWidgetItem* cur = m_tree->currentItem())
        selectedId = cur->data(0, IdRole).toString();

    m_tree->clear();
    QFont catFont = m_tree->font();
    catFont.setBold(true);
    for (const StencilCategory& cat : m_library->categories()) {
        auto* catItem = new QTreeWidgetItem(m_tree); // owned by the tree
        catItem->setText(0, cat.name);
        catItem->setFont(0, catFont);
        catItem->setData(0, IdRole, cat.id);
        catItem->setData(0, KindRole, CategoryKind);
        catItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        catItem->setToolTip(0, tr("%n item(s)", nullptr, static_cast<int>(cat.items.size())));
        for (const StencilItem& it : cat.items) {
            auto* row = new QTreeWidgetItem(catItem);
            row->setText(0, it.name);
            row->setIcon(0, StencilItemDialog::shapeIcon(it.shape));
            row->setData(0, IdRole, it.id);
            row->setData(0, KindRole, ItemKind);
            row->setData(0, ItemJsonRole, QJsonDocument(it.toJson()).toJson(QJsonDocument::Compact));
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
            QStringList tip{tr("%1 (%2)").arg(it.name, StencilItemDialog::shapeTitle(it.shape))};
            for (auto p = it.properties.constBegin(); p != it.properties.constEnd(); ++p)
                tip.append(QStringLiteral("  %1").arg(p.key()));
            tip.append(tr("Drag onto the drawing; double-click to edit."));
            row->setToolTip(0, tip.join(QLatin1Char('\n')));
            if (it.id == selectedId)
                m_tree->setCurrentItem(row);
        }
        catItem->setExpanded(!m_collapsed.contains(cat.id));
        if (cat.id == selectedId)
            m_tree->setCurrentItem(catItem);
    }
    applyFilter();
    updateActions();
}

void StencilPalette::applyFilter()
{
    const QString needle = m_search->text().trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* cat = m_tree->topLevelItem(i);
        const bool catMatch = needle.isEmpty() || cat->text(0).contains(needle, Qt::CaseInsensitive);
        int visible = 0;
        for (int j = 0; j < cat->childCount(); ++j) {
            QTreeWidgetItem* it = cat->child(j);
            const bool show = catMatch || it->text(0).contains(needle, Qt::CaseInsensitive);
            it->setHidden(!show);
            visible += show ? 1 : 0;
        }
        cat->setHidden(!catMatch && visible == 0);
        if (!needle.isEmpty() && visible > 0)
            cat->setExpanded(true);
    }
}

void StencilPalette::updateActions()
{
    const QTreeWidgetItem* cur = m_tree->currentItem();
    const bool online = m_sync && m_sync->isConnected();
    m_newCategory->setEnabled(online);
    m_newItem->setEnabled(online && !m_library->categories().isEmpty());
    m_edit->setEnabled(online && cur);
    m_delete->setEnabled(online && cur);
    m_copy->setEnabled(cur != nullptr);
    m_paste->setEnabled(online && !clipboardPayload().isEmpty());
    const QUndoStack* stack = m_history->stack();
    m_undo->setEnabled(online && m_history->canUndo());
    m_redo->setEnabled(online && m_history->canRedo());
    m_undo->setToolTip(stack->canUndo() ? tr("Undo %1 (Shapes library)").arg(stack->undoText())
                                        : tr("Undo library change"));
    m_redo->setToolTip(stack->canRedo() ? tr("Redo %1 (Shapes library)").arg(stack->redoText())
                                        : tr("Redo library change"));
}

bool StencilPalette::confirm(const QString& title, const QString& question)
{
    return QMessageBox::question(this, title, question, QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) ==
           QMessageBox::Yes;
}

void StencilPalette::undoLibrary()
{
    if (!m_history->canUndo())
        return;
    const QString text = m_history->stack()->undoText();
    if (confirm(tr("Undo"), tr("Undo \"%1\" in the Shapes library?").arg(text)))
        m_history->undo();
}

void StencilPalette::redoLibrary()
{
    if (!m_history->canRedo())
        return;
    const QString text = m_history->stack()->redoText();
    if (confirm(tr("Redo"), tr("Redo \"%1\" in the Shapes library?").arg(text)))
        m_history->redo();
}

QString StencilPalette::selectedCategoryId() const
{
    const QTreeWidgetItem* cur = m_tree->currentItem();
    if (!cur)
        return m_library->categories().isEmpty() ? QString() : m_library->categories().first().id;
    if (cur->data(0, KindRole).toInt() == CategoryKind)
        return cur->data(0, IdRole).toString();
    return cur->parent() ? cur->parent()->data(0, IdRole).toString() : QString();
}

void StencilPalette::newCategory()
{
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, tr("New Category"), tr("Category name:"), QLineEdit::Normal, tr("My Shapes"), &ok)
            .trimmed();
    if (!ok || name.isEmpty())
        return;
    const StencilCategory cat{newUuid(), name.left(128), m_library->nextCategoryOrder(), 0, {}};
    if (!confirm(tr("New Category"), tr("Create category \"%1\"?").arg(cat.name)))
        return;
    m_history->submit(new LibraryCommand(LibraryCommand::Category, cat.id, {}, cat.toJson(true),
                                         tr("New Category \"%1\"").arg(cat.name)));
}

void StencilPalette::newItem()
{
    StencilItem item;
    item.id = newUuid();
    item.categoryId = selectedCategoryId();
    item.name = tr("New Shape");
    item.shape = QStringLiteral("rectangle");
    StencilItemDialog dlg(item, m_library->categories(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    StencilItem out = dlg.result();
    out.sortOrder = m_library->nextItemOrder(out.categoryId);
    const StencilCategory* cat = m_library->category(out.categoryId);
    if (!confirm(tr("New Shape"),
                 tr("Add shape \"%1\" to category \"%2\"?").arg(out.name, cat ? cat->name : QString())))
        return;
    m_history->submit(new LibraryCommand(LibraryCommand::Item, out.id, {}, out.toJson(),
                                         tr("New Shape \"%1\"").arg(out.name)));
}

void StencilPalette::editSelected()
{
    const QTreeWidgetItem* cur = m_tree->currentItem();
    if (!cur)
        return;
    const QString id = cur->data(0, IdRole).toString();
    if (cur->data(0, KindRole).toInt() == CategoryKind) {
        const StencilCategory* cat = m_library->category(id);
        if (!cat)
            return;
        const QJsonObject before = m_history->categoryState(id); // detects changes while the dialog is open
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename Category"), tr("Category name:"),
                                                   QLineEdit::Normal, cat->name, &ok)
                                 .trimmed();
        cat = m_library->category(id); // the library may have been reloaded meanwhile
        if (!ok || name.isEmpty() || !cat || name == cat->name)
            return;
        const QString oldName = cat->name;
        if (!confirm(tr("Rename Category"),
                     tr("Rename category \"%1\" to \"%2\"?").arg(oldName, name.left(128))))
            return;
        QJsonObject after = before;
        after.insert(QStringLiteral("name"), name.left(128));
        m_history->submit(new LibraryCommand(LibraryCommand::Category, id, before, after,
                                             tr("Rename Category \"%1\"").arg(oldName)));
        return;
    }
    const StencilItem* found = m_library->item(id);
    if (!found)
        return;
    const StencilItem original = *found;
    const QJsonObject before = m_history->itemState(id); // detects changes while the dialog is open
    StencilItemDialog dlg(original, m_library->categories(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QJsonObject after = dlg.result().toJson();
    if (after == before)
        return; // nothing changed
    if (!confirm(tr("Edit Shape"), tr("Save the changes to shape \"%1\"?").arg(original.name)))
        return;
    m_history->submit(new LibraryCommand(LibraryCommand::Item, id, before, after,
                                         tr("Edit Shape \"%1\"").arg(original.name)));
}

void StencilPalette::deleteSelected()
{
    const QTreeWidgetItem* cur = m_tree->currentItem();
    if (!cur)
        return;
    const QString id = cur->data(0, IdRole).toString();
    const bool isCategory = cur->data(0, KindRole).toInt() == CategoryKind;
    const QString question = isCategory
                                 ? tr("Delete category \"%1\" and all %2 of its items?")
                                       .arg(cur->text(0))
                                       .arg(cur->childCount())
                                 : tr("Delete item \"%1\"?").arg(cur->text(0));
    if (!confirm(tr("Delete"), question)) // the one confirmation for deletes
        return;
    const LibraryCommand::Kind kind = isCategory ? LibraryCommand::Category : LibraryCommand::Item;
    m_history->submit(new LibraryCommand(kind, id, m_history->state(kind, id), {},
                                         isCategory ? tr("Delete Category \"%1\"").arg(cur->text(0))
                                                    : tr("Delete Shape \"%1\"").arg(cur->text(0))));
}

void StencilPalette::copySelected()
{
    const QTreeWidgetItem* cur = m_tree->currentItem();
    if (!cur)
        return;
    const QString id = cur->data(0, IdRole).toString();
    QJsonObject payload;
    if (cur->data(0, KindRole).toInt() == CategoryKind) {
        const StencilCategory* cat = m_library->category(id);
        if (!cat)
            return;
        payload = QJsonObject{{QStringLiteral("kind"), QStringLiteral("category")},
                              {QStringLiteral("category"), cat->toJson(true)}};
    } else {
        const StencilItem* it = m_library->item(id);
        if (!it)
            return;
        payload = QJsonObject{{QStringLiteral("kind"), QStringLiteral("item")}, {QStringLiteral("item"), it->toJson()}};
    }
    auto* mime = new QMimeData(); // ownership passes to the clipboard
    const QByteArray json = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    mime->setData(QString::fromLatin1(kLibraryClipMimeType), json);
    mime->setText(QString::fromUtf8(json));
    QApplication::clipboard()->setMimeData(mime);
}

void StencilPalette::paste()
{
    const QJsonObject payload = clipboardPayload();
    const QString kind = payload.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("category")) {
        StencilCategory cat = StencilCategory::fromJson(payload.value(QStringLiteral("category")).toObject());
        cat.id = newUuid();
        cat.name = tr("%1 (copy)").arg(cat.name).left(128);
        cat.sortOrder = m_library->nextCategoryOrder();
        for (StencilItem& it : cat.items) {
            it.id = newUuid();
            it.categoryId.clear(); // implied by the enclosing category
        }
        if (!confirm(tr("Paste"), tr("Paste category \"%1\" with %n shape(s)?", nullptr, int(cat.items.size()))
                                      .arg(cat.name)))
            return;
        m_history->submit(new LibraryCommand(LibraryCommand::Category, cat.id, {}, cat.toJson(true),
                                             tr("Paste Category \"%1\"").arg(cat.name)));
    } else if (kind == QLatin1String("item")) {
        StencilItem it = StencilItem::fromJson(payload.value(QStringLiteral("item")).toObject());
        const QString target = selectedCategoryId();
        if (target.isEmpty()) {
            QMessageBox::information(this, tr("Paste"), tr("Create a category first."));
            return;
        }
        if (it.categoryId == target)
            it.name = tr("%1 (copy)").arg(it.name).left(128);
        it.id = newUuid();
        it.categoryId = target;
        it.sortOrder = m_library->nextItemOrder(target);
        const StencilCategory* cat = m_library->category(target);
        if (!confirm(tr("Paste"), tr("Paste shape \"%1\" into category \"%2\"?").arg(it.name, cat ? cat->name : QString())))
            return;
        m_history->submit(new LibraryCommand(LibraryCommand::Item, it.id, {}, it.toJson(),
                                             tr("Paste Shape \"%1\"").arg(it.name)));
    }
}

void StencilPalette::showContextMenu(const QPoint& pos)
{
    if (QTreeWidgetItem* it = m_tree->itemAt(pos))
        m_tree->setCurrentItem(it);
    updateActions();
    QMenu menu(this);
    menu.addAction(m_newCategory);
    menu.addAction(m_newItem);
    menu.addSeparator();
    menu.addAction(m_edit);
    menu.addAction(m_delete);
    menu.addSeparator();
    menu.addAction(m_copy);
    menu.addAction(m_paste);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace visio
