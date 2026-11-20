#pragma once
// Data Graphics of the current page (Visio "Data Graphics"): a list of items, each
// showing one Shape Data key on the shapes - a text callout, a fill colour by value,
// a status icon by value or a data bar - plus whether the page shows a legend.
// The caller saves the result as one undoable, team-shared page change.

#include "model/DataGraphics.h"

#include <QDialog>
#include <QHash>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace visio {

class DataGraphicsDialog : public QDialog {
    Q_OBJECT
public:
    // keys: data keys used in the diagram; values: key -> distinct values (for "Fill from diagram")
    DataGraphicsDialog(const DataGraphics& graphics, const QStringList& keys,
                       const QHash<QString, QStringList>& values, QWidget* parent = nullptr);
    DataGraphics graphics() const;

    // For tests / scripting.
    void addItem(GraphicItem::Type type, const QString& key);
    void fillFromDiagram(); // the selected colour / icon item's table from the diagram's values
    QListWidget* list() const { return m_list; }
    QTableWidget* mapTable() const { return m_map; }

private:
    void showItem(int row);
    void storeItem(); // editor -> m_items[current]
    void refreshList();
    QString keysFallback() const; // a new item's property

    QVector<GraphicItem> m_items;
    QHash<QString, QStringList> m_values;
    int m_current = -1;
    bool m_loading = false;
    QListWidget* m_list = nullptr;
    QWidget* m_editor = nullptr;
    QComboBox* m_key = nullptr;
    QComboBox* m_position = nullptr;
    QCheckBox* m_showLabel = nullptr;
    QTableWidget* m_map = nullptr;
    QPushButton* m_fill = nullptr;
    QDoubleSpinBox* m_min = nullptr;
    QDoubleSpinBox* m_max = nullptr;
    QCheckBox* m_legend = nullptr;
};

} // namespace visio
