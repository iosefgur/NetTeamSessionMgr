// Data Graphics (decorations, automatic colours, drawing, legend) and Shape Reports
// (presets, scopes, grouping, sorting, CSV / HTML / TSV), offline.
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/DataGraphics.h"
#include "model/Pages.h"
#include "model/Report.h"
#include "net/SyncClient.h"
#include "ui/CanvasView.h"
#include "ui/DataGraphicsDialog.h"
#include "ui/MainWindow.h"
#include "ui/ReportDialog.h"

#include <QDir>
#include <QGraphicsView>
#include <QImage>
#include <QJsonArray>
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

using namespace visio;

namespace {

const QString kP2 = "22222222-0000-0000-0000-000000000000";

QJsonObject graphicsJson()
{
    return DataGraphics{{GraphicItem{GraphicItem::Type::Text, "ip_address", "below", false, {}, 0, 100},
                         GraphicItem{GraphicItem::Type::Color, "vendor", "below", false, {}, 0, 100},
                         GraphicItem{GraphicItem::Type::Icon, "status", "below", false,
                                     {{"up", "ok"}, {"down", "error"}}, 0, 100},
                         GraphicItem{GraphicItem::Type::Bar, "utilization", "right", false, {}, 0, 100}},
                        true}
        .toJson();
}

QJsonArray pagesJson(const QJsonObject& graphics)
{
    return QJsonArray{
        QJsonObject{{"id", kDefaultPageId}, {"name", "Core"}, {"sort_order", 0}, {"version", 1}, {"graphics", graphics}},
        QJsonObject{{"id", kP2}, {"name", "Edge"}, {"sort_order", 1}, {"version", 1}}};
}

QJsonObject obj(const QString& id, const QString& type, QJsonObject props)
{
    return {{"id", id}, {"object_type", type}, {"parent_id", QJsonValue()}, {"version", 1},
            {"locked_by", QJsonValue()}, {"properties", props}};
}

QString nid(int i) { return QString("00000000-0000-0000-0000-%1").arg(i, 12, 10, QChar('0')); }

// SW-1..SW-10 on page 1 (Cisco / Juniper alternating), R-1 on page 2, links in a chain.
void load(VisioScene& scene)
{
    QJsonArray objects, edges;
    for (int i = 1; i <= 10; ++i)
        objects.append(obj(nid(i), "NODE",
                           {{"x", i * 200}, {"y", 0}, {"width", 120}, {"height", 70}, {"label", QString("SW-%1").arg(i)},
                            {"shape", "switch"},
                            {"data", QJsonObject{{"vendor", i % 2 ? "Cisco" : "juniper"},
                                                 {"ip_address", QString("10.0.0.%1").arg(i)},
                                                 {"status", i == 3 ? "DOWN" : "up"},
                                                 {"utilization", i * 10},
                                                 {"port_count", 24}}}}));
    objects.append(obj(nid(11), "NODE",
                       {{"x", 0}, {"y", 400}, {"width", 120}, {"height", 70}, {"label", "R-1"}, {"shape", "router"},
                        {"page", kP2}, {"data", QJsonObject{{"vendor", "Cisco"}, {"ip_address", "10.9.0.1"}}}}));
    for (int i = 2; i <= 10; ++i) {
        const QString e = QString("eeeeeeee-0000-0000-0000-%1").arg(i, 12, 10, QChar('0'));
        objects.append(obj(e, "EDGE", {{"waypoints", QJsonArray()},
                                       {"data", QJsonObject{{"source_interface", QString("Gi0/%1").arg(i)},
                                                            {"speed", "1G"}, {"vlan", "10, \"core\""}}}}));
        edges.append(QJsonObject{{"edge_id", e}, {"source_node_id", nid(i - 1)}, {"target_node_id", nid(i)},
                                 {"source_port", "EAST"}, {"target_port", "WEST"}});
    }
    scene.loadSnapshot(objects, edges);
}

} // namespace

class TstDataGraphics : public QObject {
    Q_OBJECT
private slots:
    void decorations()
    {
        const DataGraphics g = DataGraphics::fromJson(graphicsJson());
        QCOMPARE(g.items.size(), 4);
        QCOMPARE(DataGraphics::fromJson(g.toJson()).toJson(), g.toJson()); // round trip
        const AutoColors autos{{"vendor", autoPalette({"Cisco", "juniper", "CISCO"})}};
        QCOMPARE(autos.value("vendor").size(), 2); // case-insensitive distinct values
        const Decoration d = decorate(g, {{"ip_address", "10.0.0.1"}, {"vendor", "cisco"}, {"status", "Down"},
                                          {"utilization", 150}},
                                      autos);
        QCOMPARE(d.texts.size(), 1);
        QCOMPARE(d.texts[0].text, QString("10.0.0.1"));
        QCOMPARE(d.texts[0].position, QString("below"));
        QCOMPARE(d.fill, QColor::fromString(autos.value("vendor").value("cisco")));
        QCOMPARE(d.icon, QString("error")); // "Down" matches "down"
        QCOMPARE(d.bar, 1.0);               // clamped
        QCOMPARE(d.barPosition, QString("right"));
        QVERIFY(decorate(g, {}, autos).isEmpty()); // no data: nothing shown
        // Labelled text; an explicit colour map.
        GraphicItem t{GraphicItem::Type::Text, "speed", "right", true, {}, 0, 100};
        GraphicItem c{GraphicItem::Type::Color, "vendor", "below", false, {{"Cisco", "#FF0000"}}, 0, 100};
        const Decoration e = decorate(DataGraphics{{t, c}, true}, {{"speed", "10G"}, {"vendor", "CISCO"}}, {});
        QCOMPARE(e.texts[0].text, QString("speed: 10G"));
        QCOMPARE(e.fill, QColor("#FF0000"));
        // Stable palette: sorted values, the same colours every time.
        QCOMPARE(autoPalette({"b", "a"}), autoPalette({"a", "b", "A"}));
    }

