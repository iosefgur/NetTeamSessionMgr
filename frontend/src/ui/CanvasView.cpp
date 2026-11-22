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
#include <QTimer>
#include <QHelpEvent>
#include <QToolTip>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QJsonDocument>
#include <QMimeData>
#include <QMouseEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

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
        connect(scene, &QGraphicsScene::sceneRectChanged, this, [this] {
            const bool was = m_navigating;
            m_navigating = true; // keeps the centre: not a user gesture
            updatePanRange();
            m_navigating = was;
        });
    updatePanRange();
    centerOn(400, 300);

    m_settleTimer = new QTimer(this);
    m_settleTimer->setSingleShot(true);
    m_settleTimer->setInterval(kSettleMs);
    connect(m_settleTimer, &QTimer::timeout, this, &CanvasView::settleGesture);
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, &CanvasView::onViewChanged);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &CanvasView::onViewChanged);
    connect(this, &CanvasView::zoomChanged, this, &CanvasView::onViewChanged);
}

// ---------------------------------------------------------------------------
// View history
// ---------------------------------------------------------------------------

CanvasView::ViewState CanvasView::currentView(const QString& label) const
{
    return ViewState{zoom(), mapToScene(viewport()->rect().center()), label, m_page};
}

bool CanvasView::sameView(const ViewState& a, const ViewState& b)
{
    if (a.page != b.page)
        return false;
    if (std::abs(a.zoom - b.zoom) > 1e-6 * std::max(a.zoom, b.zoom))
        return false;
    return QLineF(a.center, b.center).length() * a.zoom <= 2.0; // within 2 screen pixels
}

void CanvasView::pushView(const ViewState& state)
{
    if (m_histIndex + 1 < m_history.size())
        m_history.resize(m_histIndex + 1); // a new view drops the "forward" ones
    m_history.append(state);
    while (m_history.size() > kMaxViews)
        m_history.removeFirst();
    m_histIndex = int(m_history.size()) - 1;
}

void CanvasView::markView(const QString& label)
{
    m_settleTimer->stop();
    const ViewState now = currentView(label);
    if (m_settled && sameView(*m_settled, now))
        return; // nothing changed (e.g. Fit when already fitted)
    // The view we are leaving was reached without a record (e.g. before any zoom):
    // keep it so Previous View can return to it.
    if (m_settled && (m_histIndex < 0 || !sameView(m_history[m_histIndex], *m_settled)))
        pushView(*m_settled);
    pushView(now);
    m_settled = now;
    emit viewHistoryChanged();
}

QPointF CanvasView::viewCenter() const { return mapToScene(viewport()->rect().center()); }

void CanvasView::setOverlay(QWidget* overlay)
{
    m_overlay = overlay;
    placeOverlay();
}

void CanvasView::placeOverlay()
{
    // A child of the view, not of the viewport: scrolling moves the viewport's
    // children along (QWidget::scroll), which would carry the legend away.
    if (!m_overlay)
        return;
    const QRect vp = viewport()->geometry();
    m_overlay->move(vp.left() + 10, std::max(vp.top(), vp.bottom() - m_overlay->height() - 10));
    m_overlay->raise();
}

void CanvasView::restoreView(const ViewState& state, const QString& label)
{
    setZoom(state.zoom);
    updatePanRange();
    centerOn(state.center);
    markView(label);
}

void CanvasView::clearViewHistory()
{
    m_settleTimer->stop();
    m_history.clear();
    m_histIndex = -1;
    m_settled.reset();
    emit viewHistoryChanged();
}

void CanvasView::onViewChanged()
{
    if (!m_navigating)
        m_settleTimer->start(); // (re)start: recorded once the view is still
}

void CanvasView::settleGesture()
{
    const ViewState now = currentView();
    const bool zoomed = !m_settled || std::abs(now.zoom - m_settled->zoom) > 1e-6 * now.zoom;
    markView(zoomed ? tr("Zoom %1%").arg(qRound(now.zoom * 100)) : tr("Pan"));
}

bool CanvasView::canGoBack() const { return m_histIndex > 0 || m_settleTimer->isActive(); }

bool CanvasView::canGoForward() const { return m_histIndex >= 0 && m_histIndex + 1 < m_history.size(); }

QString CanvasView::backText() const
{
    int i = m_histIndex - 1;
    if (m_settleTimer->isActive()) // the gesture in progress becomes an entry first
        i = m_histIndex;
    if (i < 0 || i >= m_history.size())
        return {};
    return tr("%1 (%2%)").arg(m_history[i].label).arg(qRound(m_history[i].zoom * 100));
}

QString CanvasView::forwardText() const
{
    if (!canGoForward())
        return {};
    const ViewState& s = m_history[m_histIndex + 1];
    return tr("%1 (%2%)").arg(s.label).arg(qRound(s.zoom * 100));
}

