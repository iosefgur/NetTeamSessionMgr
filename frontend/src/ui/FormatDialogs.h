#pragma once
// Format dialogs for the selection:
//   FontDialog       font family / size / bold / italic / underline / colour
//                    (shapes and connector labels, canvas/TextStyle.h keys)
//   ConnectorDialog  label, routing style, line colour / weight / dashes, arrows
//                    (VisioEdgeItem property keys)
// Both are initialised from the first selected object and return only the
// properties the user actually changed, so applying them to a mixed selection
// does not overwrite the untouched attributes of the other objects.

#include <QColor>
#include <QDialog>
#include <QJsonObject>
#include <QPushButton>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QLineEdit;

namespace visio {

// Push button showing a colour swatch; click opens QColorDialog.
class ColorButton : public QPushButton {
    Q_OBJECT
public:
    explicit ColorButton(const QColor& color, QWidget* parent = nullptr);
    QColor color() const { return m_color; }
    void setColor(const QColor& c);

signals:
    void colorChanged(const QColor& c);

private:
    QColor m_color;
};

class FontDialog : public QDialog {
    Q_OBJECT
public:
    FontDialog(const QJsonObject& current, QWidget* parent = nullptr);
    QJsonObject changes() const;

private:
    QJsonObject values() const;
    void updatePreview();

    QJsonObject m_initial;
    QFontComboBox* m_family = nullptr;
    QDoubleSpinBox* m_size = nullptr;
    QCheckBox* m_bold = nullptr;
    QCheckBox* m_italic = nullptr;
    QCheckBox* m_underline = nullptr;
    ColorButton* m_color = nullptr;
    QLabel* m_preview = nullptr;
};

class ConnectorDialog : public QDialog {
    Q_OBJECT
public:
    ConnectorDialog(const QJsonObject& current, QWidget* parent = nullptr);
    QJsonObject changes() const;

    static QString arrowTitle(const QString& kind);
    static QString routingTitle(const QString& style);

private:
    QJsonObject values() const;

    QJsonObject m_initial;
    QLineEdit* m_label = nullptr;
    QComboBox* m_routing = nullptr;
    ColorButton* m_lineColor = nullptr;
    QDoubleSpinBox* m_width = nullptr;
    QComboBox* m_pattern = nullptr;
    QComboBox* m_beginArrow = nullptr;
    QComboBox* m_endArrow = nullptr;
};

} // namespace visio
