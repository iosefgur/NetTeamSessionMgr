#pragma once
// Font / text-colour properties shared by shapes and connector labels.
// All keys are optional and live flat in an object's "properties":
//   font_family: string   font_size: pt (> 0)   bold / italic / underline: bool
//   text_color: "#RRGGBB"

#include <QColor>
#include <QFont>
#include <QJsonObject>
#include <QStringList>

namespace visio {

inline const QStringList& fontPropertyKeys()
{
    static const QStringList keys{QStringLiteral("font_family"), QStringLiteral("font_size"),
                                  QStringLiteral("bold"),        QStringLiteral("italic"),
                                  QStringLiteral("underline"),   QStringLiteral("text_color")};
    return keys;
}

inline QFont fontFromProperties(const QJsonObject& props, QFont base)
{
    const QString family = props.value(QStringLiteral("font_family")).toString();
    if (!family.isEmpty())
        base.setFamily(family);
    const double size = props.value(QStringLiteral("font_size")).toDouble(0.0);
    if (size > 0.0)
        base.setPointSizeF(qBound(4.0, size, 144.0));
    base.setBold(props.value(QStringLiteral("bold")).toBool(false));
    base.setItalic(props.value(QStringLiteral("italic")).toBool(false));
    base.setUnderline(props.value(QStringLiteral("underline")).toBool(false));
    return base;
}

inline QColor textColorFromProperties(const QJsonObject& props, const QColor& fallback)
{
    const QColor c = QColor::fromString(props.value(QStringLiteral("text_color")).toString());
    return c.isValid() ? c : fallback;
}

} // namespace visio
