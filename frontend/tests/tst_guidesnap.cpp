// Unit tests for smart alignment guide snapping (visio-routing skill, section 2)
// and the 20px grid snap.

#include "core/GuideSnap.h"

#include <QtTest>

using namespace visio::core;

class TestGuideSnap : public QObject {
    Q_OBJECT

private slots:
    void snapsLeftEdgeWithinThreshold()
    {
        const GuideSnapResult r = computeGuideSnap({103, 300, 100, 50}, {{100, 0, 100, 50}});
        QVERIFY(r.snappedX);
        QCOMPARE(r.dx, -3.0);
        QVERIFY(!r.snappedY);
    }

    void thresholdIsInclusiveAtFivePixels()
    {
        const GuideSnapResult r = computeGuideSnap({105, 300, 100, 50}, {{100, 0, 100, 50}});
        QVERIFY(r.snappedX);
        QCOMPARE(r.dx, -5.0);
    }

    void doesNotSnapBeyondThreshold()
    {
        const GuideSnapResult r = computeGuideSnap({106, 300, 100, 50}, {{100, 0, 100, 50}});
        QVERIFY(!r.snappedX);
        QVERIFY(!r.snappedY);
    }

    void snapsCentersAcrossDifferentSizes()
    {
        // moving centre 32 vs other centre 30 -> dx = -2 (edges are further away)
        const GuideSnapResult r = computeGuideSnap({12, 200, 40, 40}, {{0, 0, 60, 60}});
        QVERIFY(r.snappedX);
        QCOMPARE(r.dx, -2.0);
    }

    void snapsVerticalAxis()
    {
        // moving bottom 97 vs other top 100 -> dy = +3
        const GuideSnapResult r = computeGuideSnap({400, 47, 50, 50}, {{0, 100, 60, 60}});
        QVERIFY(r.snappedY);
        QCOMPARE(r.dy, 3.0);
        QVERIFY(!r.snappedX);
    }

    void prefersNearestCandidate()
    {
        const std::vector<Rect> others{{96, 0, 100, 50}, {102, 500, 100, 50}};
        const GuideSnapResult r = computeGuideSnap({100, 300, 100, 50}, others);
        QVERIFY(r.snappedX);
        QCOMPARE(r.dx, 2.0);
    }

    void guideLinesSpanBothRects()
    {
        // Same x/width: left, centre and right all align -> 3 vertical guides.
        const std::vector<Segment> lines = alignmentGuides({100, 300, 100, 50}, {{100, 0, 100, 50}});
        QCOMPARE(lines.size(), std::size_t(3));
        for (const Segment& s : lines) {
            QCOMPARE(s.a.x, s.b.x); // vertical
            QCOMPARE(std::min(s.a.y, s.b.y), 0.0);
            QCOMPARE(std::max(s.a.y, s.b.y), 350.0);
        }
    }

    void noGuidesWhenNothingAligns()
    {
        QVERIFY(alignmentGuides({13, 17, 31, 29}, {{100, 200, 60, 40}}).empty());
    }

    void gridSnapRoundsToTwentyPixels()
    {
        QCOMPARE(snapToGrid(29.0), 20.0);
        QCOMPARE(snapToGrid(31.0), 40.0);
        QCOMPARE(snapToGrid(9.0), 0.0);
        QCOMPARE(snapToGrid(-11.0), -20.0);
        QCOMPARE(snapToGrid(140.0), 140.0);
    }
};

QTEST_APPLESS_MAIN(TestGuideSnap)
#include "tst_guidesnap.moc"
