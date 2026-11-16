// Regression test: while another user drags a shape, this client's canvas must
// not keep stale pixels ("Locked: User_A" badge / connector trails).
// Compares the incrementally repainted window (backing store, as the user sees
// it) with a full fresh render of the same view.
#include "canvas/VisioScene.h"
#include "model/GraphTypes.h"
#include "ui/CanvasView.h"
#include "ui/MainWindow.h"

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QBackingStore>
#include <QGuiApplication>
#include <qpa/qplatformbackingstore.h>
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QScreen>
#include <QtTest>

using namespace visio;

namespace {

const QString kA = QStringLiteral("11111111-1111-1111-1111-111111111111");
const QString kB = QStringLiteral("22222222-2222-2222-2222-222222222222");
const QString kE = QStringLiteral("33333333-3333-3333-3333-333333333333");

ObjectRecord node(const QString& id, int x, int y, const QString& lockedBy)
{
    ObjectRecord r;
    r.id = id;
    r.objectType = kTypeNode;
    r.properties = QJsonObject{{"x", x}, {"y", y}, {"width", 120}, {"height", 70}, {"label", id.left(4)},
                               {"shape", "router"}};
    r.lockedBy = lockedBy;
    return r;
}

QImage backingStoreImage(CanvasView& view)
{
    QCoreApplication::processEvents();
    // Let queued viewport updates and the deferred full reroute (60 ms) land.
    QTest::qWait(150);
    QBackingStore* store = view.window()->backingStore();
    if (!store || !store->handle())
        return {};
    const qreal dpr = view.devicePixelRatioF();
    const QPoint origin = view.viewport()->mapTo(view.window(), QPoint(0, 0));
    return store->handle()->toImage().convertToFormat(QImage::Format_RGB32)
        .copy(QRect(origin * dpr, view.viewport()->size() * dpr));
}

// Pixels that differ between what is on screen now and the same view after a
// forced full repaint (same render path, so only stale pixels can differ).
int staleSpots(CanvasView& view, QImage* onScreenOut = nullptr)
{
    const QImage onScreen = backingStoreImage(view);
    view.viewport()->update();
    const QImage clean = backingStoreImage(view);
    if (onScreenOut)
        *onScreenOut = onScreen;
    if (qEnvironmentVariableIsSet("TST_DUMP")) {
        static int n = 0;
        const QString dir = qEnvironmentVariable("TST_DUMP");
        onScreen.save(QStringLiteral("%1/screen_%2.png").arg(dir).arg(n));
        clean.save(QStringLiteral("%1/clean_%2.png").arg(dir).arg(n));
        ++n;
    }
    if (onScreen.isNull() || onScreen.size() != clean.size())
        return -1;
    int diff = 0;
    for (int y = 0; y < clean.height(); ++y)
        for (int x = 0; x < clean.width(); ++x)
            if (onScreen.pixel(x, y) != clean.pixel(x, y))
                ++diff;
    return diff;
}

} // namespace

class TstRemoteDrag : public QObject {
    Q_OBJECT
private slots:
    // Control: proves the grab shows incremental repaints, so a badly behaved
    // item (painting outside its bounds) really leaves trails here.
    void detectorSeesTrails()
    {
        struct Overflowing : QGraphicsItem {
            QRectF boundingRect() const override { return {0, 0, 20, 20}; }
            void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
            {
                p->fillRect(QRectF(-30, -30, 80, 80), Qt::red);
            }
        };
        QGraphicsScene scene(0, 0, 800, 600);
        auto* item = new Overflowing;
        scene.addItem(item); // owned by the scene
        CanvasView view(&scene);
        view.resize(900, 650);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(staleSpots(view), 0);
        for (int i = 1; i <= 10; ++i) {
            item->setPos(i * 15, i * 10);
            QCoreApplication::processEvents();
        }
        QVERIFY(staleSpots(view) > 0);
    }

