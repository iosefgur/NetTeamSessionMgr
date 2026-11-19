#pragma once
// Bulk Edit: set or remove one Shape Data / Connector Data value on many objects
// at once (e.g. every device the Problems pane lists as "Vendor missing").
// The caller applies the result as ONE undoable MultiPropertyCommand.
//
// With the team's validation rules, properties that have problems on the selected
// objects get a severity icon in the Property list (listed first, the worst one
// preselected); the chosen property's problems are shown, and the preview says how
// many of the objects the change fixes (the whole diagram is re-checked).

#include "model/Validator.h"

#include <QDialog>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QSet>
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
    BulkEditDialog(VisioScene* scene, const QStringList& ids, const QVector<ValidationRule>& rules = {},
                   QWidget* parent = nullptr);

    enum class Action { Set, Remove };
    Action action() const;
    QString key() const;
    QJsonValue value() const; // typed (text / number / yes-no)

    // New "data" of an object after the edit; == current data if unchanged.
    static QJsonObject applyTo(const QJsonObject& data, Action action, const QString& key, const QJsonValue& value);

    // Problems per property among the selected objects (key "" = not about one property).
    struct KeyProblems {
        QString severity;     // worst
        QSet<QString> objects; // selected objects with a problem on this key
        QStringList messages;  // distinct "message (rule)" lines, a few
    };
    const QMap<QString, KeyProblems>& problems() const { return m_problems; }
    QString problemText() const;  // the chosen property's problems ("" = none)
    QString previewText() const;
    void setKey(const QString& key); // for tests

    void accept() override;

private:
    void updatePreview();
    void updateProblemText();
    QMap<QString, KeyProblems> collect(const QVector<ValidationIssue>& issues) const;

    VisioScene* m_scene = nullptr;
    QStringList m_ids;
    QSet<QString> m_idSet;
    QVector<ValidationRule> m_rules;
    GraphView m_graph;
    QHash<QString, int> m_nodeIndex, m_edgeIndex; // selected id -> index in m_graph
    QMap<QString, KeyProblems> m_problems;
    QComboBox* m_key = nullptr;
    QRadioButton* m_set = nullptr;
    QRadioButton* m_remove = nullptr;
    QLineEdit* m_value = nullptr;
    QComboBox* m_type = nullptr;
    QLabel* m_problemLabel = nullptr;
    QLabel* m_preview = nullptr;
};

} // namespace visio
