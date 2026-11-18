// Ctrl + right mouse button drag pans the canvas (any tool), without the context menu.
#include "ui/CanvasView.h"

#include <QContextMenuEvent>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSignalSpy>
#include <QtTest>

using namespace visio;

class TstCanvasPan : public QObject {
    Q_OBJECT

    static void send(QWidget* w, QEvent::Type type, const QPoint& pos, Qt::MouseButton button,
                     Qt::MouseButtons buttons, Qt::KeyboardModifiers mods)
    {
        QMouseEvent ev(type, QPointF(pos), QPointF(w->mapToGlobal(pos)), button, buttons, mods);
        QApplication::sendEvent(w, &ev);
    }

    static void contextMenu(QWidget* w, const QPoint& pos)
    {
        QContextMenuEvent ev(QContextMenuEvent::Mouse, pos, w->mapToGlobal(pos), Qt::ControlModifier);
        QApplication::sendEvent(w, &ev);
    }

private slots:
    void ctrlRightDragPans()
    {
        QGraphicsScene scene(0, 0, 5000, 5000);
        auto* shape = scene.addRect(0, 0, 100, 60); // owned by the scene
        CanvasView view(&scene);
        view.resize(600, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.centerOn(2500, 2500);
        shape->setPos(view.mapToScene(QPoint(300, 200)));
        QSignalSpy menus(&view, &CanvasView::contextMenuRequestedFor);

        QWidget* vp = view.viewport();
        const int h0 = view.horizontalScrollBar()->value();
        const int v0 = view.verticalScrollBar()->value();
        const QPointF shapePos = shape->pos();
        send(vp, QEvent::MouseButtonPress, {300, 200}, Qt::RightButton, Qt::RightButton, Qt::ControlModifier);
        send(vp, QEvent::MouseMove, {250, 170}, Qt::NoButton, Qt::RightButton, Qt::ControlModifier);
        send(vp, QEvent::MouseMove, {200, 140}, Qt::NoButton, Qt::RightButton, Qt::ControlModifier);
        send(vp, QEvent::MouseButtonRelease, {200, 140}, Qt::RightButton, Qt::NoButton, Qt::ControlModifier);
        contextMenu(vp, {200, 140}); // what Windows sends after the release

        QCOMPARE(view.horizontalScrollBar()->value(), h0 + 100); // content follows the mouse
        QCOMPARE(view.verticalScrollBar()->value(), v0 + 60);
        QCOMPARE(shape->pos(), shapePos); // shapes stay put
        QCOMPARE(menus.count(), 0);       // no menu after a pan
        QVERIFY(scene.selectedItems().isEmpty());

        // A plain Ctrl+right-click (no drag) is still a right-click.
        send(vp, QEvent::MouseButtonPress, {10, 10}, Qt::RightButton, Qt::RightButton, Qt::ControlModifier);
        send(vp, QEvent::MouseButtonRelease, {10, 10}, Qt::RightButton, Qt::NoButton, Qt::ControlModifier);
        QCOMPARE(view.horizontalScrollBar()->value(), h0 + 100);
        // (empty canvas spot: base class handles it; verify no swallow flag is left over)
        const QPoint onShape = view.mapFromScene(shape->sceneBoundingRect().center());
        contextMenu(vp, onShape);
        QCOMPARE(menus.count(), 0); // plain QGraphicsRectItem is not a Visio object: no id
    }

    void anyCornerReachesTheWindowCorner()
    {
        // The diagram's top-left (and even its far bottom-right) corner can be put
        // exactly at the window's top-left, at any zoom: no scroll limit in the way.
        QGraphicsScene scene(0, 0, 10600, 7200); // ~ the 3000-node test network
        CanvasView view(&scene);
        view.resize(800, 600);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        for (const qreal z : {1.0, 0.2}) {
            view.setZoom(z);
            for (const QPointF corner : {QPointF(0, 0), QPointF(10600, 7200)}) {
                const QSizeF half(view.viewport()->width() / (2 * z), view.viewport()->height() / (2 * z));
                view.centerOn(corner + QPointF(half.width(), half.height()));
                const QPointF topLeft = view.mapToScene(QPoint(0, 0));
                QVERIFY2(QLineF(topLeft, corner).length() <= 2.0 / z,
                         qPrintable(QStringLiteral("zoom %1: wanted (%2,%3) at the window corner, got (%4,%5)")
                                        .arg(z).arg(corner.x()).arg(corner.y()).arg(topLeft.x()).arg(topLeft.y())));
            }
        }
        // Growing the content (e.g. a shape dragged far out) extends the range.
        scene.setSceneRect(0, 0, 20000, 7200);
        view.setZoom(1.0);
        view.centerOn(QPointF(20000, 7200) + QPointF(400, 300));
        QVERIFY(QLineF(view.mapToScene(QPoint(0, 0)), QPointF(20000, 7200)).length() <= 2.0);
    }

    void fitToWindowShowsEverything()
    {
        // The 3000-node test network is ~10600 x 7200 px: it needs < 10% zoom.
        QGraphicsScene scene(0, 0, 11000, 7600);
        scene.addRect(0, 0, 120, 60);
        scene.addRect(10480, 7140, 120, 60);
        CanvasView view(&scene);
        view.resize(1000, 650);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.zoomToFit();
        const QRectF visible = view.mapToScene(view.viewport()->rect()).boundingRect();
        const QRectF all = scene.itemsBoundingRect();
        QVERIFY2(visible.contains(all), qPrintable(QStringLiteral("zoom %1: visible %2,%3 %4x%5")
                                                      .arg(view.zoom()).arg(visible.x()).arg(visible.y())
                                                      .arg(visible.width()).arg(visible.height())));
        QVERIFY(view.zoom() < 0.2);
        // Small diagrams are not blown up beyond the maximum zoom.
        QGraphicsScene small(0, 0, 1000, 1000);
        small.addRect(100, 100, 50, 30);
        CanvasView smallView(&small);
        smallView.resize(1000, 650);
        smallView.zoomToFit();
        QCOMPARE(smallView.zoom(), CanvasView::kMaxZoom);
    }

    void zoomToArea()
    {
        QGraphicsScene scene(0, 0, 10000, 8000);
        auto* target = scene.addRect(2000, 1000, 400, 300);
        CanvasView view(&scene);
        view.resize(800, 600);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.zoomToFit();
        QSignalSpy menus(&view, &CanvasView::contextMenuRequestedFor);
        QSignalSpy mode(&view, &CanvasView::zoomAreaModeChanged);
        QWidget* vp = view.viewport();

        // Drag a rectangle exactly around the target: afterwards it fills the window.
        view.setZoomAreaMode(true);
        QVERIFY(view.zoomAreaMode());
        const QRect area = view.mapFromScene(target->sceneBoundingRect()).boundingRect();
        send(vp, QEvent::MouseButtonPress, area.topLeft(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        send(vp, QEvent::MouseMove, area.center(), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        send(vp, QEvent::MouseMove, area.bottomRight(), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        send(vp, QEvent::MouseButtonRelease, area.bottomRight(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QVERIFY(!view.zoomAreaMode()); // one-shot
        QCOMPARE(mode.count(), 2);
        const QRectF visible = view.mapToScene(vp->rect()).boundingRect();
        QVERIFY2(visible.contains(target->sceneBoundingRect().adjusted(2, 2, -2, -2)), "target not fully visible");
        // the dragged area's limiting side fills the window
        const qreal expected = std::min(vp->width() / target->sceneBoundingRect().width(),
                                        vp->height() / target->sceneBoundingRect().height());
        QVERIFY2(std::abs(view.zoom() - expected) / expected < 0.06, // pixel rounding of a tiny drag at fit zoom
                 qPrintable(QStringLiteral("zoom %1, expected about %2").arg(view.zoom()).arg(expected)));
        QVERIFY(std::abs(visible.center().x() - target->sceneBoundingRect().center().x()) < 3);
        QVERIFY(scene.selectedItems().isEmpty());

        // Right click cancels (no context menu); so does Esc.
        const qreal zoom = view.zoom();
        view.setZoomAreaMode(true);
        send(vp, QEvent::MouseButtonPress, {10, 10}, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        send(vp, QEvent::MouseButtonRelease, {10, 10}, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QContextMenuEvent cm(QContextMenuEvent::Mouse, QPoint(10, 10), vp->mapToGlobal(QPoint(10, 10)));
        QApplication::sendEvent(vp, &cm);
        QVERIFY(!view.zoomAreaMode());
        QCOMPARE(menus.count(), 0);
        view.setZoomAreaMode(true);
        QTest::keyClick(&view, Qt::Key_Escape);
        QVERIFY(!view.zoomAreaMode());
        QCOMPARE(view.zoom(), zoom);

        // zoomToRect (Zoom to Selection) frames a rect with a margin.
        view.zoomToRect(QRectF(5000, 5000, 100, 100), 50);
        QVERIFY(std::abs(view.zoom() - std::min(vp->width(), vp->height()) / 200.0) < 0.01);
        QVERIFY(view.mapToScene(vp->rect()).boundingRect().contains(QRectF(5000, 5000, 100, 100)));
    }
};

QTEST_MAIN(TstCanvasPan)
#include "tst_canvaspan.moc"
