#include "io/CsvFormat.h"

#include "model/NodeDefaults.h"

#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace visio::io {

namespace {

const QStringList& fixedColumns()
{
    static const QStringList c{QStringLiteral("id"),        QStringLiteral("kind"),        QStringLiteral("label"),
                               QStringLiteral("shape"),     QStringLiteral("x"),           QStringLiteral("y"),
                               QStringLiteral("width"),     QStringLiteral("height"),      QStringLiteral("parent_id"),
                               QStringLiteral("source_id"), QStringLiteral("target_id"),   QStringLiteral("source_port"),
                               QStringLiteral("target_port")};
    return c;
}

const QStringList& styleColumns()
{
    static const QStringList c{QStringLiteral("fill"),        QStringLiteral("line_color"),
                               QStringLiteral("line_width"),  QStringLiteral("line_pattern"),
                               QStringLiteral("text_color"),  QStringLiteral("font_family"),
                               QStringLiteral("font_size"),   QStringLiteral("bold"),
                               QStringLiteral("italic"),      QStringLiteral("underline"),
                               QStringLiteral("style"),       QStringLiteral("begin_arrow"),
                               QStringLiteral("end_arrow")};
    return c;
}

QString cell(const QJsonValue& v)
{
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 12);
    if (v.isString())
        return v.toString();
    return {};
}

QString quoted(const QString& s)
{
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n')) ||
        s.contains(QLatin1Char('\r')) || s.contains(QLatin1Char(';')) || s.startsWith(QLatin1Char(' ')) ||
        s.endsWith(QLatin1Char(' ')))
        return QLatin1Char('"') + QString(s).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    return s;
}

QString kindName(const ObjectRecord& r)
{
    return r.isEdge() ? QStringLiteral("EDGE") : r.isContainer() ? QStringLiteral("CONTAINER") : QStringLiteral("NODE");
}

} // namespace

QByteArray csvBytes(const QVector<ObjectRecord>& records)
{
    // Data columns: default node keys first, then the rest A-Z.
    QSet<QString> keys;
    for (const ObjectRecord& r : records) {
        const QJsonObject data = r.properties.value(QStringLiteral("data")).toObject();
        for (auto it = data.constBegin(); it != data.constEnd(); ++it)
            keys.insert(it.key());
    }
    QStringList dataKeys;
    for (const QString& k : defaultNodeDataKeys())
        if (keys.remove(k))
            dataKeys.append(k);
    QStringList rest(keys.begin(), keys.end());
    std::sort(rest.begin(), rest.end());
    dataKeys += rest;
    QSet<QString> usedStyle;
    for (const ObjectRecord& r : records)
        for (const QString& k : styleColumns())
            if (r.properties.contains(k))
                usedStyle.insert(k);
    QStringList style;
    for (const QString& k : styleColumns())
        if (usedStyle.contains(k))
            style.append(k);
    auto dataColumn = [&](const QString& key) {
        return fixedColumns().contains(key) || styleColumns().contains(key) || key.startsWith(QLatin1String("data:"))
                   ? QStringLiteral("data:") + key
                   : key;
    };

    QStringList header = fixedColumns() + style;
    for (const QString& k : dataKeys)
        header.append(dataColumn(k));
    QString out;
    out += QChar(0xFEFF); // BOM: Excel opens UTF-8 correctly
    QStringList quotedHeader;
    for (const QString& h : header)
        quotedHeader.append(quoted(h));
    out += quotedHeader.join(QLatin1Char(',')) + QStringLiteral("\r\n");

    for (const ObjectRecord& r : orderForCreate(records)) {
        const QJsonObject& p = r.properties;
        QStringList row{r.id,
                        kindName(r),
                        cell(p.value(QStringLiteral("label"))),
                        r.isEdge() ? QString() : cell(p.value(QStringLiteral("shape"))),
                        r.isEdge() ? QString() : cell(p.value(QStringLiteral("x"))),
                        r.isEdge() ? QString() : cell(p.value(QStringLiteral("y"))),
                        r.isEdge() ? QString() : cell(p.value(QStringLiteral("width"))),
                        r.isEdge() ? QString() : cell(p.value(QStringLiteral("height"))),
                        r.parentId,
                        r.isEdge() ? r.endpoints.sourceNodeId : QString(),
                        r.isEdge() ? r.endpoints.targetNodeId : QString(),
                        r.isEdge() ? r.endpoints.sourcePort : QString(),
                        r.isEdge() ? r.endpoints.targetPort : QString()};
        for (const QString& k : style)
            row.append(cell(p.value(k)));
        const QJsonObject data = p.value(QStringLiteral("data")).toObject();
        for (const QString& k : dataKeys)
            row.append(cell(data.value(k)));
        for (QString& c : row)
            c = quoted(c);
        out += row.join(QLatin1Char(',')) + QStringLiteral("\r\n");
    }
    return out.toUtf8();
}

