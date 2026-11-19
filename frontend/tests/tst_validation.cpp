// Network validation: every rule kind on a small network with known faults,
// the Problems pane grouping/selection, Bulk Edit's change logic and speed.
#include "model/Validator.h"
#include "ui/BulkEditDialog.h"
#include "ui/ProblemsPane.h"
#include "ui/PropertyTable.h"
#include "ui/ShapeDataDialog.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "ui/CanvasView.h"
#include "ui/MainWindow.h"

#include <QDir>
#include <QDockWidget>

#include <QElapsedTimer>
#include <QHelpEvent>
#include <QComboBox>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTimer>
#include <QSignalSpy>
#include <QToolTip>
#include <QTableWidget>
#include <QTreeWidget>
#include <QtTest>

using namespace visio;

namespace {

GraphView::Node dev(const QString& id, const QString& shape, const QJsonObject& data)
{
    return {id, id.toUpper(), shape, false, data};
}

GraphView::Edge link(const QString& id, const QString& s, const QString& t, const QJsonObject& data = {})
{
    return {id, QString(), s, t, data};
}

ValidationRule rule(const QString& kind, const QJsonObject& params, const QString& severity = "error")
{
    ValidationRule r;
    r.id = kind;
    r.name = kind;
    r.kind = kind;
    r.severity = severity;
    r.params = params;
    return r;
}

// r1 --(a)-- s1 --(b)-- s2   s3 (alone)   box(container, alone)
//            s1 --(c)-- s2  (a second link: s1 over capacity)
GraphView network()
{
    GraphView g;
    g.nodes = {
        dev("r1", "router", {{"vendor", "Cisco"}, {"ip_address", "10.0.0.1/30"}, {"speed", "10G"}, {"sfp", "SFP+"},
                             {"hostname", "core"}, {"port_count", 4}}),
        dev("s1", "switch", {{"vendor", ""}, {"ip_address", "10.0.0.2"}, {"speed", "1G"}, {"sfp", "SFP+"},
                             {"hostname", "CORE"}, {"port_count", 2}}),
        dev("s2", "switch", {{"vendor", "Arista"}, {"ip_address", "10.0.1.9"}, {"speed", "1G"}, {"sfp", "QSFP"}}),
        dev("s3", "switch", {{"vendor", "Arista"}, {"ip_address", "10.0.0.300"}}),
        dev("s4", "switch", {{"ip_address", "10.0.0.2/24"}}),
        {"box", "Site", "container", true, {}},
    };
    g.edges = {
        link("a", "r1", "s1", {{"source_interface", "Te1/1"}, {"target_interface", "Gi0/1"}, {"speed", "10G"}}),
        link("b", "s1", "s2", {{"source_interface", "gi0/1"}, {"target_interface", "Gi0/2"}, {"speed", "1G"}, {"vlan", "10"}}),
        link("c", "s1", "s2", {{"source_interface", "Gi0/3"}, {"speed", "1G"}, {"vlan", "10"}}),
        link("d", "s4", "r1"),
    };
    return g;
}

QStringList objectsOf(const QVector<ValidationIssue>& issues)
{
    QStringList ids;
    for (const ValidationIssue& i : issues)
        ids.append(i.objectId);
    ids.sort();
    return ids;
}

} // namespace

