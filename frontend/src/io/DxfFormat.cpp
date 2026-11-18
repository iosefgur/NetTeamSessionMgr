#include "io/DxfFormat.h"

#include <QFile>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTransform>

#include <cmath>
#include <QtMath>

namespace visio::io {

namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

namespace {

// AutoCAD Color Index -> RGB (7 = black/white: black on our white page).
QColor aciColor(int i)
{
    static const QColor base[] = {QColor(0, 0, 0),     QColor(255, 0, 0),   QColor(255, 255, 0),
                                  QColor(0, 255, 0),   QColor(0, 255, 255), QColor(0, 0, 255),
                                  QColor(255, 0, 255), QColor(0, 0, 0),     QColor(128, 128, 128),
                                  QColor(192, 192, 192)};
    i = std::abs(i);
    if (i >= 1 && i <= 9)
        return base[i];
    if (i >= 250 && i <= 255) {
        static const int g[] = {51, 80, 105, 130, 190, 255};
        return QColor(g[i - 250], g[i - 250], g[i - 250]);
    }
    if (i >= 10 && i <= 249) {
        static const qreal v[] = {1.0, 1.0, 0.8, 0.8, 0.6, 0.6, 0.5, 0.5, 0.3, 0.3};
        const qreal hue = ((i - 10) / 10) * 15.0 / 360.0;
        return QColor::fromHsvF(float(hue), (i % 2) ? 0.5f : 1.0f, float(v[i % 10]));
    }
    return QColor(0, 0, 0);
}

int nearestAci(const QColor& c)
{
    if (!c.isValid())
        return 7;
    int best = 7;
    double bestD = 1e18;
    for (int i = 1; i <= 255; ++i) {
        const QColor a = i == 7 ? QColor(0, 0, 0) : aciColor(i);
        const double d = std::pow(a.red() - c.red(), 2) + std::pow(a.green() - c.green(), 2) +
                         std::pow(a.blue() - c.blue(), 2);
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return best;
}

QString n(qreal v) { return QString::number(v, 'f', 3); }

} // namespace

// ---------------------------------------------------------------------------
// Writer (R12)
// ---------------------------------------------------------------------------

QByteArray dxfBytes(const VectorDrawing& drawing)
{
    const QRectF b = drawing.bounds().adjusted(-10, -10, 10, 10);
    auto X = [&](qreal x) { return x - b.left(); };
    auto Y = [&](qreal y) { return b.bottom() - y; }; // y up
    QString s;
    auto g = [&](int code, const QString& value) {
        s += QString::number(code).rightJustified(3) + QLatin1Char('\n') + value + QLatin1Char('\n');
    };

    g(0, QStringLiteral("SECTION"));
    g(2, QStringLiteral("HEADER"));
    g(9, QStringLiteral("$ACADVER"));
    g(1, QStringLiteral("AC1009"));
    g(9, QStringLiteral("$INSBASE"));
    g(10, n(0)); g(20, n(0)); g(30, n(0));
    g(9, QStringLiteral("$EXTMIN"));
    g(10, n(0)); g(20, n(0)); g(30, n(0));
    g(9, QStringLiteral("$EXTMAX"));
    g(10, n(b.width())); g(20, n(b.height())); g(30, n(0));
    g(0, QStringLiteral("ENDSEC"));

    g(0, QStringLiteral("SECTION"));
    g(2, QStringLiteral("TABLES"));
    g(0, QStringLiteral("TABLE")); g(2, QStringLiteral("LTYPE")); g(70, QStringLiteral("1"));
    g(0, QStringLiteral("LTYPE")); g(2, QStringLiteral("CONTINUOUS")); g(70, QStringLiteral("0"));
    g(3, QStringLiteral("Solid line")); g(72, QStringLiteral("65")); g(73, QStringLiteral("0")); g(40, n(0));
    g(0, QStringLiteral("ENDTAB"));
    const QStringList layers{QStringLiteral("0"), QStringLiteral("SHAPES"), QStringLiteral("CONNECTORS"),
                             QStringLiteral("TEXT")};
    g(0, QStringLiteral("TABLE")); g(2, QStringLiteral("LAYER")); g(70, QString::number(layers.size()));
    for (const QString& l : layers) {
        g(0, QStringLiteral("LAYER")); g(2, l); g(70, QStringLiteral("0"));
        g(62, QStringLiteral("7")); g(6, QStringLiteral("CONTINUOUS"));
    }
    g(0, QStringLiteral("ENDTAB"));
    g(0, QStringLiteral("TABLE")); g(2, QStringLiteral("STYLE")); g(70, QStringLiteral("1"));
    g(0, QStringLiteral("STYLE")); g(2, QStringLiteral("STANDARD")); g(70, QStringLiteral("0"));
    g(40, n(0)); g(41, n(1)); g(50, n(0)); g(71, QStringLiteral("0")); g(42, n(2.5));
    g(3, QStringLiteral("txt")); g(4, QString());
    g(0, QStringLiteral("ENDTAB"));
    g(0, QStringLiteral("ENDSEC"));

    g(0, QStringLiteral("SECTION")); g(2, QStringLiteral("BLOCKS")); g(0, QStringLiteral("ENDSEC"));

    g(0, QStringLiteral("SECTION"));
    g(2, QStringLiteral("ENTITIES"));
    auto polyline = [&](const QPolygonF& pts, bool closed, const QString& layer, const QColor& c) {
        g(0, QStringLiteral("POLYLINE")); g(8, layer); g(62, QString::number(nearestAci(c)));
        g(66, QStringLiteral("1")); g(10, n(0)); g(20, n(0)); g(30, n(0)); g(70, closed ? QStringLiteral("1") : QStringLiteral("0"));
        for (const QPointF& p : pts) {
            g(0, QStringLiteral("VERTEX")); g(8, layer);
            g(10, n(X(p.x()))); g(20, n(Y(p.y()))); g(30, n(0));
        }
        g(0, QStringLiteral("SEQEND")); g(8, layer);
    };
    for (const VectorItem& it : drawing.items) {
        const QString layer = it.layer.isEmpty() ? QStringLiteral("SHAPES") : it.layer;
        // CAD drawings are outlines: filled-only shapes are drawn in their fill
        // colour, except white backgrounds (label boxes, page fills).
        QColor c = it.stroke;
        if (!c.isValid() && it.fill.isValid() && it.fill.lightness() < 245)
            c = it.fill;
        switch (it.kind) {
        case VectorItem::Path:
            if (c.isValid())
                polyline(it.points, it.closed, layer, c);
            break;
        case VectorItem::Rect:
            if (c.isValid())
                polyline(QPolygonF(it.rect).mid(0, 4), true, layer, c);
            break;
        case VectorItem::Ellipse: {
            if (!c.isValid())
                break;
            const QRectF r = it.rect;
            if (std::abs(r.width() - r.height()) < 0.01) {
                g(0, QStringLiteral("CIRCLE")); g(8, layer); g(62, QString::number(nearestAci(c)));
                g(10, n(X(r.center().x()))); g(20, n(Y(r.center().y()))); g(30, n(0)); g(40, n(r.width() / 2));
            } else {
                QPolygonF pts;
                for (int i = 0; i < 64; ++i) {
                    const qreal a = 2 * kPi * i / 64;
                    pts.append(QPointF(r.center().x() + r.width() / 2 * std::cos(a),
                                       r.center().y() + r.height() / 2 * std::sin(a)));
                }
                polyline(pts, true, layer, c);
            }
            break;
        }
        case VectorItem::Text: {
            const QPointF base = it.baseline.isNull() ? QPointF(it.rect.left(), it.rect.top() + it.fontPx * 0.8)
                                                      : it.baseline;
            const QStringList lines = it.text.split(QLatin1Char('\n'));
            for (qsizetype i = 0; i < lines.size(); ++i) {
                if (lines[i].trimmed().isEmpty())
                    continue;
                g(0, QStringLiteral("TEXT")); g(8, QStringLiteral("TEXT"));
                g(62, QString::number(nearestAci(it.fill.isValid() ? it.fill : QColor(Qt::black))));
                g(10, n(X(base.x()))); g(20, n(Y(base.y() + i * it.fontPx * 1.2))); g(30, n(0));
                g(40, n(it.fontPx * 0.72)); // cap height
                g(1, lines[i]);
                g(7, QStringLiteral("STANDARD"));
            }
            break;
        }
        }
    }
    g(0, QStringLiteral("ENDSEC"));
    g(0, QStringLiteral("EOF"));
    return s.toUtf8();
}

bool writeDxf(const QString& path, const VectorDrawing& drawing, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(dxfBytes(drawing));
    return true;
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

namespace {

struct Entity {
    QString type;
    QVector<QPair<int, QString>> codes;

    QString str(int code, const QString& fallback = QString()) const
    {
        for (const auto& c : codes)
            if (c.first == code)
                return c.second;
        return fallback;
    }
    qreal num(int code, qreal fallback = 0.0) const
    {
        bool ok = false;
        const qreal v = str(code).toDouble(&ok);
        return ok ? v : fallback;
    }
    bool has(int code) const
    {
        for (const auto& c : codes)
            if (c.first == code)
                return true;
        return false;
    }
    QVector<qreal> all(int code) const
    {
        QVector<qreal> out;
        for (const auto& c : codes)
            if (c.first == code)
                out.append(c.second.toDouble());
        return out;
    }
};

struct Block {
    QPointF base;
    QVector<Entity> entities;
};

QString decodeText(QString s)
{
    static const QRegularExpression uni(QStringLiteral(R"(\\U\+([0-9A-Fa-f]{4}))"));
    QRegularExpressionMatch m;
    while ((m = uni.match(s)).hasMatch())
        s.replace(m.capturedStart(), m.capturedLength(), QChar(ushort(m.captured(1).toUInt(nullptr, 16))));
    s.replace(QStringLiteral("%%c"), QStringLiteral("⌀"), Qt::CaseInsensitive);
    s.replace(QStringLiteral("%%d"), QStringLiteral("°"), Qt::CaseInsensitive);
    s.replace(QStringLiteral("%%p"), QStringLiteral("±"), Qt::CaseInsensitive);
    s.remove(QStringLiteral("%%u"), Qt::CaseInsensitive);
    s.remove(QStringLiteral("%%o"), Qt::CaseInsensitive);
    return s;
}

QString mtextPlain(QString s)
{
    s.replace(QStringLiteral("\\P"), QStringLiteral("\n"));
    s.replace(QStringLiteral("\\~"), QStringLiteral(" "));
    static const QRegularExpression stacked(QStringLiteral(R"(\\S([^;]*);)"));
    s.replace(stacked, QStringLiteral("\\1"));
    static const QRegularExpression codes(QStringLiteral(R"(\\[A-Za-z][^;\\{}]*;)"));
    s.remove(codes);
    static const QRegularExpression simple(QStringLiteral(R"(\\[LlOoKk])"));
    s.remove(simple);
    s.remove(QLatin1Char('{'));
    s.remove(QLatin1Char('}'));
    return decodeText(s);
}

class DxfReader {
public:
    explicit DxfReader(VectorDrawing* out)
        : m_out(out)
    {
    }

    bool read(const QByteArray& raw, QString* error)
    {
        if (raw.startsWith("AutoCAD Binary DXF")) {
            if (error)
                *error = QStringLiteral("binary DXF is not supported; save it as ASCII DXF");
            return false;
        }
        QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
        QString text = utf8.decode(raw);
        if (utf8.hasError())
            text = QString::fromLatin1(raw); // pre-2007 files: ANSI code page
        const QStringList lines = text.split(QLatin1Char('\n'));
        QVector<QPair<int, QString>> pairs;
        pairs.reserve(lines.size() / 2);
        for (qsizetype i = 0; i + 1 < lines.size(); i += 2) {
            bool ok = false;
            const int code = lines[i].trimmed().toInt(&ok);
            if (!ok) {
                if (error)
                    *error = QStringLiteral("not a DXF file (bad group code at line %1)").arg(i + 1);
                return false;
            }
            QString v = lines[i + 1];
            if (v.endsWith(QLatin1Char('\r')))
                v.chop(1);
            pairs.append({code, code == 1 || code == 3 ? v : v.trimmed()});
        }
        if (pairs.isEmpty() || !(pairs[0].first == 0 || pairs[0].first == 999)) {
            if (error)
                *error = QStringLiteral("not a DXF file");
            return false;
        }

        // Split into sections of entities.
        QString section;
        QVector<Entity> entities;
        Block* block = nullptr;
        QString blockName;
        Entity cur;
        auto flush = [&] {
            if (cur.type.isEmpty())
                return;
            if (section == QLatin1String("TABLES") && cur.type == QLatin1String("LAYER")) {
                const int c = int(cur.num(62, 7));
                m_layerColor.insert(cur.str(2), c);
                if (c < 0)
                    m_hiddenLayers.insert(cur.str(2));
            } else if (section == QLatin1String("BLOCKS")) {
                if (cur.type == QLatin1String("BLOCK")) {
                    blockName = cur.str(2);
                    block = &m_blocks[blockName];
                    block->base = QPointF(cur.num(10), cur.num(20));
                } else if (cur.type == QLatin1String("ENDBLK")) {
                    block = nullptr;
                } else if (block) {
                    block->entities.append(cur);
                }
            } else if (section == QLatin1String("ENTITIES")) {
                entities.append(cur);
            }
            cur = Entity();
        };
        for (qsizetype i = 0; i < pairs.size(); ++i) {
            const auto& [code, value] = pairs[i];
            if (code == 0) {
                flush();
                if (value == QLatin1String("SECTION") && i + 1 < pairs.size() && pairs[i + 1].first == 2) {
                    section = pairs[i + 1].second;
                    ++i;
                    continue;
                }
                if (value == QLatin1String("ENDSEC")) {
                    section.clear();
                    continue;
                }
                if (value == QLatin1String("EOF"))
                    break;
                cur.type = value;
            } else if (!cur.type.isEmpty()) {
                cur.codes.append({code, value});
            }
        }
        flush();

        draw(entities, QTransform(), 7, 0);
        flipAndFit();
        for (auto it = m_skipped.constBegin(); it != m_skipped.constEnd(); ++it)
            m_out->warnings.append(QStringLiteral("%1 %2 entit%3 skipped")
                                       .arg(it.value())
                                       .arg(it.key())
                                       .arg(it.value() == 1 ? QStringLiteral("y was") : QStringLiteral("ies were")));
        return true;
    }

private:
    QColor colorOf(const Entity& e, int blockColor) const
    {
        if (e.has(420)) {
            const quint32 rgb = e.str(420).toUInt();
            return QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
        }
        int c = e.has(62) ? int(e.num(62)) : 256;
        if (c == 0)
            c = blockColor; // BYBLOCK
        if (c == 256)
            c = m_layerColor.value(e.str(8, QStringLiteral("0")), 7); // BYLAYER
        return aciColor(c);
    }

    void addPath(QPolygonF pts, bool closed, const QColor& c, const QTransform& t, bool filled = false)
    {
        if (pts.size() < 2)
            return;
        VectorItem it;
        it.kind = VectorItem::Path;
        it.points = t.map(pts);
        it.closed = closed && pts.size() > 2;
        it.stroke = c;
        if (filled && it.closed)
            it.fill = c;
        m_out->items.append(it);
    }

    // Points of a polyline vertex list with bulges (arc segments).
    static QPolygonF withBulges(const QPolygonF& pts, const QVector<qreal>& bulges, bool closed)
    {
        QPolygonF out;
        const int n = int(pts.size());
        for (int i = 0; i < n; ++i) {
            out.append(pts[i]);
            if (i == n - 1 && !closed)
                break;
            const qreal b = bulges.value(i, 0.0);
            if (std::abs(b) < 1e-9)
                continue;
            const QPointF p0 = pts[i], p1 = pts[(i + 1) % n];
            const qreal theta = 4 * std::atan(b); // > 0: counter-clockwise (DXF is y-up)
            const qreal chord = QLineF(p0, p1).length();
            if (chord < 1e-9)
                continue;
            const QPointF mid = (p0 + p1) / 2;
            const QPointF dir = (p1 - p0) / chord;
            const QPointF left(-dir.y(), dir.x());
            const QPointF c = mid + left * (chord / 2 * (1 - b * b) / (2 * b)); // signed distance to the centre
            const qreal r = QLineF(c, p0).length();
            const qreal a0 = std::atan2(p0.y() - c.y(), p0.x() - c.x());
            const int steps = std::max(2, int(std::abs(theta) / (kPi / 18)));
            for (int k = 1; k < steps; ++k) {
                const qreal a = a0 + theta * k / steps;
                out.append(QPointF(c.x() + r * std::cos(a), c.y() + r * std::sin(a)));
            }
        }
        return out;
    }

    void draw(const QVector<Entity>& ents, const QTransform& t, int blockColor, int depth)
    {
        if (depth > 8)
            return;
        for (qsizetype i = 0; i < ents.size(); ++i) {
            const Entity& e = ents[i];
            if (m_hiddenLayers.contains(e.str(8, QStringLiteral("0"))))
                continue;
            const QColor c = colorOf(e, blockColor);
            const QString& ty = e.type;
            if (ty == QLatin1String("LINE")) {
                addPath({QPointF(e.num(10), e.num(20)), QPointF(e.num(11), e.num(21))}, false, c, t);
            } else if (ty == QLatin1String("LWPOLYLINE")) {
                const QVector<qreal> xs = e.all(10), ys = e.all(20);
                QPolygonF pts;
                for (qsizetype k = 0; k < std::min(xs.size(), ys.size()); ++k)
                    pts.append(QPointF(xs[k], ys[k]));
                // Bulges follow their vertex: walk the codes to align them.
                QVector<qreal> bulges(pts.size(), 0.0);
                int v = -1;
                for (const auto& cd : e.codes) {
                    if (cd.first == 10)
                        ++v;
                    else if (cd.first == 42 && v >= 0 && v < bulges.size())
                        bulges[v] = cd.second.toDouble();
                }
                const bool closed = (int(e.num(70)) & 1) != 0;
                addPath(withBulges(pts, bulges, closed), closed, c, t);
            } else if (ty == QLatin1String("POLYLINE")) {
                const int flags = int(e.num(70));
                QPolygonF pts;
                QVector<qreal> bulges;
                while (i + 1 < ents.size() && ents[i + 1].type == QLatin1String("VERTEX")) {
                    ++i;
                    if (int(ents[i].num(70)) & 16) // spline frame control point
                        continue;
                    pts.append(QPointF(ents[i].num(10), ents[i].num(20)));
                    bulges.append(ents[i].num(42));
                }
                if (i + 1 < ents.size() && ents[i + 1].type == QLatin1String("SEQEND"))
                    ++i;
                if (flags & (16 | 64)) {
                    ++m_skipped[QStringLiteral("3D mesh")];
                    continue;
                }
                addPath(withBulges(pts, bulges, flags & 1), flags & 1, c, t);
            } else if (ty == QLatin1String("CIRCLE") || ty == QLatin1String("ARC")) {
                const QPointF ctr(e.num(10), e.num(20));
                const qreal r = e.num(40);
                if (r <= 0)
                    continue;
                if (ty == QLatin1String("CIRCLE") && qFuzzyIsNull(t.m12()) && qFuzzyIsNull(t.m21())) {
                    VectorItem it;
                    it.kind = VectorItem::Ellipse;
                    it.rect = t.mapRect(QRectF(ctr.x() - r, ctr.y() - r, 2 * r, 2 * r));
                    it.stroke = c;
                    m_out->items.append(it);
                    continue;
                }
                qreal a0 = 0, a1 = 360;
                if (ty == QLatin1String("ARC")) {
                    a0 = e.num(50);
                    a1 = e.num(51);
                    if (a1 <= a0)
                        a1 += 360;
                }
                QPolygonF pts;
                const int steps = std::max(8, int((a1 - a0) / 5));
                for (int k = 0; k <= steps; ++k) {
                    const qreal a = (a0 + (a1 - a0) * k / steps) * kPi / 180;
                    pts.append(QPointF(ctr.x() + r * std::cos(a), ctr.y() + r * std::sin(a)));
                }
                const bool full = ty == QLatin1String("CIRCLE");
                if (full)
                    pts.removeLast();
                addPath(pts, full, c, t);
            } else if (ty == QLatin1String("ELLIPSE")) {
                const QPointF ctr(e.num(10), e.num(20));
                const QPointF major(e.num(11), e.num(21));
                const qreal ratio = e.num(40, 1.0);
                qreal p0 = e.num(41, 0.0), p1 = e.num(42, 2 * kPi);
                if (p1 <= p0)
                    p1 += 2 * kPi;
                const QPointF minor(-major.y() * ratio, major.x() * ratio);
                QPolygonF pts;
                const int steps = 72;
                for (int k = 0; k <= steps; ++k) {
                    const qreal a = p0 + (p1 - p0) * k / steps;
                    pts.append(ctr + major * std::cos(a) + minor * std::sin(a));
                }
                const bool full = (p1 - p0) > 2 * kPi - 1e-6;
                if (full)
                    pts.removeLast();
                addPath(pts, full, c, t);
            } else if (ty == QLatin1String("SOLID") || ty == QLatin1String("TRACE") || ty == QLatin1String("3DFACE")) {
                QPolygonF pts{QPointF(e.num(10), e.num(20)), QPointF(e.num(11), e.num(21))};
                if (ty == QLatin1String("3DFACE"))
                    pts << QPointF(e.num(12), e.num(22)) << QPointF(e.num(13), e.num(23));
                else // SOLID/TRACE vertex order is 1, 2, 4, 3
                    pts << QPointF(e.num(13), e.num(23)) << QPointF(e.num(12), e.num(22));
                addPath(pts, true, c, t, ty != QLatin1String("3DFACE"));
            } else if (ty == QLatin1String("SPLINE")) {
                QVector<qreal> xs = e.all(11), ys = e.all(21); // fit points
                if (xs.size() < 2) {
                    xs = e.all(10);
                    ys = e.all(20);
                }
                QPolygonF pts;
                for (qsizetype k = 0; k < std::min(xs.size(), ys.size()); ++k)
                    pts.append(QPointF(xs[k], ys[k]));
                addPath(pts, (int(e.num(70)) & 1) != 0, c, t);
            } else if (ty == QLatin1String("TEXT") || ty == QLatin1String("ATTRIB") || ty == QLatin1String("MTEXT")) {
                const bool mtext = ty == QLatin1String("MTEXT");
                QString s;
                if (mtext) {
                    for (const auto& cd : e.codes)
                        if (cd.first == 3)
                            s += cd.second;
                    s = mtextPlain(s + e.str(1));
                } else {
                    s = decodeText(e.str(1));
                }
                if (s.trimmed().isEmpty() || (ty == QLatin1String("ATTRIB") && (int(e.num(70)) & 1)))
                    continue;
                const qreal capHeight = e.num(40, 2.5);
                const qreal scale = std::sqrt(std::abs(t.determinant()));
                QPointF p(e.num(10), e.num(20));
                const int hj = int(e.num(72)), vj = int(e.num(73));
                if (!mtext && (hj != 0 || vj != 0) && e.has(11))
                    p = QPointF(e.num(11), e.num(21));
                VectorItem it;
                it.kind = VectorItem::Text;
                it.text = s;
                it.fontPx = capHeight / 0.72 * scale;
                it.fill = c;
                const qreal width = estimateTextWidth(s, it.fontPx);
                const qreal lines = s.count(QLatin1Char('\n')) + 1;
                // Store in DXF space (y up); flipAndFit converts. baseline: left end of the first line.
                QPointF base = t.map(p);
                if (mtext) {
                    const int att = int(e.num(71, 1));
                    const int col = (att - 1) % 3, row = (att - 1) / 3;
                    base.rx() -= width * col / 2.0;
                    base.ry() += it.fontPx * 1.2 * lines * row / 2.0;
                    base.ry() -= it.fontPx * 0.8; // top -> first baseline
                } else {
                    if (hj == 1 || hj == 4)
                        base.rx() -= width / 2;
                    else if (hj == 2)
                        base.rx() -= width;
                }
                it.baseline = base;
                it.rect = QRectF(base.x(), base.y() + it.fontPx * 0.8, width, -it.fontPx * 1.25 * lines);
                m_out->items.append(it);
            } else if (ty == QLatin1String("INSERT") || ty == QLatin1String("DIMENSION")) {
                const auto blk = m_blocks.constFind(e.str(2));
                if (blk == m_blocks.constEnd())
                    continue;
                QTransform bt;
                if (ty == QLatin1String("INSERT")) {
                    bt.translate(e.num(10), e.num(20));
                    bt.rotate(e.num(50));
                    bt.scale(e.num(41, 1.0), e.num(42, 1.0));
                }
                bt.translate(-blk->base.x(), -blk->base.y());
                int bc = e.has(62) ? int(e.num(62)) : 256;
                if (bc == 256)
                    bc = m_layerColor.value(e.str(8, QStringLiteral("0")), 7);
                draw(blk->entities, bt * t, bc, depth + 1);
                // Attributes after an INSERT
                while (i + 1 < ents.size() && (ents[i + 1].type == QLatin1String("ATTRIB") ||
                                               ents[i + 1].type == QLatin1String("SEQEND"))) {
                    ++i;
                    if (ents[i].type == QLatin1String("ATTRIB"))
                        draw({ents[i]}, t, blockColor, depth + 1);
                }
            } else if (ty == QLatin1String("POINT") || ty == QLatin1String("ATTDEF") || ty == QLatin1String("VIEWPORT") ||
                       ty == QLatin1String("SEQEND") || ty == QLatin1String("VERTEX")) {
                // nothing visible worth importing
            } else {
                ++m_skipped[ty];
            }
        }
    }

    // DXF is y-up in drawing units: flip to y-down and scale into a usable range.
    void flipAndFit()
    {
        QRectF b;
        for (const VectorItem& it : m_out->items)
            b |= it.kind == VectorItem::Path ? it.points.boundingRect() : it.rect.normalized();
        if (m_out->items.isEmpty())
            return;
        const qreal size = std::max(b.width(), b.height());
        qreal k = 1.0;
        if (size > 20000)
            k = 20000 / size;
        else if (size > 0 && size < 400)
            k = 400 / size;
        if (!qFuzzyCompare(k, 1.0))
            m_out->warnings.append(QStringLiteral("the drawing was scaled by %1 to a usable size").arg(k, 0, 'g', 4));
        const QTransform flip = QTransform::fromTranslate(-b.left(), -b.bottom()) * QTransform::fromScale(k, -k);
        for (VectorItem& it : m_out->items) {
            it.strokeWidth = 1.0;
            if (it.kind == VectorItem::Path) {
                it.points = flip.map(it.points);
            } else {
                it.rect = flip.mapRect(it.rect.normalized());
                if (it.kind == VectorItem::Text) {
                    it.baseline = flip.map(it.baseline);
                    it.fontPx *= k;
                }
            }
        }
    }

    VectorDrawing* m_out;
    QHash<QString, int> m_layerColor;
    QSet<QString> m_hiddenLayers;
    QHash<QString, Block> m_blocks;
    QMap<QString, int> m_skipped;
};

} // namespace

bool parseDxf(const QByteArray& data, VectorDrawing* out, QString* error)
{
    return DxfReader(out).read(data, error);
}

bool readDxf(const QString& path, VectorDrawing* out, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return parseDxf(f.readAll(), out, error);
}

} // namespace visio::io
