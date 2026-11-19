// Pages & layers offline: the page model's rules, which objects the scene shows
// for a page and its layers, new objects landing on the current page / active
// layer, the layer dialogs and the page tabs of the main window.
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/Clipboard.h"
#include "model/Pages.h"
#include "net/SyncClient.h"
#include "ui/CanvasView.h"
#include "ui/LayersDialog.h"
#include "ui/MainWindow.h"
#include "undo/GraphCommands.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QListWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QtTest>

using namespace visio;

namespace {

const QString kP2 = "22222222-0000-0000-0000-000000000000";
const QString kN1 = "00000000-0000-0000-0000-0000000000a1"; // page 1 (no "page": default)
const QString kN2 = "00000000-0000-0000-0000-0000000000a2"; // page 1, layer "hidden"
const QString kN3 = "00000000-0000-0000-0000-0000000000a3"; // page 1, layer "locked"
const QString kBox = "00000000-0000-0000-0000-0000000000b0"; // page 2 container
const QString kN4 = "00000000-0000-0000-0000-0000000000a4"; // inside the box
const QString kN5 = "00000000-0000-0000-0000-0000000000a5"; // page 2
const QString kN6 = "00000000-0000-0000-0000-0000000000a6"; // unknown page -> first page
const QString kE1 = "00000000-0000-0000-0000-0000000000e1"; // N1-N3 (page 1)
const QString kE2 = "00000000-0000-0000-0000-0000000000e2"; // N4-N5 (page 2)
const QString kE3 = "00000000-0000-0000-0000-0000000000e3"; // N1-N6 on layer "hidden"

QJsonArray pagesJson(bool hiddenVisible = false)
{
    return QJsonArray{
        QJsonObject{{"id", kDefaultPageId}, {"name", "Core"}, {"sort_order", 0}, {"version", 1},
                    {"layers", QJsonArray{QJsonObject{{"id", "hidden"}, {"name", "Hidden"}, {"visible", hiddenVisible}},
                                          QJsonObject{{"id", "locked"}, {"name", "Locked"}, {"locked", true},
                                                      {"print", false}, {"color", "#FF0000"}},
                                          QJsonObject{{"id", "plain"}, {"name", "Plain"}}}}},
        QJsonObject{{"id", kP2}, {"name", "Edge"}, {"sort_order", 1}, {"version", 1}, {"layers", QJsonArray()}},
    };
}

QJsonObject obj(const QString& id, const QString& type, const QString& parent, QJsonObject props)
{
    return {{"id", id}, {"object_type", type}, {"parent_id", parent.isEmpty() ? QJsonValue() : QJsonValue(parent)},
            {"version", 1}, {"locked_by", QJsonValue()}, {"properties", props}};
}

QJsonObject node(int x, const QJsonObject& extra = {})
{
    QJsonObject p{{"x", x}, {"y", 0}, {"width", 100}, {"height", 60}, {"label", "n"}, {"shape", "router"}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
        p.insert(it.key(), it.value());
    return p;
}

QJsonObject edgeRow(const QString& id, const QString& s, const QString& t)
{
    return {{"edge_id", id}, {"source_node_id", s}, {"target_node_id", t}, {"source_port", "EAST"}, {"target_port", "WEST"}};
}

void load(VisioScene& scene)
{
    QJsonArray objects{
        obj(kN1, "NODE", {}, node(0)),
        obj(kN2, "NODE", {}, node(200, {{"page", kDefaultPageId}, {"layers", QJsonArray{"hidden"}}})),
        obj(kN3, "NODE", {}, node(400, {{"layers", QJsonArray{"locked", "plain"}}})),
        obj(kBox, "CONTAINER", {}, {{"x", 0}, {"y", 300}, {"width", 400}, {"height", 300}, {"label", "Box"},
                                    {"shape", "container"}, {"page", kP2}}),
        obj(kN4, "NODE", kBox, node(40)),
        obj(kN5, "NODE", {}, node(700, {{"page", kP2}})),
        obj(kN6, "NODE", {}, node(900, {{"page", "deleted-page"}})),
        obj(kE1, "EDGE", {}, {{"waypoints", QJsonArray()}}),
        obj(kE2, "EDGE", {}, {{"waypoints", QJsonArray()}}),
        obj(kE3, "EDGE", {}, {{"waypoints", QJsonArray()}, {"layers", QJsonArray{"hidden"}}}),
    };
    scene.loadSnapshot(objects, QJsonArray{edgeRow(kE1, kN1, kN3), edgeRow(kE2, kN4, kN5), edgeRow(kE3, kN1, kN6)});
}

QSet<QString> shown(const VisioScene& scene)
{
    QSet<QString> out;
    for (const VisioNodeItem* n : scene.allNodes())
        if (n->isVisible())
            out.insert(n->id());
    for (const VisioEdgeItem* e : scene.allEdges())
        if (e->isVisible())
            out.insert(e->id());
    return out;
}

} // namespace

class TstPages : public QObject {
    Q_OBJECT
private slots:
    void pageModelRules()
    {
        PageSet pages;
        QVERIFY(!pages.loaded());
        QCOMPARE(pages.pageOf({}), kDefaultPageId);
        pages.setFromJson(pagesJson());
        QCOMPARE(pages.pages().size(), 2);
        QCOMPARE(pages.pages().first().name, QString("Core"));
        QCOMPARE(pages.pageOf({{"page", kP2}}), kP2);
        QCOMPARE(pages.pageOf({{"page", "gone"}}), kDefaultPageId); // unknown -> first page
        QCOMPARE(pages.uniqueName(), QString("Page-3"));
        QCOMPARE(pages.nextSortOrder(), 2);
        // Hidden only when ALL of its layers are hidden; locked when ANY is locked.
        QVERIFY(pages.hiddenByLayers({{"layers", QJsonArray{"hidden"}}}));
        QVERIFY(!pages.hiddenByLayers({{"layers", QJsonArray{"hidden", "plain"}}}));
        QVERIFY(!pages.hiddenByLayers({{"layers", QJsonArray{"removed-layer"}}})); // unknown ids ignored
        QVERIFY(pages.lockedByLayers({{"layers", QJsonArray{"plain", "locked"}}}));
        QVERIFY(!pages.printable({{"layers", QJsonArray{"locked"}}}));
        QVERIFY(pages.printable({{"layers", QJsonArray{"locked", "plain"}}}));
        QVERIFY(pages.printable({}));
        QCOMPARE(pages.layerColor({{"layers", QJsonArray{"plain", "locked"}}}), QString("#FF0000"));
        // Layers of another page don't apply.
        QVERIFY(!pages.hiddenByLayers({{"page", kP2}, {"layers", QJsonArray{"hidden"}}}));
        // JSON round trip (what PAGE_UPSERT sends).
        const Page core = *pages.page(kDefaultPageId);
        QCOMPARE(Page::fromJson(core.toJson()).layers, core.layers);
    }