class TstValidation : public QObject {
    Q_OBJECT
private slots:
    void ruleKinds_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QJsonObject>("params");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("unconnected (containers excluded)") << "unconnected" << QJsonObject{} << QStringList{"s3"};
        QTest::newRow("unconnected, routers only")
            << "unconnected" << QJsonObject{{"applies_to", QJsonArray{"router"}}} << QStringList{};
        QTest::newRow("required vendor") << "required" << QJsonObject{{"property", "vendor"}} << QStringList{"s1", "s4"};
        QTest::newRow("ipv4 format") << "pattern" << QJsonObject{{"property", "ip_address"}, {"preset", "ipv4"}}
                                     << QStringList{"s3"};
        QTest::newRow("cidr format required")
            << "pattern" << QJsonObject{{"property", "ip_address"}, {"preset", "ipv4_cidr"}}
            << QStringList{"s1", "s2", "s3"};
        QTest::newRow("custom pattern, empty not allowed")
            << "pattern"
            << QJsonObject{{"property", "vendor"}, {"preset", "custom"}, {"pattern", "[A-Z].*"}, {"allow_empty", false}}
            << QStringList{"s1", "s4"};
        QTest::newRow("port capacity") << "port_capacity" << QJsonObject{{"property", "port_count"}} << QStringList{"s1"};
        QTest::newRow("unique ip (prefix ignored)") << "unique" << QJsonObject{{"property", "ip_address"}}
                                                    << QStringList{"s1", "s4"};
        QTest::newRow("unique hostname, case-insensitive")
            << "unique" << QJsonObject{{"property", "hostname"}, {"ignore_case", true}} << QStringList{"r1", "s1"};
        QTest::newRow("unique hostname, case-sensitive")
            << "unique" << QJsonObject{{"property", "hostname"}} << QStringList{};
        QTest::newRow("ends equal speed") << "ends_equal" << QJsonObject{{"property", "speed"}, {"ignore_empty", true}}
                                          << QStringList{"a"};
        QTest::newRow("ends equal sfp") << "ends_equal" << QJsonObject{{"property", "sfp"}, {"ignore_empty", true}}
                                        << QStringList{"b", "c"};
        QTest::newRow("ends equal sfp, empty counts")
            << "ends_equal" << QJsonObject{{"property", "sfp"}, {"ignore_empty", false}} << QStringList{"b", "c", "d"};
        QTest::newRow("same subnet (/30 from the value)")
            << "same_subnet" << QJsonObject{{"property", "ip_address"}, {"prefix", 24}} << QStringList{"b", "c"};
        QTest::newRow("link speed vs devices")
            << "link_matches_ends" << QJsonObject{{"link_property", "speed"}, {"device_property", "speed"}}
            << QStringList{"a"};
        QTest::newRow("interface used twice (case-insensitive)") << "interface_unique" << QJsonObject{}
                                                                  << QStringList{"a", "b"};
        QTest::newRow("vlan required on links") << "link_required" << QJsonObject{{"property", "vlan"}}
                                                << QStringList{"a", "d"};
    }

    void ruleKinds()
    {
        QFETCH(QString, kind);
        QFETCH(QJsonObject, params);
        QFETCH(QStringList, expected);
        const auto issues = validate(network(), {rule(kind, params)});
        QCOMPARE(objectsOf(issues), expected);
        for (const ValidationIssue& i : issues) {
            QVERIFY(!i.message.isEmpty());
            QCOMPARE(i.connector, kind == "ends_equal" || kind == "same_subnet" || kind == "link_matches_ends" ||
                                      kind == "interface_unique" || kind == "link_required");
        }
    }

    void messagesAndDetails()
    {
        auto issues = validate(network(), {rule("port_capacity", {{"property", "port_count"}})});
        QCOMPARE(issues.size(), 1);
        QVERIFY2(issues[0].message.contains("3 connections"), qPrintable(issues[0].message));
        issues = validate(network(), {rule("same_subnet", {{"property", "ip_address"}, {"prefix", 24}})});
        QVERIFY2(issues[0].message.contains("/24"), qPrintable(issues[0].message));
        issues = validate(network(), {rule("unique", {{"property", "ip_address"}})});
        QCOMPARE(issues[0].related.size(), 1);
        issues = validate(network(), {rule("interface_unique", {})});
        QVERIFY2(issues[0].message.contains("Gi0/1", Qt::CaseInsensitive), qPrintable(issues[0].message));
    }

    void disabledAndBrokenRules()
    {
        ValidationRule off = rule("unconnected", {});
        off.enabled = false;
        QVERIFY(validate(network(), {off}).isEmpty());
        // a broken rule reports itself instead of silently passing
        auto issues = validate(network(), {rule("pattern", {{"property", "x"}, {"preset", "custom"}, {"pattern", "("}})});
        QCOMPARE(issues.size(), 1);
        QVERIFY(issues[0].objectId.isEmpty());
        issues = validate(network(), {rule("future_kind", {})});
        QCOMPARE(issues.size(), 1);
        QVERIFY(issues[0].message.contains("unknown"));
    }

    void problemsPaneSelectsWholeGroups()
    {
        ProblemsPane pane;
        const auto issues = validate(network(), {rule("required", {{"property", "vendor"}}, "warning"),
                                                 rule("interface_unique", {}, "error")});
        pane.setIssues(issues, {{"s1", "S1"}, {"s4", "S4"}, {"a", "R1 → S1"}, {"b", "S1 → S2"}});
        auto* tree = pane.findChild<QTreeWidget*>();
        QVERIFY(tree);
        QCOMPARE(tree->topLevelItemCount(), 2);
        QVERIFY(tree->topLevelItem(0)->text(0).startsWith("interface_unique")); // errors first
        QSignalSpy select(&pane, &ProblemsPane::selectRequested);
        tree->topLevelItem(1)->setSelected(true); // the whole "required" group
        QCOMPARE(select.count(), 1);
        QStringList ids = select.at(0).at(0).toStringList();
        ids.sort();
        QCOMPARE(ids, (QStringList{"s1", "s4"}));
        tree->topLevelItem(0)->child(0)->setSelected(true); // plus one connector row
        QCOMPARE(pane.selectedObjectIds().size(), 3);
    }

    void problemTipsText()
    {
        QVector<ValidationIssue> issues;
        issues.append({"r1", "Vendor missing", "warning", "a", false, "vendor is empty", {}});
        issues.append({"r2", "IP <bad>", "error", "a", false, "ip_address 10.0.0.999 is not an IPv4 address", {}});
        issues.append({"r3", "Broken", "error", "", false, "rule is broken", {}});
        for (int k = 0; k < 20; ++k)
            issues.append({"r4", "Many", "info", "b", false, QString("note %1").arg(k), {}});
        const auto tips = problemTips(issues, {{"a", "Core <1>"}, {"b", "Edge"}}, 12);
        QCOMPARE(tips.size(), 2); // the broken rule has no object
        const QString a = tips.value("a");
        QVERIFY(a.startsWith("<b>Core &lt;1&gt;</b>")); // names / messages are escaped
        QVERIFY(a.contains("IP &lt;bad&gt;"));
        QVERIFY(a.indexOf("Error:") < a.indexOf("Warning:"));
        QVERIFY(tips.value("b").contains("note 11"));
        QVERIFY(!tips.value("b").contains("note 12"));
        QVERIFY(tips.value("b").contains("and 8 more"));
    }

    // The rules of the Shape Data markers test: one per kind that blames a property.
    static QVector<ValidationRule> propertyRules()
    {
        return {
            rule("required", {{"property", "vendor"}}, "warning"),
            rule("pattern", {{"property", "ip_address"}, {"preset", "ipv4"}}),
            rule("unique", {{"property", "hostname"}, {"ignore_case", true}}),
            rule("ends_equal", {{"property", "sfp"}}, "warning"),
            rule("link_matches_ends", {{"link_property", "speed"}, {"device_property", "speed"}}),
            rule("interface_unique", {}),
            rule("link_required", {{"property", "vlan"}}, "info"),
            rule("unconnected", {}, "warning"),
        };
    }

    void propertyProblemsPerKey()
    {
        const GraphView g = network();
        const QVector<ValidationIssue> issues = validate(g, propertyRules());
        auto keys = [&](const QString& id) {
            const auto pp = propertyProblems(issues, id);
            QStringList k;
            for (auto it = pp.constBegin(); it != pp.constEnd(); ++it)
                k.append(QString("%1=%2").arg(it.key().isEmpty() ? "-" : it.key(), it->severity));
            return k.join(' ');
        };
        // s1: own vendor/hostname, plus device properties blamed by its links (sfp vs s2, speed vs link a)
        QCOMPARE(keys("s1"), QString("hostname=error sfp=warning speed=error vendor=warning"));
        QCOMPARE(keys("s2"), QString("sfp=warning"));
        QCOMPARE(keys("s3"), QString("-=warning ip_address=error")); // not connected + bad address
        // connectors: the interface key that clashes, the empty VLAN, the link speed
        QCOMPARE(keys("a"), QString("speed=error target_interface=error vlan=info"));
        QCOMPARE(keys("b"), QString("-=warning source_interface=error")); // "-": the ends' sfp differ
        const auto s1 = propertyProblems(issues, "s1");
        QVERIFY(s1.value("speed").messages.first().startsWith("connection: speed 10G"));
        QVERIFY(s1.value("hostname").messages.first().endsWith("(unique)"));
    }

    void shapeDataDialogMarksProperties()
    {
        const GraphView g = network();
        ShapeDataDialog dlg("Shape Data - S1", "s1", g.nodes[1].data, {"vendor"}, g, propertyRules());
        PropertyTable* t = dlg.table();
        QCOMPARE(t->rowMarkerSeverity("vendor"), QString("warning"));
        QCOMPARE(t->rowMarkerSeverity("hostname"), QString("error"));
        QCOMPARE(t->rowMarkerSeverity("speed"), QString("error"));
        QCOMPARE(t->rowMarkerSeverity("ip_address"), QString()); // fine
        QVERIFY(dlg.summaryText().contains("4 properties to fix"));
        QVERIFY(!dlg.changed());

        // Fix the vendor and the hostname: their markers go away at once, the others stay.
        auto* table = dlg.findChild<QTableWidget*>();
        QVERIFY(table);
        auto setValue = [&](const QString& key, const QString& value) {
            for (int r = 0; r < table->rowCount(); ++r)
                if (table->item(r, 0)->text() == key)
                    return table->item(r, 2)->setText(value);
            QFAIL(qPrintable("no row " + key));
        };
        setValue("vendor", "Arista");
        QCOMPARE(t->rowMarkerSeverity("vendor"), QString());
        setValue("hostname", "dist-1");
        QCOMPARE(t->rowMarkerSeverity("hostname"), QString());
        QCOMPARE(t->rowMarkerSeverity("speed"), QString("error")); // 10G on link a, but links b, c are 1G
        QCOMPARE(t->rowMarkerSeverity("sfp"), QString("warning"));
        QVERIFY(dlg.summaryText().contains("2 properties to fix"));
        QVERIFY(dlg.changed());
        QCOMPARE(dlg.data().value("vendor").toString(), QString("Arista"));

        // A flagged property the shape doesn't have is offered as an empty row (not a change by itself).
        ShapeDataDialog s4("Shape Data - S4", "s4", g.nodes[4].data, {}, g, propertyRules());
        QCOMPARE(s4.table()->rowMarkerSeverity("vendor"), QString("warning"));
        QVERIFY(s4.data().contains("vendor"));
        QVERIFY(!s4.changed());

        // Problems that aren't about one property are listed above the table.
        ShapeDataDialog s3("Shape Data - S3", "s3", g.nodes[3].data, {}, g, propertyRules());
        QVERIFY2(s3.summaryText().contains("not connected"), qPrintable(s3.summaryText()));
        QCOMPARE(s3.table()->rowMarkerSeverity("ip_address"), QString("error"));

        // Without rules: a plain editor.
        ShapeDataDialog plain("Shape Data - S1", "s1", g.nodes[1].data, {}, g, {});
        QCOMPARE(plain.table()->rowMarkerSeverity("vendor"), QString());
        QVERIFY(plain.summaryText().isEmpty());

        const QString out = qEnvironmentVariable("VISIO_IO_OUT");
        if (!out.isEmpty()) {
            ShapeDataDialog shot("Shape Data - S1", "s1", g.nodes[1].data, {"vendor"}, g, propertyRules());
            shot.show();
            QVERIFY(QTest::qWaitForWindowExposed(&shot));
            shot.grab().save(QDir(out).filePath("shape_data_markers.png"));
        }
    }

    void bulkEditLogic()
    {
        const QJsonObject data{{"vendor", ""}, {"vlan", "10"}};
        QCOMPARE(BulkEditDialog::applyTo(data, BulkEditDialog::Action::Set, "vendor", "Cisco").value("vendor").toString(),
                 QString("Cisco"));
        QVERIFY(!BulkEditDialog::applyTo(data, BulkEditDialog::Action::Remove, "vlan", {}).contains("vlan"));
        QCOMPARE(BulkEditDialog::applyTo(data, BulkEditDialog::Action::Set, "vlan", "10"), data); // no change
    }

    void largeNetworkIsFast()
    {
        GraphView g;
        for (int i = 0; i < 3000; ++i)
            g.nodes.append(dev(QString("n%1").arg(i), "switch",
                               {{"vendor", i % 7 ? "Cisco" : ""},
                                {"ip_address", QString("10.%1.%2.%3/24").arg(i / 65536).arg(i / 256 % 256).arg(i % 256)},
                                {"speed", i % 2 ? "1G" : "10G"},
                                {"port_count", 48}}));
        for (int i = 1; i < 3000; ++i)
            g.edges.append(link(QString("e%1").arg(i), QString("n%1").arg((i - 1) / 2), QString("n%1").arg(i),
                                {{"source_interface", QString("Gi0/%1").arg(i % 48)}, {"speed", "1G"}}));
        QVector<ValidationRule> all;
        for (const char* k : {"unconnected", "required", "pattern", "port_capacity", "unique", "ends_equal",
                              "same_subnet", "link_matches_ends", "interface_unique", "link_required"})
            all.append(rule(k, {{"property", k == QString("link_required") ? "vlan" : "ip_address"},
                                {"preset", "ipv4"},
                                {"link_property", "speed"},
                                {"device_property", "speed"}}));
        QElapsedTimer t;
        t.start();
        const auto issues = validate(g, all);
        const qint64 ms = t.elapsed();
        qInfo("10 rules on 3000 devices + 2999 links: %lld issues in %lld ms", qint64(issues.size()), ms);
        QVERIFY(!issues.isEmpty());
        QVERIFY2(ms < 1000, qPrintable(QString::number(ms)));
    }

    void mainWindowShowsProblems()
    {
        MainWindow w;
        w.resize(1920, 1000);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QJsonArray objects, edges;
        auto obj = [&](const QString& id, const QString& label, int x, int y, const QJsonObject& data) {
            objects.append(QJsonObject{{"id", id}, {"object_type", "NODE"}, {"parent_id", QJsonValue()}, {"version", 1},
                                       {"locked_by", QJsonValue()},
                                       {"properties", QJsonObject{{"x", x}, {"y", y}, {"width", 140}, {"height", 80},
                                                                  {"label", label}, {"shape", "switch"}, {"data", data}}}});
        };
        obj("11111111-0000-0000-0000-000000000001", "Core", 0, 0, {{"vendor", "Cisco"}, {"ip_address", "10.0.0.1"}});
        obj("11111111-0000-0000-0000-000000000002", "Access 1", 300, 0, {{"vendor", ""}, {"ip_address", "10.0.0.1"}});
        obj("11111111-0000-0000-0000-000000000003", "Lonely", 600, 200, {{"vendor", "HP"}, {"ip_address", "10.0.0.999"}});
        objects.append(QJsonObject{{"id", "11111111-0000-0000-0000-0000000000e1"}, {"object_type", "EDGE"},
                                   {"parent_id", QJsonValue()}, {"version", 1}, {"locked_by", QJsonValue()},
                                   {"properties", QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}}}});
        edges.append(QJsonObject{{"edge_id", "11111111-0000-0000-0000-0000000000e1"},
                                 {"source_node_id", "11111111-0000-0000-0000-000000000001"},
                                 {"target_node_id", "11111111-0000-0000-0000-000000000002"},
                                 {"source_port", "EAST"}, {"target_port", "WEST"}});
        w.scene()->loadSnapshot(objects, edges);
        auto* rules = w.findChild<RuleSet*>();
        QVERIFY(rules);
        rules->setFromJson(QJsonArray{
            rule("unconnected", {}, "warning").toJson(),
            rule("required", {{"property", "vendor"}}, "warning").toJson(),
            rule("pattern", {{"property", "ip_address"}, {"preset", "ipv4"}}).toJson(),
            rule("unique", {{"property", "ip_address"}}).toJson(),
        });
        auto* dock = w.findChild<QDockWidget*>("problemsDock");
        QVERIFY(dock);
        dock->show();
        auto* pane = w.findChild<ProblemsPane*>();
        QTRY_COMPARE(pane->issues().size(), 5); // Lonely x2, Access vendor, duplicate IP x2

        // Hovering a shape with problems shows them in a tooltip; a clean spot shows none.
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(view);
        view->zoomToFit();
        QTest::qWait(50);
        auto hoverTip = [&](const QPointF& scenePos) {
            QToolTip::hideText(); // hides after a short delay
            QElapsedTimer t;
            t.start();
            while (QToolTip::isVisible() && t.elapsed() < 2000)
                QTest::qWait(20);
            const QPoint vp = view->mapFromScene(scenePos);
            QHelpEvent help(QEvent::ToolTip, vp, view->viewport()->mapToGlobal(vp));
            QApplication::sendEvent(view->viewport(), &help);
            return QToolTip::isVisible() ? QToolTip::text() : QString();
        };
        const QString lonelyTip = hoverTip(QPointF(670, 240)); // body of "Lonely"
        QVERIFY2(lonelyTip.contains("Lonely") && lonelyTip.contains("Warning:") && lonelyTip.contains("Error:"),
                 qPrintable(lonelyTip));
        QVERIFY(lonelyTip.indexOf("Error:") < lonelyTip.indexOf("Warning:")); // worst first
        QVERIFY(lonelyTip.contains("10.0.0.999"));
        QVERIFY2(hoverTip(QPointF(70, 40)).contains("Core"), "duplicate IP on Core");
        QVERIFY(hoverTip(QPointF(500, 400)).isEmpty()); // empty canvas
        // The badge sticks out of the shape's top-right corner and has the same tooltip.
        const QPointF badge = w.scene()->node("11111111-0000-0000-0000-000000000003")->bodySceneRect().topRight();
        const qreal outside = 5.0 / view->zoom();
        QCOMPARE(hoverTip(badge + QPointF(outside, -outside)), lonelyTip);
        // Closing the Problems pane removes badges and tooltips.
        dock->hide();
        QTRY_VERIFY(hoverTip(QPointF(670, 240)).isEmpty());
        dock->show();
        QTRY_VERIFY(!hoverTip(QPointF(670, 240)).isEmpty());

        // Bulk Edit of three problem shapes: problem properties first, with icons; the preview
        // tells how many objects the change fixes.
        {
            const QStringList three{"11111111-0000-0000-0000-000000000001", "11111111-0000-0000-0000-000000000002",
                                    "11111111-0000-0000-0000-000000000003"};
            BulkEditDialog bulk(w.scene(), three, rules->rules());
            auto* combo = bulk.findChild<QComboBox*>();
            QVERIFY(combo);
            QCOMPARE(combo->itemText(0), QString("ip_address")); // error, 3 objects: listed first and chosen
            QVERIFY(!combo->itemIcon(0).isNull());
            QCOMPARE(combo->itemText(1), QString("vendor"));      // warning, 1 object
            QVERIFY(!combo->itemIcon(1).isNull());
            QVERIFY(combo->itemIcon(combo->findText("type")).isNull());
            QVERIFY(combo->itemData(1, Qt::ToolTipRole).toString().contains("1 of 3"));
            QCOMPARE(bulk.problems().value("ip_address").objects.size(), 3);
            QVERIFY2(bulk.problemText().contains("3 of 3"), qPrintable(bulk.problemText()));
            QVERIFY(bulk.findChild<QLabel*>("bulkOtherProblems")); // Lonely is not connected
            auto* value = bulk.findChild<QLineEdit*>();
            bulk.setKey("vendor");
            value->setText("Cisco");
            QVERIFY2(bulk.previewText().contains("Fixes the 1 problem(s) with vendor"), qPrintable(bulk.previewText()));
            bulk.setKey("ip_address");
            value->setText("10.0.0.5"); // the same address everywhere: still duplicates
            QVERIFY2(bulk.previewText().contains("3 of 3 object(s) will still have problems"),
                     qPrintable(bulk.previewText()));
            bulk.setKey("hostname");
            QVERIFY(bulk.problemText().isEmpty());
            const QString out = qEnvironmentVariable("VISIO_IO_OUT");
            if (!out.isEmpty()) {
                bulk.setKey("ip_address");
                bulk.show();
                QVERIFY(QTest::qWaitForWindowExposed(&bulk));
                bulk.grab().save(QDir(out).filePath("bulk_edit_problems.png"));
            }
        }

        // Right-click > Shape Data: problem properties carry a severity icon and their messages.
        bool menuIcon = false;
        QStringList menuLines;
        QTimer::singleShot(300, [&] {
            if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                if (auto* data = popup->findChild<QMenu*>("shapeDataMenu")) {
                    menuIcon = !data->icon().isNull();
                    for (QAction* a : data->actions())
                        if (!a->isSeparator())
                            menuLines.append(QString("%1|%2|%3").arg(a->text(), a->icon().isNull() ? "-" : "icon",
                                                                     a->toolTip()));
                }
                popup->close();
            }
        });
        emit view->contextMenuRequestedFor("11111111-0000-0000-0000-000000000002", QCursor::pos()); // Access 1
        QVERIFY(menuIcon);
        auto lineOf = [&](const QString& prefix) {
            for (const QString& l : std::as_const(menuLines))
                if (l.startsWith(prefix))
                    return l;
            return QString();
        };
        QVERIFY2(lineOf("vendor:").contains("|icon|vendor is empty (required)"), qPrintable(menuLines.join(QLatin1Char(10))));
        QVERIFY2(lineOf("ip_address:").contains("|icon|ip_address 10.0.0.1 also used by Core"),
                 qPrintable(menuLines.join(QLatin1Char(10))));
        QVERIFY2(lineOf("type:").contains("|-|"), qPrintable(menuLines.join(QLatin1Char(10))));

        // A shape with a problem that isn't about one property lists it at the top.
        menuLines.clear();
        QTimer::singleShot(300, [&] {
            if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                if (auto* data = popup->findChild<QMenu*>("shapeDataMenu"))
                    for (QAction* a : data->actions())
                        if (!a->isSeparator())
                            menuLines.append(a->text());
                popup->close();
            }
        });
        emit view->contextMenuRequestedFor("11111111-0000-0000-0000-000000000003", QCursor::pos()); // Lonely
        QVERIFY2(!menuLines.isEmpty() && menuLines.first() == "not connected (unconnected)",
                 qPrintable(menuLines.join(QLatin1Char(10))));
        const QString out = qEnvironmentVariable("VISIO_IO_OUT");
        if (!out.isEmpty()) {
            view->zoomToFit();
            QTest::qWait(200);
            w.grab().save(QDir(out).filePath("problems_pane.png"));
        }
    }
};

QTEST_MAIN(TstValidation)
#include "tst_validation.moc"
