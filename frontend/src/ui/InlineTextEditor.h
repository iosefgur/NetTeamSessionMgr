#pragma once
// In-place text editing of a shape's or connector's text (Visio: double-click,
// F2, or just start typing on the selected shape). A scene item over the text:
// Enter confirms (Shift+Enter: new line), Esc cancels, clicking elsewhere confirms.
// While it has the focus, editing keys (arrows, Delete, Ctrl+C / V / Z / A) go to
// the text, not to the drawing's shortcuts.

#include <QGraphicsTextItem>

namespace visio {

class InlineTextEditor : public QGraphicsTextItem {
    Q_OBJECT
public:
    InlineTextEditor(const QString& text, const QRectF& sceneRect, const QFont& font, bool selectAll);
    bool finished() const { return m_finished; }

signals:
    void committed(const QString& text);
    void cancelled();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;
    bool sceneEvent(QEvent* event) override;

private:
    void finish(bool commit);
    bool m_finished = false;
};

} // namespace visio