    void sceneShowsOnePageAndHonoursLayers()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson()); // like INIT_GRAPH: pages before objects
        QCOMPARE(scene.currentPage(), kDefaultPageId);
        load(scene);
        // Page 1: N1, N3 (+ their link), N6 (unknown page); N2 and E3 on the hidden layer.
        QCOMPARE(shown(scene), (QSet<QString>{kN1, kN3, kN6, kE1}));
        QCOMPARE(scene.pageOfObject(kN4), kP2); // contents are on their container's page
        QCOMPARE(scene.pageOfObject(kE2), kP2);
        QVERIFY(scene.visibleItemsBoundingRect().right() < 1100);
        QVERIFY(scene.visibleItemsBoundingRect().bottom() < 100); // not the page-2 box
        // Locked layer: not selectable.
        QVERIFY(scene.isLayerLocked(kN3));
        QVERIFY(!scene.node(kN3)->flags().testFlag(QGraphicsItem::ItemIsSelectable));
        QVERIFY(scene.node(kN1)->flags().testFlag(QGraphicsItem::ItemIsSelectable));

        // Page 2: the box with its child, N5 and their link.
        scene.node(kN1)->setSelected(true);
        scene.setCurrentPage(kP2);
        QVERIFY(scene.selectedItems().isEmpty()); // switching pages clears the selection
        QCOMPARE(shown(scene), (QSet<QString>{kBox, kN4, kN5, kE2}));
        QCOMPARE(scene.objectsOnPage(kP2).size(), 4);

