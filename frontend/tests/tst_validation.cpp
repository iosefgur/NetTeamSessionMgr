// Network validation: every rule kind on a small network with known faults,
// the Problems pane grouping/selection, Bulk Edit's change logic and speed.
#include "model/Validator.h"
#include "ui/BulkEditDialog.h"
#include "ui/ProblemsPane.h"
#include "canvas/VisioScene.h"
#include "ui/CanvasView.h"
#include "ui/MainWindow.h"

#include <QDir>
#include <QDockWidget>

#include <QElapsedTimer>
#include <QJsonArray>
#include <QSignalSpy>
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
        const QString out = qEnvironmentVariable("VISIO_IO_OUT");
        if (!out.isEmpty()) {
            if (auto* view = w.findChild<CanvasView*>())
                view->zoomToFit();
            QTest::qWait(200);
            w.grab().save(QDir(out).filePath("problems_pane.png"));
        }
    }
};

QTEST_MAIN(TstValidation)
#include "tst_validation.moc"