void CanvasView::showView(int index)
{
    if (index < 0 || index >= m_history.size())
        return;
    const ViewState s = m_history[index];
    m_navigating = true;
    if (!s.page.isEmpty() && s.page != m_page) {
        m_historyPageSwitch = true;
        emit pageRequested(s.page); // the window switches pages and calls setPage
        m_historyPageSwitch = false;
    }
    setZoom(s.zoom);
    updatePanRange();
    centerOn(s.center);
    m_navigating = false;
    m_settleTimer->stop();
    m_histIndex = index;
    m_settled = s;
    emit viewHistoryChanged();
}

void CanvasView::goBack()
{
    if (m_settleTimer->isActive())
        settleGesture(); // so Next View can return to where the gesture ended
    showView(m_histIndex - 1);
}

void CanvasView::goForward() { showView(m_histIndex + 1); }

void CanvasView::commitPendingView()
{
    if (m_settleTimer->isActive())
        settleGesture();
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
    const bool was = m_navigating;
    m_navigating = true; // a window resize is not a view change of its own
    QGraphicsView::resizeEvent(event);
    updatePanRange();
    m_navigating = was;
    placeOverlay();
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
    const auto* vs = qobject_cast<const VisioScene*>(scene());
    const QRectF bounds = vs ? vs->visibleItemsBoundingRect() : scene() ? scene()->itemsBoundingRect() : QRectF();
    if (bounds.isEmpty()) {
        setZoom(1.0);
        markView(tr("Fit to Window"));
        return;
    }
    const QRectF target = bounds.adjusted(-40, -40, 40, 40);
    const QSizeF port = viewport()->size();
    setZoom(qMin(port.width() / target.width(), port.height() / target.height()));
    centerOn(target.center());
    markView(tr("Fit to Window"));
}

void CanvasView::zoomToRect(const QRectF& sceneRect, qreal margin, const QString& label)
{
    const QRectF target = sceneRect.normalized().adjusted(-margin, -margin, margin, margin);
    if (target.width() <= 0 || target.height() <= 0)
        return;
    const QSizeF port = viewport()->size();
    setZoom(qMin(port.width() / target.width(), port.height() / target.height()));
    centerOn(target.center());
    markView(label.isEmpty() ? tr("Zoom to Area") : label);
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
    // Typing on the drawing (no text item has the focus): edit the selection's text.
    const QString text = event->text();
    if (scene() && !scene()->focusItem() && !text.isEmpty() && text.at(0).isPrint() &&
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        emit textTyped(text);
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
            const QPointF at = mapToScene(help->pos());
            if (const QString linked = vs->linkBadgeAt(at); !linked.isEmpty()) {
                tip = vs->linkTip(linked); // the link badge: where it goes
            } else {
                QString id = vs->problemBadgeAt(at);
                if (id.isEmpty())
                    id = objectIdAt(help->pos());
                if (!id.isEmpty())
                    tip = vs->problemTip(id);
                if (!id.isEmpty() && tip.isEmpty())
                    tip = vs->linkTip(id); // a linked shape without problems
            }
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
    if (event->button() == Qt::BackButton || event->button() == Qt::ForwardButton) {
        event->button() == Qt::BackButton ? goBack() : goForward(); // mouse side buttons
        event->accept();
        return;
    }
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
    if (event->button() == Qt::LeftButton && !(event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) {
        // A shape's link badge: follow the link; the shape itself never sees the press.
        if (auto* vs = qobject_cast<VisioScene*>(scene())) {
            if (const QString id = vs->linkBadgeAt(mapToScene(event->position().toPoint())); !id.isEmpty()) {
                m_linkPress = true;
                vs->requestLinkActivation(id);
                event->accept();
                return;
            }
        }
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
    if (m_linkPress) {
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
    // A hand over a link badge (set after the base class, which applies item cursors).
    if (event->buttons() == Qt::NoButton) {
        auto* vs = qobject_cast<VisioScene*>(scene());
        const bool over = vs && !vs->linkBadgeAt(mapToScene(event->position().toPoint())).isEmpty();
        if (over) {
            viewport()->setCursor(Qt::PointingHandCursor);
            m_badgeCursor = true;
        } else if (m_badgeCursor) {
            m_badgeCursor = false;
            viewport()->unsetCursor();
            if (dragMode() == QGraphicsView::ScrollHandDrag) // Move tool keeps its hand cursor
                viewport()->setCursor(Qt::OpenHandCursor);
        }
    }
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
                markView(tr("Zoom to Area"));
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
    if (m_linkPress && event->button() == Qt::LeftButton) {
        m_linkPress = false;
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
    event->accept();
    emit contextMenuRequestedFor(id, event->globalPos()); // "" = the empty canvas (Paste, Select All)
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (auto* vs = qobject_cast<VisioScene*>(scene());
        vs && event->button() == Qt::LeftButton && !vs->linkBadgeAt(mapToScene(event->position().toPoint())).isEmpty()) {
        m_linkPress = true; // a quick second click on a badge: not "edit the text"
        event->accept();
        return;
    }
    const QString id = objectIdAt(event->position().toPoint());
    if (!id.isEmpty() && event->button() == Qt::LeftButton) {
        event->accept();
        emit objectDoubleClicked(id);
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

} // namespace visio
