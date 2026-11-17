// Default Shape Data of network nodes (model/NodeDefaults.h) and the
// PropertyTable key order used to show them.
#include "model/NodeDefaults.h"
#include "ui/PropertyTable.h"

#include <QTableWidget>
#include <QtTest>

using namespace visio;

class TstNodeDefaults : public QObject {
    Q_OBJECT
private slots:
    void defaultsHaveAllKeys()
    {
        const QJsonObject d = defaultNodeData();
        QCOMPARE(d.size(), 6);
        for (const QString& k : defaultNodeDataKeys())
            QVERIFY2(d.contains(k), qPrintable(k));
        QVERIFY(d.value(kDataPortCount).isDouble());
        QVERIFY(d.value(kDataVendor).isString());
    }

    void existingValuesWin()
    {
        const QJsonObject data{{kDataVendor, QStringLiteral("Cisco")}, {QStringLiteral("hostname"), QStringLiteral("r1")}};
        const QJsonObject merged = withDefaultNodeData(data);
        QCOMPARE(merged.value(kDataVendor).toString(), QStringLiteral("Cisco"));
        QCOMPARE(merged.value(QStringLiteral("hostname")).toString(), QStringLiteral("r1"));
        QCOMPARE(merged.value(kDataPortCount).toInt(), 0);
        QCOMPARE(merged.size(), 7);
        QCOMPARE(withDefaultNodeData(merged), merged); // idempotent
    }

    void defaultsListedFirst()
    {
        const QJsonObject merged = withDefaultNodeData({{QStringLiteral("hostname"), QString()}, {QStringLiteral("alpha"), 1}});
        const QStringList keys = orderedDataKeys(merged);
        QCOMPARE(keys.mid(0, 6), defaultNodeDataKeys());
        QCOMPARE(keys.mid(6), (QStringList{QStringLiteral("alpha"), QStringLiteral("hostname")}));
    }

    void tableKeepsOrderAndValues()
    {
        PropertyTable table;
        const QJsonObject merged = withDefaultNodeData({{QStringLiteral("alpha"), 1}});
        table.setProperties(merged, defaultNodeDataKeys());
        auto* grid = table.findChild<QTableWidget*>();
        QVERIFY(grid);
        QCOMPARE(grid->rowCount(), 7);
        QCOMPARE(grid->item(0, 0)->text(), kDataVendor);
        QCOMPARE(grid->item(3, 0)->text(), kDataPortCount);
        QCOMPARE(grid->item(6, 0)->text(), QStringLiteral("alpha"));
        QCOMPARE(table.properties(), merged); // round trip, no spurious change
    }
};

QTEST_MAIN(TstNodeDefaults)
#include "tst_nodedefaults.moc"
