#pragma once
// In-memory mirror of the user's stencil library (server event LIBRARY).
// The server is the source of truth: every edit is sent as CATEGORY_* / ITEM_*
// and the reply is a complete LIBRARY snapshot that replaces this model.

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

namespace visio {

struct StencilItem {
    QString id;
    QString categoryId;
    QString name;
    QString shape = QStringLiteral("rectangle");
    double width = 120.0;
    double height = 80.0;
    QJsonObject properties; // custom properties -> dropped shape's "data"
    QJsonObject style;      // fill, line_color, line_width, text_color, font_size
    int sortOrder = 0;
    int version = 0;

    static StencilItem fromJson(const QJsonObject& o);
    // Wire form for ITEM_UPSERT / CATEGORY_UPSERT.items / clipboard.
    QJsonObject toJson() const;
};

struct StencilCategory {
    QString id;
    QString name;
    int sortOrder = 0;
    int version = 0;
    QVector<StencilItem> items;

    static StencilCategory fromJson(const QJsonObject& o);
    QJsonObject toJson(bool withItems) const;
};

class StencilLibrary : public QObject {
    Q_OBJECT
public:
    explicit StencilLibrary(QObject* parent = nullptr);

    const QVector<StencilCategory>& categories() const { return m_categories; }
    const StencilCategory* category(const QString& id) const;
    const StencilItem* item(const QString& id) const;
    int nextCategoryOrder() const;
    int nextItemOrder(const QString& categoryId) const;

public slots:
    void setFromJson(const QJsonArray& categories);

signals:
    void changed();

private:
    QVector<StencilCategory> m_categories;
};

} // namespace visio
