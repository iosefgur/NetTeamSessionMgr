#include "ui/CanvasView.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "ui/StencilPalette.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QScrollBar>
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
    if (scene)
        connect(scene, &QGraphicsScene::sceneRectChanged, this, [this] { updatePanRange(); });
    updatePanRange();
    centerOn(400, 300);
}

void CanvasView::updatePanRange()
{
    if (!scene())
        return;
    const qreal z = zoom() > 0 ? zoom() : 1.0;
    const qreal mx = viewport()->width() / z;
    const qreal my = viewport()->height() / z;
    const QRectF range = scene()->sceneRect().adjusted(-mx, -my, mx, my);
    if (range == sceneRect())
        return;
    // Keep what is under the middle of the window where it is.
    const QPointF center = mapToScene(viewport()->rect().center());
    setSceneRect(range);
    centerOn(center);
}

void CanvasView::resizeEvent(QResizeEvent* event)
{
    QGraphicsView::resizeEvent(event);
    updatePanRange();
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
    updatePanRange();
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

void CanvasView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::RightButton && (event->modifiers() & Qt::ControlModifier)) {
        m_panning = true;
        m_panMoved = false;
        m_suppressMenu = false;
        m_panStart = m_panLast = event->position().toPoint();
        viewport()->setCursor(Qt::ClosedHandCursor);
        event->accept(); // items never see this press
        return;
    }
    QGraphicsView::mousePressEvent(event);
}

void CanvasView::mouseMoveEvent(QMouseEvent* event)
{
    if (m_panning) {
        const QPoint pos = event->position().toPoint();
        if (!m_panMoved && (pos - m_panStart).manhattanLength() >= QApplication::startDragDistance())
            m_panMoved = true;
        const QPoint delta = pos - m_panLast;
        m_panLast = pos;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void CanvasView::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_panning && event->button() == Qt::RightButton) {
        // A real drag must not end in the right-click menu (Windows sends it on release);
        // a plain Ctrl+right-click still opens it.
        m_suppressMenu = m_panMoved;
        endPan();
        event->accept();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

void CanvasView::endPan()
{
    m_panning = false;
    viewport()->unsetCursor();
    if (dragMode() == QGraphicsView::ScrollHandDrag) // Move tool keeps its hand cursor
        viewport()->setCursor(Qt::OpenHandCursor);
}

void CanvasView::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_panning || m_suppressMenu) {
        m_suppressMenu = false;
        event->accept();
        return;
    }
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