    void remoteDragLeavesNoResiduals_data()
    {
        QTest::addColumn<qreal>("zoom");
        QTest::newRow("100%") << 1.0;
        QTest::newRow("150%") << 1.5;
        QTest::newRow("75%") << 0.75;
    }
    void remoteDragLeavesNoResiduals()
    {
        QFETCH(qreal, zoom);
        VisioScene scene(nullptr);
        scene.ensureObject(node(kA, 100, 100, QStringLiteral("User_A")));
        scene.ensureObject(node(kB, 420, 260, QString()));
        ObjectRecord e;
        e.id = kE;
        e.objectType = kTypeEdge;
        e.properties = QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}};
        e.endpoints = EdgeEndpoints{kA, kB, QStringLiteral("EAST"), QStringLiteral("WEST")};
        e.lockedBy = QStringLiteral("User_A");
        scene.ensureObject(e);

        CanvasView view(&scene);
        view.resize(900, 650);
        view.setZoom(zoom);
        view.centerOn(300, 220);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(staleSpots(view), 0);

        // Live UPDATEs from user A every ~50 ms (CLAUDE.md rule 4).
        int version = 2;
        for (int i = 1; i <= 25; ++i) {
            scene.applyPropertiesLocal(kA, QJsonObject{{"x", 100 + i * 9}, {"y", 100 + i * 5}}, version++);
            QCoreApplication::processEvents();
        }
        QImage shot;
        const int stale = staleSpots(view, &shot);
        if (stale != 0)
            shot.save(QDir::temp().filePath(QStringLiteral("tst_remotedrag_%1.png").arg(int(zoom * 100))));
        QVERIFY2(stale <= 2, qPrintable(QStringLiteral("%1 stale pixels").arg(stale))); // AA rounding noise
    }

    // A container dragged by user A carries locked children (each with its own
    // badge) and a connector from a child to an outside shape.
    void remoteContainerDragLeavesNoResiduals_data() { remoteDragLeavesNoResiduals_data(); }
    void remoteContainerDragLeavesNoResiduals()
    {
        QFETCH(qreal, zoom);
        const QString c = QStringLiteral("00000000-0000-0000-0000-00000000000c");
        const QString user = QStringLiteral("User_A");
        VisioScene scene(nullptr);
        ObjectRecord cont;
        cont.id = c;
        cont.objectType = kTypeContainer;
        cont.properties = QJsonObject{{"x", 60}, {"y", 80}, {"width", 320}, {"height", 220}, {"label", "Rack"}};
        cont.lockedBy = user;
        scene.ensureObject(cont);
        ObjectRecord a = node(kA, 20, 50, user);
        a.parentId = c;
        scene.ensureObject(a);
        ObjectRecord b = node(kB, 520, 300, QString());
        scene.ensureObject(b);
        ObjectRecord e;
        e.id = kE;
        e.objectType = kTypeEdge;
        e.properties = QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}, {"label", "uplink"}};
        e.endpoints = EdgeEndpoints{kA, kB, QStringLiteral("EAST"), QStringLiteral("WEST")};
        e.lockedBy = user;
        scene.ensureObject(e);

        CanvasView view(&scene);
        view.resize(900, 650);
        view.setZoom(zoom);
        view.centerOn(380, 260);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QVERIFY(staleSpots(view) <= 2);

        int version = 2;
        for (int i = 1; i <= 25; ++i) {
            scene.applyPropertiesLocal(c, QJsonObject{{"x", 60 + i * 7}, {"y", 80 + i * 4}}, version++);
            QCoreApplication::processEvents();
        }
        // Drag ends: final position, then UNLOCK.
        scene.applyPropertiesLocal(c, QJsonObject{{"x", 240}, {"y", 180}}, version++);
        QCoreApplication::processEvents();
        QImage shot;
        const int stale = staleSpots(view, &shot);
        if (stale > 2)
            shot.save(QDir::temp().filePath(QStringLiteral("tst_remotedrag_c%1.png").arg(int(zoom * 100))));
        QVERIFY2(stale <= 2, qPrintable(QStringLiteral("%1 stale pixels").arg(stale)));
    }

    // Same drag inside the real main window (ribbon, Find pane, all signal
    // wiring), with the shape also being a Find hit. Regression: a
    // QGraphicsScene::changed listener in MainWindow made every move leave a
    // trail of "Locked: User_A" badges.
    void mainWindowRemoteDragLeavesNoResiduals()
    {
        MainWindow window;
        VisioScene* scene = window.scene();
        scene->ensureObject(node(kA, 100, 100, QStringLiteral("User_A")));
        scene->ensureObject(node(kB, 420, 260, QString()));
        auto* view = window.findChild<CanvasView*>();
        QVERIFY(view);
        window.resize(1200, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        scene->setSearchHits({kA});
        view->centerOn(300, 220);
        QTest::qWait(300); // ribbon / docks finish their first layout
        QVERIFY(staleSpots(*view) <= 2);

        int version = 2;
        for (int i = 1; i <= 25; ++i) {
            scene->applyPropertiesLocal(kA, QJsonObject{{"x", 100 + i * 9}, {"y", 100 + i * 5}}, version++);
            QCoreApplication::processEvents();
        }
        QImage shot;
        const int stale = staleSpots(*view, &shot);
        if (stale > 2)
            shot.save(QDir::temp().filePath(QStringLiteral("tst_remotedrag_mainwindow.png")));
        QVERIFY2(stale <= 2, qPrintable(QStringLiteral("%1 stale pixels").arg(stale)));
    }
};

QTEST_MAIN(TstRemoteDrag)
#include "tst_remotedrag.moc"
