#include "model/Validator.h"

#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <optional>

namespace visio {

QString dataText(const QJsonObject& data, const QString& key)
{
    const QJsonValue v = data.value(key);
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 12);
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return v.toString().trimmed();
}

GraphView graphViewOf(const VisioScene* scene)
{
    GraphView g;
    if (!scene)
        return g;
    const QList<VisioNodeItem*> nodes = scene->allNodes();
    g.nodes.reserve(nodes.size());
    for (const VisioNodeItem* n : nodes)
        g.nodes.append({n->id(), n->label(), n->shapeName(), n->isContainer(),
                        n->properties().value(QStringLiteral("data")).toObject()});
    const QList<VisioEdgeItem*> edges = scene->allEdges();
    g.edges.reserve(edges.size());
    for (const VisioEdgeItem* e : edges)
        g.edges.append({e->id(), e->properties().value(QStringLiteral("label")).toString(),
                        e->endpoints().sourceNodeId, e->endpoints().targetNodeId,
                        e->properties().value(QStringLiteral("data")).toObject()});
    return g;
}

namespace {

QString norm(const QString& s) { return s.simplified().toLower(); }

QString param(const ValidationRule& r, const char* key, const QString& fallback = QString())
{
    const QJsonValue v = r.params.value(QLatin1String(key));
    if (v.isString() && !v.toString().trimmed().isEmpty())
        return v.toString().trimmed();
    if (v.isDouble())
        return QString::number(v.toDouble());
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return fallback;
}

bool flag(const ValidationRule& r, const char* key, bool fallback)
{
    const QJsonValue v = r.params.value(QLatin1String(key));
    return v.isBool() ? v.toBool() : fallback;
}

// Shape kinds the rule applies to: empty = every non-container shape.
bool applies(const ValidationRule& r, const GraphView::Node& n)
{
    const QJsonArray kinds = r.params.value(QStringLiteral("applies_to")).toArray();
    if (kinds.isEmpty())
        return !n.container;
    for (const QJsonValue& k : kinds)
        if (k.toString() == n.shape)
            return true;
    return false;
}

// IPv4 "a.b.c.d[/n]" -> (address, prefix) ; prefix -1 when absent.
std::optional<std::pair<quint32, int>> parseIpv4(const QString& text)
{
    static const QRegularExpression re(QStringLiteral(R"(^\s*(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?:/(\d{1,2}))?\s*$)"));
    const auto m = re.match(text);
    if (!m.hasMatch())
        return std::nullopt;
    quint32 a = 0;
    for (int i = 1; i <= 4; ++i) {
        const int o = m.captured(i).toInt();
        if (o > 255)
            return std::nullopt;
        a = (a << 8) | quint32(o);
    }
    int prefix = -1;
    if (!m.captured(5).isEmpty()) {
        prefix = m.captured(5).toInt();
        if (prefix > 32)
            return std::nullopt;
    }
    return std::make_pair(a, prefix);
}

QString ipText(quint32 a)
{
    return QStringLiteral("%1.%2.%3.%4").arg(a >> 24).arg((a >> 16) & 0xFF).arg((a >> 8) & 0xFF).arg(a & 0xFF);
}

class Run {
public:
    Run(const GraphView& g, QVector<ValidationIssue>& out)
        : m_g(g)
        , m_out(out)
    {
        for (int i = 0; i < g.nodes.size(); ++i)
            m_node.insert(g.nodes[i].id, i);
        for (const GraphView::Edge& e : g.edges) {
            ++m_degree[e.source];
            if (e.target != e.source)
                ++m_degree[e.target];
        }
    }

    void rule(const ValidationRule& r)
    {
        m_rule = &r;
        const QString k = r.kind;
        if (k == QLatin1String("unconnected"))
            unconnected();
        else if (k == QLatin1String("required"))
            required();
        else if (k == QLatin1String("pattern"))
            pattern();
        else if (k == QLatin1String("port_capacity"))
            portCapacity();
        else if (k == QLatin1String("unique"))
            unique();
        else if (k == QLatin1String("ends_equal"))
            endsEqual();
        else if (k == QLatin1String("same_subnet"))
            sameSubnet();
        else if (k == QLatin1String("link_matches_ends"))
            linkMatchesEnds();
        else if (k == QLatin1String("interface_unique"))
            interfaceUnique();
        else if (k == QLatin1String("link_required"))
            linkRequired();
        else
            ruleBroken(QObject::tr("unknown rule kind \"%1\" (newer client needed?)").arg(k));
    }

private:
    const GraphView::Node* node(const QString& id) const
    {
        const auto it = m_node.constFind(id);
        return it == m_node.constEnd() ? nullptr : &m_g.nodes[*it];
    }
    QString name(const QString& id) const
    {
        const GraphView::Node* n = node(id);
        return n ? (n->label.isEmpty() ? n->shape : n->label) : QStringLiteral("?");
    }

