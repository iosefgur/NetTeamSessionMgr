#pragma once
// Layer Properties of the current page (Visio-like): one row per layer with
// Visible / Print / Lock check boxes, a colour, the active-layer choice and the
// number of objects on it; New / Rename / Remove. The caller applies the result as
// one undoable page change; the active layer is a local, per-user setting.
// Each layer row expands to its members (shapes and connectors). Selecting a layer
// row, or some members, emits highlightRequested with those objects, so the window
// selects them on the drawing while the dialog is open.
//
// AssignLayerDialog: which layers the selected objects are on (a partially
// checked layer = some of them; left as is). New Layer... adds a layer to the
// page and ticks it.

#include "model/Pages.h"

#include <QDialog>
#include <QHash>
#include <QVector>

class QListWidget;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace visio {

struct LayerMember {
    QString id;
    QString name;
    bool connector = false;
};

class LayersDialog : public QDialog {
    Q_OBJECT
public:
    enum Column { kName, kVisible, kPrint, kLock, kColor, kActive, kCount, kColumns };

    // members: layer id -> the objects on it (in display order)
    LayersDialog(const Page& page, const QString& activeLayer, const QHash<QString, QVector<LayerMember>>& members,
                 QWidget* parent = nullptr);
    QVector<Layer> layers() const;
    QString activeLayer() const; // "" = none

    // For tests / scripting.
    QTreeWidget* tree() const { return m_tree; }
    QTreeWidgetItem* layerItem(int row) const;
    void addLayer(const QString& name);
    void removeRow(int row);
    QStringList highlighted() const; // the objects of the current selection

signals:
    // The selected layer rows (all their members) and member rows: show these objects.
    void highlightRequested(const QStringList& objectIds);
    // Any layer setting changed (Visible, Print, Lock, colour, name, new / removed layer):
    // the window previews layers() on the drawing at once; Cancel puts it back.
    void layersEdited();

private:
    QTreeWidgetItem* addRow(const Layer& layer);
    void fillMembers(QTreeWidgetItem* layerRow);
    void onSelectionChanged();
    void updateButtons();
    QTreeWidgetItem* currentLayerRow() const;

    QTreeWidget* m_tree = nullptr;
    QPushButton* m_rename = nullptr;
    QPushButton* m_remove = nullptr;
    QHash<QTreeWidgetItem*, QString> m_colors; // layer row -> "#RRGGBB"
    QHash<QString, QVector<LayerMember>> m_members;
};

class AssignLayerDialog : public QDialog {
    Q_OBJECT
public:
    // state: layer id -> Qt::Checked (all selected objects) / PartiallyChecked / Unchecked
    AssignLayerDialog(const Page& page, const QHash<QString, Qt::CheckState>& state, QWidget* parent = nullptr);
    QHash<QString, Qt::CheckState> state() const;
    QListWidget* list() const { return m_list; }
    // Layers made with New Layer... (to add to the page first); they are in state() too.
    QVector<Layer> newLayers() const { return m_new; }
    void addNewLayer(const QString& name); // as New Layer... does (tests)

    // New layers of an object: checked ones added, unchecked ones removed,
    // partially checked ones left as they were.
    static QStringList apply(const QStringList& current, const QHash<QString, Qt::CheckState>& state);

private:
    QListWidget* m_list = nullptr;
    QVector<Layer> m_new;
    QStringList m_names; // existing + new layer names (unique suggestions)
};

// A short random layer id (layers are stored in the page's JSON).
QString newLayerId();

} // namespace visio
