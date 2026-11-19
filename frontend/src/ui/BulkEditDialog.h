#pragma once
// Bulk Edit: set or remove one Shape Data / Connector Data value on many objects
// at once (e.g. every device the Problems pane lists as "Vendor missing").
// The caller applies the result as ONE undoable MultiPropertyCommand.

#include <QDialog>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QRadioButton;

namespace visio {

class VisioScene;

class BulkEditDialog : public QDialog {
    Q_OBJECT
public:
    BulkEditDialog(VisioScene* scene, const QStringList& ids, QWidget* parent = nullptr);

    enum class Action { Set, Remove };
    Action action() const;
    QString key() const;
    QJsonValue value() const; // typed (text / number / yes-no)

    // New "data" of an object after the edit; == current data if unchanged.
    static QJsonObject applyTo(const QJsonObject& data, Action action, const QString& key, const QJsonValue& value);

    void accept() override;

private:
    void updatePreview();

    VisioScene* m_scene = nullptr;
    QStringList m_ids;
    QComboBox* m_key = nullptr;
    QRadioButton* m_set = nullptr;
    QRadioButton* m_remove = nullptr;
    QLineEdit* m_value = nullptr;
    QComboBox* m_type = nullptr;
    QLabel* m_preview = nullptr;
};

} // namespace visio
