#pragma once
// QGraphicsView: stencil drop target, Ctrl+wheel zoom, Ctrl+right-drag pan, context menu and
// double-click forwarding (handled by MainWindow outside item event handlers,
// so items are never deleted from under their own handlers).

#include <QGraphicsView>
#include <QJsonObject>
#include <QPointer>
#include <QVector>

#include <optional>

class QRubberBand;
class QTimer;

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
    // Fits a scene rectangle into the window (clamped to the zoom limits); recorded in
    // the view history as `label` (default "Zoom to Area").
    void zoomToRect(const QRectF& sceneRect, qreal margin = 0.0, const QString& label = QString());
    // Zoom to Area: the next left-drag draws a rectangle; releasing zooms to it.
    // Esc or a right click cancels. One-shot: the mode ends after one zoom.
    void setZoomAreaMode(bool on);
    void goBack();    // Previous View (Alt+Left, mouse "back" button)
    void goForward(); // Next View (Alt+Right, mouse "forward" button)
public:
    bool zoomAreaMode() const { return m_zoomArea; }

    // ---- view history: Previous / Next View (like a browser's Back / Forward) ----
    // Zoom commands record their result at once (markView); wheel zoom, panning and
    // scrolling are recorded when the view has been still for kSettleMs (one entry
    // per gesture). Local to this window; not part of the drawing's Undo / Redo.
    // Each entry remembers its page: going back to a view on another page shows that
    // page again (pageRequested), e.g. after following a shape's link.
    struct ViewState {
        qreal zoom = 1.0;
        QPointF center; // scene point in the middle of the window
        QString label;  // what produced it ("Fit to Window", "Pan", ...)
        QString page;   // page id ("" = no pages)
    };
    static constexpr int kMaxViews = 50;
    static constexpr int kSettleMs = 600;
    void markView(const QString& label); // after a zoom command: record the current view
    void commitPendingView(); // a pan / wheel zoom still settling: record it now (before navigating)
    void restoreView(const ViewState& state, const QString& label); // e.g. a page's last view
    // A widget (child of this view) kept over the drawing's bottom-left corner (legend).
    void setOverlay(QWidget* overlay);
    void placeOverlay();
    QPointF viewCenter() const; // scene point in the middle of the window
    void clearViewHistory();             // new session
    // The page now shown (set by the window before it records that page's view).
    void setPage(const QString& pageId) { m_page = pageId; }
    QString page() const { return m_page; }
    bool isNavigatingHistory() const { return m_historyPageSwitch; }
    bool canGoBack() const;
    bool canGoForward() const;
    QString backText() const;    // "Fit to Window (12%)" - the view Previous View returns to
    QString forwardText() const;
    const QVector<ViewState>& viewHistory() const { return m_history; } // for tests
    int viewHistoryIndex() const { return m_histIndex; }

signals:
    void zoomChanged(qreal factor);
    void stencilDropped(const QJsonObject& item, const QPointF& scenePos); // StencilItem::toJson() form
    void contextMenuRequestedFor(const QString& objectId, const QPoint& globalPos); // "" = empty canvas
    void objectDoubleClicked(const QString& objectId);
    void zoomAreaModeChanged(bool on);
    void textTyped(const QString& text); // a printable key on the canvas (start editing the selection)
    void viewHistoryChanged();
    // Previous / Next View needs another page: show it now (synchronously), then call setPage.
    void pageRequested(const QString& pageId);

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
    void keyPressEvent(QKeyEvent* event) override;
    // Tooltip: the validation problems of the shape / connector (or badge) under the mouse.
    bool viewportEvent(QEvent* event) override;

private:
    // Scroll range = the scene's content area plus one viewport (at the current
    // zoom) on every side, so any corner of the diagram can be brought to any
    // corner of the window and the grid fills the whole view.
    void updatePanRange();
    QString objectIdAt(const QPoint& viewPos) const;
    void endPan();
    ViewState currentView(const QString& label = QString()) const;
    static bool sameView(const ViewState& a, const ViewState& b);
    void onViewChanged();  // scroll / zoom happened (maybe mid-gesture)
    void settleGesture();  // the gesture ended: record it
    void pushView(const ViewState& state);
    void showView(int index);

    bool m_zoomArea = false;
    bool m_zoomDragging = false;
    QPoint m_zoomStart;
    QPointer<QRubberBand> m_band; // child of the viewport
    bool m_panning = false;
    bool m_panMoved = false;       // dragged beyond the click threshold
    bool m_suppressMenu = false;   // swallow the context menu that follows a pan
    QPoint m_panStart;
    QPoint m_panLast;
    QVector<ViewState> m_history;
    int m_histIndex = -1;
    std::optional<ViewState> m_settled; // the view as last recorded / shown
    QTimer* m_settleTimer = nullptr;
    QPointer<QWidget> m_overlay;
    bool m_navigating = false; // own view changes (Back / Forward, resize): not a gesture
    bool m_historyPageSwitch = false; // pageRequested in progress: the window must not record views
    bool m_linkPress = false;   // a left press on a link badge: swallow the rest of that click
    bool m_badgeCursor = false; // the pointing hand over a link badge is ours
    QString m_page;
};

} // namespace visio
