#include "io/ImportCommon.h"

#include <QSet>
#include <QUuid>

#include <cmath>

namespace visio::io {

QString newObjectId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString guessShape(const QString& text)
{
    const QString t = text.toLower();
    struct Rule {
        const char* shape;
        QStringList words;
    };
    static const QVector<Rule> rules{
        {"firewall", {QStringLiteral("firewall"), QStringLiteral("asa"), QStringLiteral("fortigate"),
                      QStringLiteral("palo alto"), QStringLiteral("utm")}},
        {"router", {QStringLiteral("router"), QStringLiteral("gateway"), QStringLiteral("isr"), QStringLiteral("asr")}},
        {"access_point", {QStringLiteral("access point"), QStringLiteral("access_point"), QStringLiteral("wireless"),
                          QStringLiteral("wifi"), QStringLiteral("wi-fi"), QStringLiteral("wlan")}},
        {"switch", {QStringLiteral("switch"), QStringLiteral("hub"), QStringLiteral("catalyst"),
                    QStringLiteral("nexus")}},
        {"database", {QStringLiteral("database"), QStringLiteral("db"), QStringLiteral("sql"),
                      QStringLiteral("storage"), QStringLiteral("san"), QStringLiteral("nas")}},
        {"server", {QStringLiteral("server"), QStringLiteral("host"), QStringLiteral("blade"),
                    QStringLiteral("mainframe"), QStringLiteral("rack")}},
        {"workstation", {QStringLiteral("workstation"), QStringLiteral("pc"), QStringLiteral("laptop"),
                         QStringLiteral("desktop"), QStringLiteral("computer"), QStringLiteral("terminal"),
                         QStringLiteral("printer"), QStringLiteral("phone")}},
        {"cloud", {QStringLiteral("cloud"), QStringLiteral("internet"), QStringLiteral("wan"),
                   QStringLiteral("isp")}},
    };
    for (const Rule& r : rules) {
        for (const QString& w : r.words) {
            // whole words only ("db" must not match "feedback")
            const qsizetype at = t.indexOf(w);
            if (at < 0)
                continue;
            const bool startOk = at == 0 || !t.at(at - 1).isLetterOrNumber();
            const qsizetype end = at + w.size();
            const bool endOk = end >= t.size() || !t.at(end).isLetter();
            if (startOk && endOk)
                return QString::fromLatin1(r.shape);
        }
    }
    return {};
}

void choosePorts(const QRectF& s, const QRectF& t, QString* sp, QString* tp)
{
    const QPointF d = t.center() - s.center();
    if (std::abs(d.x()) >= std::abs(d.y())) {
        *sp = d.x() >= 0 ? QStringLiteral("EAST") : QStringLiteral("WEST");
        *tp = d.x() >= 0 ? QStringLiteral("WEST") : QStringLiteral("EAST");
    } else {
        *sp = d.y() >= 0 ? QStringLiteral("SOUTH") : QStringLiteral("NORTH");
        *tp = d.y() >= 0 ? QStringLiteral("NORTH") : QStringLiteral("SOUTH");
    }
}

QVector<ObjectRecord> orderForCreate(const QVector<ObjectRecord>& records)
{
    QVector<ObjectRecord> out;
    out.reserve(records.size());
    QSet<QString> placed;
    QSet<QString> nodeIds;
    for (const ObjectRecord& r : records)
        if (!r.isEdge())
            nodeIds.insert(r.id);
    // Nodes: repeatedly take those whose parent is placed (or not part of the import).
    QVector<const ObjectRecord*> pending;
    for (const ObjectRecord& r : records)
        if (!r.isEdge())
            pending.append(&r);
    while (!pending.isEmpty()) {
        QVector<const ObjectRecord*> next;
        for (const ObjectRecord* r : pending) {
            if (r->parentId.isEmpty() || !nodeIds.contains(r->parentId) || placed.contains(r->parentId)) {
                out.append(*r);
                placed.insert(r->id);
            } else {
                next.append(r);
            }
        }
        if (next.size() == pending.size()) { // cycle: drop the parent links
            for (const ObjectRecord* r : next) {
                ObjectRecord copy = *r;
                copy.parentId.clear();
                out.append(copy);
            }
            break;
        }
        pending = next;
    }
    for (const ObjectRecord& r : records)
        if (r.isEdge())
            out.append(r);
    return out;
}

QRectF absoluteRect(const QHash<QString, const ObjectRecord*>& byId, const ObjectRecord& r)
{
    QRectF rect(r.properties.value(QStringLiteral("x")).toDouble(), r.properties.value(QStringLiteral("y")).toDouble(),
                r.properties.value(QStringLiteral("width")).toDouble(120),
                r.properties.value(QStringLiteral("height")).toDouble(80));
    QString parent = r.parentId;
    for (int guard = 0; !parent.isEmpty() && guard < 32; ++guard) {
        const ObjectRecord* p = byId.value(parent);
        if (!p)
            break;
        rect.translate(p->properties.value(QStringLiteral("x")).toDouble(),
                       p->properties.value(QStringLiteral("y")).toDouble());
        parent = p->parentId;
    }
    return rect;
}

} // namespace visio::io
