#pragma once
// Validation rules editor (team-wide rules, form-based):
//   RulesDialog   - list of rules: enable/disable, New, Edit, Duplicate, Delete,
//                   Undo/Redo (RuleHistory: refuses to overwrite newer edits)
//   RuleEditDialog - one rule: name, kind (with description), severity and the
//                   kind's fields (property pickers offer keys used in the diagram)

#include "model/ValidationRules.h"

#include <QDialog>
#include <QHash>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace visio {

class RuleEditDialog : public QDialog {
    Q_OBJECT
public:
    RuleEditDialog(const ValidationRule& rule, const QStringList& shapeKeys, const QStringList& linkKeys,
                   QWidget* parent = nullptr);
    ValidationRule rule() const;
    void accept() override;

private:
    void rebuildParams();

    ValidationRule m_rule;
    QStringList m_shapeKeys, m_linkKeys;
    QLineEdit* m_name = nullptr;
    QComboBox* m_kind = nullptr;
    QLabel* m_description = nullptr;
    QComboBox* m_severity = nullptr;
    QCheckBox* m_enabled = nullptr;
    QFormLayout* m_params = nullptr;
    QWidget* m_paramsBox = nullptr;
    QHash<QString, QWidget*> m_fields; // param key -> editor
};

class RulesDialog : public QDialog {
    Q_OBJECT
public:
    RulesDialog(RuleSet* rules, RuleHistory* history, const QStringList& shapeKeys, const QStringList& linkKeys,
                QWidget* parent = nullptr);

private:
    void rebuild();
    QString currentId() const;
    void newRule();
    void editRule();
    void duplicateRule();
    void deleteRule();
    void updateButtons();

    RuleSet* m_rules = nullptr;       // not owned
    RuleHistory* m_history = nullptr; // not owned
    QStringList m_shapeKeys, m_linkKeys;
    QTreeWidget* m_list = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_edit = nullptr;
    QPushButton* m_duplicate = nullptr;
    QPushButton* m_delete = nullptr;
    QPushButton* m_undo = nullptr;
    QPushButton* m_redo = nullptr;
    bool m_rebuilding = false;
};

} // namespace visio
