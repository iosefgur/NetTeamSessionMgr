#include "ui/CanvasView.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "ui/StencilPalette.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QRubberBand>
#include <QScrollBar>
#include <QHelpEvent>
#include <QToolTip>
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

void CanvasView::zoomToRect(const QRectF& sceneRect, qreal margin)
{
    const QRectF target = sceneRect.normalized().adjusted(-margin, -margin, margin, margin);
    if (target.width() <= 0 || target.height() <= 0)
        return;
    const QSizeF port = viewport()->size();
    setZoom(qMin(port.width() / target.width(), port.height() / target.height()));
    centerOn(target.center());
}

void CanvasView::setZoomAreaMode(bool on)
{
    if (on == m_zoomArea)
        return;
    m_zoomArea = on;
    m_zoomDragging = false;
    if (m_band)
        m_band->hide();
    if (on) {
        viewport()->setCursor(Qt::CrossCursor);
        setFocus(Qt::OtherFocusReason); // so Esc reaches the view
    }
    else
        endPan(); // restores the tool's cursor
    emit zoomAreaModeChanged(on);
}

void CanvasView::keyPressEvent(QKeyEvent* event)
{
    if (m_zoomArea && event->key() == Qt::Key_Escape) {
        setZoomAreaMode(false);
        event->accept();
        return;
    }
    QGraphicsView::keyPressEvent(event);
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

bool CanvasView::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        auto* vs = qobject_cast<VisioScene*>(scene());
        QString tip;
        if (vs) {
            QString id = vs->problemBadgeAt(mapToScene(help->pos()));
            if (id.isEmpty())
                id = objectIdAt(help->pos());
            if (!id.isEmpty())
                tip = vs->problemTip(id);
        }
        if (!tip.isEmpty()) {
            QToolTip::showText(help->globalPos(), tip, viewport());
            return true;
        }
        QToolTip::hideText();
        event->ignore();
        return true;
    }
    return QGraphicsView::viewportEvent(event);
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
    if (m_zoomArea) {
        if (event->button() == Qt::LeftButton) {
            m_zoomDragging = true;
            m_zoomStart = event->position().toPoint();
            if (!m_band)
                m_band = new QRubberBand(QRubberBand::Rectangle, viewport());
            m_band->setGeometry(QRect(m_zoomStart, QSize()));
            m_band->show();
        } else {
            m_suppressMenu = event->button() == Qt::RightButton;
            setZoomAreaMode(false); // right/middle click cancels
        }
        event->accept(); // items never see clicks in this mode
        return;
    }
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
    if (m_zoomArea) {
        if (m_zoomDragging && m_band)
            m_band->setGeometry(QRect(m_zoomStart, event->position().toPoint()).normalized());
        event->accept();
        return;
    }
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
    if (m_zoomArea) {
        if (m_zoomDragging && event->button() == Qt::LeftButton) {
            const QRect r = QRect(m_zoomStart, event->position().toPoint()).normalized();
            const QRectF scene = mapToScene(r).boundingRect();
            setZoomAreaMode(false);
            if (r.width() >= 5 && r.height() >= 5)
                zoomToRect(scene);
            else { // a click: zoom in around that point
                zoomBy(2.0);
                centerOn(scene.center());
            }
        }
        event->accept();
        return;
    }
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
