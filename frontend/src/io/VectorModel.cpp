#include "io/VectorModel.h"

#include <QJsonArray>
#include <QUuid>

#include <algorithm>

namespace visio::io {

namespace {
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString colorName(const QColor& c) { return c.isValid() ? c.name(QColor::HexRgb) : QStringLiteral("transparent"); }
} // namespace

QRectF VectorItem::bounds() const
{
    return kind == Path ? points.boundingRect() : rect;
}

QRectF VectorDrawing::bounds() const
{
    QRectF r;
    for (const VectorItem& it : items)
        r |= it.bounds();
    return r;
}

qreal estimateTextWidth(const QString& text, qreal fontPx)
{
    qsizetype longest = 0;
    for (const QString& line : text.split(QLatin1Char('\n')))
        longest = std::max(longest, line.size());
    return std::max<qreal>(fontPx, longest * fontPx * 0.55);
}

QVector<ObjectRecord> recordsFromDrawing(const VectorDrawing& drawing, int maxObjects, QStringList* warnings)
{
    QVector<ObjectRecord> out;
    int skipped = 0;
    for (const VectorItem& it : drawing.items) {
        if (out.size() >= maxObjects) {
            ++skipped;
            continue;
        }
        ObjectRecord r;
        r.id = newId();
        r.objectType = kTypeNode;
        QJsonObject p;
        const qreal lineWidth = std::clamp(it.strokeWidth, 0.25, 12.0);
        switch (it.kind) {
        case VectorItem::Rect:
        case VectorItem::Ellipse: {
            const QRectF b = it.rect.normalized();
            if (b.width() < 0.5 && b.height() < 0.5)
                continue;
            p = {{QStringLiteral("x"), b.x()},
                 {QStringLiteral("y"), b.y()},
                 {QStringLiteral("width"), std::max<qreal>(b.width(), 2.0)},
                 {QStringLiteral("height"), std::max<qreal>(b.height(), 2.0)},
                 {QStringLiteral("shape"), it.kind == VectorItem::Rect ? QStringLiteral("rectangle")
                                                                      : QStringLiteral("ellipse")},
                 {QStringLiteral("label"), QString()},
                 {QStringLiteral("fill"), colorName(it.fill)},
                 {QStringLiteral("line_color"), colorName(it.stroke)},
                 {QStringLiteral("line_width"), lineWidth}};
            break;
        }
        case VectorItem::Text: {
            if (it.text.trimmed().isEmpty())
                continue;
            QRectF b = it.rect;
            if (b.width() <= 0)
                b.setWidth(estimateTextWidth(it.text, it.fontPx));
            if (b.height() <= 0)
                b.setHeight(it.fontPx * 1.3 * (it.text.count(QLatin1Char('\n')) + 1));
            p = {{QStringLiteral("x"), b.x()},
                 {QStringLiteral("y"), b.y()},
                 {QStringLiteral("width"), std::max<qreal>(b.width() + 8.0, 4.0)}, // node text has 6px padding
                 {QStringLiteral("height"), std::max<qreal>(b.height() + 4.0, 4.0)},
                 {QStringLiteral("shape"), QStringLiteral("text")},
                 {QStringLiteral("label"), it.text},
                 {QStringLiteral("font_size"), std::clamp(it.fontPx * 0.75, 4.0, 144.0)}, // px -> pt
                 {QStringLiteral("text_color"), it.fill.isValid() ? it.fill.name() : QStringLiteral("#000000")}};
            if (!it.fontFamily.isEmpty())
                p.insert(QStringLiteral("font_family"), it.fontFamily);
            if (it.bold)
                p.insert(QStringLiteral("bold"), true);
            if (it.italic)
                p.insert(QStringLiteral("italic"), true);
            break;
        }
        case VectorItem::Path: {
            if (it.points.size() < 2)
                continue;
            QRectF b = it.points.boundingRect();
            if (b.width() < 2.0)
                b.adjust(-(2.0 - b.width()) / 2, 0, (2.0 - b.width()) / 2, 0);
            if (b.height() < 2.0)
                b.adjust(0, -(2.0 - b.height()) / 2, 0, (2.0 - b.height()) / 2);
            QJsonArray pts;
            for (const QPointF& q : it.points)
                pts.append(QJsonArray{(q.x() - b.x()) / b.width(), (q.y() - b.y()) / b.height()});
            p = {{QStringLiteral("x"), b.x()},
                 {QStringLiteral("y"), b.y()},
                 {QStringLiteral("width"), b.width()},
                 {QStringLiteral("height"), b.height()},
                 {QStringLiteral("shape"), QStringLiteral("path")},
                 {QStringLiteral("label"), QString()},
                 {QStringLiteral("points"), pts},
                 {QStringLiteral("closed"), it.closed},
                 {QStringLiteral("fill"), it.closed ? colorName(it.fill) : QStringLiteral("transparent")},
                 {QStringLiteral("line_color"), colorName(it.stroke)},
                 {QStringLiteral("line_width"), lineWidth}};
            break;
        }
        }
        r.properties = p;
        out.append(r);
    }
    if (skipped > 0 && warnings)
        warnings->append(QStringLiteral("%1 more drawing elements were not imported (limit %2 shapes)")
                             .arg(skipped)
                             .arg(maxObjects));
    return out;
}

} // namespace visio::io