    void issue(const QString& objectId, bool connector, const QString& message, const QStringList& related = {},
               const QString& property = {}, const QString& relatedProperty = {})
    {
        m_out.append({m_rule->id, m_rule->name, m_rule->severity, objectId, connector, message, related, property,
                      relatedProperty});
    }
    void ruleBroken(const QString& why) { issue(QString(), false, QObject::tr("rule problem: %1").arg(why)); }

    void unconnected()
    {
        for (const GraphView::Node& n : m_g.nodes)
            if (applies(*m_rule, n) && m_degree.value(n.id) == 0)
                issue(n.id, false, QObject::tr("not connected"));
    }

    void required()
    {
        const QString p = param(*m_rule, "property");
        if (p.isEmpty())
            return ruleBroken(QObject::tr("no property chosen"));
        for (const GraphView::Node& n : m_g.nodes)
            if (applies(*m_rule, n) && dataText(n.data, p).isEmpty())
                issue(n.id, false, QObject::tr("%1 is empty").arg(p), {}, p);
    }

    void pattern()
    {
        const QString p = param(*m_rule, "property");
        const QString preset = param(*m_rule, "preset", QStringLiteral("custom"));
        const QString rx = preset == QLatin1String("custom") ? param(*m_rule, "pattern") : presetRegex(preset);
        if (p.isEmpty() || rx.isEmpty())
            return ruleBroken(QObject::tr("no property or format chosen"));
        const QRegularExpression re(QRegularExpression::anchoredPattern(rx));
        if (!re.isValid())
            return ruleBroken(QObject::tr("invalid pattern: %1").arg(re.errorString()));
        const bool allowEmpty = flag(*m_rule, "allow_empty", true);
        for (const GraphView::Node& n : m_g.nodes) {
            if (!applies(*m_rule, n))
                continue;
            const QString v = dataText(n.data, p);
            if (v.isEmpty() ? !allowEmpty : !re.match(v).hasMatch())
                issue(n.id, false, v.isEmpty() ? QObject::tr("%1 is empty").arg(p)
                                               : QObject::tr("%1 \"%2\" is not a valid %3").arg(p, v, preset),
                      {}, p);
        }
    }

    void portCapacity()
    {
        const QString p = param(*m_rule, "property", QStringLiteral("port_count"));
        for (const GraphView::Node& n : m_g.nodes) {
            if (!applies(*m_rule, n))
                continue;
            bool ok = false;
            const double ports = dataText(n.data, p).toDouble(&ok);
            const int used = m_degree.value(n.id);
            if (ok && ports > 0 && used > ports)
                issue(n.id, false, QObject::tr("%1 connections but %2 = %3").arg(used).arg(p).arg(ports), {}, p);
        }
    }

    void unique()
    {
        const QString p = param(*m_rule, "property");
        if (p.isEmpty())
            return ruleBroken(QObject::tr("no property chosen"));
        const bool ic = flag(*m_rule, "ignore_case", false);
        QHash<QString, QStringList> byValue;
        for (const GraphView::Node& n : m_g.nodes) {
            if (!applies(*m_rule, n))
                continue;
            QString v = dataText(n.data, p);
            if (v.isEmpty())
                continue;
            if (const auto ip = parseIpv4(v)) // "10.0.0.1/24" and "10.0.0.1" are the same address
                v = ipText(ip->first);
            byValue[ic ? v.toLower() : v].append(n.id);
        }
        for (auto it = byValue.constBegin(); it != byValue.constEnd(); ++it) {
            if (it->size() < 2)
                continue;
            for (const QString& id : *it) {
                QStringList others = *it;
                others.removeOne(id);
                QStringList names;
                for (const QString& o : others.mid(0, 3))
                    names.append(name(o));
                issue(id, false,
                      QObject::tr("%1 %2 also used by %3%4")
                          .arg(p, dataText(node(id)->data, p), names.join(QStringLiteral(", ")),
                               others.size() > 3 ? QObject::tr(" and %1 more").arg(others.size() - 3) : QString()),
                      others, p);
            }
        }
    }