bool writeCsv(const QString& path, const QVector<ObjectRecord>& records, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(csvBytes(records));
    return true;
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

namespace {

QVector<QStringList> splitCsv(const QString& text, QChar sep)
{
    QVector<QStringList> rows;
    QStringList row;
    QString field;
    bool inQuotes = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inQuotes) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
                    field += QLatin1Char('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field += c;
            }
        } else if (c == QLatin1Char('"') && field.trimmed().isEmpty()) {
            field.clear();
            inQuotes = true;
        } else if (c == sep) {
            row.append(field);
            field.clear();
        } else if (c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
            if (c == QLatin1Char('\r') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n'))
                ++i;
            row.append(field);
            field.clear();
            if (!(row.size() == 1 && row.first().isEmpty()))
                rows.append(row);
            row.clear();
        } else {
            field += c;
        }
    }
    if (!field.isEmpty() || !row.isEmpty()) {
        row.append(field);
        rows.append(row);
    }
    return rows;
}

QChar detectSeparator(const QString& text)
{
    const QString first = text.section(QLatin1Char('\n'), 0, 0);
    int best = 0;
    QChar sep = QLatin1Char(',');
    for (const QChar c : {QLatin1Char(','), QLatin1Char(';'), QLatin1Char('\t')}) {
        int count = 0;
        bool q = false;
        for (const QChar ch : first) {
            if (ch == QLatin1Char('"'))
                q = !q;
            else if (!q && ch == c)
                ++count;
        }
        if (count > best) {
            best = count;
            sep = c;
        }
    }
    return sep;
}

QString normalizeHeader(const QString& h)
{
    QString n = h.trimmed().toLower();
    n.replace(QRegularExpression(QStringLiteral("[\\s\\-]+")), QStringLiteral("_"));
    static const QHash<QString, QString> aliases{
        {QStringLiteral("name"), QStringLiteral("label")},       {QStringLiteral("text"), QStringLiteral("label")},
        {QStringLiteral("from"), QStringLiteral("source_id")},   {QStringLiteral("source"), QStringLiteral("source_id")},
        {QStringLiteral("to"), QStringLiteral("target_id")},     {QStringLiteral("target"), QStringLiteral("target_id")},
        {QStringLiteral("parent"), QStringLiteral("parent_id")}, {QStringLiteral("container"), QStringLiteral("parent_id")},
        {QStringLiteral("object_type"), QStringLiteral("kind")}, {QStringLiteral("w"), QStringLiteral("width")},
        {QStringLiteral("h"), QStringLiteral("height")},
    };
    return aliases.value(n, n);
}

