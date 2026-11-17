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

signals:
    void edited(); // any user change (cell edit, type change, add, remove)

private:
    void addRow(const QString& name, const QJsonValue& value);
    void addEmptyRow();
    void removeSelectedRows();
    void emitEdited();

    QTableWidget* m_table = nullptr;
    QToolButton* m_add = nullptr;
    QToolButton* m_remove = nullptr;
    bool m_loading = false;
    bool m_readOnly = false;
};

} // namespace visio
