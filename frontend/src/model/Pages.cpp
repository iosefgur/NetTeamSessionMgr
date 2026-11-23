#include "model/Pages.h"

#include <QSet>

#include <algorithm>

namespace visio {

Layer Layer::fromJson(const QJsonObject& o)
{
    Layer l;
    l.id = o.value(QStringLiteral("id")).toString();
    l.name = o.value(QStringLiteral("name")).toString();
    l.visible = o.value(QStringLiteral("visible")).toBool(true);
    l.locked = o.value(QStringLiteral("locked")).toBool(false);
    l.print = o.value(QStringLiteral("print")).toBool(true);
    l.color = o.value(QStringLiteral("color")).toString();
    return l;
}

QJsonObject Layer::toJson() const
{
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("visible"), visible},
                       {QStringLiteral("locked"), locked},
                       {QStringLiteral("print"), print},
                       {QStringLiteral("color"), color.isEmpty() ? QJsonValue() : QJsonValue(color)}};
}

bool Layer::operator==(const Layer& o) const
{
    return id == o.id && name == o.name && visible == o.visible && locked == o.locked && print == o.print &&
           color == o.color;
}

Page Page::fromJson(const QJsonObject& o)
{
    Page p;
    p.id = o.value(QStringLiteral("id")).toString();
    p.name = o.value(QStringLiteral("name")).toString();
    p.sortOrder = o.value(QStringLiteral("sort_order")).toInt();
    p.version = o.value(QStringLiteral("version")).toInt();
    p.updatedBy = o.value(QStringLiteral("updated_by")).toString();
    p.updatedAt = o.value(QStringLiteral("updated_at")).toString();
    for (const QJsonValue& v : o.value(QStringLiteral("layers")).toArray())
        p.layers.append(Layer::fromJson(v.toObject()));
    p.graphics = o.value(QStringLiteral("graphics")).toObject();
    return p;
}

QJsonObject Page::toJson() const
{
    QJsonArray arr;
    for (const Layer& l : layers)
        arr.append(l.toJson());
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("sort_order"), sortOrder},
                       {QStringLiteral("layers"), arr},
                       {QStringLiteral("graphics"), graphics}};
}

const Layer* Page::layer(const QString& layerId) const
{
    for (const Layer& l : layers)
        if (l.id == layerId)
            return &l;
    return nullptr;
}

PageSet::PageSet(QObject* parent)
    : QObject(parent)
{
}

void PageSet::setFromJson(const QJsonArray& pages)
{
    QVector<Page> next;
    for (const QJsonValue& v : pages) {
        Page p = Page::fromJson(v.toObject());
        if (!p.id.isEmpty())
            next.append(p);
    }
    std::stable_sort(next.begin(), next.end(), [](const Page& a, const Page& b) {
        return a.sortOrder != b.sortOrder ? a.sortOrder < b.sortOrder : a.name < b.name;
    });
    for (const Page& p : std::as_const(next)) {
        const Page* old = page(p.id);
        const bool changed = !old || old->version != p.version || old->updatedAt != p.updatedAt;
        if (changed && p.updatedBy != m_localUser)
            m_foreignChange.insert(p.id, ++m_seq);
    }
    m_pages = next;
    m_loaded = true;
    m_previewPage.clear(); // the stored state replaces any preview
    m_previewOriginal.clear();
    emit changed();
}

void PageSet::clear()
{
    m_pages.clear();
    m_loaded = false;
    m_previewPage.clear();
    m_previewOriginal.clear();
    emit changed();
}

void PageSet::previewLayers(const QString& pageId, const QVector<Layer>& layers)
{
    const int i = indexOf(pageId);
    if (i < 0)
        return;
    if (m_previewPage != pageId) {
        endPreview();
        m_previewPage = pageId;
        m_previewOriginal = m_pages[i].layers;
    }
    if (m_pages[i].layers == layers)
        return;
    m_pages[i].layers = layers;
    emit changed();
}