    void sceneShowsGraphicsOfTheCurrentPage()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson({}));
        load(scene);
        VisioNodeItem* sw1 = scene.node(nid(1));
        const QRectF plain = sw1->boundingRect();
        QVERIFY(!scene.dataGraphicsActive());
        QSignalSpy changed(&scene, &VisioScene::dataGraphicsChanged);
        pages.setFromJson(pagesJson(graphicsJson())); // someone saved data graphics on page 1
        QVERIFY(scene.dataGraphicsActive());
        QVERIFY(changed.count() >= 1);
        QVERIFY(sw1->boundingRect().height() > plain.height() + 40); // room for callouts
        QVERIFY(sw1->boundingRect().width() > plain.width() + 80);
        const Decoration d = scene.decorationFor(sw1->properties());
        QCOMPARE(d.texts.value(0).text, QString("10.0.0.1"));
        QVERIFY(d.fill.isValid());
        QCOMPARE(scene.decorationFor(scene.node(nid(3))->properties()).icon, QString("error"));
        // Legend: the vendor colours (automatic) and the status icons.
        const auto legend = scene.legend();
        QCOMPARE(legend.size(), 2);
        QCOMPARE(legend[0].title, QString("vendor"));
        QCOMPARE(legend[0].entries.size(), 2); // cisco, juniper (R-1 is on page 2)
        QCOMPARE(legend[1].entries.size(), 2);
        QVERIFY(legend[1].entries[0].second.startsWith("icon:"));
        // A new vendor value gets its own automatic colour (debounced).
        scene.applyPropertiesLocal(nid(2), {{"data", QJsonObject{{"vendor", "Arista"}}}}, 2);
        QTRY_COMPARE(scene.legend().at(0).entries.size(), 3);
        // Page 2 has no graphics; switching there turns them off.
        scene.setCurrentPage(kP2);
        QVERIFY(!scene.dataGraphicsActive());
        QCOMPARE(sw1->boundingRect(), plain);
    }

    void shapesAreDrawnWithTheirData()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        GraphicItem red{GraphicItem::Type::Color, "vendor", "below", false, {{"Cisco", "#FF0000"}}, 0, 100};
        pages.setFromJson(pagesJson(DataGraphics{{red}, false}.toJson()));
        load(scene);
        scene.setShowGrid(false);
        // Render SW-1 (Cisco) and look at its body: filled red.
        const QRectF body = scene.node(nid(1))->bodySceneRect();
        QImage img(int(body.width()), int(body.height()), QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        scene.render(&p, QRectF(0, 0, body.width(), body.height()), body);
        p.end();
        const QColor c = img.pixelColor(int(body.width()) - 10, int(body.height()) - 8);
        QVERIFY2(c.red() > 200 && c.green() < 80 && c.blue() < 80, qPrintable(c.name()));
    }

    void reports()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson({}));
        load(scene);
        const QVector<ReportDefinition> presets = reportPresets();
        QVERIFY(presets.size() >= 5);

        // Inventory, all pages: 11 devices, natural order (SW-2 before SW-10), page names.
        ReportTable t = runReport(&scene, &pages, presets[0]);
        QCOMPARE(t.objects, 11);
        QCOMPARE(t.headers.value(0), QString("Name"));
        QCOMPARE(t.rows[0][0], QString("R-1"));
        QCOMPARE(t.rows[1][0], QString("SW-1"));
        QCOMPARE(t.rows[2][0], QString("SW-2"));
        QCOMPARE(t.rows.last()[0], QString("SW-10"));
        QCOMPARE(t.rows[0].last(), QString("Edge")); // page name
        // This page only / the selection.
        ReportDefinition def = presets[0];
        def.scope = ReportDefinition::Scope::Page;
        QCOMPARE(runReport(&scene, &pages, def).objects, 10);
        def.scope = ReportDefinition::Scope::Selection;
        QCOMPARE(runReport(&scene, &pages, def, {nid(1), nid(4)}).objects, 2);

        // Connections: shape names at both ends + connector data.
        t = runReport(&scene, &pages, presets[1]);
        QCOMPARE(t.objects, 9);
        QCOMPARE(t.headers.mid(0, 2), (QStringList{"From", "source_interface"}));
        QCOMPARE(t.rows[0][0], QString("SW-1"));
        QCOMPARE(t.rows[0][2], QString("SW-2"));
        QCOMPARE(t.rows[0][1], QString("Gi0/2"));

        // Devices per vendor: counts only, values grouped case-sensitively as typed.
        t = runReport(&scene, &pages, presets[2]);
        QCOMPARE(t.headers, (QStringList{"vendor", "Count"}));
        QCOMPARE(t.rows.size(), 2);
        QCOMPARE(t.rows[0], (QStringList{"Cisco", "6"}));
        QCOMPARE(t.rows[1], (QStringList{"juniper", "5"}));

        // CSV quoting / HTML escaping / TSV for the clipboard.
        const QString csv = reportToCsv(runReport(&scene, &pages, presets[1]));
        QVERIFY2(csv.contains("\"10, \"\"core\"\"\""), qPrintable(csv.left(300)));
        QVERIFY(csv.startsWith("From,source_interface,To"));
        ReportTable evil;
        evil.title = "<b>x</b>";
        evil.headers = {"a"};
        evil.rows = {{"<script>"}};
        QVERIFY(reportToHtml(evil).contains("&lt;script&gt;"));
        QVERIFY(!reportToHtml(evil).contains("<script>"));
        QCOMPARE(reportToTsv(evil), QString("a\n<script>\n"));
    }

    void dialogs()
    {
        SyncClient sync;
        PageSet pages;
        VisioScene scene(&sync);
        scene.setPages(&pages);
        pages.setFromJson(pagesJson({}));
        load(scene);

        ReportDialog report(&scene, &pages, {});
        QCOMPARE(report.table().objects, 11); // preset 0: inventory
        report.choosePreset(1);
        QCOMPARE(report.table().objects, 9);
        QTemporaryDir dir;
        QVERIFY(report.exportTo(dir.filePath("links.csv")));
        QVERIFY(report.exportTo(dir.filePath("links.html")));
        QFile csv(dir.filePath("links.csv"));
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const QByteArray bytes = csv.readAll();
        QVERIFY(bytes.startsWith("\xEF\xBB\xBF" "From,")); // BOM for Excel
        QCOMPARE(bytes.count('\n'), 10);                      // header + 9 links
        QFile html(dir.filePath("links.html"));
        QVERIFY(html.open(QIODevice::ReadOnly));
        QVERIFY(html.readAll().contains("<td>SW-1</td>"));

        DataGraphicsDialog graphics(DataGraphics{}, {"vendor", "status"},
                                    {{"vendor", {"Cisco", "juniper"}}, {"status", {"DOWN", "up"}}});
        graphics.addItem(GraphicItem::Type::Icon, "status");
        graphics.fillFromDiagram();
        QCOMPARE(graphics.mapTable()->rowCount(), 2);
        const DataGraphics out = graphics.graphics();
        QCOMPARE(out.items.size(), 1);
        QCOMPARE(out.items[0].map.value("up"), QString("ok"));
        QCOMPARE(out.items[0].map.value("DOWN"), QString("error"));
        graphics.addItem(GraphicItem::Type::Color, "vendor");
        graphics.fillFromDiagram();
        QCOMPARE(graphics.graphics().items[1].map.size(), 2);
        QCOMPARE(graphics.list()->count(), 2);
    }

    void mainWindowLegend()
    {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* pages = w.findChild<PageSet*>();
        auto* legend = w.findChild<LegendWidget*>("legend");
        QVERIFY(pages && legend);
        pages->setFromJson(pagesJson({}));
        load(*w.scene());
        QVERIFY(!legend->isVisible());
        pages->setFromJson(pagesJson(graphicsJson()));
        QTRY_VERIFY(legend->isVisible());
        QCOMPARE(legend->sections().size(), 2);
        // Bottom-left corner of the drawing, also after scrolling / zooming.
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(view);
        view->zoomToFit();
        view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->value() + 300);
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->value() + 200);
        const QRect vp = view->viewport()->geometry();
        QVERIFY2(vp.contains(legend->geometry()),
                 qPrintable(QString("legend %1,%2 %3x%4").arg(legend->x()).arg(legend->y()).arg(legend->width()).arg(legend->height())));
        QVERIFY(legend->geometry().left() < vp.left() + 20 && legend->geometry().bottom() > vp.bottom() - 20);
        const QString out = qEnvironmentVariable("VISIO_IO_OUT");
        if (!out.isEmpty()) {
            view->fitInView(w.scene()->visibleItemsBoundingRect().adjusted(-60, -60, 60, 120), Qt::KeepAspectRatio);
            QTest::qWait(300);
            w.grab().save(QDir(out).filePath("data_graphics.png"));
        }
        pages->setFromJson(pagesJson({}));
        QTRY_VERIFY(!legend->isVisible());
    }
};

QTEST_MAIN(TstDataGraphics)
#include "tst_datagraphics.moc"
