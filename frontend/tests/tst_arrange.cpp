#include "core/Arrange.h"

#include <QtTest>

using namespace visio::core;

class TstArrange : public QObject {
    Q_OBJECT
private slots:
    void alignLeftUsesFirstAsAnchor()
    {
        const auto d = alignDeltas({{100, 0, 50, 50}, {140, 80, 30, 30}, {60, 200, 80, 20}}, Align::Left);
        QCOMPARE(d[0].x, 0.0);
        QCOMPARE(d[1].x, -40.0);
        QCOMPARE(d[2].x, 40.0);
        QCOMPARE(d[1].y, 0.0);
    }
    void alignCenterAndBottom()
    {
        const auto c = alignDeltas({{0, 0, 100, 100}, {200, 0, 20, 20}}, Align::Center);
        QCOMPARE(c[1].x, 50.0 - 210.0);
        const auto b = alignDeltas({{0, 0, 100, 100}, {0, 10, 20, 20}}, Align::Bottom);
        QCOMPARE(b[1].y, 70.0);
    }
    void singleShapeIsNoop()
    {
        const auto d = alignDeltas({{1, 2, 3, 4}}, Align::Right);
        QCOMPARE(d.size(), std::size_t(1));
        QCOMPARE(d[0].x, 0.0);
    }
    void distributeHorizontalEqualGaps()
    {
        // widths 20, 40, 20 spanning 0..200 -> total 80, gap 60: middle at x=80.
        const std::vector<Rect> rects{{180, 0, 20, 20}, {10, 50, 40, 20}, {0, 0, 20, 20}};
        const auto d = distributeDeltas(rects, Distribute::Horizontal);
        QCOMPARE(d[0].x, 0.0);
        QCOMPARE(d[2].x, 0.0);
        QCOMPARE(rects[1].x + d[1].x, 80.0);
    }
    void distributeNeedsThree()
    {
        const auto d = distributeDeltas({{0, 0, 10, 10}, {50, 50, 10, 10}}, Distribute::Vertical);
        QCOMPARE(d[1].y, 0.0);
    }
};

QTEST_APPLESS_MAIN(TstArrange)
#include "tst_arrange.moc"
