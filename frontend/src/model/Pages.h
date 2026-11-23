#pragma once
// Pages and layers of the shared drawing (protocol v1.8).
//
// Page: name, order and layer definitions, stored on the server and shared by
// the team. Objects belong to a page through properties.page; objects without it
// (older drawings) belong to kDefaultPageId; an unknown page id falls back to the
// first page, so nothing is ever unreachable.
//
// Layers (per page; Visio semantics, simplified):
//   - an object is on the layers listed in properties.layers (ids of its page)
//   - visible: an object whose layers are ALL hidden is hidden (none -> always shown)
//   - locked: an object on ANY locked layer cannot be selected, moved or edited
//   - print: objects only on non-printing layers are left out of exports
//   - color: optional outline colour for the layer's objects

#include <QJsonArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace visio {

inline const QString kDefaultPageId = QStringLiteral("00000000-0000-0000-0000-000000000001");
inline const QString kPageKey = QStringLiteral("page");     // object property: its page id
inline const QString kLayersKey = QStringLiteral("layers"); // object property: its layer ids

struct Layer {
    QString id;
    QString name;
    bool visible = true;
    bool locked = false;
    bool print = true;
    QString color; // "#RRGGBB" or empty

    static Layer fromJson(const QJsonObject& o);
    QJsonObject toJson() const;
    bool operator==(const Layer& o) const;
};

struct Page {
    QString id;
    QString name;
    int sortOrder = 0;
    QVector<Layer> layers;
    QJsonObject graphics; // Data Graphics (model/DataGraphics.h), v1.10
    int version = 0;
    QString updatedBy; // last writer (server)
    QString updatedAt;

    static Page fromJson(const QJsonObject& o);
    QJsonObject toJson() const; // what PAGE_UPSERT sends (no version)
    const Layer* layer(const QString& layerId) const;
};

class PageSet : public QObject {
    Q_OBJECT
public:
    explicit PageSet(QObject* parent = nullptr);

    bool loaded() const { return m_loaded; }
    const QVector<Page>& pages() const { return m_pages; } // in display order
    const Page* page(const QString& id) const;
    int indexOf(const QString& id) const;
    int version(const QString& id) const; // 0 = no such page
    QString firstPageId() const;
    // The page an object with these properties is shown on (see the header comment).
    QString pageOf(const QJsonObject& properties) const;
    QString nameOf(const QString& pageId) const;
    QString uniqueName(const QString& base = QStringLiteral("Page")) const; // "Page-3"
    int nextSortOrder() const;

    // Layer rules for an object's properties on its page.
    // `pageId`: the page the object is on. Shapes inside containers and connectors have no
    // "page" property of their own (they are on their container's / shapes' page), so
    // callers that know the object pass VisioScene::pageOfObject(); "" = from properties.
    bool hiddenByLayers(const QJsonObject& properties, const QString& pageId = QString()) const;
    bool lockedByLayers(const QJsonObject& properties, const QString& pageId = QString()) const;
    bool printable(const QJsonObject& properties, const QString& pageId = QString()) const;
    // first coloured layer, "" = none
    QString layerColor(const QJsonObject& properties, const QString& pageId = QString()) const;

    // Rule 3 for pages: a local counter that advances only when a page list arrives
    // in which ANOTHER user created / changed a page. A command remembers seq()
    // after it applied; its undo / redo is refused when foreignChange(page) > that.
    // (Versions alone can't tell: undoing a page delete re-creates it at version 1.)
    void setLocalUser(const QString& userId) { m_localUser = userId; }
    quint64 seq() const { return m_seq; }
    quint64 foreignChange(const QString& pageId) const { return m_foreignChange.value(pageId); }

    // ---- Layers dialog preview: local only, never sent ----
    // Shows `layers` on page pageId at once (visibility, lock, colour) while the dialog is
    // open. endPreview() puts the page's real layers back (Cancel, or a refused change).
    // A page list from the server (e.g. the echo of the committed change) ends the
    // preview by itself: it then shows the real, stored state.
    void previewLayers(const QString& pageId, const QVector<Layer>& layers);
    bool endPreview(); // true when it restored something
    bool inPreview() const { return !m_previewPage.isEmpty(); }
    // The page as stored (without the preview), for building the real change.
    QJsonObject storedPageJson(const QString& pageId) const;

public slots:
    void setFromJson(const QJsonArray& pages);
    void clear();

signals:
    void changed();

private:
    QVector<const Layer*> layersOf(const QJsonObject& properties, const QString& pageId) const;
    QVector<Page> m_pages;
    bool m_loaded = false;
    QString m_localUser;
    quint64 m_seq = 0;
    QHash<QString, quint64> m_foreignChange;
    QString m_previewPage;          // "" = no preview
    QVector<Layer> m_previewOriginal; // that page's stored layers
};

} // namespace visio