bool PageSet::endPreview()
{
    if (m_previewPage.isEmpty())
        return false;
    const int i = indexOf(m_previewPage);
    const bool restore = i >= 0 && m_pages[i].layers != m_previewOriginal;
    if (restore)
        m_pages[i].layers = m_previewOriginal;
    m_previewPage.clear();
    m_previewOriginal.clear();
    if (restore)
        emit changed();
    return restore;
}

QJsonObject PageSet::storedPageJson(const QString& pageId) const
{
    const Page* p = page(pageId);
    if (!p)
        return {};
    if (pageId != m_previewPage)
        return p->toJson();
    Page stored = *p;
    stored.layers = m_previewOriginal;
    return stored.toJson();
}

const Page* PageSet::page(const QString& id) const
{
    for (const Page& p : m_pages)
        if (p.id == id)
            return &p;
    return nullptr;
}

int PageSet::indexOf(const QString& id) const
{
    for (int i = 0; i < m_pages.size(); ++i)
        if (m_pages[i].id == id)
            return i;
    return -1;
}

int PageSet::version(const QString& id) const
{
    const Page* p = page(id);
    return p ? p->version : 0;
}

QString PageSet::firstPageId() const { return m_pages.isEmpty() ? kDefaultPageId : m_pages.first().id; }

QString PageSet::pageOf(const QJsonObject& properties) const
{
    QString id = properties.value(kPageKey).toString();
    if (id.isEmpty())
        id = kDefaultPageId;
    if (!m_pages.isEmpty() && !page(id))
        return firstPageId(); // page deleted meanwhile / unknown: never unreachable
    return id;
}

QString PageSet::nameOf(const QString& pageId) const
{
    const Page* p = page(pageId);
    return p ? p->name : QString();
}

QString PageSet::uniqueName(const QString& base) const
{
    QSet<QString> used;
    for (const Page& p : m_pages)
        used.insert(p.name.toLower());
    for (int i = int(m_pages.size()) + 1;; ++i) {
        const QString name = QStringLiteral("%1-%2").arg(base).arg(i);
        if (!used.contains(name.toLower()))
            return name;
    }
}

int PageSet::nextSortOrder() const
{
    int max = 0;
    for (const Page& p : m_pages)
        max = std::max(max, p.sortOrder);
    return m_pages.isEmpty() ? 0 : max + 1;
}

QVector<const Layer*> PageSet::layersOf(const QJsonObject& properties, const QString& pageId) const
{
    QVector<const Layer*> out;
    const QJsonArray ids = properties.value(kLayersKey).toArray();
    if (ids.isEmpty())
        return out;
    const Page* p = page(pageId.isEmpty() ? pageOf(properties) : pageId);
    if (!p)
        return out;
    for (const QJsonValue& v : ids)
        if (const Layer* l = p->layer(v.toString()))
            out.append(l); // ids of removed layers are ignored
    return out;
}

bool PageSet::hiddenByLayers(const QJsonObject& properties, const QString& pageId) const
{
    const QVector<const Layer*> layers = layersOf(properties, pageId);
    if (layers.isEmpty())
        return false;
    return std::none_of(layers.begin(), layers.end(), [](const Layer* l) { return l->visible; });
}

bool PageSet::lockedByLayers(const QJsonObject& properties, const QString& pageId) const
{
    const QVector<const Layer*> layers = layersOf(properties, pageId);
    return std::any_of(layers.begin(), layers.end(), [](const Layer* l) { return l->locked; });
}

bool PageSet::printable(const QJsonObject& properties, const QString& pageId) const
{
    const QVector<const Layer*> layers = layersOf(properties, pageId);
    if (layers.isEmpty())
        return true;
    return std::any_of(layers.begin(), layers.end(), [](const Layer* l) { return l->print; });
}

QString PageSet::layerColor(const QJsonObject& properties, const QString& pageId) const
{
    for (const Layer* l : layersOf(properties, pageId))
        if (!l->color.isEmpty())
            return l->color;
    return {};
}

} // namespace visio
