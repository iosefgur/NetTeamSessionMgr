#include "io/SceneCapture.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"

#include <QFontMetricsF>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QStyleOptionGraphicsItem>
#include <QTextItem>

#include <cmath>

namespace visio::io {

namespace {

constexpr qreal kDpi = 96.0;

// Turns QPainter calls into VectorItems (scene coordinates).
class RecorderEngine : public QPaintEngine {
public:
    RecorderEngine()
        : QPaintEngine(QPaintEngine::AllFeatures) // never emulate via raster images
    {
    }

    VectorDrawing* out = nullptr;
    QString layer;
    int skippedImages = 0;

    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    Type type() const override { return QPaintEngine::User; }

    void updateState(const QPaintEngineState& st) override
    {
        const DirtyFlags f = st.state();
        if (f & DirtyPen)
            m_pen = st.pen();
        if (f & DirtyBrush)
            m_brush = st.brush();
        if (f & DirtyTransform)
            m_xf = st.transform();
        if (f & DirtyFont)
            m_font = st.font();
    }

    void drawPath(const QPainterPath& path) override
    {
        for (QPolygonF poly : path.toSubpathPolygons(m_xf)) {
            if (poly.size() < 2)
                continue;
            // Explicitly closed, or filled (QPainter fills an open subpath as if closed).
            const bool closed = poly.isClosed() || (m_brush.style() != Qt::NoBrush && m_brush.color().alpha() > 0);
            if (poly.isClosed())
                poly.removeLast();
            addPath(poly, closed && poly.size() > 2);
        }
    }

    void drawPolygon(const QPointF* pts, int n, PolygonDrawMode mode) override
    {
        QPolygonF poly;
        for (int i = 0; i < n; ++i)
            poly.append(m_xf.map(pts[i]));
        addPath(poly, mode != PolylineMode && n > 2);
    }

    void drawPolygon(const QPoint* pts, int n, PolygonDrawMode mode) override
    {
        QPolygonF poly;
        for (int i = 0; i < n; ++i)
            poly.append(m_xf.map(QPointF(pts[i])));
        addPath(poly, mode != PolylineMode && n > 2);
    }

    void drawLines(const QLineF* lines, int n) override
    {
        for (int i = 0; i < n; ++i)
            addPath(QPolygonF{m_xf.map(lines[i].p1()), m_xf.map(lines[i].p2())}, false);
    }

    void drawLines(const QLine* lines, int n) override
    {
        for (int i = 0; i < n; ++i)
            addPath(QPolygonF{m_xf.map(QPointF(lines[i].p1())), m_xf.map(QPointF(lines[i].p2()))}, false);
    }

    void drawRects(const QRectF* rects, int n) override
    {
        for (int i = 0; i < n; ++i) {
            if (axisAligned()) {
                VectorItem it = styled(VectorItem::Rect);
                it.rect = m_xf.mapRect(rects[i]);
                push(it);
            } else {
                QPolygonF poly = m_xf.map(QPolygonF(rects[i]));
                if (poly.isClosed())
                    poly.removeLast();
                addPath(poly, true);
            }
        }
    }

    void drawRects(const QRect* rects, int n) override
    {
        for (int i = 0; i < n; ++i) {
            const QRectF r(rects[i]);
            drawRects(&r, 1);
        }
    }

    void drawEllipse(const QRectF& r) override
    {
        if (axisAligned()) {
            VectorItem it = styled(VectorItem::Ellipse);
            it.rect = m_xf.mapRect(r);
            push(it);
            return;
        }
        QPainterPath p;
        p.addEllipse(r);
        drawPath(p);
    }

    void drawEllipse(const QRect& r) override { drawEllipse(QRectF(r)); }

    void drawPoints(const QPointF*, int) override {}
    void drawPoints(const QPoint*, int) override {}

    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override { ++skippedImages; }
    void drawImage(const QRectF&, const QImage&, const QRectF&, Qt::ImageConversionFlags) override
    {
        ++skippedImages;
    }

    void drawTextItem(const QPointF& p, const QTextItem& ti) override
    {
        const QString text = ti.text();
        if (text.trimmed().isEmpty())
            return;
        const QFont font = ti.font();
        const qreal scale = std::sqrt(std::abs(m_xf.determinant()));
        const QFontMetricsF fm(font);
        VectorItem it;
        it.kind = VectorItem::Text;
        it.text = text;
        it.fontPx = (font.pixelSize() > 0 ? font.pixelSize() : font.pointSizeF() * kDpi / 72.0) * scale;
        it.fontFamily = font.family();
        it.bold = font.bold();
        it.italic = font.italic();
        const QPointF base = m_xf.map(p);
        it.baseline = base;
        it.rect = QRectF(base.x(), base.y() - fm.ascent() * scale, fm.horizontalAdvance(text) * scale,
                         fm.height() * scale);
        it.fill = m_pen.color(); // text colour
        it.layer = QStringLiteral("TEXT");
        out->items.append(it);
    }

private:
    bool axisAligned() const { return qFuzzyIsNull(m_xf.m12()) && qFuzzyIsNull(m_xf.m21()); }

