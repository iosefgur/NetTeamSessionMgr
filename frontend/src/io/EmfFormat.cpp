#include "io/EmfFormat.h"

#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QPainterPath>
#include <QStack>
#include <QTransform>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <QtMath>

namespace visio::io {

namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

namespace {

// Record types ([MS-EMF] 2.1.1).
enum : quint32 {
    EMR_HEADER = 1, EMR_POLYBEZIER = 2, EMR_POLYGON = 3, EMR_POLYLINE = 4, EMR_POLYBEZIERTO = 5,
    EMR_POLYLINETO = 6, EMR_POLYPOLYLINE = 7, EMR_POLYPOLYGON = 8, EMR_SETWINDOWEXTEX = 9,
    EMR_SETWINDOWORGEX = 10, EMR_SETVIEWPORTEXTEX = 11, EMR_SETVIEWPORTORGEX = 12, EMR_EOF = 14,
    EMR_SETMAPMODE = 17, EMR_SETBKMODE = 18, EMR_SETPOLYFILLMODE = 19, EMR_SETTEXTALIGN = 22,
    EMR_SETTEXTCOLOR = 24, EMR_MOVETOEX = 27, EMR_SAVEDC = 33, EMR_RESTOREDC = 34,
    EMR_SETWORLDTRANSFORM = 35, EMR_MODIFYWORLDTRANSFORM = 36, EMR_SELECTOBJECT = 37, EMR_CREATEPEN = 38,
    EMR_CREATEBRUSHINDIRECT = 39, EMR_DELETEOBJECT = 40, EMR_ELLIPSE = 42, EMR_RECTANGLE = 43,
    EMR_ROUNDRECT = 44, EMR_ARC = 45, EMR_CHORD = 46, EMR_PIE = 47, EMR_LINETO = 54, EMR_ARCTO = 55,
    EMR_SETARCDIRECTION = 57, EMR_BEGINPATH = 59, EMR_ENDPATH = 60, EMR_CLOSEFIGURE = 61, EMR_FILLPATH = 62,
    EMR_STROKEANDFILLPATH = 63, EMR_STROKEPATH = 64, EMR_ABORTPATH = 68, EMR_GDICOMMENT = 70,
    EMR_BITBLT = 76, EMR_STRETCHBLT = 77, EMR_MASKBLT = 78, EMR_PLGBLT = 79, EMR_SETDIBITSTODEVICE = 80,
    EMR_STRETCHDIBITS = 81, EMR_EXTCREATEFONTINDIRECTW = 82, EMR_EXTTEXTOUTA = 83, EMR_EXTTEXTOUTW = 84,
    EMR_POLYBEZIER16 = 85, EMR_POLYGON16 = 86, EMR_POLYLINE16 = 87, EMR_POLYBEZIERTO16 = 88,
    EMR_POLYLINETO16 = 89, EMR_POLYPOLYLINE16 = 90, EMR_POLYPOLYGON16 = 91, EMR_CREATEMONOBRUSH = 93,
    EMR_CREATEDIBPATTERNBRUSHPT = 94, EMR_EXTCREATEPEN = 95, EMR_ALPHABLEND = 114, EMR_TRANSPARENTBLT = 116,
};

constexpr quint32 kEmfSignature = 0x464D4520; // " EMF"
constexpr int kSub = 16;                      // logical units per scene pixel (writer)

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------

class Writer {
public:
    void u32(quint32 v) { put(&v, 4); }
    void i32(qint32 v) { put(&v, 4); }
    void u16(quint16 v) { put(&v, 2); }
    void u8(quint8 v) { m_buf.append(char(v)); }
    void f32(float v) { put(&v, 4); }
    void put(const void* p, int n)
    {
        // little-endian host assumed for the scalar types above (x86/ARM Windows, Linux, macOS)
        m_buf.append(static_cast<const char*>(p), n);
    }

    // Starts a record; finish() patches its size.
    void begin(quint32 type)
    {
        m_start = m_buf.size();
        u32(type);
        u32(0);
    }
    void finish()
    {
        while ((m_buf.size() - m_start) % 4)
            u8(0);
        const quint32 size = quint32(m_buf.size() - m_start);
        std::memcpy(m_buf.data() + m_start + 4, &size, 4);
        ++m_records;
    }

