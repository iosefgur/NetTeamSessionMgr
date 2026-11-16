#include "model/StencilLibrary.h"

#include <algorithm>

namespace visio {

StencilItem StencilItem::fromJson(const QJsonObject& o)
{
    StencilItem it;
    it.id = o.value(QStringLiteral("id")).toString();
    it.categoryId = o.value(QStringLiteral("category_id")).toString();
    it.name = o.value(QStringLiteral("name")).toString();
    it.shape = o.value(QStringLiteral("shape")).toString(QStringLiteral("rectangle"));
    it.width = o.value(QStringLiteral("width")).toDouble(120.0);
    it.height = o.value(QStringLiteral("height")).toDouble(80.0);
    it.properties = o.value(QStringLiteral("properties")).toObject();
    it.style = o.value(QStringLiteral("style")).toObject();
    it.sortOrder = o.value(QStringLiteral("sort_order")).toInt();
    it.version = o.value(QStringLiteral("version")).toInt();
    return it;
}

QJsonObject StencilItem::toJson() const
{
    QJsonObject o{{QStringLiteral("id"), id},
                  {QStringLiteral("name"), name},
                  {QStringLiteral("shape"), shape},
                  {QStringLiteral("width"), width},
                  {QStringLiteral("height"), height},
                  {QStringLiteral("properties"), properties},
                  {QStringLiteral("style"), style},
                  {QStringLiteral("sort_order"), sortOrder}};
    if (!categoryId.isEmpty())
        o.insert(QStringLiteral("category_id"), categoryId);
    return o;
}

StencilCategory StencilCategory::fromJson(const QJsonObject& o)
{
    StencilCategory c;
    c.id = o.value(QStringLiteral("id")).toString();
    c.name = o.value(QStringLiteral("name")).toString();
    c.sortOrder = o.value(QStringLiteral("sort_order")).toInt();
    c.version = o.value(QStringLiteral("version")).toInt();
    for (const QJsonValue& v : o.value(QStringLiteral("items")).toArray())
        c.items.append(StencilItem::fromJson(v.toObject()));
    return c;
}

QJsonObject StencilCategory::toJson(bool withItems) const
{
    QJsonObject o{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("sort_order"), sortOrder}};
    if (withItems) {
        QJsonArray arr;
        for (const StencilItem& it : items)
            arr.append(it.toJson());
        o.insert(QStringLiteral("items"), arr);
    }
    return o;
}

StencilLibrary::StencilLibrary(QObject* parent)
    : QObject(parent)
{
}

void StencilLibrary::setFromJson(const QJsonArray& categories)
{
    m_categories.clear();
    for (const QJsonValue& v : categories)
        m_categories.append(StencilCategory::fromJson(v.toObject()));
    emit changed();
}

const StencilCategory* StencilLibrary::category(const QString& id) const
{
    for (const StencilCategory& c : m_categories)
        if (c.id == id)
            return &c;
    return nullptr;
}

const StencilItem* StencilLibrary::item(const QString& id) const
{
    for (const StencilCategory& c : m_categories)
        for (const StencilItem& it : c.items)
            if (it.id == id)
                return &it;
    return nullptr;
}

int StencilLibrary::nextCategoryOrder() const
{
    int m = -1;
    for (const StencilCategory& c : m_categories)
        m = std::max(m, c.sortOrder);
    return m + 1;
}

int StencilLibrary::nextItemOrder(const QString& categoryId) const
{
    int m = -1;
    if (const StencilCategory* c = category(categoryId))
        for (const StencilItem& it : c->items)
            m = std::max(m, it.sortOrder);
    return m + 1;
}

} // namespace visio
