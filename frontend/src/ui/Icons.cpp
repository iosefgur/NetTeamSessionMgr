#include "ui/Icons.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>

namespace visio {

namespace {

const QColor kInk(0x33, 0x41, 0x55);
const QColor kBlue(0x25, 0x63, 0xEB);
const QColor kShape(0xBF, 0xDB, 0xFE);

void arrowHead(QPainter& p, const QPointF& tip, const QPointF& dir, qreal s = 4.0)
{
    const QPointF perp(-dir.y(), dir.x());
    QPolygonF head;
    head << tip << tip - dir * s + perp * s * 0.7 << tip - dir * s - perp * s * 0.7;
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(kInk);
    p.drawPolygon(head);
    p.restore();
}

void box(QPainter& p, const QRectF& r, const QColor& fill = kShape)
{
    p.save();
    p.setBrush(fill);
    p.setPen(QPen(kBlue, 1.0));
    p.drawRect(r);
    p.restore();
}

void paintIcon(QPainter& p, const QString& n)
{
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(kInk, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    if (n == QLatin1String("undo") || n == QLatin1String("redo")) {
        const bool undo = n == QLatin1String("undo");
        QPainterPath arc;
        if (undo) {
            arc.moveTo(7, 10);
            arc.cubicTo(13, 4, 22, 8, 19, 18);
        } else {
            arc.moveTo(17, 10);
            arc.cubicTo(11, 4, 2, 8, 5, 18);
        }
        p.setPen(QPen(kBlue, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(arc);
        arrowHead(p, QPointF(undo ? 4 : 20, 12), QPointF(undo ? -0.6 : 0.6, 0.8), 5);
    } else if (n == QLatin1String("cut")) {
        p.drawEllipse(QPointF(7, 18), 3, 3);
        p.drawEllipse(QPointF(17, 18), 3, 3);
        p.drawLine(QPointF(9, 16), QPointF(17, 4));
        p.drawLine(QPointF(15, 16), QPointF(7, 4));
    } else if (n == QLatin1String("copy") || n == QLatin1String("duplicate")) {
        box(p, QRectF(4, 3, 11, 13), Qt::white);
        box(p, QRectF(9, 8, 11, 13), kShape);
    } else if (n == QLatin1String("paste")) {
        p.setBrush(QColor(0xFD, 0xE6, 0x8A));
        p.drawRoundedRect(QRectF(4, 5, 14, 16), 2, 2);
        p.setBrush(kInk);
        p.drawRect(QRectF(8, 3, 6, 4));
        box(p, QRectF(11, 11, 10, 11), Qt::white);
    } else if (n == QLatin1String("delete")) {
        p.setPen(QPen(QColor(0xDC, 0x26, 0x26), 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(6, 6), QPointF(18, 18));
        p.drawLine(QPointF(18, 6), QPointF(6, 18));
    } else if (n == QLatin1String("pointer")) {
        QPolygonF arrow;
        arrow << QPointF(7, 3) << QPointF(7, 19) << QPointF(11, 15) << QPointF(14, 21) << QPointF(16, 20)
              << QPointF(13, 14) << QPointF(18, 14);
        p.setBrush(Qt::white);
        p.drawPolygon(arrow);
    } else if (n == QLatin1String("connector") || n == QLatin1String("connect") ||
               n == QLatin1String("route_orthogonal")) {
        box(p, QRectF(2, 3, 7, 6));
        box(p, QRectF(15, 15, 7, 6));
        p.setPen(QPen(kInk, 1.6));
        p.drawPolyline(QPolygonF{QPointF(9, 6), QPointF(13, 6), QPointF(13, 18), QPointF(15, 18)});
    } else if (n == QLatin1String("route_straight")) {
        box(p, QRectF(2, 3, 7, 6));
        box(p, QRectF(15, 15, 7, 6));
        p.drawLine(QPointF(9, 8), QPointF(15, 16));
    } else if (n == QLatin1String("route_curved")) {
        box(p, QRectF(2, 3, 7, 6));
        box(p, QRectF(15, 15, 7, 6));
        QPainterPath c;
        c.moveTo(9, 6);
        c.cubicTo(18, 6, 6, 18, 15, 18);
        p.drawPath(c);
    } else if (n == QLatin1String("text")) {
        QFont f = p.font();
        f.setPixelSize(17);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter, QStringLiteral("A"));
    } else if (n == QLatin1String("bold")) {
        QFont f = p.font();
        f.setPixelSize(16);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter, QStringLiteral("B"));
    } else if (n == QLatin1String("italic") || n == QLatin1String("underline")) {
        QFont f = p.font();
        f.setPixelSize(16);
        f.setFamily(QStringLiteral("Times New Roman"));
        f.setItalic(n == QLatin1String("italic"));
        f.setUnderline(n == QLatin1String("underline"));
        p.setFont(f);
        p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter,
                   n == QLatin1String("italic") ? QStringLiteral("I") : QStringLiteral("U"));
    } else if (n.startsWith(QLatin1String("align_"))) {
        const QString w = n.mid(6);
        const bool vertical = w == QLatin1String("left") || w == QLatin1String("center") || w == QLatin1String("right");
        p.setPen(QPen(kBlue, 1.4));
        if (vertical) {
            const qreal x = w == QLatin1String("left") ? 4 : (w == QLatin1String("right") ? 20 : 12);
            p.drawLine(QPointF(x, 2), QPointF(x, 22));
            const qreal w1 = 14, w2 = 9;
            auto left = [&](qreal ww) { return w == QLatin1String("left") ? 4 : (w == QLatin1String("right") ? 20 - ww : 12 - ww / 2); };
            box(p, QRectF(left(w1), 5, w1, 5));
            box(p, QRectF(left(w2), 14, w2, 5));
        } else {
            const qreal y = w == QLatin1String("top") ? 4 : (w == QLatin1String("bottom") ? 20 : 12);
            p.drawLine(QPointF(2, y), QPointF(22, y));
            const qreal h1 = 14, h2 = 9;
            auto top = [&](qreal hh) { return w == QLatin1String("top") ? 4 : (w == QLatin1String("bottom") ? 20 - hh : 12 - hh / 2); };
            box(p, QRectF(5, top(h1), 5, h1));
            box(p, QRectF(14, top(h2), 5, h2));
        }
    } else if (n == QLatin1String("distribute_h")) {
        box(p, QRectF(2, 7, 4, 10));
        box(p, QRectF(10, 7, 4, 10));
        box(p, QRectF(18, 7, 4, 10));
        p.setPen(QPen(kBlue, 1.0, Qt::DotLine));
        p.drawLine(QPointF(2, 21), QPointF(22, 21));
    } else if (n == QLatin1String("distribute_v")) {
        box(p, QRectF(7, 2, 10, 4));
        box(p, QRectF(7, 10, 10, 4));
        box(p, QRectF(7, 18, 10, 4));
        p.setPen(QPen(kBlue, 1.0, Qt::DotLine));
        p.drawLine(QPointF(21, 2), QPointF(21, 22));
    } else if (n == QLatin1String("front") || n == QLatin1String("back")) {
        const bool front = n == QLatin1String("front");
        box(p, QRectF(3, 3, 12, 12), front ? Qt::white : kShape);
        box(p, QRectF(9, 9, 12, 12), front ? kShape : Qt::white);
        if (!front)
            box(p, QRectF(3, 3, 12, 12), kShape);
    } else if (n == QLatin1String("same_width")) {
        box(p, QRectF(4, 3, 16, 7));
        box(p, QRectF(4, 14, 16, 7));
    } else if (n == QLatin1String("same_height")) {
        box(p, QRectF(3, 4, 7, 16));
        box(p, QRectF(14, 4, 7, 16));
    } else if (n == QLatin1String("fill")) {
        QPolygonF bucket;
        bucket << QPointF(6, 8) << QPointF(13, 3) << QPointF(20, 10) << QPointF(13, 16);
        p.setBrush(Qt::white);
        p.drawPolygon(bucket);
        p.drawLine(QPointF(6, 8), QPointF(4, 13));
    } else if (n == QLatin1String("line_color")) {
        p.setPen(QPen(kInk, 1.6));
        p.drawLine(QPointF(5, 16), QPointF(17, 4));
        p.drawLine(QPointF(17, 4), QPointF(20, 7));
    } else if (n == QLatin1String("text_color")) {
        QFont f = p.font();
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(0, 0, 24, 18), Qt::AlignCenter, QStringLiteral("A"));
    } else if (n == QLatin1String("line_weight")) {
        for (int i = 0; i < 3; ++i) {
            p.setPen(QPen(kInk, 1.0 + i * 1.5));
            p.drawLine(QPointF(4, 6 + i * 6), QPointF(20, 6 + i * 6));
        }
    } else if (n == QLatin1String("line_pattern")) {
        const Qt::PenStyle st[3] = {Qt::SolidLine, Qt::DashLine, Qt::DotLine};
        for (int i = 0; i < 3; ++i) {
            p.setPen(QPen(kInk, 1.6, st[i]));
            p.drawLine(QPointF(4, 6 + i * 6), QPointF(20, 6 + i * 6));
        }
    } else if (n == QLatin1String("arrow_end") || n == QLatin1String("arrow_begin")) {
        const bool end = n == QLatin1String("arrow_end");
        p.drawLine(QPointF(3, 12), QPointF(21, 12));
        arrowHead(p, QPointF(end ? 21 : 3, 12), QPointF(end ? 1 : -1, 0), 6);
    } else if (n == QLatin1String("problems")) {
        QPolygonF tri;
        tri << QPointF(12, 3) << QPointF(21.5, 20) << QPointF(2.5, 20);
        p.setPen(QPen(QColor(0xB4, 0x53, 0x09), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(0xFD, 0xE6, 0x8A));
        p.drawPolygon(tri);
        p.setPen(QPen(QColor(0x78, 0x35, 0x0F), 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(12, 9), QPointF(12, 14));
        p.drawPoint(QPointF(12, 17.3));
    } else if (n == QLatin1String("rules")) {
        p.setPen(QPen(kInk, 1.4));
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(4, 2.5, 16, 19), 2, 2);
        for (int i = 0; i < 3; ++i) {
            p.setPen(QPen(QColor(0x16, 0xA3, 0x4A), 1.8, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(6.5, 7.5 + i * 5), QPointF(8, 9 + i * 5));
            p.drawLine(QPointF(8, 9 + i * 5), QPointF(10.5, 6 + i * 5));
            p.setPen(QPen(kInk, 1.2));
            p.drawLine(QPointF(12, 7.5 + i * 5), QPointF(18, 7.5 + i * 5));
        }
    } else if (n == QLatin1String("group") || n == QLatin1String("ungroup")) {
        const bool group = n == QLatin1String("group");
        box(p, group ? QRectF(5, 6, 7, 6) : QRectF(3, 4, 7, 6));
        box(p, group ? QRectF(11, 12, 8, 6) : QRectF(14, 14, 7, 6));
        p.setPen(QPen(kBlue, 1.0, Qt::DashLine));
        if (group) {
            p.drawRect(QRectF(2.5, 3.5, 19, 17));
        } else {
            p.drawRect(QRectF(1.5, 2.5, 10, 9));
            p.drawRect(QRectF(12.5, 12.5, 10, 9));
        }
    } else if (n == QLatin1String("view_back") || n == QLatin1String("view_forward")) {
        // a small window frame with an arrow pointing back / forward
        const bool back = n == QLatin1String("view_back");
        p.setPen(QPen(kInk, 1.2));
        p.setBrush(QColor(0xBF, 0xDB, 0xFE));
        p.drawRect(QRectF(back ? 10.5 : 2.5, 4.5, 11, 9));
        p.setPen(QPen(kBlue, 2.2, Qt::SolidLine, Qt::RoundCap));
        const qreal y = 17.5;
        p.drawLine(QPointF(back ? 18 : 6, y), QPointF(back ? 5 : 19, y));
        arrowHead(p, QPointF(back ? 3 : 21, y), QPointF(back ? -1 : 1, 0), 4.5);
    } else if (n == QLatin1String("page_add")) {
        p.setPen(QPen(kInk, 1.2));
        p.setBrush(Qt::white);
        p.drawRect(QRectF(4.5, 3.5, 12, 16));
        p.setPen(QPen(QColor(0x16, 0xA3, 0x4A), 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(17, 14), QPointF(17, 22));
        p.drawLine(QPointF(13, 18), QPointF(21, 18));
    } else if (n == QLatin1String("layers") || n == QLatin1String("layer_assign")) {
        // stacked sheets
        p.setPen(QPen(kBlue, 1.2));
        for (int i = 2; i >= 0; --i) {
            QPolygonF sheet;
            const qreal y = 6 + i * 5;
            sheet << QPointF(12, y - 4) << QPointF(21, y) << QPointF(12, y + 4) << QPointF(3, y);
            p.setBrush(i == 0 ? QColor(0xBF, 0xDB, 0xFE) : QColor(Qt::white));
            p.drawPolygon(sheet);
        }
        if (n == QLatin1String("layer_assign")) {
            p.setPen(QPen(QColor(0x16, 0xA3, 0x4A), 2.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(14, 19), QPointF(17, 22));
            p.drawLine(QPointF(17, 22), QPointF(22, 15));
        }
    } else if (n.startsWith(QLatin1String("layout_"))) {
        // small boxes connected in the layout's shape
        QVector<QPointF> c;
        if (n == QLatin1String("layout_hierarchy"))
            c = {{12, 5}, {6, 18}, {18, 18}};
        else if (n == QLatin1String("layout_hierarchy_lr"))
            c = {{5, 12}, {18, 6}, {18, 18}};
        else if (n == QLatin1String("layout_radial"))
            c = {{12, 12}, {4, 5}, {20, 5}, {4, 19}, {20, 19}};
        else if (n == QLatin1String("layout_circular"))
            c = {{12, 4}, {20, 12}, {12, 20}, {4, 12}};
        else
            c = {{6, 6}, {18, 6}, {6, 18}, {18, 18}};
        p.setPen(QPen(kInk, 1.2));
        if (n == QLatin1String("layout_circular")) {
            p.drawEllipse(QPointF(12, 12), 8, 8);
        } else if (n != QLatin1String("layout_grid")) {
            for (int i = 1; i < c.size(); ++i)
                p.drawLine(c.first(), c[i]);
        }
        for (const QPointF& pt : c)
            box(p, QRectF(pt.x() - 3, pt.y() - 2.5, 6, 5));
    } else if (n == QLatin1String("line_jumps")) {
        p.setPen(QPen(kInk, 1.8, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(12, 2), QPointF(12, 22));
        QPainterPath hop;
        hop.moveTo(2, 14);
        hop.lineTo(8, 14);
        hop.cubicTo(8, 8.5, 16, 8.5, 16, 14);
        hop.lineTo(22, 14);
        p.setPen(QPen(kBlue, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(hop);
    } else if (n == QLatin1String("data_graphics")) {
        box(p, QRectF(3, 4, 12, 9), QColor(0xBB, 0xF7, 0xD0));
        p.setPen(QPen(kInk, 1.2));
        p.drawLine(QPointF(4, 17), QPointF(14, 17));
        p.drawLine(QPointF(4, 20.5), QPointF(11, 20.5));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x16, 0xA3, 0x4A));
        p.drawEllipse(QPointF(19, 6), 3.2, 3.2);
        p.setBrush(QColor(0xF5, 0x9E, 0x0B));
        p.drawRect(QRectF(17, 12, 5, 9));
    } else if (n == QLatin1String("report")) {
        p.setPen(QPen(kInk, 1.2));
        p.setBrush(Qt::white);
        p.drawRect(QRectF(4.5, 2.5, 15, 19));
        p.setBrush(QColor(0xE2, 0xE8, 0xF0));
        p.drawRect(QRectF(4.5, 2.5, 15, 4));
        for (int i = 0; i < 4; ++i)
            p.drawLine(QPointF(7, 10 + i * 3), QPointF(17, 10 + i * 3));
    } else if (n == QLatin1String("select_all")) {
        p.setPen(QPen(kBlue, 1.0, Qt::DashLine));
        p.drawRect(QRectF(2.5, 2.5, 19, 19));
        box(p, QRectF(5, 5, 6, 5));
        box(p, QRectF(13, 13, 6, 5));
        box(p, QRectF(13, 5, 6, 5));
    } else if (n == QLatin1String("bulk_edit")) {
        p.setPen(QPen(kInk, 1.2));
        for (int i = 2; i >= 0; --i) {
            p.setBrush(i == 0 ? QColor(0xBF, 0xDB, 0xFE) : QColor(Qt::white));
            p.drawRect(QRectF(3 + i * 3, 3 + i * 3, 12, 9));
        }
        p.setPen(QPen(kBlue, 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(14, 21), QPointF(21, 14));
    } else if (n == QLatin1String("zoom_area") || n == QLatin1String("zoom_selection")) {
        // dashed area / selected shape under a magnifier
        p.setPen(QPen(kBlue, 1.2, n == QLatin1String("zoom_area") ? Qt::DashLine : Qt::SolidLine));
        if (n == QLatin1String("zoom_selection"))
            p.setBrush(QColor(0xBF, 0xDB, 0xFE));
        p.drawRect(QRectF(2.5, 2.5, 11, 8));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kInk, 1.4));
        p.drawEllipse(QPointF(13, 13), 4.5, 4.5);
        p.setPen(QPen(kInk, 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(16.5, 16.5), QPointF(21, 21));
    } else if (n == QLatin1String("zoom_in") || n == QLatin1String("zoom_out") ||
               n == QLatin1String("zoom_fit") || n == QLatin1String("zoom_100")) {
        p.drawEllipse(QPointF(10, 10), 6.5, 6.5);
        p.setPen(QPen(kInk, 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(15, 15), QPointF(21, 21));
        p.setPen(QPen(kBlue, 1.6));
        if (n != QLatin1String("zoom_100") && n != QLatin1String("zoom_fit"))
            p.drawLine(QPointF(7, 10), QPointF(13, 10));
        if (n == QLatin1String("zoom_in"))
            p.drawLine(QPointF(10, 7), QPointF(10, 13));
        if (n == QLatin1String("zoom_fit"))
            p.drawRect(QRectF(7, 7, 6, 6));
        if (n == QLatin1String("zoom_100")) {
            QFont f = p.font();
            f.setPixelSize(7);
            p.setFont(f);
            p.drawText(QRectF(3, 3, 14, 14), Qt::AlignCenter, QStringLiteral("1:1"));
        }
    } else if (n == QLatin1String("grid")) {
        p.setPen(QPen(QColor(0x94, 0xA3, 0xB8), 1.0));
        for (int i = 4; i <= 20; i += 4) {
            p.drawLine(QPointF(i, 3), QPointF(i, 21));
            p.drawLine(QPointF(3, i), QPointF(21, i));
        }
    } else if (n == QLatin1String("snap")) {
        p.setPen(QPen(QColor(0x94, 0xA3, 0xB8), 1.0));
        for (int i = 4; i <= 20; i += 8) {
            p.drawLine(QPointF(i, 3), QPointF(i, 21));
            p.drawLine(QPointF(3, i), QPointF(21, i));
        }
        box(p, QRectF(4, 4, 8, 8));
    } else if (n == QLatin1String("guides")) {
        box(p, QRectF(3, 4, 7, 7));
        box(p, QRectF(14, 13, 7, 7));
        p.setPen(QPen(QColor(0xEC, 0x48, 0x99), 1.2, Qt::DashLine));
        p.drawLine(QPointF(3, 2), QPointF(3, 22));
        p.drawLine(QPointF(21, 2), QPointF(21, 22));
    } else if (n == QLatin1String("category_add") || n == QLatin1String("item_add")) {
        if (n == QLatin1String("category_add")) {
            p.setBrush(QColor(0xFD, 0xE6, 0x8A));
            p.drawRect(QRectF(3, 6, 15, 12));
        } else {
            box(p, QRectF(3, 6, 13, 11));
        }
        p.setPen(QPen(QColor(0x16, 0xA3, 0x4A), 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(18, 3), QPointF(18, 11));
        p.drawLine(QPointF(14, 7), QPointF(22, 7));
    } else if (n == QLatin1String("link") || n == QLatin1String("link_go")) {
        // Two chain links (link_go: with an arrow - follow the link).
        p.setPen(QPen(kBlue, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.save();
        p.translate(12, 12);
        p.rotate(-45);
        p.drawRoundedRect(QRectF(-10, -3.5, 11, 7), 3.5, 3.5);
        p.setPen(QPen(kInk, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawRoundedRect(QRectF(-1, -3.5, 11, 7), 3.5, 3.5);
        p.restore();
        if (n == QLatin1String("link_go")) {
            p.setPen(QPen(QColor(0x0D, 0x94, 0x88), 2.0, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(14, 20), QPointF(21, 20));
            arrowHead(p, QPointF(23, 20), QPointF(1, 0), 3.5);
        }
    } else if (n == QLatin1String("help")) {
        p.setPen(Qt::NoPen);
        p.setBrush(kBlue);
        p.drawEllipse(QPointF(12, 12), 10, 10);
        QFont f = p.font();
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter, QStringLiteral("?"));
    } else if (n == QLatin1String("find")) {
        p.setPen(QPen(kInk, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(QColor(0xE0, 0xF2, 0xFE));
        p.drawEllipse(QPointF(10, 10), 6, 6);
        p.drawLine(QPointF(14.5, 14.5), QPointF(20, 20));
    } else if (n == QLatin1String("pan")) {
        // Four-way move arrows.
        p.setPen(QPen(kInk, 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(12, 4), QPointF(12, 20));
        p.drawLine(QPointF(4, 12), QPointF(20, 12));
        arrowHead(p, QPointF(12, 2.5), QPointF(0, -1), 3.5);
        arrowHead(p, QPointF(12, 21.5), QPointF(0, 1), 3.5);
        arrowHead(p, QPointF(2.5, 12), QPointF(-1, 0), 3.5);
        arrowHead(p, QPointF(21.5, 12), QPointF(1, 0), 3.5);
    } else if (n == QLatin1String("edit")) {
        QPolygonF pencil;
        pencil << QPointF(5, 19) << QPointF(6, 15) << QPointF(16, 5) << QPointF(19, 8) << QPointF(9, 18);
        p.setBrush(QColor(0xFD, 0xE6, 0x8A));
        p.drawPolygon(pencil);
    }
}

} // namespace

QColor severityColor(const QString& severity)
{
    return severity == QLatin1String("error")     ? QColor(0xDC, 0x26, 0x26)
           : severity == QLatin1String("warning") ? QColor(0xF5, 0x9E, 0x0B)
                                                  : QColor(0x25, 0x63, 0xEB);
}

QIcon severityIcon(const QString& severity)
{
    static QHash<QString, QIcon> cache;
    if (cache.contains(severity))
        return cache.value(severity);
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(severityColor(severity));
    p.drawEllipse(QRectF(4, 4, 24, 24));
    p.setPen(QPen(Qt::white, 3.5, Qt::SolidLine, Qt::RoundCap));
    if (severity == QLatin1String("info")) {
        p.drawLine(QPointF(16, 14), QPointF(16, 23));
        p.drawPoint(QPointF(16, 9.5));
    } else {
        p.drawLine(QPointF(16, 9), QPointF(16, 18));
        p.drawPoint(QPointF(16, 23));
    }
    p.end();
    return cache[severity] = QIcon(pm);
}

QIcon visioIcon(const QString& name)
{
    // Icons are immutable per name: paint once (lists of thousands of rows ask often).
    static QHash<QString, QIcon> cache;
    if (const auto it = cache.constFind(name); it != cache.constEnd())
        return *it;
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(2.0, 2.0); // draw in a 24x24 design grid, render at 2x for HiDPI
    paintIcon(p, name);
    p.end();
    return *cache.insert(name, QIcon(pm));
}

QIcon colorIcon(const QString& name, const QColor& color)
{
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(2.0, 2.0);
    paintIcon(p, name);
    p.setPen(Qt::NoPen);
    p.setBrush(color.isValid() ? color : QColor(Qt::transparent));
    p.drawRect(QRectF(2, 19.5, 20, 4));
    p.end();
    return QIcon(pm);
}

} // namespace visio
