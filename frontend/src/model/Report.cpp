#include "model/Report.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/Pages.h"
#include "model/Validator.h" // dataText

#include <QCollator>
#include <QDateTime>
#include <QMap>
#include <QSet>

#include <algorithm>

namespace visio {

namespace {
const QString kLabel = QStringLiteral("@label");
const QString kShape = QStringLiteral("@shape");
const QString kPage = QStringLiteral("@page");
const QString kContainer = QStringLiteral("@container");
const QString kFrom = QStringLiteral("@from");
const QString kTo = QStringLiteral("@to");

QString nodeName(const VisioNodeItem* n)
{
    if (!n)
        return {};
    return n->label().isEmpty() ? n->shapeName() : n->label();
}

QString csvField(const QString& s)
{
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n')))
        return QLatin1Char('"') + QString(s).replace(QLatin1String("\""), QLatin1String("\"\"")) + QLatin1Char('"');
    return s;
}
} // namespace

QString columnTitle(const QString& column)
{
    if (column == kLabel)
        return QObject::tr("Name");
    if (column == kShape)
        return QObject::tr("Shape");
    if (column == kPage)
        return QObject::tr("Page");
    if (column == kContainer)
        return QObject::tr("Container");
    if (column == kFrom)
        return QObject::tr("From");
    if (column == kTo)
        return QObject::tr("To");
    return column;
}

QVector<ReportDefinition> reportPresets()
{
    using S = ReportDefinition::Scope;
    using K = ReportDefinition::Kind;
    const QStringList devices{QStringLiteral("router"), QStringLiteral("switch"), QStringLiteral("firewall"),
                              QStringLiteral("server"), QStringLiteral("workstation"),
                              QStringLiteral("access_point"), QStringLiteral("database")};
    QVector<ReportDefinition> out;
    out.append({QObject::tr("Network Device Inventory"), S::AllPages, K::Shapes, devices,
                {kLabel, kShape, QStringLiteral("vendor"), QStringLiteral("type"), QStringLiteral("ip_address"),
                 QStringLiteral("port_count"), QStringLiteral("speed"), kPage},
                {}, false, kLabel});
    out.append({QObject::tr("Connections"), S::AllPages, K::Connectors, {},
                {kFrom, QStringLiteral("source_interface"), kTo, QStringLiteral("target_interface"),
                 QStringLiteral("speed"), QStringLiteral("vlan"), kPage},
                {}, false, kFrom});
    out.append({QObject::tr("Devices per Vendor"), S::AllPages, K::Shapes, devices,
                {kLabel, QStringLiteral("vendor")}, QStringLiteral("vendor"), true, {}});
    out.append({QObject::tr("IP Address List"), S::AllPages, K::Shapes, devices,
                {QStringLiteral("ip_address"), kLabel, kPage}, {}, false, QStringLiteral("ip_address")});
    out.append({QObject::tr("Devices per Page"), S::AllPages, K::Shapes, devices, {kLabel, kPage}, kPage, true, {}});
    return out;
}

QStringList availableColumns(const VisioScene* scene, ReportDefinition::Kind kind)
{
    QStringList out = kind == ReportDefinition::Kind::Shapes
                          ? QStringList{kLabel, kShape, kPage, kContainer}
                          : QStringList{kFrom, kTo, kLabel, kPage};
    QSet<QString> keys;
    if (scene) {
        if (kind == ReportDefinition::Kind::Shapes) {
            for (const VisioNodeItem* n : scene->allNodes())
                for (const QString& k : n->properties().value(QStringLiteral("data")).toObject().keys())
                    keys.insert(k);
        } else {
            for (const VisioEdgeItem* e : scene->allEdges())
                for (const QString& k : e->properties().value(QStringLiteral("data")).toObject().keys())
                    keys.insert(k);
        }
    }
    QStringList sorted(keys.cbegin(), keys.cend());
    std::sort(sorted.begin(), sorted.end());
    return out + sorted;
}

ReportTable runReport(const VisioScene* scene, const PageSet* pages, const ReportDefinition& def,
                      const QStringList& selection)
{
    ReportTable t;
    t.title = def.name;
    if (!scene)
        return t;
    const QSet<QString> selected(selection.cbegin(), selection.cend());
    auto inScope = [&](const QString& id) {
        switch (def.scope) {
        case ReportDefinition::Scope::Selection: return selected.contains(id);
        case ReportDefinition::Scope::Page: return scene->pageOfObject(id) == scene->currentPage();
        case ReportDefinition::Scope::AllPages: break;
        }
        return true;
    };
    auto pageName = [&](const QString& id) {
        const QString page = scene->pageOfObject(id);
        const QString name = pages ? pages->nameOf(page) : QString();
        return name.isEmpty() ? page : name;
    };

    // One row per object: column -> text.
    QVector<QStringList> rows;
    auto valueOf = [&](const QString& column, const QString& id, const QJsonObject& props) -> QString {
        if (column == kLabel) {
            if (const VisioNodeItem* n = scene->node(id))
                return nodeName(n);
            return props.value(QStringLiteral("label")).toString();
        }
        if (column == kShape)
            return scene->node(id) ? scene->node(id)->shapeName() : QStringLiteral("connector");
        if (column == kPage)
            return pageName(id);
        if (column == kContainer) {
            const VisioNodeItem* n = scene->node(id);
            return n ? nodeName(scene->node(n->parentObjectId())) : QString();
        }
        if (column == kFrom || column == kTo) {
            const VisioEdgeItem* e = scene->edge(id);
            return e ? nodeName(scene->node(column == kFrom ? e->endpoints().sourceNodeId : e->endpoints().targetNodeId))
                     : QString();
        }
        return dataText(props.value(QStringLiteral("data")).toObject(), column);
    };
    if (def.kind == ReportDefinition::Kind::Shapes) {
        for (const VisioNodeItem* n : scene->allNodes()) {
            if (!inScope(n->id()))
                continue;
            if (def.shapeKinds.isEmpty() ? n->isContainer() : !def.shapeKinds.contains(n->shapeName()))
                continue;
            QStringList row;
            for (const QString& c : def.columns)
                row.append(valueOf(c, n->id(), n->properties()));
            rows.append(row);
        }
    } else {
        for (const VisioEdgeItem* e : scene->allEdges()) {
            if (!inScope(e->id()))
                continue;
            QStringList row;
            for (const QString& c : def.columns)
                row.append(valueOf(c, e->id(), e->properties()));
            rows.append(row);
        }
    }
    t.objects = int(rows.size());

    QCollator natural; // "SW-2" before "SW-10"
    natural.setNumericMode(true);
    natural.setCaseSensitivity(Qt::CaseInsensitive);
    const int sortCol = def.columns.indexOf(def.sortBy.isEmpty() ? def.columns.value(0) : def.sortBy);
    const int groupCol = def.columns.indexOf(def.groupBy);
    std::stable_sort(rows.begin(), rows.end(), [&](const QStringList& a, const QStringList& b) {
        if (groupCol >= 0 && a[groupCol] != b[groupCol])
            return natural.compare(a[groupCol], b[groupCol]) < 0;
        return sortCol >= 0 && natural.compare(a[sortCol], b[sortCol]) < 0;
    });

    if (groupCol >= 0) {
        QMap<QString, int> counts;
        QStringList order;
        for (const QStringList& r : std::as_const(rows)) {
            const QString g = r[groupCol].isEmpty() ? QObject::tr("(none)") : r[groupCol];
            if (!counts.contains(g))
                order.append(g);
            ++counts[g];
        }
        for (const QString& g : std::as_const(order))
            t.groups.append({g, counts.value(g)});
    }
    if (groupCol >= 0 && def.countsOnly) {
        t.headers = {columnTitle(def.groupBy), QObject::tr("Count")};
        for (const auto& [g, n] : std::as_const(t.groups))
            t.rows.append({g, QString::number(n)});
    } else {
        for (const QString& c : def.columns)
            t.headers.append(columnTitle(c));
        t.rows = rows;
    }
    return t;
}

QString reportToCsv(const ReportTable& t)
{
    QStringList lines;
    QStringList head;
    for (const QString& h : t.headers)
        head.append(csvField(h));
    lines.append(head.join(QLatin1Char(',')));
    for (const QStringList& r : t.rows) {
        QStringList cells;
        for (const QString& c : r)
            cells.append(csvField(c));
        lines.append(cells.join(QLatin1Char(',')));
    }
    return lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

QString reportToTsv(const ReportTable& t)
{
    auto clean = [](QString s) { return s.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' ')); };
    QStringList lines;
    QStringList head;
    for (const QString& h : t.headers)
        head.append(clean(h));
    lines.append(head.join(QLatin1Char('\t')));
    for (const QStringList& r : t.rows) {
        QStringList cells;
        for (const QString& c : r)
            cells.append(clean(c));
        lines.append(cells.join(QLatin1Char('\t')));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString reportToHtml(const ReportTable& t)
{
    QString h;
    h += QStringLiteral("<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>%1</title>\n").arg(t.title.toHtmlEscaped());
    h += QStringLiteral(
        "<style>body{font-family:Segoe UI,Arial,sans-serif;margin:24px;color:#1E293B}"
        "h1{font-size:20px;margin:0 0 4px}p{color:#64748B;margin:0 0 16px}"
        "table{border-collapse:collapse;font-size:13px}th,td{border:1px solid #CBD5E1;padding:4px 10px;text-align:left}"
        "th{background:#E2E8F0}tr:nth-child(even) td{background:#F8FAFC}</style></head><body>\n");
    h += QStringLiteral("<h1>%1</h1>\n<p>%2 - %3</p>\n")
             .arg(t.title.toHtmlEscaped(),
                  QObject::tr("%n object(s)", nullptr, t.objects).toHtmlEscaped(),
                  QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    h += QStringLiteral("<table>\n<tr>");
    for (const QString& c : t.headers)
        h += QStringLiteral("<th>%1</th>").arg(c.toHtmlEscaped());
    h += QStringLiteral("</tr>\n");
    for (const QStringList& r : t.rows) {
        h += QStringLiteral("<tr>");
        for (const QString& c : r)
            h += QStringLiteral("<td>%1</td>").arg(c.toHtmlEscaped());
        h += QStringLiteral("</tr>\n");
    }
    h += QStringLiteral("</table>\n</body></html>\n");
    return h;
}

} // namespace visio