    void endsEqual()
    {
        const QString p = param(*m_rule, "property");
        if (p.isEmpty())
            return ruleBroken(QObject::tr("no property chosen"));
        const bool ignoreEmpty = flag(*m_rule, "ignore_empty", true);
        for (const GraphView::Edge& e : m_g.edges) {
            const GraphView::Node* a = node(e.source);
            const GraphView::Node* b = node(e.target);
            if (!a || !b)
                continue;
            const QString va = dataText(a->data, p), vb = dataText(b->data, p);
            if (ignoreEmpty && (va.isEmpty() || vb.isEmpty()))
                continue;
            if (norm(va) != norm(vb))
                issue(e.id, true,
                      QObject::tr("%1: %2 (%3) vs %4 (%5)")
                          .arg(p, va.isEmpty() ? QStringLiteral("-") : va, name(a->id),
                               vb.isEmpty() ? QStringLiteral("-") : vb, name(b->id)),
                      {a->id, b->id}, {}, p);
        }
    }

    void sameSubnet()
    {
        const QString p = param(*m_rule, "property", QStringLiteral("ip_address"));
        const int fallbackPrefix = std::clamp(param(*m_rule, "prefix", QStringLiteral("24")).toInt(), 0, 32);
        for (const GraphView::Edge& e : m_g.edges) {
            const GraphView::Node* a = node(e.source);
            const GraphView::Node* b = node(e.target);
            if (!a || !b)
                continue;
            const auto ia = parseIpv4(dataText(a->data, p));
            const auto ib = parseIpv4(dataText(b->data, p));
            if (!ia || !ib)
                continue; // missing/invalid addresses are the pattern rule's job
            const int prefix = std::min(ia->second >= 0 ? ia->second : fallbackPrefix,
                                        ib->second >= 0 ? ib->second : fallbackPrefix);
            const quint32 mask = prefix == 0 ? 0u : ~quint32(0) << (32 - prefix);
            if ((ia->first & mask) != (ib->first & mask))
                issue(e.id, true,
                      QObject::tr("%1 (%2) and %3 (%4) are not in the same /%5")
                          .arg(ipText(ia->first), name(a->id), ipText(ib->first), name(b->id))
                          .arg(prefix),
                      {a->id, b->id}, {}, p);
        }
    }

    void linkMatchesEnds()
    {
        const QString lp = param(*m_rule, "link_property");
        const QString dp = param(*m_rule, "device_property", lp);
        if (lp.isEmpty())
            return ruleBroken(QObject::tr("no connector property chosen"));
        for (const GraphView::Edge& e : m_g.edges) {
            const QString lv = dataText(e.data, lp);
            if (lv.isEmpty())
                continue;
            QStringList bad;
            QStringList related;
            for (const QString& end : {e.source, e.target}) {
                const GraphView::Node* n = node(end);
                if (!n)
                    continue;
                const QString dv = dataText(n->data, dp);
                if (!dv.isEmpty() && norm(dv) != norm(lv)) {
                    bad.append(QStringLiteral("%1 %2").arg(name(n->id), dv));
                    related.append(n->id);
                }
            }
            if (!bad.isEmpty())
                issue(e.id, true, QObject::tr("%1 %2, but %3").arg(lp, lv, bad.join(QStringLiteral("; "))), related,
                      lp, dp);
        }
    }

    void interfaceUnique()
    {
        // "device\ninterface" -> (edge, its data key naming that interface)
        QHash<QString, QVector<std::pair<QString, QString>>> used;
        auto add = [&used](const QString& device, const QString& key, const GraphView::Edge& e) {
            const QString iface = dataText(e.data, key);
            if (!iface.isEmpty())
                used[device + QLatin1Char('\n') + norm(iface)].append({e.id, key});
        };
        for (const GraphView::Edge& e : m_g.edges) {
            add(e.source, QStringLiteral("source_interface"), e);
            add(e.target, QStringLiteral("target_interface"), e);
        }
        for (auto it = used.constBegin(); it != used.constEnd(); ++it) {
            if (it->size() < 2)
                continue;
            const QString device = it.key().section(QLatin1Char('\n'), 0, 0);
            const QString iface = it.key().section(QLatin1Char('\n'), 1);
            for (const auto& [edge, key] : *it) {
                QStringList others;
                for (const auto& other : *it)
                    if (other.first != edge)
                        others.append(other.first);
                issue(edge, true,
                      QObject::tr("interface %1 of %2 is used by %n other connection(s)", nullptr, int(others.size()))
                          .arg(iface, name(device)),
                      QStringList{device} + others, key);
            }
        }
    }

