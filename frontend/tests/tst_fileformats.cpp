// File import/export: Visio (.vsdx/.vsdm/.vstx/.vstm/.vssx), CSV, SVG, EMF, DXF.
// Set VISIO_IO_OUT=<dir> to keep the written files (external validation).
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "io/CsvFormat.h"
#include "io/DxfFormat.h"
#include "io/EmfFormat.h"
#include "io/SceneCapture.h"
#include "io/SvgFormat.h"
#include "io/VisioFormat.h"
#include "io/ZipArchive.h"

#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QTemporaryDir>
#include <QtTest>

using namespace visio;
using namespace visio::io;

namespace {

ObjectRecord node(const QString& id, const QString& shape, const QString& label, qreal x, qreal y, qreal w = 120,
                  qreal h = 60, const QString& parent = QString(), const QJsonObject& extra = {})
{
    ObjectRecord r;
    r.id = id;
    r.objectType = shape == QLatin1String("container") ? kTypeContainer : kTypeNode;
    r.parentId = parent;
    QJsonObject p{{"x", x}, {"y", y}, {"width", w}, {"height", h}, {"label", label}, {"shape", shape}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
        p.insert(it.key(), it.value());
    r.properties = p;
    return r;
}

ObjectRecord edge(const QString& id, const QString& s, const QString& t, const QString& sp = "EAST",
                  const QString& tp = "WEST", const QJsonObject& extra = {})
{
    ObjectRecord r;
    r.id = id;
    r.objectType = kTypeEdge;
    r.endpoints = {s, t, sp, tp};
    QJsonObject p{{"waypoints", QJsonArray()}, {"style", "orthogonal"}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
        p.insert(it.key(), it.value());
    r.properties = p;
    return r;
}

// A small network: site container with a router and a switch, a cloud, a free-form path, 2 links.
QVector<ObjectRecord> sampleRecords()
{
    return {
        node("c1", "container", "Site A", 0, 0, 420, 260),
        node("r1", "router", "Core Router", 40, 60, 140, 80, "c1",
             {{"data", QJsonObject{{"vendor", "Cisco"}, {"port_count", 48}, {"sfp", "4x SFP+"}, {"managed", true}}},
              {"fill", "#E0F2FE"},
              {"font_size", 11.0},
              {"bold", true}}),
        node("s1", "switch", "Access, \"Floor 1\"", 240, 60, 140, 80, "c1"),
        node("i1", "ellipse", "Internet", 600, 40, 160, 100, QString(), {{"fill", "#FFEEDD"}, {"line_color", "#AA5500"}}),
        node("p1", "path", "", 600, 300, 100, 50, QString(),
             {{"points", QJsonArray{QJsonArray{0, 0}, QJsonArray{1, 0}, QJsonArray{0.5, 1}}}, {"closed", true},
              {"fill", "#00FF00"}}),
        edge("e1", "r1", "s1", "EAST", "WEST", {{"label", "10G"}, {"line_color", "#FF0000"}, {"end_arrow", "none"}}),
        edge("e2", "s1", "i1", "NORTH", "SOUTH"),
    };
}

const ObjectRecord* byLabel(const QVector<ObjectRecord>& recs, const QString& label)
{
    for (const ObjectRecord& r : recs)
        if (!r.isEdge() && r.properties.value("label").toString() == label)
            return &r;
    return nullptr;
}

QString outDir(QTemporaryDir& tmp)
{
    const QString keep = qEnvironmentVariable("VISIO_IO_OUT");
    if (!keep.isEmpty()) {
        QDir().mkpath(keep);
        return keep;
    }
    return tmp.path();
}

void populateScene(VisioScene& scene)
{
    for (const ObjectRecord& r : sampleRecords())
        scene.ensureObject(r);
    scene.rerouteAll();
}

} // namespace

class TstFileFormats : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;

private slots:
    // ---------------------------------------------------------------- Visio
    void visioRoundTrip_data()
    {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<QString>("contentType");
        QTest::newRow("vsdx") << "vsdx" << "application/vnd.ms-visio.drawing.main+xml";
        QTest::newRow("vsdm") << "vsdm" << "application/vnd.ms-visio.drawing.macroEnabled.main+xml";
        QTest::newRow("vstx") << "vstx" << "application/vnd.ms-visio.template.main+xml";
        QTest::newRow("vstm") << "vstm" << "application/vnd.ms-visio.template.macroEnabled.main+xml";
    }

    void visioRoundTrip()
    {
        QFETCH(QString, suffix);
        QFETCH(QString, contentType);
        const QVector<ObjectRecord> recs = sampleRecords();
        QHash<QString, QPolygonF> routes{{"e1", QPolygonF{{220, 100}, {280, 100}}},
                                         {"e2", QPolygonF{{310, 60}, {310, 20}, {680, 20}, {680, 140}}}};
        const QString path = outDir(m_tmp) + "/roundtrip." + suffix;
        QString err;
        QVERIFY2(writeVisioDrawing(path, visioKindForSuffix(suffix), recs, routes, &err), qPrintable(err));

        ZipReader zip(path);
        QVERIFY(zip.isOpen());
        QVERIFY(zip.read("[Content_Types].xml").contains(contentType.toUtf8()));
        for (const char* part : {"_rels/.rels", "visio/document.xml", "visio/pages/pages.xml", "visio/pages/page1.xml",
                                 "visio/_rels/document.xml.rels", "visio/pages/_rels/pages.xml.rels",
                                 "docProps/core.xml", "docProps/app.xml"})
            QVERIFY2(zip.contains(part), part);

        ImportedDiagram in;
        QVERIFY2(readVisioDrawing(path, &in, &err), qPrintable(err));
        int nodes = 0, edges = 0;
        for (const ObjectRecord& r : in.records)
            (r.isEdge() ? edges : nodes)++;
        QCOMPARE(nodes, 5);
        QCOMPARE(edges, 2);
        const ObjectRecord* router = byLabel(in.records, "Core Router");
        const ObjectRecord* sw = byLabel(in.records, "Access, \"Floor 1\"");
        const ObjectRecord* site = byLabel(in.records, "Site A");
        const ObjectRecord* cloud = byLabel(in.records, "Internet");
        QVERIFY(router && sw && site && cloud);
        QVERIFY(site->isContainer());
        QCOMPARE(router->parentId, site->id);
        QCOMPARE(router->properties.value("shape").toString(), QString("router"));
        QCOMPARE(cloud->properties.value("shape").toString(), QString("ellipse"));
        // container-relative geometry survives (x/y/w/h within half a pixel)
        QVERIFY(std::abs(router->properties.value("x").toDouble() - 40) < 0.5);
        QVERIFY(std::abs(router->properties.value("y").toDouble() - 60) < 0.5);
        QVERIFY(std::abs(router->properties.value("width").toDouble() - 140) < 0.5);
        // relative position between top-level objects too
        QVERIFY(std::abs((cloud->properties.value("x").toDouble() - site->properties.value("x").toDouble()) - 600) < 0.5);
        const QJsonObject data = router->properties.value("data").toObject();
        QCOMPARE(data.value("vendor").toString(), QString("Cisco"));
        QCOMPARE(data.value("port_count").toDouble(), 48.0);
        QCOMPARE(data.value("managed").toBool(), true);
        QCOMPARE(QColor::fromString(router->properties.value("fill").toString()), QColor("#e0f2fe"));
        QCOMPARE(router->properties.value("bold").toBool(), true);
        bool found = false;
        for (const ObjectRecord& r : in.records) {
            if (!r.isEdge() || r.properties.value("label").toString() != "10G")
                continue;
            found = true;
            QCOMPARE(r.endpoints.sourceNodeId, router->id);
            QCOMPARE(r.endpoints.targetNodeId, sw->id);
            QCOMPARE(r.endpoints.sourcePort, QString("EAST"));
            QCOMPARE(QColor::fromString(r.properties.value("line_color").toString()), QColor("#ff0000"));
            QCOMPARE(r.properties.value("end_arrow").toString(), QString("none"));
        }
        QVERIFY(found);
        const ObjectRecord* path1 = nullptr;
        for (const ObjectRecord& r : in.records)
            if (r.properties.value("shape").toString() == "path")
                path1 = &r;
        QVERIFY(path1);
        QCOMPARE(path1->properties.value("points").toArray().size(), 3);
        // fresh ids
        for (const ObjectRecord& r : in.records)
            QVERIFY(!QStringList({"c1", "r1", "s1", "i1", "p1", "e1", "e2"}).contains(r.id));
    }

    void visioThirdPartyDrawing()
    {
        // A file shaped like Visio's own output: masters, an instance, plain
        // geometry, a group, a glued connector and a loose line; no Ntsm cells.
        const QString ns = "xmlns='http://schemas.microsoft.com/office/visio/2012/main' "
                           "xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'";
        auto rels = [](const QString& body) {
            return ("<?xml version='1.0'?><Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'>" +
                    body + "</Relationships>").toUtf8();
        };
        const QString rel = "<Relationship Id='%1' Type='http://schemas.microsoft.com/visio/2010/relationships/%2' Target='%3'/>";
        ZipEntries files{
            {"[Content_Types].xml", "<Types/>"},
            {"_rels/.rels", rels(rel.arg("rId1", "document", "visio/document.xml"))},
            {"visio/document.xml", ("<VisioDocument " + ns + "/>").toUtf8()},
            {"visio/_rels/document.xml.rels",
             rels(rel.arg("rId1", "masters", "masters/masters.xml") + rel.arg("rId2", "pages", "pages/pages.xml"))},
            {"visio/masters/masters.xml",
             ("<Masters " + ns + "><Master ID='2' NameU='Router' Name='Router'><Rel r:id='rId1'/></Master></Masters>").toUtf8()},
            {"visio/masters/_rels/masters.xml.rels", rels(rel.arg("rId1", "master", "master1.xml"))},
            {"visio/masters/master1.xml",
             ("<MasterContents " + ns + "><Shapes><Shape ID='5' Type='Shape'>"
              "<Cell N='Width' V='1'/><Cell N='Height' V='0.75'/><Cell N='LocPinX' V='0.5'/><Cell N='LocPinY' V='0.375'/>"
              "<Section N='Property'><Row N='Vendor'><Cell N='Value' V='Juniper' U='STR'/><Cell N='Label' V='vendor'/></Row></Section>"
              "</Shape></Shapes></MasterContents>").toUtf8()},
            {"visio/pages/pages.xml",
             ("<Pages " + ns + "><Page ID='0' NameU='Page-1'><PageSheet><Cell N='PageWidth' V='11'/>"
              "<Cell N='PageHeight' V='8.5'/></PageSheet><Rel r:id='rId1'/></Page>"
              "<Page ID='1' NameU='VBackground-1' Background='1'><Rel r:id='rId2'/></Page></Pages>").toUtf8()},
            {"visio/pages/_rels/pages.xml.rels", rels(rel.arg("rId1", "page", "page1.xml") + rel.arg("rId2", "page", "page2.xml"))},
            {"visio/pages/page2.xml", ("<PageContents " + ns + "><Shapes/></PageContents>").toUtf8()},
            {"visio/pages/page1.xml",
             ("<PageContents " + ns + "><Shapes>"
              // master instance (router) with own text and overridden shape data
              "<Shape ID='1' Type='Shape' Master='2'><Cell N='PinX' V='2'/><Cell N='PinY' V='7'/>"
              "<Section N='Property'><Row N='Site'><Cell N='Value' V='HQ' U='STR'/><Cell N='Label' V='site'/></Row></Section>"
              "<Text>R-1</Text></Shape>"
              // plain rectangle geometry
              "<Shape ID='2' Type='Shape'><Cell N='PinX' V='6'/><Cell N='PinY' V='7'/><Cell N='Width' V='2'/>"
              "<Cell N='Height' V='1'/><Cell N='LocPinX' V='1'/><Cell N='LocPinY' V='0.5'/>"
              "<Cell N='FillForegnd' V='#FFCC00'/><Section N='Geometry' IX='0'>"
              "<Row T='RelMoveTo' IX='1'><Cell N='X' V='0'/><Cell N='Y' V='0'/></Row>"
              "<Row T='RelLineTo' IX='2'><Cell N='X' V='1'/><Cell N='Y' V='0'/></Row>"
              "<Row T='RelLineTo' IX='3'><Cell N='X' V='1'/><Cell N='Y' V='1'/></Row>"
              "<Row T='RelLineTo' IX='4'><Cell N='X' V='0'/><Cell N='Y' V='1'/></Row>"
              "<Row T='RelLineTo' IX='5'><Cell N='X' V='0'/><Cell N='Y' V='0'/></Row></Section><Text>Box</Text></Shape>"
              // plain group of two ellipses -> flattened
              "<Shape ID='3' Type='Group'><Cell N='PinX' V='2'/><Cell N='PinY' V='3'/><Cell N='Width' V='3'/>"
              "<Cell N='Height' V='1'/><Cell N='LocPinX' V='1.5'/><Cell N='LocPinY' V='0.5'/><Shapes>"
              "<Shape ID='4' Type='Shape'><Cell N='PinX' V='0.5'/><Cell N='PinY' V='0.5'/><Cell N='Width' V='1'/>"
              "<Cell N='Height' V='1'/><Cell N='LocPinX' V='0.5'/><Cell N='LocPinY' V='0.5'/><Section N='Geometry' IX='0'>"
              "<Row T='Ellipse' IX='1'><Cell N='X' V='0.5'/><Cell N='Y' V='0.5'/><Cell N='A' V='1'/><Cell N='B' V='0.5'/>"
              "<Cell N='C' V='0.5'/><Cell N='D' V='1'/></Row></Section></Shape>"
              "<Shape ID='5' Type='Shape'><Cell N='PinX' V='2.5'/><Cell N='PinY' V='0.5'/><Cell N='Width' V='1'/>"
              "<Cell N='Height' V='1'/><Cell N='LocPinX' V='0.5'/><Cell N='LocPinY' V='0.5'/><Section N='Geometry' IX='0'>"
              "<Row T='Ellipse' IX='1'><Cell N='X' V='0.5'/><Cell N='Y' V='0.5'/><Cell N='A' V='1'/><Cell N='B' V='0.5'/>"
              "<Cell N='C' V='0.5'/><Cell N='D' V='1'/></Row></Section></Shape></Shapes></Shape>"
              // glued connector router -> box
              "<Shape ID='6' Type='Shape'><Cell N='BeginX' V='2.5'/><Cell N='BeginY' V='7'/><Cell N='EndX' V='5'/>"
              "<Cell N='EndY' V='7'/><Cell N='ObjType' V='2'/><Text>uplink</Text></Shape>"
              // loose line
              "<Shape ID='7' Type='Shape'><Cell N='BeginX' V='1'/><Cell N='BeginY' V='1'/><Cell N='EndX' V='4'/>"
              "<Cell N='EndY' V='1'/></Shape>"
              "</Shapes><Connects>"
              "<Connect FromSheet='6' FromCell='BeginX' ToSheet='1'/><Connect FromSheet='6' FromCell='EndX' ToSheet='2'/>"
              "</Connects></PageContents>").toUtf8()},
            {"visio/vbaProject.bin", "macros"},
        };
        const QString path = outDir(m_tmp) + "/thirdparty.vsdm";
        QString err;
        QVERIFY(writeZip(path, files, &err));
        ImportedDiagram in;
        QVERIFY2(readVisioDrawing(path, &in, &err), qPrintable(err));
        const ObjectRecord* router = byLabel(in.records, "R-1");
        const ObjectRecord* box = byLabel(in.records, "Box");
        QVERIFY(router && box);
        QCOMPARE(router->properties.value("shape").toString(), QString("router"));
        QCOMPARE(router->properties.value("width").toDouble(), 96.0); // master width 1 in
        QCOMPARE(router->properties.value("data").toObject().value("vendor").toString(), QString("Juniper"));
        QCOMPARE(router->properties.value("data").toObject().value("site").toString(), QString("HQ"));
        QCOMPARE(box->properties.value("shape").toString(), QString("rectangle"));
        QCOMPARE(box->properties.value("fill").toString(), QString("#ffcc00"));
        // y flip: router (PinY 7 of 8.5) is above the group (PinY 3)
        int ellipses = 0, paths = 0, edges = 0;
        for (const ObjectRecord& r : in.records) {
            if (r.isEdge()) {
                ++edges;
                QCOMPARE(r.endpoints.sourceNodeId, router->id);
                QCOMPARE(r.endpoints.targetNodeId, box->id);
                QCOMPARE(r.properties.value("label").toString(), QString("uplink"));
                QCOMPARE(r.endpoints.sourcePort, QString("EAST"));
            } else if (r.properties.value("shape").toString() == "ellipse") {
                ++ellipses;
                QVERIFY(r.properties.value("y").toDouble() > router->properties.value("y").toDouble());
            } else if (r.properties.value("shape").toString() == "path") {
                ++paths;
            }
        }
        QCOMPARE(ellipses, 2);
        QCOMPARE(edges, 1);
        QCOMPARE(paths, 1);
        QVERIFY(in.warnings.join(' ').contains("macros"));
        QVERIFY(in.warnings.join(' ').contains("background"));
    }

    void visioStencilRoundTrip()
    {
        StencilCategory cat;
        cat.id = "cat";
        cat.name = "Data Center";
        for (int i = 0; i < 3; ++i) {
            StencilItem it;
            it.id = QString("item%1").arg(i);
            it.name = QStringList{"Spine", "Leaf", "Big Database"}[i];
            it.shape = QStringList{"switch", "switch", "database"}[i];
            it.width = 140 + i * 10;
            it.height = 80;
            it.properties = {{"vendor", "Arista"}, {"port_count", 32 + i}};
            it.style = {{"fill", "#E0F2FE"}};
            cat.items.append(it);
        }
        for (const char* suffix : {"vssx", "vssm"}) {
            const QString path = outDir(m_tmp) + "/stencil." + suffix;
            QString err;
            QVERIFY2(writeVisioStencil(path, visioKindForSuffix(suffix), cat, &err), qPrintable(err));
            QVERIFY(ZipReader(path).read("[Content_Types].xml").contains(
                QString("application/vnd.ms-visio.stencil%1.main+xml").arg(QString(suffix) == "vssm" ? ".macroEnabled" : "").toUtf8()));
            StencilCategory back;
            QStringList warnings;
            QVERIFY2(readVisioStencil(path, &back, &warnings, &err), qPrintable(err));
            QCOMPARE(back.name, QString("stencil"));
            QCOMPARE(back.items.size(), 3);
            QCOMPARE(back.items[2].name, QString("Big Database"));
            QCOMPARE(back.items[2].shape, QString("database"));
            QVERIFY(std::abs(back.items[1].width - 150) < 0.5);
            QCOMPARE(back.items[0].properties.value("vendor").toString(), QString("Arista"));
            QCOMPARE(back.items[2].properties.value("port_count").toDouble(), 34.0);
            QCOMPARE(back.items[0].style.value("fill").toString(), QString("#E0F2FE"));
            QVERIFY(back.items[0].id != "item0");
        }
        ImportedDiagram notADrawing;
        QString err;
        QVERIFY(!readVisioDrawing(outDir(m_tmp) + "/stencil.vssx", &notADrawing, &err));
        QVERIFY(err.contains("stencil"));
    }

    // ---------------------------------------------------------------- CSV
    void csvRoundTrip()
    {
        const QByteArray csv = csvBytes(sampleRecords());
        ImportedDiagram in;
        QString err;
        QVERIFY2(parseCsv(csv, &in, &err), qPrintable(err));
        QCOMPARE(in.records.size(), 7);
        const ObjectRecord* router = byLabel(in.records, "Core Router");
        const ObjectRecord* site = byLabel(in.records, "Site A");
        const ObjectRecord* sw = byLabel(in.records, "Access, \"Floor 1\"");
        QVERIFY(router && site && sw);
        QCOMPARE(router->parentId, site->id);
        QCOMPARE(router->properties.value("x").toDouble(), 40.0);
        QCOMPARE(router->properties.value("data").toObject().value("port_count").toDouble(), 48.0);
        QCOMPARE(router->properties.value("data").toObject().value("managed").toBool(), true);
        QCOMPARE(router->properties.value("bold").toBool(), true);
        int edges = 0;
        for (const ObjectRecord& r : in.records)
            if (r.isEdge() && r.properties.value("label").toString() == "10G") {
                ++edges;
                QCOMPARE(r.endpoints.sourceNodeId, router->id);
                QCOMPARE(r.endpoints.targetNodeId, sw->id);
            }
        QCOMPARE(edges, 1);
        QVERIFY(QString::fromUtf8(csv).section('\n', 0, 0).contains("vendor"));
        if (!qEnvironmentVariable("VISIO_IO_OUT").isEmpty()) {
            QString e;
            writeCsv(outDir(m_tmp) + "/roundtrip.csv", sampleRecords(), &e);
        }
    }

    void csvHandWritten()
    {
        // Excel (European locale) style: semicolons, no ids, no kind, no positions,
        // references by name, quoted text with separators and a line break.
        const QByteArray csv = "\xEF\xBB\xBFName;Type;Vendor;Parent;From;To;Port Count\r\n"
                               "Site North;;;;;;\r\n"
                               "\"Core; main\";Router;Cisco;;;;48\r\n"
                               "sw-1;Access switch;Arista;Site North;;;24\r\n"
                               "\"Server\nrack 2\";Server;Dell;Site North;;;\r\n"
                               "uplink;;;;\"Core; main\";sw-1;\r\n"
                               "broken;;;;nowhere;sw-1;\r\n";
        ImportedDiagram in;
        QString err;
        QVERIFY2(parseCsv(csv, &in, &err), qPrintable(err));
        const ObjectRecord* core = byLabel(in.records, "Core; main");
        const ObjectRecord* sw = byLabel(in.records, "sw-1");
        const ObjectRecord* server = byLabel(in.records, "Server\nrack 2");
        const ObjectRecord* site = byLabel(in.records, "Site North");
        QVERIFY(core && sw && server && site);
        QCOMPARE(core->properties.value("shape").toString(), QString("router"));
        QCOMPARE(sw->properties.value("shape").toString(), QString("switch"));
        QCOMPARE(server->properties.value("shape").toString(), QString("server"));
        QCOMPARE(core->properties.value("data").toObject().value("Vendor").toString(), QString("Cisco"));
        QCOMPARE(core->properties.value("data").toObject().value("Port Count").toDouble(), 48.0);
        // "Site North" is referenced as a parent but is a plain row (no kind): not a container
        QVERIFY(sw->parentId.isEmpty());
        QVERIFY(in.warnings.join(' ').contains("not a container"));
        int edges = 0;
        for (const ObjectRecord& r : in.records)
            if (r.isEdge()) {
                ++edges;
                QCOMPARE(r.endpoints.sourceNodeId, core->id);
                QCOMPARE(r.endpoints.targetNodeId, sw->id);
                QCOMPARE(r.properties.value("label").toString(), QString("uplink"));
            }
        QCOMPARE(edges, 1);
        QVERIFY(in.warnings.join(' ').contains("nowhere"));
        // grid layout: distinct positions
        QVERIFY(core->properties.value("x").toDouble() != sw->properties.value("x").toDouble() ||
                core->properties.value("y").toDouble() != sw->properties.value("y").toDouble());

        ImportedDiagram bad;
        QVERIFY(!parseCsv("just one line", &bad, &err));
    }

    // ---------------------------------------------------------------- SVG
    void svgImport()
    {
        const QByteArray svg =
            "<?xml version=\"1.0\"?>\n"
            "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200mm\" height=\"100mm\" viewBox=\"0 0 200 100\">\n"
            "  <style>.x{fill:red}</style>\n"
            "  <defs><linearGradient id=\"g\"/></defs>\n"
            "  <g transform=\"translate(10,5) scale(2)\" style=\"stroke:#0000ff;stroke-width:0.5\">\n"
            "    <rect x=\"0\" y=\"0\" width=\"20\" height=\"10\" fill=\"#ff0000\"/>\n"
            "    <circle cx=\"40\" cy=\"5\" r=\"5\" fill=\"none\"/>\n"
            "    <path d=\"M0 20 C 10 30, 20 30, 30 20 A 5 5 0 0 1 40 20 Z\" fill=\"url(#g)\"/>\n"
            "    <polyline points=\"0,40 10,45 20,40\" fill=\"none\"/>\n"
            "    <text x=\"0\" y=\"60\" font-size=\"4\" font-family=\"'Arial', sans-serif\" font-weight=\"bold\">Hello <tspan>world</tspan></text>\n"
            "    <rect x=\"50\" y=\"50\" width=\"5\" height=\"5\" display=\"none\"/>\n"
            "  </g>\n"
            "  <image href=\"x.png\" x=\"0\" y=\"0\" width=\"1\" height=\"1\"/>\n"
            "</svg>\n";
        VectorDrawing d;
        QString err;
        QVERIFY2(parseSvg(svg, &d, &err), qPrintable(err));
        int rects = 0, ellipses = 0, paths = 0, texts = 0;
        for (const VectorItem& it : d.items) {
            switch (it.kind) {
            case VectorItem::Rect: {
                ++rects;
                const qreal mm = 96.0 / 25.4; // viewBox units are mm here
                QVERIFY(std::abs(it.rect.x() - 10 * mm) < 0.01);
                QVERIFY(std::abs(it.rect.width() - 40 * mm) < 0.01);
                QCOMPARE(it.fill, QColor("#ff0000"));
                QCOMPARE(it.stroke, QColor("#0000ff"));
                QVERIFY(std::abs(it.strokeWidth - 1.0 * mm) < 0.01);
                break;
            }
            case VectorItem::Ellipse: ++ellipses; QVERIFY(!it.fill.isValid()); break;
            case VectorItem::Path: ++paths; break;
            case VectorItem::Text:
                ++texts;
                QCOMPARE(it.text, QString("Hello world"));
                QVERIFY(it.bold);
                QCOMPARE(it.fontFamily, QString("Arial"));
                break;
            }
        }
        QCOMPARE(rects, 1); // the hidden one is skipped
        QCOMPARE(ellipses, 1);
        QCOMPARE(paths, 2);
        QCOMPARE(texts, 1);
        QVERIFY(d.warnings.join(' ').contains("CSS"));
        QVERIFY(d.warnings.join(' ').contains("images"));
        QVERIFY(d.warnings.join(' ').contains("gradients"));
        // the curved/arc path is flattened into many points and closed
        for (const VectorItem& it : d.items)
            if (it.kind == VectorItem::Path && it.closed)
                QVERIFY(it.points.size() > 10);

        const QVector<ObjectRecord> recs = recordsFromDrawing(d, 1000, nullptr);
        QCOMPARE(recs.size(), 5);
        for (const ObjectRecord& r : recs) {
            if (r.properties.value("shape").toString() != "path")
                continue;
            for (const QJsonValue& v : r.properties.value("points").toArray()) {
                const QJsonArray xy = v.toArray();
                QVERIFY(xy[0].toDouble() >= -1e-9 && xy[0].toDouble() <= 1 + 1e-9);
                QVERIFY(xy[1].toDouble() >= -1e-9 && xy[1].toDouble() <= 1 + 1e-9);
            }
        }
        VectorDrawing notSvg;
        QVERIFY(!parseSvg("<html><body/></html>", &notSvg, &err));
    }

    // ------------------------------------------------- scene capture + vector writers
    void captureAndVectorRoundTrips()
    {
        VisioScene scene(nullptr);
        populateScene(scene);
        scene.node("r1")->setSelected(true); // decorations must not be exported
        const VectorDrawing d = captureScene(&scene);
        QVERIFY(!scene.isExporting());
        int texts = 0, paths = 0;
        QStringList labels;
        for (const VectorItem& it : d.items) {
            if (it.kind == VectorItem::Text) {
                ++texts;
                labels.append(it.text);
            } else if (it.kind == VectorItem::Path) {
                ++paths;
            }
            QVERIFY2(!(it.stroke == QColor(0x25, 0x63, 0xEB)), "selection colour exported");
        }
        // (labels wrap inside their shape: one text item per line)
        QVERIFY(labels.join(' ').contains("Core"));
        QVERIFY(labels.join(' ').contains("Router"));
        QVERIFY(labels.contains("10G"));
        QVERIFY(paths > 5); // connectors, glyphs, the free-form path

        // selection only: the switch and its connectors to exported shapes
        const VectorDrawing part = captureScene(&scene, {"s1"});
        QStringList partLabels;
        for (const VectorItem& it : part.items)
            if (it.kind == VectorItem::Text)
                partLabels.append(it.text);
        QVERIFY(partLabels.join(' ').contains("Access"));
        QVERIFY(!partLabels.join(' ').contains("Core"));
        QVERIFY(!partLabels.contains("10G"));

        // SVG writer -> reader
        VectorDrawing svgBack;
        QString err;
        QVERIFY2(parseSvg(svgBytes(d), &svgBack, &err), qPrintable(err));
        QCOMPARE(svgBack.items.size(), d.items.size());

        // EMF writer -> reader: same primitives at the same place (1/16 px precision)
        const QByteArray emf = emfBytes(d);
        QCOMPARE(emf.mid(40, 4), QByteArray(" EMF"));
        VectorDrawing emfBack;
        QVERIFY2(parseEmf(emf, &emfBack, &err), qPrintable(err));
        QCOMPARE(emfBack.items.size(), d.items.size());
        const QPointF shift = emfBack.bounds().topLeft() - d.bounds().topLeft();
        for (int i = 0; i < d.items.size(); ++i) {
            QCOMPARE(emfBack.items[i].kind, d.items[i].kind);
            if (d.items[i].kind == VectorItem::Path) {
                QCOMPARE(emfBack.items[i].points.size(), d.items[i].points.size());
                QVERIFY(QLineF(emfBack.items[i].points[0] - shift, d.items[i].points[0]).length() < 0.1);
            }
            if (d.items[i].kind == VectorItem::Text)
                QCOMPARE(emfBack.items[i].text, d.items[i].text);
        }

        // DXF writer -> reader: outlines and text
        const QByteArray dxf = dxfBytes(d);
        VectorDrawing dxfBack;
        QVERIFY2(parseDxf(dxf, &dxfBack, &err), qPrintable(err));
        int dxfTexts = 0;
        for (const VectorItem& it : dxfBack.items)
            dxfTexts += it.kind == VectorItem::Text ? 1 : 0;
        QCOMPARE(dxfTexts, texts);
        QVERIFY(dxfBack.items.size() > paths / 2);

        if (!qEnvironmentVariable("VISIO_IO_OUT").isEmpty()) {
            QVERIFY(writeSvg(outDir(m_tmp) + "/scene.svg", d, &err));
            QVERIFY(writeEmf(outDir(m_tmp) + "/scene.emf", d, &err));
            QVERIFY(writeDxf(outDir(m_tmp) + "/scene.dxf", d, &err));
        }
    }

    void dxfImport()
    {
        auto g = [](int code, const QString& v) { return QString("%1\n%2\n").arg(code).arg(v); };
        QString s;
        s += g(0, "SECTION") + g(2, "TABLES") + g(0, "TABLE") + g(2, "LAYER") + g(0, "LAYER") + g(2, "WALLS") +
             g(62, "1") + g(0, "LAYER") + g(2, "HIDDEN") + g(62, "-3") + g(0, "ENDTAB") + g(0, "ENDSEC");
        s += g(0, "SECTION") + g(2, "BLOCKS") + g(0, "BLOCK") + g(2, "SYM") + g(10, "0") + g(20, "0") +
             g(0, "LINE") + g(8, "0") + g(10, "0") + g(20, "0") + g(11, "10") + g(21, "0") + g(0, "ENDBLK") + g(0, "ENDSEC");
        s += g(0, "SECTION") + g(2, "ENTITIES");
        s += g(0, "LINE") + g(8, "WALLS") + g(10, "0") + g(20, "0") + g(11, "100") + g(21, "0");
        s += g(0, "LWPOLYLINE") + g(8, "0") + g(62, "3") + g(90, "2") + g(70, "0") + g(10, "0") + g(20, "50") + g(42, "1") +
             g(10, "100") + g(20, "50");
        s += g(0, "CIRCLE") + g(8, "0") + g(10, "200") + g(20, "200") + g(40, "25");
        s += g(0, "TEXT") + g(8, "0") + g(10, "0") + g(20, "300") + g(40, "10") + g(1, "Room %%c 101");
        s += g(0, "MTEXT") + g(8, "0") + g(10, "0") + g(20, "400") + g(40, "10") + g(1, "{\\fArial;Line one}\\PLine two");
        s += g(0, "INSERT") + g(8, "0") + g(2, "SYM") + g(10, "300") + g(20, "0") + g(41, "2") + g(42, "2");
        s += g(0, "LINE") + g(8, "HIDDEN") + g(10, "0") + g(20, "0") + g(11, "1") + g(21, "1");
        s += g(0, "HATCH") + g(8, "0");
        s += g(0, "ENDSEC") + g(0, "EOF");
        VectorDrawing d;
        QString err;
        QVERIFY2(parseDxf(s.toUtf8(), &d, &err), qPrintable(err));
        int paths = 0, ellipses = 0;
        QStringList texts;
        for (const VectorItem& it : d.items) {
            if (it.kind == VectorItem::Path)
                ++paths;
            else if (it.kind == VectorItem::Ellipse)
                ++ellipses;
            else if (it.kind == VectorItem::Text)
                texts.append(it.text);
        }
        QCOMPARE(paths, 3);    // LINE, bulge polyline, INSERTed LINE (hidden layer skipped)
        QCOMPARE(ellipses, 1); // CIRCLE
        QVERIFY(texts.contains(QString("Room ⌀ 101")));
        QVERIFY(texts.contains(QString("Line one\nLine two")));
        QVERIFY(d.warnings.join(' ').contains("HATCH"));
        // layer colour (ACI 1 = red) on the LINE; bulge 1 = half circle -> many points
        bool red = false, arc = false;
        for (const VectorItem& it : d.items) {
            red = red || (it.kind == VectorItem::Path && it.stroke == QColor(255, 0, 0));
            arc = arc || (it.kind == VectorItem::Path && it.points.size() > 10);
        }
        QVERIFY(red);
        QVERIFY(arc);
        // y flipped: the circle (y=200) ends above the text (y=300) in DXF -> below in scene
        qreal circleY = 0, textY = 0;
        for (const VectorItem& it : d.items) {
            if (it.kind == VectorItem::Ellipse)
                circleY = it.rect.center().y();
            if (it.kind == VectorItem::Text && it.text.startsWith("Room"))
                textY = it.rect.center().y();
        }
        QVERIFY(circleY > textY);

        VectorDrawing binary;
        QVERIFY(!parseDxf("AutoCAD Binary DXF\r\n\x1a", &binary, &err));
        QVERIFY(err.contains("binary"));
    }

    void emfThirdPartyRecords()
    {
        // Hand-made EMF: MM_ANISOTROPIC, a world transform, a rectangle, a
        // poly-polygon (16 bit), a path bracket and EXTTEXTOUTW.
        QByteArray b;
        auto u32 = [&](quint32 v) { b.append(reinterpret_cast<const char*>(&v), 4); };
        auto i16 = [&](qint16 v) { b.append(reinterpret_cast<const char*>(&v), 2); };
        auto f32 = [&](float v) { b.append(reinterpret_cast<const char*>(&v), 4); };
        auto rec = [&](quint32 type, const std::function<void()>& body) {
            const qsizetype start = b.size();
            u32(type);
            u32(0);
            body();
            while ((b.size() - start) % 4)
                b.append('\0');
            const quint32 size = quint32(b.size() - start);
            memcpy(b.data() + start + 4, &size, 4);
        };
        rec(1, [&] {
            for (int i = 0; i < 8; ++i) u32(0);
            u32(0x464D4520); u32(0x10000); u32(0); u32(0); u32(0); u32(0); u32(0); u32(0);
            u32(1920); u32(1080); u32(508); u32(286);
        });
        rec(17, [&] { u32(8); });                 // MM_ANISOTROPIC
        rec(9, [&] { u32(200); u32(200); });       // window ext 200 -> viewport 100: half size
        rec(11, [&] { u32(100); u32(100); });
        rec(35, [&] { f32(1); f32(0); f32(0); f32(1); f32(20); f32(0); }); // world: +20 x
        rec(39, [&] { u32(1); u32(0); u32(0x0000FF); u32(0); });           // red brush (COLORREF 0x00BBGGRR)
        rec(37, [&] { u32(1); });
        rec(43, [&] { u32(0); u32(0); u32(100); u32(50); });                // RECTANGLE
        rec(91, [&] {                                                         // POLYPOLYGON16: 2 triangles
            for (int i = 0; i < 4; ++i) u32(0);
            u32(2); u32(6); u32(3); u32(3);
            i16(0); i16(100); i16(10); i16(100); i16(5); i16(110);
            i16(50); i16(100); i16(60); i16(100); i16(55); i16(110);
        });
        rec(59, [] {});                                                       // BEGINPATH
        rec(27, [&] { u32(0); u32(200); });                                   // MOVETOEX
        rec(54, [&] { u32(100); u32(200); });                                 // LINETO
        rec(60, [] {});                                                       // ENDPATH
        rec(64, [&] { for (int i = 0; i < 4; ++i) u32(0); });               // STROKEPATH
        rec(84, [&] {                                                         // EXTTEXTOUTW "Hi"
            for (int i = 0; i < 4; ++i) u32(0);
            u32(1); f32(0); f32(0);
            u32(0); u32(300); u32(2); u32(76); u32(0);
            for (int i = 0; i < 4; ++i) u32(0);
            u32(0);
            i16('H'); i16('i');
        });
        rec(14, [&] { u32(0); u32(16); u32(20); });
        VectorDrawing d;
        QString err;
        QVERIFY2(parseEmf(b, &d, &err), qPrintable(err));
        QCOMPARE(d.items.size(), 5); // rect, 2 triangles, stroked path, text
        QCOMPARE(d.items[0].kind, VectorItem::Rect);
        QCOMPARE(d.items[0].fill, QColor(255, 0, 0));
        QVERIFY(std::abs(d.items[0].rect.left() - 10) < 0.01);  // (0 + 20) * 0.5
        QVERIFY(std::abs(d.items[0].rect.width() - 50) < 0.01); // 100 * 0.5
        QCOMPARE(d.items[1].kind, VectorItem::Path);
        QVERIFY(d.items[1].closed);
        QCOMPARE(d.items[3].kind, VectorItem::Path);
        QVERIFY(!d.items[3].closed);
        QCOMPARE(d.items[4].kind, VectorItem::Text);
        QCOMPARE(d.items[4].text, QString("Hi"));
        VectorDrawing notEmf;
        QVERIFY(!parseEmf("not an emf file at all, really not", &notEmf, &err));
    }

    // Opt-in: VISIO_SAMPLES=<dir with real .vsdx/.vstx/...> imports each file,
    // reports what was found and renders it to <VISIO_IO_OUT>/<name>.png.
    void realVisioFiles()
    {
        const QString dir = qEnvironmentVariable("VISIO_SAMPLES");
        if (dir.isEmpty())
            QSKIP("set VISIO_SAMPLES to a folder of Visio files");
        const QStringList files = QDir(dir).entryList({"*.vsdx", "*.vsdm", "*.vstx", "*.vstm"}, QDir::Files);
        QVERIFY(!files.isEmpty());
        for (const QString& f : files) {
            ImportedDiagram in;
            QString err;
            const bool ok = readVisioDrawing(QDir(dir).filePath(f), &in, &err);
            QVERIFY2(ok, qPrintable(f + ": " + err));
            QMap<QString, int> kinds;
            int edges = 0;
            for (const ObjectRecord& r : in.records) {
                if (r.isEdge())
                    ++edges;
                else
                    ++kinds[r.properties.value("shape").toString()];
            }
            QStringList k;
            for (auto it = kinds.cbegin(); it != kinds.cend(); ++it)
                k.append(QString("%1=%2").arg(it.key()).arg(it.value()));
            qInfo().noquote() << QString("[visio] %1: %2 objects, %3 connections; %4; warnings: %5")
                                     .arg(f)
                                     .arg(in.records.size())
                                     .arg(edges)
                                     .arg(k.join(' '), in.warnings.join(" | "));
            QVERIFY2(!in.records.isEmpty(), qPrintable(f + ": nothing imported"));
            // Every record must load into a scene (parents before children, endpoints exist).
            VisioScene scene(nullptr);
            for (const ObjectRecord& r : in.records)
                scene.ensureObject(r);
            scene.rerouteAll();
            for (const ObjectRecord& r : in.records)
                QVERIFY2(scene.containsObject(r.id), qPrintable(f + ": not loaded " + r.id));
            const QString out = qEnvironmentVariable("VISIO_IO_OUT");
            if (!out.isEmpty()) {
                const QRectF b = scene.itemsBoundingRect().adjusted(-20, -20, 20, 20);
                const qreal k2 = std::min(1.0, 1600.0 / std::max(b.width(), b.height()));
                QImage img((b.size() * k2).toSize(), QImage::Format_RGB32);
                img.fill(Qt::white);
                QPainter p(&img);
                p.setRenderHint(QPainter::Antialiasing);
                scene.setExporting(true);
                scene.render(&p, QRectF(QPointF(0, 0), b.size() * k2), b);
                scene.setExporting(false);
                p.end();
                img.save(QDir(out).filePath(QFileInfo(f).completeBaseName() + ".png"));
            }
        }
    }

    void pathShapePaints()
    {
        VisioScene scene(nullptr);
        scene.ensureObject(node("p", "path", "", 0, 0, 100, 50, QString(),
                                {{"points", QJsonArray{QJsonArray{0, 0}, QJsonArray{1, 1}}}, {"line_color", "#000000"}}));
        VisioNodeItem* n = scene.node("p");
        QVERIFY(n);
        QImage img(120, 70, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        QPainter p(&img);
        p.translate(10, 10);
        QStyleOptionGraphicsItem opt;
        n->paint(&p, &opt, nullptr);
        p.end();
        QVERIFY(qGray(img.pixel(60, 35)) < 128); // the diagonal passes the centre
        QVERIFY(qGray(img.pixel(100, 15)) > 200); // nothing at the opposite corner
    }
};

QTEST_MAIN(TstFileFormats)
#include "tst_fileformats.moc"
