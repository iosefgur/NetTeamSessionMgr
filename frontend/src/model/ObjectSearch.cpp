#include "model/ObjectSearch.h"

#include <QJsonArray>
#include <QSet>

namespace visio {

namespace {

const QSet<QString>& skippedKeys()
{
    static const QSet<QString> keys{QStringLiteral("x"),         QStringLiteral("y"),
                                    QStringLiteral("width"),     QStringLiteral("height"),
                                    QStringLiteral("waypoints"), QStringLiteral("z_index"),
                                    QStringLiteral("collapsed"), QStringLiteral("label")}; // label = name
    return keys;
}

QString scalarText(const QJsonValue& v)
{
    if (v.isString())
        return v.toString();
    if (v.isDouble())
        return QString::number(v.toDouble());
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return {};
}

void walk(const QString& path, const QJsonValue& v, const QString& query, Qt::CaseSensitivity cs,
          QList<SearchMatch>& out)
{
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            walk(path + QLatin1Char('.') + it.key(), it.value(), query, cs, out);
        return;
    }
    if (v.isArray()) {
        const QJsonArray a = v.toArray();
        for (int i = 0; i < a.size(); ++i)
            walk(path + QStringLiteral("[%1]").arg(i), a.at(i), query, cs, out);
        return;
    }
    const QString text = scalarText(v);
    const QString leaf = path.section(QLatin1Char('.'), -1);
    if (text.contains(query, cs) || leaf.contains(query, cs))
        out.append({path, text});
}

} // namespace

QString SearchMatch::shapeDataKey() const
{
    if (!field.startsWith(QLatin1String("data.")))
        return {};
    return field.mid(5).section(QLatin1Char('.'), 0, 0).section(QLatin1Char('['), 0, 0);
}

QList<SearchMatch> searchObject(const QString& name, const QJsonObject& properties, const QString& query,
                                const SearchOptions& options)
{
    QList<SearchMatch> out;
    const QString q = query.trimmed();
    if (q.isEmpty())
        return out;
    if (options.names && name.contains(q, options.caseSensitivity))
        out.append({QStringLiteral("name"), name});
    if (options.properties) {
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            if (skippedKeys().contains(it.key()))
                continue;
            walk(it.key(), it.value(), q, options.caseSensitivity, out);
        }
    }
    return out;
}

} // namespace visio