    VectorItem styled(VectorItem::Kind kind) const
    {
        VectorItem it;
        it.kind = kind;
        if (m_pen.style() != Qt::NoPen && m_pen.color().alpha() > 0) {
            it.stroke = m_pen.color();
            const qreal scale = std::sqrt(std::abs(m_xf.determinant()));
            it.strokeWidth = m_pen.widthF() > 0 ? m_pen.widthF() * (m_pen.isCosmetic() ? 1.0 : scale) : 1.0;
        }
        if (m_brush.style() != Qt::NoBrush && m_brush.color().alpha() > 0)
            it.fill = m_brush.color();
        it.layer = layer;
        return it;
    }

    void addPath(const QPolygonF& poly, bool closed)
    {
        if (poly.size() < 2)
            return;
        VectorItem it = styled(VectorItem::Path);
        it.points = poly;
        it.closed = closed;
        if (!closed)
            it.fill = QColor();
        push(it);
    }

    void push(const VectorItem& it)
    {
        if (!it.stroke.isValid() && !it.fill.isValid())
            return; // invisible
        out->items.append(it);
    }

    QPen m_pen;
    QBrush m_brush;
    QTransform m_xf;
    QFont m_font;
};

class RecorderDevice : public QPaintDevice {
public:
    explicit RecorderDevice(QSize size)
        : m_size(size)
    {
    }
    ~RecorderDevice() override = default;

    QPaintEngine* paintEngine() const override { return &m_engine; }
    RecorderEngine& engine() const { return m_engine; }

protected:
    int metric(PaintDeviceMetric m) const override
    {
        switch (m) {
        case PdmWidth: return m_size.width();
        case PdmHeight: return m_size.height();
        case PdmWidthMM: return int(m_size.width() * 25.4 / kDpi);
        case PdmHeightMM: return int(m_size.height() * 25.4 / kDpi);
        case PdmNumColors: return 0x7fffffff;
        case PdmDepth: return 32;
        case PdmDpiX:
        case PdmDpiY:
        case PdmPhysicalDpiX:
        case PdmPhysicalDpiY: return int(kDpi);
        case PdmDevicePixelRatio: return 1;
        case PdmDevicePixelRatioScaled: return int(QPaintDevice::devicePixelRatioFScale());
        default: return QPaintDevice::metric(m);
        }
    }

private:
    QSize m_size;
    mutable RecorderEngine m_engine;
};

} // namespace

VectorDrawing captureScene(VisioScene* scene, const QStringList& ids)
{
    VectorDrawing drawing;
    if (!scene)
        return drawing;

    // Objects to export.
    QSet<const QGraphicsItem*> chosen;
    if (ids.isEmpty()) {
        for (VisioNodeItem* n : scene->allNodes())
            chosen.insert(n);
        for (VisioEdgeItem* e : scene->allEdges())
            chosen.insert(e);
    } else {
        QSet<QString> nodeIds;
        for (const QString& id : ids) {
            if (scene->node(id)) {
                nodeIds.insert(id);
                for (const QString& d : scene->descendantIds(id))
                    nodeIds.insert(d);
            }
        }
        for (const QString& id : std::as_const(nodeIds))
            chosen.insert(scene->node(id));
        for (VisioEdgeItem* e : scene->allEdges())
            if (ids.contains(e->id()) || (nodeIds.contains(e->endpoints().sourceNodeId) &&
                                          nodeIds.contains(e->endpoints().targetNodeId)))
                chosen.insert(e);
    }

    QRectF bounds;
    for (const QGraphicsItem* it : std::as_const(chosen))
        bounds |= it->sceneBoundingRect();
    RecorderDevice device(QSize(std::max(1, int(std::ceil(bounds.right()))) + 1,
                                std::max(1, int(std::ceil(bounds.bottom()))) + 1));
    RecorderEngine& engine = device.engine();
    engine.out = &drawing;

    scene->setExporting(true);
    {
        QPainter painter(&device);
        // Bottom to top, so the file stacks shapes like the screen does.
        for (QGraphicsItem* it : scene->items(Qt::AscendingOrder)) {
            if (!it->isVisible())
                continue;
            const QGraphicsItem* owner = it;
            while (owner && owner->type() != VisioNodeItem::Type && owner->type() != VisioEdgeItem::Type)
                owner = owner->parentItem();
            if (!owner || !chosen.contains(owner))
                continue;
            engine.layer = owner->type() == VisioEdgeItem::Type ? QStringLiteral("CONNECTORS") : QStringLiteral("SHAPES");
            painter.save();
            painter.setTransform(it->sceneTransform());
            QStyleOptionGraphicsItem option;
            option.exposedRect = it->boundingRect();
            option.rect = it->boundingRect().toAlignedRect();
            it->paint(&painter, &option, nullptr);
            painter.restore();
        }
    }
    scene->setExporting(false);
    if (engine.skippedImages > 0)
        drawing.warnings.append(QStringLiteral("%1 bitmap image(s) were not exported").arg(engine.skippedImages));
    return drawing;
}

} // namespace visio::io
