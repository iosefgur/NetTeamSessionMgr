#pragma once
// Editable key/value table (Name | Type | Value) with Add / Remove buttons.
// Used for stencil item properties and for a shape's "Shape Data".
// Values are typed: Text -> JSON string, Number -> JSON number, Yes/No -> JSON bool.

#include <QJsonObject>
#include <QStringList>
#include <QWidget>

class QTableWidget;
class QToolButton;

namespace visio {

class PropertyTable : public QWidget {
    Q_OBJECT
public:
    explicit PropertyTable(QWidget* parent = nullptr);

    // Does not emit edited(). Rows follow `keyOrder` (keys not listed go after, A-Z).
    void setProperties(const QJsonObject& props, const QStringList& keyOrder = {});
    QJsonObject properties() const;               // rows with an empty name are skipped
    void setReadOnly(bool readOnly);

    // Validation problems: a severity icon and a tooltip on the Name cell of these
    // keys (rows of other keys are cleared). Kept when rows are renamed / re-set.
    struct RowMarker {
        QString severity; // error | warning | info
        QString tip;
    };
    void setRowMarkers(const QHash<QString, RowMarker>& markers);
    QString rowMarkerSeverity(const QString& key) const; // "" = no marker (for tests)

signals:
    void edited(); // any user change (cell edit, type change, add, remove)

private:
    void addRow(const QString& name, const QJsonValue& value);
    void addEmptyRow();
    void removeSelectedRows();
    void emitEdited();
    void applyMarkers();

    QTableWidget* m_table = nullptr;
    QToolButton* m_add = nullptr;
    QToolButton* m_remove = nullptr;
    QHash<QString, RowMarker> m_markers;
    bool m_loading = false;
    bool m_readOnly = false;
};

} // namespace visio