        // Collapsing the box still hides its child; expanding shows it again.
        scene.applyPropertiesLocal(kBox, {{"collapsed", true}}, 2);
        QVERIFY(!scene.node(kN4)->isVisible());
        scene.applyPropertiesLocal(kBox, {{"collapsed", false}}, 3);
        QVERIFY(scene.node(kN4)->isVisible());

        // Showing the hidden layer (a PAGES update) reveals N2 and E3 on page 1.
        scene.setCurrentPage(kDefaultPageId);
        pages.setFromJson(pagesJson(true));
        QCOMPARE(shown(scene), (QSet<QString>{kN1, kN2, kN3, kN6, kE1, kE3}));
        // Moving N5 to page 1 (its "page" property changes) shows it here.
        scene.applyPropertiesLocal(kN5, {{"page", kDefaultPageId}}, 2);
        QVERIFY(scene.node(kN5)->isVisible());
        // The shown page is deleted by someone: back to the first page.
        scene.setCurrentPage(kP2);
        pages.setFromJson(QJsonArray{pagesJson().first()});
        QCOMPARE(scene.currentPage(), kDefaultPageId);
    }

    void newObjectsLandOnTheCurrentPageAndLayer()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson());
        scene.setCurrentPage(kP2);
        scene.setActiveLayer("plain");
        ObjectRecord r;
        r.id = "00000000-0000-0000-0000-0000000000f1";
        r.objectType = kTypeNode;
        r.properties = node(0);
        ObjectRecord placed = r;
        placed.id = "00000000-0000-0000-0000-0000000000f2";
        placed.properties.insert("page", kDefaultPageId);
        placed.properties.insert("layers", QJsonArray());
        CreateObjectsCommand cmd(&scene, {r, placed}, "Add");
        const NetPlan plan = cmd.plan(NetDirection::Do);
        QCOMPARE(plan.creates.at(0).properties.value("page").toString(), kP2);
        QCOMPARE(plan.creates.at(0).properties.value("layers").toArray(), QJsonArray{"plain"});
        QCOMPARE(plan.creates.at(1).properties.value("page").toString(), kDefaultPageId); // kept
        QVERIFY(plan.creates.at(1).properties.value("layers").toArray().isEmpty());
        // Pasted copies drop the source page / layers (then get the current ones).
        load(scene);
        const QJsonObject c = clip::capture(&scene, {kN2});
        const QVector<ObjectRecord> copies = clip::instantiate(c, {});
        QVERIFY(!copies.first().properties.contains("page"));
        QVERIFY(!copies.first().properties.contains("layers"));
    }

    void layerDialogs()
    {
        PageSet pages;
        pages.setFromJson(pagesJson());
        const Page core = *pages.page(kDefaultPageId);
        LayersDialog dlg(core, "plain", {{"hidden", 2}}, nullptr);
        QCOMPARE(dlg.layers(), core.layers); // unchanged round trip
        QCOMPARE(dlg.activeLayer(), QString("plain"));
        QCOMPARE(dlg.table()->item(0, 6)->text(), QString("2")); // object count
        dlg.table()->item(0, 1)->setCheckState(Qt::Checked);     // make "Hidden" visible
        dlg.addLayer("Servers");
        dlg.removeRow(1); // "Locked"
        const QVector<Layer> out = dlg.layers();
        QCOMPARE(out.size(), 3);
        QVERIFY(out[0].visible);
        QCOMPARE(out[1].name, QString("Plain"));
        QCOMPARE(out[2].name, QString("Servers"));
        QVERIFY(!out[2].id.isEmpty() && out[2].visible && out[2].print && !out[2].locked);

        // Assign: checked added, unchecked removed, partial kept as it was.
        const QHash<QString, Qt::CheckState> state{
            {"hidden", Qt::Checked}, {"locked", Qt::Unchecked}, {"plain", Qt::PartiallyChecked}};
        QCOMPARE(AssignLayerDialog::apply({"locked", "plain"}, state), (QStringList{"plain", "hidden"}));
        QCOMPARE(AssignLayerDialog::apply({}, state), QStringList{"hidden"});
        AssignLayerDialog assign(core, state, nullptr);
        QCOMPARE(assign.list()->count(), 3);
        QCOMPARE(assign.state(), state);
    }

    void pageSwitchOnALargeNetworkIsFast()
    {
        // 3000 devices in a 60x50 grid, linked in rows, split over two pages.
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson());
        QJsonArray objects, edges;
        auto id = [](const char* kind, int i) { return QString("%1-0000-0000-0000-%2").arg(kind).arg(i, 12, 10, QChar('0')); };
        for (int i = 0; i < 3000; ++i) {
            const QString page = i < 1500 ? kDefaultPageId : kP2;
            objects.append(obj(id("aaaaaaaa", i), "NODE", {},
                               {{"x", (i % 60) * 180}, {"y", (i / 60) * 140}, {"width", 100}, {"height", 60},
                                {"label", QString("N%1").arg(i)}, {"shape", "switch"}, {"page", page}}));
            if (i % 60 != 0) {
                objects.append(obj(id("eeeeeeee", i), "EDGE", {}, {{"waypoints", QJsonArray()}}));
                edges.append(edgeRow(id("eeeeeeee", i), id("aaaaaaaa", i - 1), id("aaaaaaaa", i)));
            }
        }
        QElapsedTimer t;
        t.start();
        scene.loadSnapshot(objects, edges);
        const qint64 load = t.restart();
        scene.setCurrentPage(kP2);
        const qint64 toP2 = t.restart();
        scene.setCurrentPage(kDefaultPageId);
        const qint64 toP1 = t.elapsed();
        qInfo("3000 devices: load %lld ms, switch to page 2 %lld ms, back %lld ms", load, toP2, toP1);
        int visible = 0;
        for (const VisioNodeItem* n : scene.allNodes())
            visible += n->isVisible();
        QCOMPARE(visible, 1500);
        QVERIFY2(toP2 < 3000 && toP1 < 3000, "page switch too slow");
    }

    void mainWindowPageTabs()
    {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* pages = w.findChild<PageSet*>();
        auto* tabs = w.findChild<QTabBar*>("pageTabs");
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(pages && tabs && view);
        pages->setFromJson(pagesJson());
        load(*w.scene());
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), QString("Core"));
        QCOMPARE(tabs->tabText(1), QString("Edge"));
        QCOMPARE(tabs->currentIndex(), 0);

        // A page keeps its own view: zoom on page 1, visit page 2, come back.
        view->zoomToFit();
        view->setZoom(1.5);
        view->centerOn(100, 30);
        const qreal page1Zoom = view->zoom();
        tabs->setCurrentIndex(1);
        QCOMPARE(w.scene()->currentPage(), kP2);
        QVERIFY(w.scene()->node(kN5)->isVisible());
        tabs->setCurrentIndex(0);
        QCOMPARE(w.scene()->currentPage(), kDefaultPageId);
        QCOMPARE(view->zoom(), page1Zoom);

        // Selecting an object on another page (Find / Problems) shows that page.
        w.selectObjects({kN5}, false);
        QCOMPARE(w.scene()->currentPage(), kP2);
        QCOMPARE(tabs->currentIndex(), 1);
        QVERIFY(w.scene()->node(kN5)->isSelected());
    }
};

QTEST_MAIN(TstPages)
#include "tst_pages.moc"
