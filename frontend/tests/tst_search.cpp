#include "model/ObjectSearch.h"

#include <QJsonArray>
#include <QtTest>

using namespace visio;

class TstSearch : public QObject {
    Q_OBJECT
private slots:
    void emptyQueryFindsNothing()
    {
        QVERIFY(searchObject(QStringLiteral("Core Router"), {}, QStringLiteral("  ")).isEmpty());
    }
    void matchesNameCaseInsensitive()
    {
        const auto m = searchObject(QStringLiteral("Core Router"), {}, QStringLiteral("router"));
        QCOMPARE(m.size(), 1);
        QVERIFY(m[0].isName());
    }
    void caseSensitiveOption()
    {
        SearchOptions o;
        o.caseSensitivity = Qt::CaseSensitive;
        QVERIFY(searchObject(QStringLiteral("Core Router"), {}, QStringLiteral("router"), o).isEmpty());
    }
    void matchesShapeDataValuesAndKeys()
    {
        const QJsonObject props{{QStringLiteral("data"),
                                 QJsonObject{{QStringLiteral("ip"), QStringLiteral("10.0.0.1")},
                                             {QStringLiteral("vlan"), 42},
                                             {QStringLiteral("managed"), true}}}};
        auto m = searchObject(QStringLiteral("sw1"), props, QStringLiteral("10.0"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].field, QStringLiteral("data.ip"));
        QCOMPARE(m[0].shapeDataKey(), QStringLiteral("ip"));
        m = searchObject(QStringLiteral("sw1"), props, QStringLiteral("42"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].value, QStringLiteral("42"));
        m = searchObject(QStringLiteral("sw1"), props, QStringLiteral("VLAN")); // key match
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].field, QStringLiteral("data.vlan"));
    }
    void skipsGeometryAndLabel()
    {
        const QJsonObject props{{QStringLiteral("x"), 120}, {QStringLiteral("label"), QStringLiteral("120")},
                                {QStringLiteral("waypoints"), QJsonArray{QJsonObject{{QStringLiteral("x"), 120}}}}};
        SearchOptions o;
        o.names = false;
        QVERIFY(searchObject(QStringLiteral("120"), props, QStringLiteral("120"), o).isEmpty());
    }
    void namesOffSearchesOnlyProperties()
    {
        SearchOptions o;
        o.names = false;
        const QJsonObject props{{QStringLiteral("shape"), QStringLiteral("router")}};
        const auto m = searchObject(QStringLiteral("router A"), props, QStringLiteral("router"), o);
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].field, QStringLiteral("shape"));
        QVERIFY(m[0].shapeDataKey().isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstSearch)
#include "tst_search.moc"
