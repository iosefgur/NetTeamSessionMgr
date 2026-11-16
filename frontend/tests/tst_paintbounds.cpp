// Regression test: an item must never paint outside its boundingRect().
// QGraphicsView only repaints an item's old/new bounding rect when it moves, so
// any pixel drawn outside it stays on screen as a "residual" (seen by user B as
// trails of the "Locked: User A" badge while user A drags a shape).
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "model/GraphTypes.h"

#include <QImage>
#include <QJsonObject>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QtTest>

using namespace visio;

namespace {

// Paints `item` and its visible children at `zoom` into a canvas and returns the
// number of painted pixels lying outside the item's (children-inclusive) bounds.
int pixelsOutsideBounds(QGraphicsItem* item, qreal zoom, QString* where)
{
    QRectF bounds = item->boundingRect();
    for (QGraphicsItem* c : item->childItems())
        if (c->isVisible())
            bounds = bounds.united(c->mapRectToParent(c->boundingRect()));
    const qreal pad = 60.0;
    const QRectF canvas = bounds.adjusted(-pad, -pad, pad, pad);
    QImage img((canvas.size() * zoom).toSize() + QSize(2, 2), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.scale(zoom, zoom);
    p.translate(-canvas.topLeft());
    QStyleOptionGraphicsItem opt;
    item->paint(&p, &opt, nullptr);
    for (QGraphicsItem* c : item->childItems()) {
        if (!c->isVisible())
            continue;
        p.save();
        p.translate(c->pos());
        c->paint(&p, &opt, nullptr);
        p.restore();
    }
    p.end();

    // Allowed region in device pixels (bounds rounded outwards).
    const QRect allowed = QRectF((bounds.topLeft() - canvas.topLeft()) * zoom, bounds.size() * zoom)
                              .toAlignedRect();
    int outside = 0;
    int painted = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(img.pixel(x, y)) != 0 && ++painted && !allowed.contains(x, y)) {
                if (outside++ == 0 && where)
                    *where = QStringLiteral("first at (%1,%2), allowed %3,%4 %5x%6")
                                 .arg(x).arg(y).arg(allowed.x()).arg(allowed.y())
                                 .arg(allowed.width()).arg(allowed.height());
            }
    if (painted == 0)
        return -1; // nothing painted at all: the test itself is broken
    return outside;
}

} // namespace

class TstPaintBounds : public QObject {
    Q_OBJECT
private slots:
    void lockedNodeStaysInBounds_data()
    {
        QTest::addColumn<QString>("user");
        QTest::addColumn<qreal>("zoom");
        for (const char* u : {"User_A", "a_really_long_user_identifier_WWWWWWWWWW"})
            for (qreal z : {0.5, 1.0, 1.25, 1.5, 2.0, 3.0})
                QTest::addRow("%s@%.2f", u, z) << QString::fromLatin1(u) << z;
    }
    void lockedNodeStaysInBounds()
    {
        QFETCH(QString, user);
        QFETCH(qreal, zoom);
        VisioNodeItem n(QStringLiteral("n1"), kTypeNode);
        n.applyProperties({{"x", 0}, {"y", 0}, {"width", 60}, {"height", 40}, {"label", "R"}, {"shape", "router"}});
        n.setLockState(user, false);
        QString where;
        QCOMPARE(pixelsOutsideBounds(&n, zoom, &where), 0);
        Q_UNUSED(where);
    }

    void everyShapeStaysInBounds_data()
    {
        QTest::addColumn<QString>("shape");
        QTest::addColumn<QString>("label");
        QTest::addColumn<double>("fontSize");
        QTest::addColumn<qreal>("zoom");
        const QString longLabel = QStringLiteral("Core distribution switch building 7 floor 3 rack B12");
        for (const QString& shape : VisioNodeItem::knownShapes())
            for (const QString& label : {QStringLiteral("R1"), longLabel})
                for (double fs : {0.0, 24.0})
                    for (qreal z : {1.0, 1.5})
                        QTest::addRow("%s/%s/%g@%.1f", qPrintable(shape), label.size() > 5 ? "long" : "short", fs, z)
                            << shape << label << fs << z;
    }
    void everyShapeStaysInBounds()
    {
        QFETCH(QString, shape);
        QFETCH(QString, label);
        QFETCH(double, fontSize);
        QFETCH(qreal, zoom);
        const bool container = shape == QLatin1String("container");
        VisioNodeItem n(QStringLiteral("n1"), container ? kTypeContainer : kTypeNode);
        QJsonObject props{{"x", 0}, {"y", 0}, {"label", label}, {"shape", shape}, {"bold", true}};
        if (fontSize > 0)
            props.insert("font_size", fontSize);
        n.applyProperties(props);
        n.setLockState(QStringLiteral("User_A"), false);
        QString where;
        const int out = pixelsOutsideBounds(&n, zoom, &where);
        if (out != 0)
            qWarning("%d px outside: %s", out, qPrintable(where));
        QCOMPARE(out, 0);
    }

    // Guards the helper: a painter that overflows its bounds must be detected.
    void helperDetectsOverflow()
    {
        struct Overflowing : QGraphicsItem {
            QRectF boundingRect() const override { return {0, 0, 10, 10}; }
            void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
            {
                p->fillRect(QRectF(0, 0, 30, 10), Qt::red);
            }
        } item;
        QVERIFY(pixelsOutsideBounds(&item, 1.0, nullptr) > 0);
    }

    void lockedEdgeStaysInBounds_data() { lockedNodeStaysInBounds_data(); }
    void lockedEdgeStaysInBounds()
    {
        QFETCH(QString, user);
        QFETCH(qreal, zoom);
        VisioEdgeItem e(QStringLiteral("e1"), EdgeEndpoints{});
        e.applyProperties({{"label", "uplink"}});
        e.setRoute(QPolygonF{{0, 0}, {80, 0}, {80, 60}});
        e.setLockState(user, false);
        QString where;
        const int out = pixelsOutsideBounds(&e, zoom, &where);
        if (out != 0)
            qWarning("%s", qPrintable(where));
        QCOMPARE(out, 0);
    }
};

QTEST_MAIN(TstPaintBounds)
#include "tst_paintbounds.moc"
