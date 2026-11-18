#include "io/SvgFormat.h"

#include <QFile>
#include <QHash>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTransform>
#include <QXmlStreamReader>

#include <cmath>
#include <QtMath>

namespace visio::io {

namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------

namespace {

QString num(qreal v)
{
    QString s = QString::number(v, 'f', 2);
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0')))
            s.chop(1);
        if (s.endsWith(QLatin1Char('.')))
            s.chop(1);
    }
    return s == QLatin1String("-0") ? QStringLiteral("0") : s;
}

QString esc(const QString& s) { return s.toHtmlEscaped(); }

QString paint(const VectorItem& it)
{
    QString a;
    a += QStringLiteral(" fill=\"%1\"").arg(it.fill.isValid() ? it.fill.name() : QStringLiteral("none"));
    if (it.fill.isValid() && it.fill.alpha() < 255)
        a += QStringLiteral(" fill-opacity=\"%1\"").arg(num(it.fill.alphaF()));
    if (it.stroke.isValid()) {
        a += QStringLiteral(" stroke=\"%1\" stroke-width=\"%2\"").arg(it.stroke.name(), num(it.strokeWidth));
        if (it.stroke.alpha() < 255)
            a += QStringLiteral(" stroke-opacity=\"%1\"").arg(num(it.stroke.alphaF()));
    } else {
        a += QStringLiteral(" stroke=\"none\"");
    }
    return a;
}

} // namespace

QByteArray svgBytes(const VectorDrawing& drawing)
{
    const QRectF b = drawing.bounds().adjusted(-10, -10, 10, 10);
    const QPointF o = b.topLeft();
    QString s;
    s += QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    s += QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" width=\"%1\" height=\"%2\" "
                        "viewBox=\"0 0 %1 %2\">\n")
             .arg(num(b.width()), num(b.height()));
    s += QStringLiteral("<title>Network diagram</title>\n");
    for (const VectorItem& it : drawing.items) {
        switch (it.kind) {
        case VectorItem::Rect:
            s += QStringLiteral("<rect x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\"%5/>\n")
                     .arg(num(it.rect.x() - o.x()), num(it.rect.y() - o.y()), num(it.rect.width()),
                          num(it.rect.height()), paint(it));
            break;
        case VectorItem::Ellipse:
            s += QStringLiteral("<ellipse cx=\"%1\" cy=\"%2\" rx=\"%3\" ry=\"%4\"%5/>\n")
                     .arg(num(it.rect.center().x() - o.x()), num(it.rect.center().y() - o.y()),
                          num(it.rect.width() / 2), num(it.rect.height() / 2), paint(it));
            break;
        case VectorItem::Path: {
            QStringList pts;
            for (const QPointF& p : it.points)
                pts.append(num(p.x() - o.x()) + QLatin1Char(',') + num(p.y() - o.y()));
            s += QStringLiteral("<%1 points=\"%2\"%3/>\n")
                     .arg(it.closed ? QStringLiteral("polygon") : QStringLiteral("polyline"),
                          pts.join(QLatin1Char(' ')), paint(it));
            break;
        }
        case VectorItem::Text: {
            const QPointF base = it.baseline.isNull() ? QPointF(it.rect.left(), it.rect.top() + it.fontPx * 0.8)
                                                      : it.baseline;
            QString attrs = QStringLiteral(" font-size=\"%1\"").arg(num(it.fontPx));
            if (!it.fontFamily.isEmpty())
                attrs += QStringLiteral(" font-family=\"%1\"").arg(esc(it.fontFamily));
            if (it.bold)
                attrs += QStringLiteral(" font-weight=\"bold\"");
            if (it.italic)
                attrs += QStringLiteral(" font-style=\"italic\"");
            s += QStringLiteral("<text x=\"%1\" y=\"%2\" fill=\"%3\"%4 xml:space=\"preserve\">%5</text>\n")
                     .arg(num(base.x() - o.x()), num(base.y() - o.y()),
                          it.fill.isValid() ? it.fill.name() : QStringLiteral("#000000"), attrs, esc(it.text));
            break;
        }
        }
    }
    s += QStringLiteral("</svg>\n");
    return s.toUtf8();
}

