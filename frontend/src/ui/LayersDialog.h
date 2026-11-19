#pragma once
// Layer Properties of the current page (Visio-like): one row per layer with
// Visible / Print / Lock check boxes, a colour, the active-layer choice and the
// number of objects on it; New / Rename / Remove. The caller applies the result as
// one undoable page change; the active layer is a local, per-user setting.
//
// AssignLayerDialog: which layers the selected objects are on (a partially
// checked layer = some of them; left as is).

#include "model/Pages.h"

#include <QDialog>
#include <QHash>

class QListWidget;
class QPushButton;
class QTableWidget;

namespace visio {

class LayersDialog : public QDialog {
    Q_OBJECT
public:
    // counts: layer id -> number of objects on it
    LayersDialog(const Page& page, const QString& activeLayer, const QHash<QString, int>& counts,
                 QWidget* parent = nullptr);
    QVector<Layer> layers() const;
    QString activeLayer() const; // "" = none

    // For tests / scripting.
    QTableWidget* table() const { return m_table; }
    void addLayer(const QString& name);
    void removeRow(int row);

private:
    void addRow(const Layer& layer, int count);
    void updateButtons();

    QTableWidget* m_table = nullptr;
    QPushButton* m_rename = nullptr;
    QPushButton* m_remove = nullptr;
    QHash<int, QString> m_colors; // row -> "#RRGGBB"
};

class AssignLayerDialog : public QDialog {
    Q_OBJECT
public:
    // state: layer id -> Qt::Checked (all selected objects) / PartiallyChecked / Unchecked
    AssignLayerDialog(const Page& page, const QHash<QString, Qt::CheckState>& state, QWidget* parent = nullptr);
    QHash<QString, Qt::CheckState> state() const;
    QListWidget* list() const { return m_list; }

    // New layers of an object: checked ones added, unchecked ones removed,
    // partially checked ones left as they were.
    static QStringList apply(const QStringList& current, const QHash<QString, Qt::CheckState>& state);

private:
    QListWidget* m_list = nullptr;
};

} // namespace visio
