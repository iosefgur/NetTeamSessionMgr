#include "ui/CanvasView.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "ui/StencilPalette.h"

#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QJsonDocument>
#include <QMimeData>
#include <QMouseEvent>
#include <QWheelEvent>

namespace visio {

CanvasView::CanvasView(QGraphicsScene* scene, QWidget* parent)
    : QGraphicsView(scene, parent)
{
    setAcceptDrops(true);
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::RubberBandDrag);
    setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    centerOn(400, 300);
}

void CanvasView::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasFormat(QString::fromLatin1(kStencilMimeType))) {
        event->acceptProposedAction();
        return;
    }
    QGraphicsView::dragEnterEvent(event);
}

void CanvasView::dragMoveEvent(QDragMoveEvent* event)
{
    if (event->mimeData()->hasFormat(QString::fromLatin1(kStencilMimeType))) {
        event->acceptProposedAction();
        return;
    }
    QGraphicsView::dragMoveEvent(event);
}

void CanvasView::dropEvent(QDropEvent* event)
{
    const QString fmt = QString::fromLatin1(kStencilMimeType);
    if (event->mimeData()->hasFormat(fmt)) {
        const QJsonDocument doc = QJsonDocument::fromJson(event->mimeData()->data(fmt));
        if (!doc.isObject()) {
            event->ignore();
            return;
        }
        const QPointF scenePos = mapToScene(event->position().toPoint());
        event->acceptProposedAction();
        emit stencilDropped(doc.object(), scenePos);
        return;
    }
    QGraphicsView::dropEvent(event);
}

void CanvasView::setZoom(qreal factor)
{
    factor = qBound(kMinZoom, factor, kMaxZoom);
    if (qFuzzyCompare(factor, zoom()))
        return;
    setTransform(QTransform::fromScale(factor, factor));
    emit zoomChanged(factor);
}

void CanvasView::zoomToFit()
{
    const QRectF bounds = scene() ? scene()->itemsBoundingRect() : QRectF();
    if (bounds.isEmpty()) {
        setZoom(1.0);
        return;
    }
    const QRectF target = bounds.adjusted(-40, -40, 40, 40);
    const QSizeF port = viewport()->size();
    setZoom(qMin(port.width() / target.width(), port.height() / target.height()));
    centerOn(target.center());
}

void CanvasView::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        zoomBy(event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15);
        event->accept();
        return;
    }
    QGraphicsView::wheelEvent(event);
}

QString CanvasView::objectIdAt(const QPoint& viewPos) const
{
    const QList<QGraphicsItem*> hits = items(viewPos);
    for (QGraphicsItem* it : hits) {
        if (it->type() == VisioNodeItem::Type)
            return static_cast<VisioNodeItem*>(it)->id();
        if (it->type() == VisioEdgeItem::Type)
            return static_cast<VisioEdgeItem*>(it)->id();
    }
    return {};
}

void CanvasView::contextMenuEvent(QContextMenuEvent* event)
{
    const QString id = objectIdAt(event->pos());
    if (id.isEmpty()) {
        QGraphicsView::contextMenuEvent(event);
        return;
    }
    event->accept();
    emit contextMenuRequestedFor(id, event->globalPos());
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent* event)
{
    const QString id = objectIdAt(event->position().toPoint());
    if (!id.isEmpty() && event->button() == Qt::LeftButton) {
        event->accept();
        emit objectDoubleClicked(id);
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

} // namespace visio