    QByteArray m_buf;
    qsizetype m_start = 0;
    quint32 m_records = 0;
};

quint32 colorRef(const QColor& c) { return quint32(c.red()) | (quint32(c.green()) << 8) | (quint32(c.blue()) << 16); }

} // namespace

QByteArray emfBytes(const VectorDrawing& drawing)
{
    const QRectF b = drawing.bounds().adjusted(-10, -10, 10, 10);
    const QPointF o = b.topLeft();
    const qint32 wPx = std::max(1, int(std::ceil(b.width())));
    const qint32 hPx = std::max(1, int(std::ceil(b.height())));
    auto lx = [&](qreal x) { return qint32(std::lround((x - o.x()) * kSub)); };
    auto ly = [&](qreal y) { return qint32(std::lround((y - o.y()) * kSub)); };

    Writer w;
    // Header (108 bytes, nBytes/nRecords/nHandles patched at the end).
    w.begin(EMR_HEADER);
    w.i32(0); w.i32(0); w.i32(wPx - 1); w.i32(hPx - 1);                   // rclBounds (device px)
    w.i32(0); w.i32(0); w.i32(wPx * 2540 / 96); w.i32(hPx * 2540 / 96);   // rclFrame (0.01 mm)
    w.u32(kEmfSignature);
    w.u32(0x00010000);   // version
    w.u32(0);            // nBytes (patched)
    w.u32(0);            // nRecords (patched)
    w.u16(4);            // nHandles: 0 reserved + pen, brush, font
    w.u16(0);
    w.u32(0); w.u32(0);  // description
    w.u32(0);            // palette entries
    w.i32(1920); w.i32(1080);   // reference device: 1920x1080 px ...
    w.i32(508); w.i32(286);     // ... of 508 x 286 mm = 96 dpi
    w.u32(0); w.u32(0); w.u32(0); // pixel format, OpenGL
    w.i32(508000); w.i32(285750); // micrometers
    w.finish();

    auto rec1 = [&](quint32 type, quint32 v) { w.begin(type); w.u32(v); w.finish(); };
    auto rec2 = [&](quint32 type, qint32 a, qint32 c) { w.begin(type); w.i32(a); w.i32(c); w.finish(); };
    rec1(EMR_SETMAPMODE, 8); // MM_ANISOTROPIC: kSub logical units per device pixel
    rec2(EMR_SETWINDOWORGEX, 0, 0);
    rec2(EMR_SETWINDOWEXTEX, wPx * kSub, hPx * kSub);
    rec2(EMR_SETVIEWPORTORGEX, 0, 0);
    rec2(EMR_SETVIEWPORTEXTEX, wPx, hPx);
    rec1(EMR_SETBKMODE, 1);       // TRANSPARENT
    rec1(EMR_SETPOLYFILLMODE, 2); // WINDING
    rec1(EMR_SETTEXTALIGN, 24);   // TA_BASELINE | TA_LEFT

    bool created[4] = {false, false, false, false}; // handle table slots in use
    auto release = [&](quint32 ih) { // delete a handle only once it exists (else the record fails to play)
        if (created[ih])
            rec1(EMR_DELETEOBJECT, ih);
        created[ih] = true;
    };
    auto selectStyle = [&](const VectorItem& it) {
        // pen (handle 1)
        rec1(EMR_SELECTOBJECT, 0x80000008); // NULL_PEN while replacing
        release(1);
        w.begin(EMR_CREATEPEN);
        w.u32(1);
        w.u32(it.stroke.isValid() ? 0 : 5); // PS_SOLID / PS_NULL
        w.i32(qint32(std::lround(std::max<qreal>(it.strokeWidth, 0.5) * kSub)));
        w.i32(0);
        w.u32(colorRef(it.stroke));
        w.finish();
        rec1(EMR_SELECTOBJECT, 1);
        // brush (handle 2)
        rec1(EMR_SELECTOBJECT, 0x80000005); // NULL_BRUSH while replacing
        release(2);
        w.begin(EMR_CREATEBRUSHINDIRECT);
        w.u32(2);
        w.u32(it.fill.isValid() ? 0 : 1); // BS_SOLID / BS_NULL
        w.u32(colorRef(it.fill));
        w.u32(0);
        w.finish();
        rec1(EMR_SELECTOBJECT, 2);
    };
    auto box = [&](const QRectF& r) {
        w.i32(lx(r.left())); w.i32(ly(r.top())); w.i32(lx(r.right())); w.i32(ly(r.bottom()));
    };

    for (const VectorItem& it : drawing.items) {
        switch (it.kind) {
        case VectorItem::Rect:
        case VectorItem::Ellipse:
            selectStyle(it);
            w.begin(it.kind == VectorItem::Rect ? EMR_RECTANGLE : EMR_ELLIPSE);
            box(it.rect);
            w.finish();
            break;
        case VectorItem::Path: {
            selectStyle(it);
            w.begin(it.closed ? EMR_POLYGON : EMR_POLYLINE);
            box(it.points.boundingRect());
            w.u32(quint32(it.points.size()));
            for (const QPointF& p : it.points) {
                w.i32(lx(p.x()));
                w.i32(ly(p.y()));
            }
            w.finish();
            break;
        }
        case VectorItem::Text: {
            const QString family = it.fontFamily.isEmpty() ? QStringLiteral("Segoe UI") : it.fontFamily;
            rec1(EMR_SELECTOBJECT, 0x8000000D); // SYSTEM_FONT while replacing
            release(3);
            w.begin(EMR_EXTCREATEFONTINDIRECTW);
            w.u32(3);
            w.i32(-qint32(std::lround(it.fontPx * kSub))); // lfHeight: character height
            w.i32(0); w.i32(0); w.i32(0);
            w.i32(it.bold ? 700 : 400);
            w.u8(it.italic ? 1 : 0); w.u8(0); w.u8(0); w.u8(1); // italic, underline, strikeout, DEFAULT_CHARSET
            w.u8(0); w.u8(0); w.u8(0); w.u8(0);
            ushort face[32] = {};
            const QString f = family.left(31);
            for (qsizetype i = 0; i < f.size(); ++i)
                face[i] = f.at(i).unicode();
            w.put(face, sizeof(face));
            w.finish();
            rec1(EMR_SELECTOBJECT, 3);
            rec1(EMR_SETTEXTCOLOR, colorRef(it.fill.isValid() ? it.fill : QColor(Qt::black)));

            const QPointF base = it.baseline.isNull() ? QPointF(it.rect.left(), it.rect.top() + it.fontPx * 0.8)
                                                      : it.baseline;
            const QString text = QString(it.text).replace(QLatin1Char('\n'), QLatin1Char(' '));
            QFont font(family);
            font.setPixelSize(std::max(1, int(std::lround(it.fontPx))));
            font.setBold(it.bold);
            font.setItalic(it.italic);
            const QFontMetricsF fm(font);
            const quint32 n = quint32(text.size());
            const quint32 strOff = 76;
            const quint32 strBytes = (n * 2 + 3) & ~3u;
            w.begin(EMR_EXTTEXTOUTW);
            box(it.rect);              // rclBounds
            w.u32(1);                  // GM_COMPATIBLE
            w.f32(0); w.f32(0);        // ex/eyScale
            w.i32(lx(base.x())); w.i32(ly(base.y())); // ptlReference
            w.u32(n);
            w.u32(strOff);
            w.u32(0);                  // options
            w.i32(0); w.i32(0); w.i32(0); w.i32(0); // rcl
            w.u32(strOff + strBytes);  // offDx
            for (const QChar c : text)
                w.u16(c.unicode());
            while ((w.m_buf.size() - w.m_start) % 4)
                w.u8(0);
            for (const QChar c : text)
                w.i32(qint32(std::lround(fm.horizontalAdvance(c) * kSub)));
            w.finish();
            break;
        }
        }
    }
    rec1(EMR_SELECTOBJECT, 0x80000008);
    rec1(EMR_SELECTOBJECT, 0x80000005);
    rec1(EMR_SELECTOBJECT, 0x8000000D);
    for (quint32 ih = 1; ih <= 3; ++ih)
        if (created[ih])
            rec1(EMR_DELETEOBJECT, ih);
    w.begin(EMR_EOF);
    w.u32(0);
    w.u32(16);
    w.u32(20);
    w.finish();

    const quint32 total = quint32(w.m_buf.size());
    std::memcpy(w.m_buf.data() + 48, &total, 4);
    std::memcpy(w.m_buf.data() + 52, &w.m_records, 4);
    return w.m_buf;
}

bool writeEmf(const QString& path, const VectorDrawing& drawing, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(emfBytes(drawing));
    return true;
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

namespace {

struct GdiObject {
    enum Kind { Pen, Brush, Font } kind = Pen;
    QColor color;
    bool null = false;
    qreal width = 0;      // pen, logical units
    qreal height = 12;    // font, logical units (absolute)
    QString family;
    bool bold = false, italic = false;
};

struct DcState {
    int mapMode = 1; // MM_TEXT
    QPointF winOrg, vpOrg;
    QSizeF winExt{1, 1}, vpExt{1, 1};
    QTransform world;
    GdiObject pen{GdiObject::Pen, QColor(Qt::black), false, 0};
    GdiObject brush{GdiObject::Brush, QColor(Qt::white), false, 0};
    GdiObject font{GdiObject::Font, QColor(), false, 0, 12};
    QColor textColor = Qt::black;
    quint32 textAlign = 0;
    QPointF pos; // logical
    bool clockwise = false;
};

class EmfReader {
public:
    EmfReader(const QByteArray& d, VectorDrawing* out)
        : m_d(d)
        , m_out(out)
    {
    }

    bool read(QString* error)
    {
        if (m_d.size() < 88 || u32(0) != EMR_HEADER || u32(40) != kEmfSignature) {
            if (error)
                *error = QStringLiteral("not an EMF file");
            return false;
        }
        // Reference device resolution -> scene pixels (96 dpi).
        const qint32 devW = i32(72), mmW = i32(80);
        if (devW > 0 && mmW > 0)
            m_devToScene = 96.0 / (devW / (mmW / 25.4));
        qsizetype off = 0;
        int drawn = 0;
        while (off + 8 <= m_d.size()) {
            const quint32 type = u32(off);
            const quint32 size = u32(off + 4);
            if (size < 8 || size % 4 || off + size > m_d.size())
                break;
            m_r = off;
            m_rSize = size;
            if (type == EMR_EOF)
                break;
            drawn += record(type) ? 1 : 0;
            off += size;
        }
        if (m_emfPlus && m_out->items.isEmpty())
            m_out->warnings.append(QStringLiteral("this is an EMF+ only file; its drawing could not be read"));
        if (m_images > 0)
            m_out->warnings.append(QStringLiteral("%1 bitmap image(s) were skipped").arg(m_images));
        (void)drawn;
        return true;
    }

private:
    // ---- raw access (bounds-checked; out of range reads 0) ----
    quint32 u32(qsizetype at) const
    {
        return at + 4 <= m_d.size() ? qFromLittleEndian<quint32>(m_d.constData() + at) : 0;
    }
    qint32 i32(qsizetype at) const { return qint32(u32(at)); }
    qint16 i16(qsizetype at) const
    {
        return at + 2 <= m_d.size() ? qFromLittleEndian<qint16>(m_d.constData() + at) : 0;
    }
    float f32(qsizetype at) const
    {
        const quint32 v = u32(at);
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    quint32 ru32(int at) const { return at + 4 <= int(m_rSize) ? u32(m_r + at) : 0; }
    qint32 ri32(int at) const { return qint32(ru32(at)); }
    QColor colorAt(int at) const
    {
        const quint32 c = ru32(at);
        return QColor(int(c & 0xFF), int((c >> 8) & 0xFF), int((c >> 16) & 0xFF));
    }

    // ---- coordinate mapping: logical -> scene ----
    QTransform total() const
    {
        const DcState& s = m_dc;
        QTransform page;
        switch (s.mapMode) {
        case 7:   // MM_ISOTROPIC
        case 8: { // MM_ANISOTROPIC
            qreal sx = s.winExt.width() ? s.vpExt.width() / s.winExt.width() : 1.0;
            qreal sy = s.winExt.height() ? s.vpExt.height() / s.winExt.height() : 1.0;
            if (s.mapMode == 7) {
                const qreal m = std::min(std::abs(sx), std::abs(sy));
                sx = std::copysign(m, sx);
                sy = std::copysign(m, sy);
            }
            page = QTransform::fromTranslate(-s.winOrg.x(), -s.winOrg.y()) * QTransform::fromScale(sx, sy) *
                   QTransform::fromTranslate(s.vpOrg.x(), s.vpOrg.y());
            break;
        }
        case 2: case 3: case 4: case 5: case 6: { // metric modes, y up
            static const qreal pxPerUnit[] = {0, 0, 96.0 / 254, 96.0 / 2540, 0.96, 0.096, 96.0 / 1440};
            const qreal f = pxPerUnit[s.mapMode] / m_devToScene; // in device pixels
            page = QTransform::fromTranslate(-s.winOrg.x(), -s.winOrg.y()) * QTransform::fromScale(f, -f) *
                   QTransform::fromTranslate(s.vpOrg.x(), s.vpOrg.y());
            break;
        }
        default:
            page = QTransform::fromTranslate(-s.winOrg.x(), -s.winOrg.y()) *
                   QTransform::fromTranslate(s.vpOrg.x(), s.vpOrg.y());
            break;
        }
        return s.world * page * QTransform::fromScale(m_devToScene, m_devToScene);
    }
    qreal scale() const { return std::sqrt(std::abs(total().determinant())); }

    // ---- emitting ----
    VectorItem styled(VectorItem::Kind kind, bool stroke = true, bool fill = true) const
    {
        VectorItem it;
        it.kind = kind;
        if (stroke && !m_dc.pen.null) {
            it.stroke = m_dc.pen.color;
            it.strokeWidth = m_dc.pen.width > 0 ? m_dc.pen.width * scale() : 1.0;
        }
        if (fill && !m_dc.brush.null)
            it.fill = m_dc.brush.color;
        return it;
    }

    void emitPath(const QPainterPath& logical, bool stroke, bool fill, bool forceOpen = false)
    {
        for (QPolygonF poly : logical.toSubpathPolygons(total())) {
            if (poly.size() < 2)
                continue;
            VectorItem it = styled(VectorItem::Path, stroke, fill && !forceOpen);
            it.closed = !forceOpen && (poly.isClosed() || it.fill.isValid());
            if (poly.isClosed())
                poly.removeLast();
            if (poly.size() < 3)
                it.closed = false;
            if (!it.closed)
                it.fill = QColor();
            it.points = poly;
            if (!it.stroke.isValid() && !it.fill.isValid())
                continue;
            // Join consecutive LineTo segments drawn with the same pen into one polyline.
            if (m_lineToChain && !it.closed && !m_out->items.isEmpty()) {
                VectorItem& last = m_out->items.last();
                if (last.kind == VectorItem::Path && !last.closed && last.stroke == it.stroke &&
                    qFuzzyCompare(last.strokeWidth, it.strokeWidth) && !last.points.isEmpty() &&
                    QLineF(last.points.last(), it.points.first()).length() < 0.01) {
                    last.points += it.points.mid(1);
                    continue;
                }
            }
            m_out->items.append(it);
        }
    }

    void emitBox(VectorItem::Kind kind, const QRectF& logical)
    {
        const QTransform t = total();
        if (qFuzzyIsNull(t.m12()) && qFuzzyIsNull(t.m21())) {
            VectorItem it = styled(kind);
            it.rect = t.mapRect(logical.normalized());
            if (it.stroke.isValid() || it.fill.isValid())
                m_out->items.append(it);
            return;
        }
        QPainterPath p;
        if (kind == VectorItem::Ellipse)
            p.addEllipse(logical);
        else
            p.addRect(logical);
        emitPath(p, true, true);
    }

    QRectF rectAt(int at) const
    {
        return QRectF(QPointF(ri32(at), ri32(at + 4)), QPointF(ri32(at + 8), ri32(at + 12)));
    }

    QPolygonF points(int at, quint32 count, bool small) const
    {
        QPolygonF poly;
        const quint32 maxCount = (m_rSize - at) / (small ? 4 : 8);
        count = std::min(count, maxCount);
        for (quint32 i = 0; i < count; ++i) {
            if (small)
                poly.append(QPointF(i16(m_r + at + i * 4), i16(m_r + at + i * 4 + 2)));
            else
                poly.append(QPointF(ri32(at + int(i) * 8), ri32(at + int(i) * 8 + 4)));
        }
        return poly;
    }

    // Path in logical units being collected inside BEGINPATH/ENDPATH, or a temp one.
    QPainterPath& target() { return m_inPath ? m_path : m_tmp; }

    void flushTemp(bool closedShape)
    {
        if (!m_inPath && !m_tmp.isEmpty()) {
            emitPath(m_tmp, true, closedShape, !closedShape);
            m_tmp = QPainterPath();
        }
    }

    void addBezier(QPainterPath& p, const QPolygonF& pts, int from)
    {
        for (int i = from; i + 2 < pts.size(); i += 3)
            p.cubicTo(pts[i], pts[i + 1], pts[i + 2]);
    }

    void arc(quint32 type)
    {
        const QRectF box = rectAt(8).normalized();
        const QPointF c = box.center();
        const QPointF s(ri32(24), ri32(28)), e(ri32(32), ri32(36));
        // GDI angles: counter-clockwise from +x with y down when !clockwise.
        const qreal a0 = std::atan2(-(s.y() - c.y()), s.x() - c.x());
        qreal a1 = std::atan2(-(e.y() - c.y()), e.x() - c.x());
        qreal sweep = a1 - a0;
        if (m_dc.clockwise) {
            if (sweep >= 0)
                sweep -= 2 * kPi;
        } else if (sweep <= 0) {
            sweep += 2 * kPi;
        }
        const int steps = std::max(4, int(std::ceil(std::abs(sweep) / (kPi / 18))));
        QPainterPath& p = target();
        auto pt = [&](qreal a) {
            return QPointF(c.x() + box.width() / 2 * std::cos(a), c.y() - box.height() / 2 * std::sin(a));
        };
        if (type == EMR_ARCTO) {
            p.moveTo(m_dc.pos);
            p.lineTo(pt(a0));
        } else if (type == EMR_PIE) {
            p.moveTo(c);
            p.lineTo(pt(a0));
        } else {
            p.moveTo(pt(a0));
        }
        for (int i = 1; i <= steps; ++i)
            p.lineTo(pt(a0 + sweep * i / steps));
        if (type == EMR_ARCTO)
            m_dc.pos = pt(a0 + sweep);
        if (type == EMR_CHORD || type == EMR_PIE)
            p.closeSubpath();
        flushTemp(type == EMR_CHORD || type == EMR_PIE);
    }

    void text(bool wide)
    {
        const quint32 n = ru32(44);
        const quint32 offString = ru32(48);
        if (n == 0 || offString + n * (wide ? 2 : 1) > m_rSize)
            return;
        QString s;
        if (wide) {
            for (quint32 i = 0; i < n; ++i)
                s.append(QChar(ushort(i16(m_r + offString + i * 2))));
        } else {
            s = QString::fromLatin1(m_d.constData() + m_r + offString, int(n));
        }
        s = s.trimmed();
        if (s.isEmpty())
            return;
        QPointF ref(ri32(36), ri32(40));
        if (m_dc.textAlign & 1) // TA_UPDATECP
            ref = m_dc.pos;
        const QTransform t = total();
        const qreal px = m_dc.font.height * std::abs(t.m22() != 0 ? t.m22() : scale());
        VectorItem it;
        it.kind = VectorItem::Text;
        it.text = s;
        it.fontPx = std::max<qreal>(px, 1.0);
        it.fontFamily = m_dc.font.family;
        it.bold = m_dc.font.bold;
        it.italic = m_dc.font.italic;
        it.fill = m_dc.textColor;
        const qreal width = estimateTextWidth(s, it.fontPx);
        QPointF p = t.map(ref);
        const quint32 v = m_dc.textAlign & 24, h = m_dc.textAlign & 6;
        if (v == 0) // TA_TOP
            p.ry() += it.fontPx * 0.8;
        else if (v == 8) // TA_BOTTOM
            p.ry() -= it.fontPx * 0.2;
        if (h == 6) // TA_CENTER
            p.rx() -= width / 2;
        else if (h == 2) // TA_RIGHT
            p.rx() -= width;
        it.baseline = p;
        it.rect = QRectF(p.x(), p.y() - it.fontPx * 0.8, width, it.fontPx * 1.25);
        m_out->items.append(it);
    }

    void selectObject(quint32 ih)
    {
        if (ih & 0x80000000) { // stock object
            switch (ih & 0x7FFFFFFF) {
            case 0: m_dc.brush = {GdiObject::Brush, QColor(Qt::white)}; break;
            case 1: m_dc.brush = {GdiObject::Brush, QColor(0xC0, 0xC0, 0xC0)}; break;
            case 2: m_dc.brush = {GdiObject::Brush, QColor(0x80, 0x80, 0x80)}; break;
            case 3: m_dc.brush = {GdiObject::Brush, QColor(0x40, 0x40, 0x40)}; break;
            case 4: m_dc.brush = {GdiObject::Brush, QColor(Qt::black)}; break;
            case 5: m_dc.brush = {GdiObject::Brush, QColor(), true}; break;
            case 6: m_dc.pen = {GdiObject::Pen, QColor(Qt::white)}; break;
            case 7: m_dc.pen = {GdiObject::Pen, QColor(Qt::black)}; break;
            case 8: m_dc.pen = {GdiObject::Pen, QColor(), true}; break;
            default: break; // stock fonts, palettes, DC pen/brush: keep current
            }
            return;
        }
        const auto it = m_objects.constFind(ih);
        if (it == m_objects.constEnd())
            return;
        if (it->kind == GdiObject::Pen)
            m_dc.pen = *it;
        else if (it->kind == GdiObject::Brush)
            m_dc.brush = *it;
        else
            m_dc.font = *it;
    }

    bool record(quint32 type)
    {
        switch (type) {
        case EMR_SETMAPMODE: m_dc.mapMode = int(ru32(8)); break;
        case EMR_SETWINDOWEXTEX: m_dc.winExt = QSizeF(ri32(8), ri32(12)); break;
        case EMR_SETWINDOWORGEX: m_dc.winOrg = QPointF(ri32(8), ri32(12)); break;
        case EMR_SETVIEWPORTEXTEX: m_dc.vpExt = QSizeF(ri32(8), ri32(12)); break;
        case EMR_SETVIEWPORTORGEX: m_dc.vpOrg = QPointF(ri32(8), ri32(12)); break;
        case EMR_SETWORLDTRANSFORM:
            m_dc.world = QTransform(f32(m_r + 8), f32(m_r + 12), f32(m_r + 16), f32(m_r + 20), f32(m_r + 24),
                                    f32(m_r + 28));
            break;
        case EMR_MODIFYWORLDTRANSFORM: {
            const QTransform x(f32(m_r + 8), f32(m_r + 12), f32(m_r + 16), f32(m_r + 20), f32(m_r + 24),
                               f32(m_r + 28));
            switch (ru32(32)) {
            case 1: m_dc.world = QTransform(); break;
            case 2: m_dc.world = x * m_dc.world; break;
            case 3: m_dc.world = m_dc.world * x; break;
            case 4: m_dc.world = x; break;
            default: break;
            }
            break;
        }
        case EMR_SAVEDC: m_saved.push(m_dc); break;
        case EMR_RESTOREDC: {
            qint32 rel = ri32(8);
            while (rel++ < 0 && !m_saved.isEmpty())
                m_dc = m_saved.pop();
            break;
        }
        case EMR_SETTEXTCOLOR: m_dc.textColor = colorAt(8); break;
        case EMR_SETTEXTALIGN: m_dc.textAlign = ru32(8); break;
        case EMR_SETARCDIRECTION: m_dc.clockwise = ru32(8) == 2; break;
        case EMR_CREATEPEN: {
            GdiObject o{GdiObject::Pen, colorAt(24), (ru32(12) & 0xF) == 5, qreal(ri32(16))};
            m_objects.insert(ru32(8), o);
            break;
        }
        case EMR_EXTCREATEPEN: {
            GdiObject o{GdiObject::Pen, colorAt(40), (ru32(28) & 0xF) == 5, qreal(ru32(32))};
            m_objects.insert(ru32(8), o);
            break;
        }
        case EMR_CREATEBRUSHINDIRECT: {
            GdiObject o{GdiObject::Brush, colorAt(16), ru32(12) == 1};
            m_objects.insert(ru32(8), o);
            break;
        }
        case EMR_CREATEMONOBRUSH:
        case EMR_CREATEDIBPATTERNBRUSHPT:
            m_objects.insert(ru32(8), GdiObject{GdiObject::Brush, QColor(0x80, 0x80, 0x80)});
            break;
        case EMR_EXTCREATEFONTINDIRECTW: {
            GdiObject o{GdiObject::Font};
            o.height = std::abs(ri32(12));
            if (ri32(12) > 0)
                o.height *= 0.8; // cell height -> character height
            o.bold = ri32(28) >= 600;
            o.italic = (ru32(32) & 0xFF) != 0;
            QString face;
            for (int i = 0; i < 32; ++i) {
                const ushort c = ushort(i16(m_r + 40 + i * 2));
                if (!c)
                    break;
                face.append(QChar(c));
            }
            o.family = face;
            m_objects.insert(ru32(8), o);
            break;
        }
        case EMR_SELECTOBJECT: selectObject(ru32(8)); break;
        case EMR_DELETEOBJECT: m_objects.remove(ru32(8)); break;

        case EMR_MOVETOEX:
            m_dc.pos = QPointF(ri32(8), ri32(12));
            if (m_inPath)
                m_path.moveTo(m_dc.pos);
            break;
        case EMR_LINETO: {
            const QPointF p(ri32(8), ri32(12));
            QPainterPath& t = target();
            if (!m_inPath)
                t.moveTo(m_dc.pos);
            else if (t.elementCount() == 0)
                t.moveTo(m_dc.pos);
            t.lineTo(p);
            m_dc.pos = p;
            m_lineToChain = true;
            flushTemp(false);
            m_lineToChain = false;
            return true;
        }
        case EMR_POLYGON:
        case EMR_POLYLINE:
        case EMR_POLYBEZIER:
        case EMR_POLYGON16:
        case EMR_POLYLINE16:
        case EMR_POLYBEZIER16:
        case EMR_POLYLINETO:
        case EMR_POLYBEZIERTO:
        case EMR_POLYLINETO16:
        case EMR_POLYBEZIERTO16: {
            const bool small = type >= EMR_POLYBEZIER16;
            const QPolygonF pts = points(28, ru32(24), small);
            if (pts.isEmpty())
                return false;
            const bool to = type == EMR_POLYLINETO || type == EMR_POLYBEZIERTO || type == EMR_POLYLINETO16 ||
                            type == EMR_POLYBEZIERTO16;
            const bool bezier = type == EMR_POLYBEZIER || type == EMR_POLYBEZIER16 || type == EMR_POLYBEZIERTO ||
                                type == EMR_POLYBEZIERTO16;
            const bool polygon = type == EMR_POLYGON || type == EMR_POLYGON16;
            QPainterPath& p = target();
            int from = 0;
            if (to) {
                if (!m_inPath || p.elementCount() == 0)
                    p.moveTo(m_dc.pos);
            } else {
                p.moveTo(pts[0]);
                from = 1;
            }
            if (bezier)
                addBezier(p, pts, from);
            else
                for (int i = from; i < pts.size(); ++i)
                    p.lineTo(pts[i]);
            if (polygon)
                p.closeSubpath();
            if (to)
                m_dc.pos = pts.last();
            flushTemp(polygon);
            return true;
        }
        case EMR_POLYPOLYLINE:
        case EMR_POLYPOLYGON:
        case EMR_POLYPOLYLINE16:
        case EMR_POLYPOLYGON16: {
            const bool small = type >= EMR_POLYPOLYLINE16;
            const bool polygon = type == EMR_POLYPOLYGON || type == EMR_POLYPOLYGON16;
            const quint32 nPolys = std::min<quint32>(ru32(24), (m_rSize - 32) / 4);
            const quint32 total = ru32(28);
            const QPolygonF all = points(32 + int(nPolys) * 4, total, small);
            QPainterPath& p = target();
            int idx = 0;
            for (quint32 k = 0; k < nPolys; ++k) {
                const int count = int(ru32(32 + int(k) * 4));
                if (count <= 0 || idx + count > all.size())
                    break;
                p.moveTo(all[idx]);
                for (int i = 1; i < count; ++i)
                    p.lineTo(all[idx + i]);
                if (polygon)
                    p.closeSubpath();
                idx += count;
            }
            flushTemp(polygon);
            return true;
        }
        case EMR_RECTANGLE:
        case EMR_ELLIPSE:
            if (m_inPath) {
                if (type == EMR_RECTANGLE)
                    m_path.addRect(rectAt(8).normalized());
                else
                    m_path.addEllipse(rectAt(8).normalized());
            } else {
                emitBox(type == EMR_RECTANGLE ? VectorItem::Rect : VectorItem::Ellipse, rectAt(8));
            }
            return true;
        case EMR_ROUNDRECT: {
            QPainterPath& p = target();
            p.addRoundedRect(rectAt(8).normalized(), ri32(24) / 2.0, ri32(28) / 2.0);
            flushTemp(true);
            return true;
        }
        case EMR_ARC:
        case EMR_CHORD:
        case EMR_PIE:
        case EMR_ARCTO:
            arc(type);
            return true;

        case EMR_BEGINPATH:
            m_inPath = true;
            m_path = QPainterPath();
            break;
        case EMR_ENDPATH: m_inPath = false; break;
        case EMR_ABORTPATH:
            m_inPath = false;
            m_path = QPainterPath();
            break;
        case EMR_CLOSEFIGURE:
            if (m_inPath)
                m_path.closeSubpath();
            break;
        case EMR_FILLPATH:
        case EMR_STROKEPATH:
        case EMR_STROKEANDFILLPATH:
            emitPath(m_path, type != EMR_FILLPATH, type != EMR_STROKEPATH, type == EMR_STROKEPATH);
            m_path = QPainterPath();
            m_inPath = false;
            return true;

        case EMR_EXTTEXTOUTW: text(true); return true;
        case EMR_EXTTEXTOUTA: text(false); return true;

        case EMR_GDICOMMENT:
            if (ru32(12) == 0x2B464D45) // "EMF+"
                m_emfPlus = true;
            break;
        case EMR_BITBLT:
        case EMR_STRETCHBLT:
        case EMR_MASKBLT:
        case EMR_PLGBLT:
        case EMR_SETDIBITSTODEVICE:
        case EMR_STRETCHDIBITS:
        case EMR_ALPHABLEND:
        case EMR_TRANSPARENTBLT:
            ++m_images;
            break;
        default: break;
        }
        return false;
    }

    const QByteArray& m_d;
    VectorDrawing* m_out;
    qsizetype m_r = 0;
    quint32 m_rSize = 0;
    qreal m_devToScene = 1.0;
    DcState m_dc;
    QStack<DcState> m_saved;
    QHash<quint32, GdiObject> m_objects;
    bool m_inPath = false;
    QPainterPath m_path, m_tmp;
    bool m_emfPlus = false;
    bool m_lineToChain = false;
    int m_images = 0;
};

} // namespace

bool parseEmf(const QByteArray& data, VectorDrawing* out, QString* error)
{
    return EmfReader(data, out).read(error);
}

bool readEmf(const QString& path, VectorDrawing* out, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return parseEmf(f.readAll(), out, error);
}

} // namespace visio::io
