#pragma once
// QGraphicsView: stencil drop target, Ctrl+wheel zoom, Ctrl+right-drag pan, context menu and
// double-click forwarding (handled by MainWindow outside item event handlers,
// so items are never deleted from under their own handlers).

#include <QGraphicsView>
#include <QJsonObject>

namespace visio {

class CanvasView : public QGraphicsView {
    Q_OBJECT
public:
    explicit CanvasView(QGraphicsScene* scene, QWidget* parent = nullptr);

    static constexpr qreal kMinZoom = 0.02; // Fit to Window must show 10000+ px diagrams completely
    static constexpr qreal kMaxZoom = 4.0;
    qreal zoom() const { return transform().m11(); }

public slots:
    void setZoom(qreal factor); // clamped to [kMinZoom, kMaxZoom]; emits zoomChanged
    void zoomBy(qreal factor) { setZoom(zoom() * factor); }
    void zoomToFit();           // all shapes, or 100% on an empty page

signals:
    void zoomChanged(qreal factor);
    void stencilDropped(const QJsonObject& item, const QPointF& scenePos); // StencilItem::toJson() form
    void contextMenuRequestedFor(const QString& objectId, const QPoint& globalPos);
    void objectDoubleClicked(const QString& objectId);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    // Ctrl + right mouse button drag pans the page with any tool (shapes stay put).
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    // Scroll range = the scene's content area plus one viewport (at the current
    // zoom) on every side, so any corner of the diagram can be brought to any
    // corner of the window and the grid fills the whole view.
    void updatePanRange();
    QString objectIdAt(const QPoint& viewPos) const;
    void endPan();

    bool m_panning = false;
    bool m_panMoved = false;       // dragged beyond the click threshold
    bool m_suppressMenu = false;   // swallow the context menu that follows a pan
    QPoint m_panStart;
    QPoint m_panLast;
};

} // namespace visio