bool writeSvg(const QString& path, const VectorDrawing& drawing, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(svgBytes(drawing));
    return true;
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

namespace {

struct Style {
    QColor fill = Qt::black; // SVG default fill
    bool fillNone = false;
    QColor stroke;           // SVG default: none
    qreal strokeWidth = 1.0;
    qreal fontPx = 16.0;
    QString fontFamily;
    bool bold = false;
    bool italic = false;
    QString anchor = QStringLiteral("start");
    bool hidden = false;
};

struct State {
    QTransform xf;
    Style style;
};

qreal parseLength(QStringView v, qreal fallback = 0.0)
{
    static const QRegularExpression re(QStringLiteral(R"(^\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)\s*([a-z%]*)\s*$)"));
    const auto m = re.matchView(v);
    if (!m.hasMatch())
        return fallback;
    const qreal n = m.captured(1).toDouble();
    const QString unit = m.captured(2);
    if (unit.isEmpty() || unit == QLatin1String("px"))
        return n;
    if (unit == QLatin1String("pt"))
        return n * 96.0 / 72.0;
    if (unit == QLatin1String("pc"))
        return n * 16.0;
    if (unit == QLatin1String("mm"))
        return n * 96.0 / 25.4;
    if (unit == QLatin1String("cm"))
        return n * 96.0 / 2.54;
    if (unit == QLatin1String("in"))
        return n * 96.0;
    if (unit == QLatin1String("em"))
        return n * 16.0;
    return fallback; // % and unknown units
}

QVector<qreal> parseNumbers(QStringView s)
{
    static const QRegularExpression re(QStringLiteral(R"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)"));
    QVector<qreal> out;
    auto it = re.globalMatchView(s);
    while (it.hasNext())
        out.append(it.next().captured(0).toDouble());
    return out;
}

// Returns false for "none"; *gradient set for url(...) paints.
bool parseColor(const QString& raw, QColor* out, bool* gradient)
{
    const QString v = raw.trimmed();
    if (v.isEmpty() || v == QLatin1String("none") || v == QLatin1String("transparent"))
        return false;
    if (v.startsWith(QLatin1String("url("))) {
        *gradient = true;
        *out = QColor(0x80, 0x80, 0x80);
        return true;
    }
    if (v == QLatin1String("currentColor")) {
        *out = Qt::black;
        return true;
    }
    if (v.startsWith(QLatin1String("rgb"))) {
        const bool percent = v.contains(QLatin1Char('%'));
        const QVector<qreal> n = parseNumbers(v);
        if (n.size() >= 3) {
            auto c = [&](qreal x) { return std::clamp(int(std::lround(percent ? x * 2.55 : x)), 0, 255); };
            *out = QColor(c(n[0]), c(n[1]), c(n[2]));
            return true;
        }
        return false;
    }
    const QColor c = QColor::fromString(v);
    if (!c.isValid())
        return false;
    *out = c;
    return true;
}

QTransform parseTransform(const QString& s)
{
    static const QRegularExpression re(QStringLiteral(R"((matrix|translate|scale|rotate|skewX|skewY)\s*\(([^)]*)\))"));
    QList<QTransform> parts;
    auto it = re.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        const QString fn = m.captured(1);
        const QVector<qreal> a = parseNumbers(m.captured(2));
        QTransform t;
        if (fn == QLatin1String("matrix") && a.size() >= 6)
            t = QTransform(a[0], a[1], a[2], a[3], a[4], a[5]);
        else if (fn == QLatin1String("translate") && !a.isEmpty())
            t.translate(a[0], a.size() > 1 ? a[1] : 0.0);
        else if (fn == QLatin1String("scale") && !a.isEmpty())
            t.scale(a[0], a.size() > 1 ? a[1] : a[0]);
        else if (fn == QLatin1String("rotate") && !a.isEmpty()) {
            if (a.size() >= 3)
                t.translate(a[1], a[2]).rotate(a[0]).translate(-a[1], -a[2]);
            else
                t.rotate(a[0]);
        } else if (fn == QLatin1String("skewX") && !a.isEmpty())
            t.shear(std::tan(a[0] * kPi / 180.0), 0);
        else if (fn == QLatin1String("skewY") && !a.isEmpty())
            t.shear(0, std::tan(a[0] * kPi / 180.0));
        parts.append(t);
    }
    // "A B" maps p -> A(B(p)): B applies first. QTransform's x * y applies x then y,
    // so the result is B * A (last listed first).
    QTransform composed;
    for (qsizetype i = parts.size() - 1; i >= 0; --i)
        composed = composed * parts[i];
    return composed;
}

// SVG path data -> QPainterPath (curves kept; flattened later by toSubpathPolygons).
class PathParser {
public:
    explicit PathParser(QStringView d)
        : m_d(d)
    {
    }

    QPainterPath parse()
    {
        QChar cmd;
        while (skipSpace()) {
            if (m_d[m_i].isLetter())
                cmd = m_d[m_i++];
            else if (cmd.isNull())
                return m_path; // malformed: numbers before any command
            if (!apply(cmd))
                return m_path;
            if (cmd == QLatin1Char('M'))
                cmd = QLatin1Char('L'); // extra coordinate pairs after M are lines
            else if (cmd == QLatin1Char('m'))
                cmd = QLatin1Char('l');
            else if (cmd == QLatin1Char('Z') || cmd == QLatin1Char('z'))
                cmd = QChar();
        }
        return m_path;
    }

private:
    bool skipSpace()
    {
        while (m_i < m_d.size() && (m_d[m_i].isSpace() || m_d[m_i] == QLatin1Char(',')))
            ++m_i;
        return m_i < m_d.size();
    }

    bool number(qreal* v)
    {
        skipSpace();
        const qsizetype start = m_i;
        if (m_i < m_d.size() && (m_d[m_i] == QLatin1Char('-') || m_d[m_i] == QLatin1Char('+')))
            ++m_i;
        bool dot = false, digits = false;
        while (m_i < m_d.size()) {
            const QChar c = m_d[m_i];
            if (c.isDigit()) {
                digits = true;
                ++m_i;
            } else if (c == QLatin1Char('.') && !dot) {
                dot = true;
                ++m_i;
            } else {
                break;
            }
        }
        if (digits && m_i < m_d.size() && (m_d[m_i] == QLatin1Char('e') || m_d[m_i] == QLatin1Char('E'))) {
            const qsizetype save = m_i++;
            if (m_i < m_d.size() && (m_d[m_i] == QLatin1Char('-') || m_d[m_i] == QLatin1Char('+')))
                ++m_i;
            if (m_i < m_d.size() && m_d[m_i].isDigit()) {
                while (m_i < m_d.size() && m_d[m_i].isDigit())
                    ++m_i;
            } else {
                m_i = save;
            }
        }
        if (!digits) {
            m_i = start;
            return false;
        }
        *v = m_d.mid(start, m_i - start).toDouble();
        return true;
    }

    bool flag(bool* f)
    {
        skipSpace();
        if (m_i < m_d.size() && (m_d[m_i] == QLatin1Char('0') || m_d[m_i] == QLatin1Char('1'))) {
            *f = m_d[m_i++] == QLatin1Char('1');
            return true;
        }
        return false;
    }

    bool numbers(qreal* v, int n)
    {
        for (int k = 0; k < n; ++k)
            if (!number(&v[k]))
                return false;
        return true;
    }

    bool apply(QChar cmd)
    {
        const bool rel = cmd.isLower();
        const QPointF o = rel ? m_cur : QPointF();
        qreal v[7];
        switch (cmd.toUpper().unicode()) {
        case 'M':
            if (!numbers(v, 2))
                return false;
            m_cur = o + QPointF(v[0], v[1]);
            m_start = m_cur;
            m_path.moveTo(m_cur);
            break;
        case 'L':
            if (!numbers(v, 2))
                return false;
            m_cur = o + QPointF(v[0], v[1]);
            m_path.lineTo(m_cur);
            break;
        case 'H':
            if (!numbers(v, 1))
                return false;
            m_cur.setX((rel ? m_cur.x() : 0.0) + v[0]);
            m_path.lineTo(m_cur);
            break;
        case 'V':
            if (!numbers(v, 1))
                return false;
            m_cur.setY((rel ? m_cur.y() : 0.0) + v[0]);
            m_path.lineTo(m_cur);
            break;
        case 'C': {
            if (!numbers(v, 6))
                return false;
            const QPointF c1 = o + QPointF(v[0], v[1]), c2 = o + QPointF(v[2], v[3]), e = o + QPointF(v[4], v[5]);
            m_path.cubicTo(c1, c2, e);
            m_lastCtrl = c2;
            m_cur = e;
            m_lastCmd = 'C';
            return true;
        }
        case 'S': {
            if (!numbers(v, 4))
                return false;
            const QPointF c1 = m_lastCmd == 'C' ? 2 * m_cur - m_lastCtrl : m_cur;
            const QPointF c2 = o + QPointF(v[0], v[1]), e = o + QPointF(v[2], v[3]);
            m_path.cubicTo(c1, c2, e);
            m_lastCtrl = c2;
            m_cur = e;
            m_lastCmd = 'C';
            return true;
        }
        case 'Q': {
            if (!numbers(v, 4))
                return false;
            const QPointF c = o + QPointF(v[0], v[1]), e = o + QPointF(v[2], v[3]);
            m_path.quadTo(c, e);
            m_lastCtrl = c;
            m_cur = e;
            m_lastCmd = 'Q';
            return true;
        }
        case 'T': {
            if (!numbers(v, 2))
                return false;
            const QPointF c = m_lastCmd == 'Q' ? 2 * m_cur - m_lastCtrl : m_cur;
            const QPointF e = o + QPointF(v[0], v[1]);
            m_path.quadTo(c, e);
            m_lastCtrl = c;
            m_cur = e;
            m_lastCmd = 'Q';
            return true;
        }
        case 'A': {
            bool large = false, sweep = false;
            if (!numbers(v, 3) || !flag(&large) || !flag(&sweep) || !numbers(v + 3, 2))
                return false;
            const QPointF e = o + QPointF(v[3], v[4]);
            arcTo(v[0], v[1], v[2], large, sweep, e);
            m_cur = e;
            break;
        }
        case 'Z':
            m_path.closeSubpath();
            m_cur = m_start;
            break;
        default:
            return false;
        }
        m_lastCmd = 0;
        return true;
    }

    // SVG elliptical arc (implementation notes F.6.5), sampled as lines.
    void arcTo(qreal rx, qreal ry, qreal phiDeg, bool large, bool sweep, const QPointF& end)
    {
        const QPointF start = m_cur;
        rx = std::abs(rx);
        ry = std::abs(ry);
        if (rx < 1e-9 || ry < 1e-9 || start == end) {
            m_path.lineTo(end);
            return;
        }
        const qreal phi = phiDeg * kPi / 180.0;
        const qreal cp = std::cos(phi), sp = std::sin(phi);
        const qreal dx = (start.x() - end.x()) / 2, dy = (start.y() - end.y()) / 2;
        const qreal x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
        const qreal lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const qreal num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const qreal den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        qreal k = den > 0 ? std::sqrt(std::max<qreal>(0, num / den)) : 0;
        if (large == sweep)
            k = -k;
        const qreal cx1 = k * rx * y1 / ry, cy1 = -k * ry * x1 / rx;
        const qreal cx = cp * cx1 - sp * cy1 + (start.x() + end.x()) / 2;
        const qreal cy = sp * cx1 + cp * cy1 + (start.y() + end.y()) / 2;
        auto angle = [](qreal ux, qreal uy, qreal vx, qreal vy) {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const qreal t1 = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
        qreal dt = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
        if (!sweep && dt > 0)
            dt -= 2 * kPi;
        else if (sweep && dt < 0)
            dt += 2 * kPi;
        const int steps = std::max(4, int(std::ceil(std::abs(dt) / (kPi / 16))));
        for (int i = 1; i <= steps; ++i) {
            const qreal t = t1 + dt * i / steps;
            m_path.lineTo(cx + rx * cp * std::cos(t) - ry * sp * std::sin(t),
                          cy + rx * sp * std::cos(t) + ry * cp * std::sin(t));
        }
    }

    QStringView m_d;
    qsizetype m_i = 0;
    QPainterPath m_path;
    QPointF m_cur, m_start, m_lastCtrl;
    char m_lastCmd = 0;
};

class SvgReader {
public:
    explicit SvgReader(VectorDrawing* out)
        : m_out(out)
    {
    }

    bool read(const QByteArray& data, QString* error)
    {
        QXmlStreamReader xml(data);
        bool sawSvg = false;
        QVector<State> stack;
        stack.append(State());
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isEndElement()) {
                if (stack.size() > 1)
                    stack.removeLast();
                continue;
            }
            if (!xml.isStartElement())
                continue;
            const QString name = xml.name().toString();
            const QXmlStreamAttributes a = xml.attributes();
            State st = stack.last();
            applyStyle(a, &st.style);

            if (name == QLatin1String("svg")) {
                QTransform view;
                const QVector<qreal> vb = parseNumbers(a.value(QLatin1String("viewBox")));
                if (!sawSvg) {
                    const qreal w = parseLength(a.value(QLatin1String("width")));
                    const qreal h = parseLength(a.value(QLatin1String("height")));
                    if (vb.size() == 4 && vb[2] > 0 && vb[3] > 0) {
                        const qreal sx = w > 0 ? w / vb[2] : 1.0;
                        const qreal sy = h > 0 ? h / vb[3] : sx;
                        view.translate(-vb[0], -vb[1]);
                        view = view * QTransform::fromScale(sx, sy);
                    }
                } else {
                    view.translate(parseLength(a.value(QLatin1String("x"))), parseLength(a.value(QLatin1String("y"))));
                }
                sawSvg = true;
                st.xf = view * st.xf;
                stack.append(st);
                continue;
            }
            if (!sawSvg) {
                if (error)
                    *error = QStringLiteral("not an SVG file");
                return false;
            }
            if (a.hasAttribute(QLatin1String("transform")))
                st.xf = parseTransform(a.value(QLatin1String("transform")).toString()) * st.xf;

            static const QStringList skipped{QStringLiteral("defs"),           QStringLiteral("symbol"),
                                             QStringLiteral("clipPath"),       QStringLiteral("mask"),
                                             QStringLiteral("pattern"),        QStringLiteral("marker"),
                                             QStringLiteral("script"),         QStringLiteral("metadata"),
                                             QStringLiteral("title"),          QStringLiteral("desc"),
                                             QStringLiteral("linearGradient"), QStringLiteral("radialGradient"),
                                             QStringLiteral("filter"),         QStringLiteral("foreignObject")};
            if (skipped.contains(name)) {
                xml.skipCurrentElement();
                continue;
            }
            if (name == QLatin1String("style")) {
                note(QStringLiteral("CSS style sheets are ignored (inline styles are used)"));
                xml.skipCurrentElement();
                continue;
            }
            if (name == QLatin1String("use") || name == QLatin1String("image")) {
                note(name == QLatin1String("use") ? QStringLiteral("<use> references were skipped")
                                                   : QStringLiteral("embedded images were skipped"));
                xml.skipCurrentElement();
                continue;
            }
            if (name == QLatin1String("text")) {
                readText(xml, a, st);
                continue; // readText consumed the end element
            }
            if (!st.style.hidden)
                shape(name, a, st);
            stack.append(st);
        }
        if (xml.hasError() && !sawSvg) {
            if (error)
                *error = xml.errorString();
            return false;
        }
        if (xml.hasError())
            note(QStringLiteral("the file is not well-formed; content after line %1 was ignored").arg(xml.lineNumber()));
        if (!sawSvg) {
            if (error)
                *error = QStringLiteral("not an SVG file");
            return false;
        }
        return true;
    }

private:
    void note(const QString& w)
    {
        if (!m_out->warnings.contains(w))
            m_out->warnings.append(w);
    }

    void applyStyle(const QXmlStreamAttributes& a, Style* s)
    {
        QHash<QString, QString> decl;
        for (const QXmlStreamAttribute& at : a)
            decl.insert(at.name().toString(), at.value().toString());
        for (const QString& part : a.value(QLatin1String("style")).toString().split(QLatin1Char(';'))) {
            const qsizetype colon = part.indexOf(QLatin1Char(':'));
            if (colon > 0)
                decl.insert(part.left(colon).trimmed(), part.mid(colon + 1).trimmed());
        }
        bool gradient = false;
        if (decl.contains(QStringLiteral("fill"))) {
            QColor c;
            s->fillNone = !parseColor(decl.value(QStringLiteral("fill")), &c, &gradient);
            if (!s->fillNone)
                s->fill = c;
        }
        if (decl.contains(QStringLiteral("stroke"))) {
            QColor c;
            s->stroke = parseColor(decl.value(QStringLiteral("stroke")), &c, &gradient) ? c : QColor();
        }
        if (gradient)
            note(QStringLiteral("gradients and patterns were replaced by grey"));
        if (decl.contains(QStringLiteral("stroke-width")))
            s->strokeWidth = parseLength(decl.value(QStringLiteral("stroke-width")), 1.0);
        if (decl.value(QStringLiteral("fill-opacity")).toDouble() == 0.0 && decl.contains(QStringLiteral("fill-opacity")))
            s->fillNone = true;
        if (decl.value(QStringLiteral("stroke-opacity")).toDouble() == 0.0 && decl.contains(QStringLiteral("stroke-opacity")))
            s->stroke = QColor();
        if (decl.contains(QStringLiteral("font-size")))
            s->fontPx = parseLength(decl.value(QStringLiteral("font-size")), s->fontPx);
        if (decl.contains(QStringLiteral("font-family")))
            s->fontFamily = decl.value(QStringLiteral("font-family")).split(QLatin1Char(',')).first().trimmed().remove(
                QRegularExpression(QStringLiteral("[\"']")));
        if (decl.contains(QStringLiteral("font-weight"))) {
            const QString w = decl.value(QStringLiteral("font-weight"));
            s->bold = w == QLatin1String("bold") || w == QLatin1String("bolder") || w.toInt() >= 600;
        }
        if (decl.contains(QStringLiteral("font-style")))
            s->italic = decl.value(QStringLiteral("font-style")) != QLatin1String("normal");
        if (decl.contains(QStringLiteral("text-anchor")))
            s->anchor = decl.value(QStringLiteral("text-anchor"));
        if (decl.value(QStringLiteral("display")) == QLatin1String("none") ||
            decl.value(QStringLiteral("visibility")) == QLatin1String("hidden") ||
            (decl.contains(QStringLiteral("opacity")) && decl.value(QStringLiteral("opacity")).toDouble() == 0.0))
            s->hidden = true;
    }

    VectorItem styled(const State& st, VectorItem::Kind kind) const
    {
        VectorItem it;
        it.kind = kind;
        if (!st.style.fillNone)
            it.fill = st.style.fill;
        it.stroke = st.style.stroke;
        const qreal scale = std::sqrt(std::abs(st.xf.determinant()));
        it.strokeWidth = st.style.strokeWidth * (scale > 0 ? scale : 1.0);
        return it;
    }

    static bool axisAligned(const QTransform& t) { return qFuzzyIsNull(t.m12()) && qFuzzyIsNull(t.m21()); }

    void addPath(const QPainterPath& path, const State& st)
    {
        for (QPolygonF poly : path.toSubpathPolygons(st.xf)) {
            if (poly.size() < 2)
                continue;
            VectorItem it = styled(st, VectorItem::Path);
            it.closed = poly.isClosed() || it.fill.isValid();
            if (poly.isClosed())
                poly.removeLast();
            if (poly.size() < 3)
                it.closed = false;
            if (!it.closed)
                it.fill = QColor();
            it.points = poly;
            if (it.fill.isValid() || it.stroke.isValid())
                m_out->items.append(it);
        }
    }

    void shape(const QString& name, const QXmlStreamAttributes& a, const State& st)
    {
        auto len = [&](const char* key, qreal fallback = 0.0) {
            return parseLength(a.value(QLatin1String(key)), fallback);
        };
        if (name == QLatin1String("rect")) {
            const QRectF r(len("x"), len("y"), len("width"), len("height"));
            if (r.width() <= 0 || r.height() <= 0)
                return;
            const qreal rx = len("rx", len("ry")), ry = len("ry", rx);
            if (axisAligned(st.xf) && rx <= 0 && ry <= 0) {
                VectorItem it = styled(st, VectorItem::Rect);
                it.rect = st.xf.mapRect(r);
                if (it.fill.isValid() || it.stroke.isValid())
                    m_out->items.append(it);
                return;
            }
            QPainterPath p;
            p.addRoundedRect(r, rx, ry);
            addPath(p, st);
        } else if (name == QLatin1String("circle") || name == QLatin1String("ellipse")) {
            const qreal rx = name == QLatin1String("circle") ? len("r") : len("rx");
            const qreal ry = name == QLatin1String("circle") ? rx : len("ry");
            if (rx <= 0 || ry <= 0)
                return;
            const QRectF r(len("cx") - rx, len("cy") - ry, 2 * rx, 2 * ry);
            if (axisAligned(st.xf)) {
                VectorItem it = styled(st, VectorItem::Ellipse);
                it.rect = st.xf.mapRect(r);
                if (it.fill.isValid() || it.stroke.isValid())
                    m_out->items.append(it);
                return;
            }
            QPainterPath p;
            p.addEllipse(r);
            addPath(p, st);
        } else if (name == QLatin1String("line")) {
            QPainterPath p;
            p.moveTo(len("x1"), len("y1"));
            p.lineTo(len("x2"), len("y2"));
            State lineState = st;
            lineState.style.fillNone = true; // lines are never filled
            addPath(p, lineState);
        } else if (name == QLatin1String("polyline") || name == QLatin1String("polygon")) {
            const QVector<qreal> n = parseNumbers(a.value(QLatin1String("points")));
            if (n.size() < 4)
                return;
            QPainterPath p;
            p.moveTo(n[0], n[1]);
            for (qsizetype i = 2; i + 1 < n.size(); i += 2)
                p.lineTo(n[i], n[i + 1]);
            if (name == QLatin1String("polygon"))
                p.closeSubpath();
            addPath(p, st);
        } else if (name == QLatin1String("path")) {
            addPath(PathParser(a.value(QLatin1String("d"))).parse(), st);
        }
    }

    void readText(QXmlStreamReader& xml, const QXmlStreamAttributes& a, const State& st)
    {
        const QVector<qreal> xs = parseNumbers(a.value(QLatin1String("x")));
        const QVector<qreal> ys = parseNumbers(a.value(QLatin1String("y")));
        QPointF pos(xs.value(0), ys.value(0));
        // Text of the element and its <tspan>s (positions of the first tspan if the text has none).
        QString text;
        int depth = 1;
        while (depth > 0 && !xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                ++depth;
                if (xs.isEmpty() && text.trimmed().isEmpty()) {
                    const QVector<qreal> tx = parseNumbers(xml.attributes().value(QLatin1String("x")));
                    const QVector<qreal> ty = parseNumbers(xml.attributes().value(QLatin1String("y")));
                    if (!tx.isEmpty())
                        pos.setX(tx[0]);
                    if (!ty.isEmpty())
                        pos.setY(ty[0]);
                }
            } else if (xml.isEndElement()) {
                --depth;
                if (depth > 0 && !text.endsWith(QLatin1Char(' ')))
                    text += QLatin1Char(' ');
            } else if (xml.isCharacters()) {
                text += xml.text();
            }
        }
        text = text.simplified();
        if (text.isEmpty() || st.style.hidden)
            return;
        const qreal scale = std::sqrt(std::abs(st.xf.determinant()));
        VectorItem it;
        it.kind = VectorItem::Text;
        it.text = text;
        it.fontPx = st.style.fontPx * (scale > 0 ? scale : 1.0);
        it.fontFamily = st.style.fontFamily;
        it.bold = st.style.bold;
        it.italic = st.style.italic;
        it.fill = st.style.fillNone ? QColor(Qt::black) : st.style.fill;
        const qreal width = estimateTextWidth(text, it.fontPx);
        QPointF base = st.xf.map(pos);
        if (st.style.anchor == QLatin1String("middle"))
            base.rx() -= width / 2;
        else if (st.style.anchor == QLatin1String("end"))
            base.rx() -= width;
        it.baseline = base;
        it.rect = QRectF(base.x(), base.y() - it.fontPx * 0.8, width, it.fontPx * 1.25);
        m_out->items.append(it);
    }

    VectorDrawing* m_out;
};

} // namespace

bool parseSvg(const QByteArray& data, VectorDrawing* out, QString* error)
{
    return SvgReader(out).read(data, error);
}

bool readSvg(const QString& path, VectorDrawing* out, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    QByteArray data = f.readAll();
    if (data.startsWith("\x1f\x8b")) { // .svgz
        if (error)
            *error = QStringLiteral("compressed SVG (.svgz) is not supported; save it as plain .svg");
        return false;
    }
    return parseSvg(data, out, error);
}

} // namespace visio::io
