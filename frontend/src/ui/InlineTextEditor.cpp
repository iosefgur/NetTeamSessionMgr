#include "ui/InlineTextEditor.h"

#include <QKeyEvent>
#include <QPainter>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextOption>

namespace visio {

InlineTextEditor::InlineTextEditor(const QString& text, const QRectF& sceneRect, const QFont& font, bool selectAll)
{
    setFont(font);
    setPlainText(text);
    setTextInteractionFlags(Qt::TextEditorInteraction);
    setTextWidth(std::max(60.0, sceneRect.width() - 8.0));
    QTextOption option = document()->defaultTextOption();
    option.setAlignment(Qt::AlignHCenter);
    document()->setDefaultTextOption(option);
    setPos(sceneRect.left() + 4.0, sceneRect.center().y() - boundingRect().height() / 2.0);
    setZValue(1e6); // above everything
    QTextCursor c = textCursor();
    if (selectAll)
        c.select(QTextCursor::Document);
    else
        c.movePosition(QTextCursor::End);
    setTextCursor(c);
}

void InlineTextEditor::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
    painter->save();
    painter->setPen(QPen(QColor(0x25, 0x63, 0xEB), 0)); // cosmetic
    painter->setBrush(QColor(255, 255, 255, 240));
    painter->drawRect(boundingRect().adjusted(-2, -1, 2, 1));
    painter->restore();
    QGraphicsTextItem::paint(painter, option, widget);
}

bool InlineTextEditor::sceneEvent(QEvent* event)
{
    // Editing keys belong to the text, not to the drawing's shortcuts (nudge,
    // Delete, Copy / Paste / Undo of shapes, Select All).
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QGraphicsTextItem::sceneEvent(event);
}

void InlineTextEditor::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        finish(false);
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        !(event->modifiers() & Qt::ShiftModifier)) {
        finish(true);
        return;
    }
    QGraphicsTextItem::keyPressEvent(event);
}

void InlineTextEditor::focusOutEvent(QFocusEvent* event)
{
    QGraphicsTextItem::focusOutEvent(event);
    finish(true); // clicking elsewhere keeps the text, like Visio
}

void InlineTextEditor::finish(bool commit)
{
    if (m_finished)
        return;
    m_finished = true;
    if (commit)
        emit committed(toPlainText());
    else
        emit cancelled();
}

} // namespace visio
