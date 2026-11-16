#pragma once
// "Find" pane: searches shapes and connectors by name and properties
// (model/ObjectSearch). Every hit is outlined on the canvas; typing selects all
// hits so ribbon formatting applies to them at once. Clicking a result selects
// and scrolls to it, double-click / Enter on a result opens its editor.

#include <QStringList>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace visio {

class VisioScene;

class FindPane : public QWidget {
    Q_OBJECT
public:
    explicit FindPane(VisioScene* scene, QWidget* parent = nullptr);

    void focusSearch(); // focus + select the query text
    QStringList hitIds() const { return m_hitIds; }

public slots:
    void refresh(); // re-run the current query (objects changed); keeps the current row

signals:
    void hitsChanged(const QStringList& ids);                // for the canvas outline
    void selectRequested(const QStringList& ids, bool scrollTo); // select these objects
    // Open the editor for `field` of object `id` ("name", "data.<key>...", or another property).
    void editRequested(const QString& id, const QString& field);

private:
    void run(bool selectHits);
    void onCurrentChanged(QTreeWidgetItem* item);
    void onActivated(QTreeWidgetItem* item);

    VisioScene* m_scene = nullptr; // not owned
    QLineEdit* m_query = nullptr;
    QCheckBox* m_shapes = nullptr;
    QCheckBox* m_connectors = nullptr;
    QCheckBox* m_names = nullptr;
    QCheckBox* m_properties = nullptr;
    QCheckBox* m_matchCase = nullptr;
    QTreeWidget* m_results = nullptr;
    QLabel* m_summary = nullptr;
    QTimer* m_debounce = nullptr;
    QStringList m_hitIds;
};

} // namespace visio
