#pragma once
// Add / edit one stencil item: name, shape, default size, default style and
// its custom properties (which become the dropped shape's Shape Data).

#include "model/StencilLibrary.h"

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QToolButton;

namespace visio {

class PropertyTable;

class StencilItemDialog : public QDialog {
    Q_OBJECT
public:
    StencilItemDialog(const StencilItem& item, const QVector<StencilCategory>& categories, QWidget* parent = nullptr);
    StencilItem result() const;

    static QIcon shapeIcon(const QString& shape);
    static QString shapeTitle(const QString& shape);

private:
    void pickColor(QToolButton* button, const char* key, const QString& title);
    void refreshColorButton(QToolButton* button, const char* key);
    void accept() override;

    StencilItem m_item;
    QLineEdit* m_name = nullptr;
    QComboBox* m_category = nullptr;
    QComboBox* m_shape = nullptr;
    QDoubleSpinBox* m_width = nullptr;
    QDoubleSpinBox* m_height = nullptr;
    QToolButton* m_fill = nullptr;
    QToolButton* m_line = nullptr;
    QToolButton* m_text = nullptr;
    PropertyTable* m_props = nullptr;
};

} // namespace visio
