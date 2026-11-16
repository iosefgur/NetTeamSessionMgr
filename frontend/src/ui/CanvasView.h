#pragma once
// QGraphicsView: stencil drop target, Ctrl+wheel zoom, context menu and
// double-click forwarding (handled by MainWindow outside item event handlers,
// so items are never deleted from under their own handlers).

#include <QGraphicsView>
#include <QJsonObject>

namespace visio {

class CanvasView : public QGraphicsView {
    Q_OBJECT
public:
    explicit CanvasView(QGraphicsScene* scene, QWidget* parent = nullptr);

    static constexpr qreal kMinZoom = 0.2;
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

private:
    QString objectIdAt(const QPoint& viewPos) const;
};

} // namespace visio