QJsonValue typedValue(const QString& raw)
{
    const QString s = raw.trimmed();
    static const QRegularExpression number(QStringLiteral(R"(^-?(0|[1-9]\d*)(\.\d+)?$)"));
    if (number.match(s).hasMatch())
        return s.toDouble();
    if (s.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
        return true;
    if (s.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
        return false;
    return raw;
}

} // namespace

bool parseCsv(const QByteArray& bytes, ImportedDiagram* out, QString* error)
{
    QString text = QString::fromUtf8(bytes);
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    const QVector<QStringList> rows = splitCsv(text, detectSeparator(text));
    if (rows.size() < 2) {
        if (error)
            *error = QStringLiteral("the file has no data rows (a header row and at least one row are needed)");
        return false;
    }
    // Columns.
    QHash<QString, int> col; // normalized fixed/style name -> index
    QVector<QPair<int, QString>> dataCols;
    const QStringList& header = rows.first();
    for (int i = 0; i < header.size(); ++i) {
        const QString raw = header[i].trimmed();
        if (raw.isEmpty())
            continue;
        const QString norm = normalizeHeader(raw);
        if (raw.startsWith(QLatin1String("data:"), Qt::CaseInsensitive))
            dataCols.append({i, raw.mid(5).trimmed()});
        else if ((fixedColumns().contains(norm) || styleColumns().contains(norm)) && !col.contains(norm))
            col.insert(norm, i);
        else
            dataCols.append({i, raw});
    }
    if (!col.contains(QStringLiteral("label")) && !col.contains(QStringLiteral("id"))) {
        if (error)
            *error = QStringLiteral("the header needs at least a \"label\" (or \"name\") or an \"id\" column");
        return false;
    }
    auto get = [&](const QStringList& row, const char* name) {
        const int i = col.value(QLatin1String(name), -1);
        return i >= 0 && i < row.size() ? row[i].trimmed() : QString();
    };

    struct Row {
        QString oldId, kind;
        QStringList cells;
        int line = 0;
    };
    QVector<Row> nodes, edges;
    for (int r = 1; r < rows.size(); ++r) {
        const QStringList& cells = rows[r];
        bool empty = true;
        for (const QString& c : cells)
            empty = empty && c.trimmed().isEmpty();
        if (empty)
            continue;
        QString kind = get(cells, "kind").toUpper();
        if (kind == QLatin1String("LINK") || kind == QLatin1String("CONNECTION") || kind == QLatin1String("CONNECTOR"))
            kind = QStringLiteral("EDGE");
        else if (kind == QLatin1String("GROUP") || kind == QLatin1String("SITE"))
            kind = QStringLiteral("CONTAINER");
        else if (kind != QLatin1String("EDGE") && kind != QLatin1String("CONTAINER") && !kind.isEmpty())
            kind = QStringLiteral("NODE");
        if (kind.isEmpty())
            kind = !get(cells, "source_id").isEmpty() && !get(cells, "target_id").isEmpty() ? QStringLiteral("EDGE")
                                                                                             : QStringLiteral("NODE");
        Row row{get(cells, "id"), kind, cells, r + 1};
        if (row.oldId.isEmpty())
            row.oldId = QStringLiteral("#row%1").arg(r + 1);
        (kind == QLatin1String("EDGE") ? edges : nodes).append(row);
    }

    // Nodes and containers.
    QHash<QString, QString> idMap;     // old id -> new id
    QHash<QString, QString> labelMap;  // label -> new id (first wins)
    QVector<ObjectRecord> recs;
    QVector<bool> positioned;
    for (const Row& row : std::as_const(nodes)) {
        ObjectRecord r;
        r.id = newObjectId();
        r.objectType = row.kind == QLatin1String("CONTAINER") ? kTypeContainer : kTypeNode;
        const QString label = get(row.cells, "label");
        QJsonObject p{{QStringLiteral("label"), label}};
        QJsonObject data;
        for (const auto& dc : std::as_const(dataCols)) {
            const QString v = dc.first < row.cells.size() ? row.cells[dc.first] : QString();
            if (!v.trimmed().isEmpty())
                data.insert(dc.second, typedValue(v));
        }
        QString shape = get(row.cells, "shape");
        if (r.isContainer())
            shape = QStringLiteral("container");
        if (shape.isEmpty()) {
            QString typeText; // the "type" Shape Data column, any capitalisation
            for (auto it = data.constBegin(); it != data.constEnd(); ++it)
                if (it.key().compare(QLatin1String("type"), Qt::CaseInsensitive) == 0)
                    typeText = it.value().toString();
            shape = guessShape(typeText + QLatin1Char(' ') + label);
        }
        if (shape.isEmpty())
            shape = QStringLiteral("rectangle");
        p.insert(QStringLiteral("shape"), shape);
        bool okX = false, okY = false;
        const qreal x = get(row.cells, "x").toDouble(&okX), y = get(row.cells, "y").toDouble(&okY);
        bool okW = false, okH = false;
        const qreal w = get(row.cells, "width").toDouble(&okW), h = get(row.cells, "height").toDouble(&okH);
        p.insert(QStringLiteral("x"), okX ? x : 0.0);
        p.insert(QStringLiteral("y"), okY ? y : 0.0);
        p.insert(QStringLiteral("width"), okW && w > 1 ? w : (r.isContainer() ? 320.0 : 120.0));
        p.insert(QStringLiteral("height"), okH && h > 1 ? h : (r.isContainer() ? 220.0 : 60.0));
        for (const QString& k : styleColumns()) {
            const QString v = get(row.cells, k.toLatin1().constData());
            if (!v.isEmpty())
                p.insert(k, typedValue(v));
        }
        if (!data.isEmpty())
            p.insert(QStringLiteral("data"), data);
        r.properties = p;
        idMap.insert(row.oldId, r.id);
        if (!label.isEmpty() && !labelMap.contains(label))
            labelMap.insert(label, r.id);
        recs.append(r);
        positioned.append(okX && okY);
    }
    auto resolve = [&](const QString& ref) {
        if (ref.isEmpty())
            return QString();
        if (idMap.contains(ref))
            return idMap.value(ref);
        return labelMap.value(ref);
    };
    for (int i = 0; i < recs.size(); ++i) {
        const QString ref = get(nodes[i].cells, "parent_id");
        if (ref.isEmpty())
            continue;
        const QString pid = resolve(ref);
        const auto parent = std::find_if(recs.cbegin(), recs.cend(), [&](const ObjectRecord& r) { return r.id == pid; });
        if (pid.isEmpty() || parent == recs.cend() || !parent->isContainer() || pid == recs[i].id)
            out->warnings.append(QStringLiteral("line %1: parent \"%2\" is not a container in the file; placed on the page")
                                     .arg(nodes[i].line)
                                     .arg(ref));
        else
            recs[i].parentId = pid;
    }

    // Grid layout for rows without a position (per parent: page or container).
    QHash<QString, int> slot;
    QRectF placedBounds;
    for (int i = 0; i < recs.size(); ++i)
        if (positioned[i] && recs[i].parentId.isEmpty())
            placedBounds |= QRectF(recs[i].properties.value(QStringLiteral("x")).toDouble(),
                                   recs[i].properties.value(QStringLiteral("y")).toDouble(), 120, 60);
    const qreal top = placedBounds.isNull() ? 0.0 : placedBounds.bottom() + 120.0;
    QHash<QString, int> childCount;
    for (int i = 0; i < recs.size(); ++i)
        if (!positioned[i] && !recs[i].parentId.isEmpty())
            ++childCount[recs[i].parentId];
    for (int i = 0; i < recs.size(); ++i) {
        if (positioned[i])
            continue;
        const QString parent = recs[i].parentId;
        const int n = slot[parent]++;
        const int cols = parent.isEmpty() ? 8 : std::max(1, int(std::ceil(std::sqrt(childCount.value(parent)))));
        const bool container = recs[i].isContainer();
        const qreal pitchX = parent.isEmpty() ? 200.0 : 160.0, pitchY = parent.isEmpty() ? 140.0 : 100.0;
        QJsonObject& p = recs[i].properties;
        if (parent.isEmpty()) {
            p.insert(QStringLiteral("x"), (n % cols) * (container ? 0.0 : pitchX));
            p.insert(QStringLiteral("y"), top + (n / cols) * pitchY);
        } else {
            p.insert(QStringLiteral("x"), 20.0 + (n % cols) * pitchX);
            p.insert(QStringLiteral("y"), 50.0 + (n / cols) * pitchY);
        }
    }
    // Containers stacked under the grid of plain nodes, sized to fit their children.
    qreal nextContainerY = top;
    for (int i = 0; i < recs.size(); ++i) {
        if (!recs[i].isContainer() || positioned[i])
            continue;
        QRectF kids;
        for (const ObjectRecord& c : std::as_const(recs))
            if (c.parentId == recs[i].id)
                kids |= QRectF(c.properties.value(QStringLiteral("x")).toDouble(),
                               c.properties.value(QStringLiteral("y")).toDouble(),
                               c.properties.value(QStringLiteral("width")).toDouble(),
                               c.properties.value(QStringLiteral("height")).toDouble());
        QJsonObject& p = recs[i].properties;
        if (!kids.isNull()) {
            p.insert(QStringLiteral("width"), std::max(p.value(QStringLiteral("width")).toDouble(), kids.right() + 20));
            p.insert(QStringLiteral("height"), std::max(p.value(QStringLiteral("height")).toDouble(), kids.bottom() + 20));
        }
        p.insert(QStringLiteral("x"), 0.0);
        p.insert(QStringLiteral("y"), nextContainerY + std::ceil(slot.value(QString()) / 8.0) * 140.0);
        nextContainerY += p.value(QStringLiteral("height")).toDouble() + 80.0;
    }

    // Connections.
    QHash<QString, const ObjectRecord*> byId;
    for (const ObjectRecord& r : std::as_const(recs))
        byId.insert(r.id, &r);
    QVector<ObjectRecord> edgeRecs;
    for (const Row& row : std::as_const(edges)) {
        const QString s = resolve(get(row.cells, "source_id")), t = resolve(get(row.cells, "target_id"));
        if (s.isEmpty() || t.isEmpty() || s == t) {
            out->warnings.append(QStringLiteral("line %1: connection skipped (source \"%2\" / target \"%3\" not found)")
                                     .arg(row.line)
                                     .arg(get(row.cells, "source_id"), get(row.cells, "target_id")));
            continue;
        }
        ObjectRecord e;
        e.id = newObjectId();
        e.objectType = kTypeEdge;
        e.endpoints.sourceNodeId = s;
        e.endpoints.targetNodeId = t;
        QString sp = get(row.cells, "source_port").toUpper(), tp = get(row.cells, "target_port").toUpper();
        static const QStringList ports{QStringLiteral("NORTH"), QStringLiteral("SOUTH"), QStringLiteral("EAST"),
                                       QStringLiteral("WEST")};
        if (!ports.contains(sp) || !ports.contains(tp))
            choosePorts(absoluteRect(byId, *byId.value(s)), absoluteRect(byId, *byId.value(t)), &sp, &tp);
        e.endpoints.sourcePort = sp;
        e.endpoints.targetPort = tp;
        QJsonObject p{{QStringLiteral("waypoints"), QJsonArray()}, {QStringLiteral("style"), QStringLiteral("orthogonal")}};
        const QString label = get(row.cells, "label");
        if (!label.isEmpty())
            p.insert(QStringLiteral("label"), label);
        for (const QString& k : styleColumns()) {
            const QString v = get(row.cells, k.toLatin1().constData());
            if (!v.isEmpty())
                p.insert(k, typedValue(v));
        }
        e.properties = p;
        edgeRecs.append(e);
    }
    out->records = orderForCreate(recs + edgeRecs);
    return true;
}

bool readCsv(const QString& path, ImportedDiagram* out, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return parseCsv(f.readAll(), out, error);
}

} // namespace visio::io