    void linkRequired()
    {
        const QString p = param(*m_rule, "property");
        if (p.isEmpty())
            return ruleBroken(QObject::tr("no connector property chosen"));
        for (const GraphView::Edge& e : m_g.edges)
            if (dataText(e.data, p).isEmpty())
                issue(e.id, true, QObject::tr("%1 is empty (%2 → %3)").arg(p, name(e.source), name(e.target)), {},
                      p);
    }

    const GraphView& m_g;
    QVector<ValidationIssue>& m_out;
    QHash<QString, int> m_node;
    QHash<QString, int> m_degree;
    const ValidationRule* m_rule = nullptr;
};

} // namespace

QVector<ValidationIssue> validate(const GraphView& graph, const QVector<ValidationRule>& rules)
{
    QVector<ValidationIssue> out;
    Run run(graph, out);
    for (const ValidationRule& r : rules)
        if (r.enabled)
            run.rule(r);
    return out;
}

QMap<QString, PropertyProblem> propertyProblems(const QVector<ValidationIssue>& issues, const QString& objectId)
{
    auto rank = [](const QString& s) { return s == QLatin1String("error") ? 0 : s == QLatin1String("warning") ? 1 : 2; };
    QMap<QString, PropertyProblem> out;
    auto add = [&](const QString& key, const ValidationIssue& i, const QString& text) {
        PropertyProblem& p = out[key];
        if (p.severity.isEmpty() || rank(i.severity) < rank(p.severity))
            p.severity = i.severity;
        const QString line = QStringLiteral("%1 (%2)").arg(text, i.ruleName);
        if (!p.messages.contains(line))
            p.messages.append(line);
    };
    for (const ValidationIssue& i : issues) {
        if (i.objectId.isEmpty())
            continue;
        if (i.objectId == objectId)
            add(i.property, i, i.message);
        else if (!i.relatedProperty.isEmpty() && i.connector && i.related.contains(objectId))
            add(i.relatedProperty, i, QObject::tr("connection: %1").arg(i.message));
    }
    return out;
}

QHash<QString, QString> problemTips(const QVector<ValidationIssue>& issues, const QHash<QString, QString>& names,
                                    int maxLines)
{
    auto rank = [](const QString& s) { return s == QLatin1String("error") ? 0 : s == QLatin1String("warning") ? 1 : 2; };
    QHash<QString, QVector<const ValidationIssue*>> byObject;
    for (const ValidationIssue& i : issues)
        if (!i.objectId.isEmpty())
            byObject[i.objectId].append(&i);
    QHash<QString, QString> tips;
    tips.reserve(byObject.size());
    for (auto it = byObject.begin(); it != byObject.end(); ++it) {
        QVector<const ValidationIssue*>& list = it.value();
        std::stable_sort(list.begin(), list.end(), [&](const ValidationIssue* a, const ValidationIssue* b) {
            return rank(a->severity) < rank(b->severity);
        });
        QString html = QStringLiteral("<b>%1</b>").arg(names.value(it.key()).toHtmlEscaped());
        for (int k = 0; k < list.size() && k < maxLines; ++k) {
            const ValidationIssue* i = list.at(k);
            const int r = rank(i->severity);
            const QString color = r == 0 ? QStringLiteral("#DC2626") : r == 1 ? QStringLiteral("#D97706")
                                                                              : QStringLiteral("#2563EB");
            const QString sev = r == 0 ? QStringLiteral("Error") : r == 1 ? QStringLiteral("Warning")
                                                                          : QStringLiteral("Info");
            html += QStringLiteral("<br><span style=\"color:%1\"><b>%2:</b></span> %3 <i>(%4)</i>")
                        .arg(color, sev, i->message.toHtmlEscaped(), i->ruleName.toHtmlEscaped());
        }
        if (list.size() > maxLines)
            html += QStringLiteral("<br>... and %1 more (see the Problems pane)").arg(list.size() - maxLines);
        tips.insert(it.key(), html);
    }
    return tips;
}

} // namespace visio
