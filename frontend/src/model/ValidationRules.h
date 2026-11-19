#pragma once
// Team-wide network validation rules (protocol v1.6, see the sync-protocol skill).
// The server stores them (RULES_GET / RULE_UPSERT / RULE_DELETE -> RULES); every
// client evaluates them locally (model/Validator) for the Problems pane.
//
// A rule = kind + severity + kind-specific params (form-based, no expression
// language). Kinds and their params are described by ruleKinds() for the editor.

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUndoCommand>
#include <QVector>

class QUndoStack;

namespace visio {

class SyncClient;

struct ValidationRule {
    QString id;
    QString name;
    QString kind;     // see ruleKinds()
    QString severity = QStringLiteral("warning"); // error | warning | info
    bool enabled = true;
    QJsonObject params;
    int sortOrder = 0;
    int version = 0;  // server version (0 = not stored yet)
    QString updatedBy;

    static ValidationRule fromJson(const QJsonObject& o);
    QJsonObject toJson() const; // wire form for RULE_UPSERT (no version)
};

// Editor metadata of one rule kind.
struct RuleParam {
    QString key;        // in ValidationRule::params
    QString label;
    QString type;       // "property" | "link_property" | "shapes" | "text" | "number" | "bool" | "preset"
    QString help;
    QJsonValue fallback;
};
struct RuleKindInfo {
    QString kind;
    QString title;
    QString description;
    bool connection = false; // checks connectors (else shapes)
    QVector<RuleParam> params;
};
const QVector<RuleKindInfo>& ruleKinds();
const RuleKindInfo* ruleKind(const QString& kind);
// Named patterns for the "pattern" kind.
QStringList patternPresets(); // ipv4, ipv4_cidr, hostname, mac, interface
QString presetRegex(const QString& preset);

// Mirror of the server's rule list.
class RuleSet : public QObject {
    Q_OBJECT
public:
    explicit RuleSet(QObject* parent = nullptr);
    const QVector<ValidationRule>& rules() const { return m_rules; }
    const ValidationRule* rule(const QString& id) const;
    int nextSortOrder() const;
    bool loaded() const { return m_loaded; }

public slots:
    void setFromJson(const QJsonArray& rules);

signals:
    void changed();

private:
    QVector<ValidationRule> m_rules;
    bool m_loaded = false;
};

// One undoable rule change: before/after states ({} = absent).
class RuleCommand : public QUndoCommand {
public:
    RuleCommand(const QString& ruleId, const QJsonObject& before, const QJsonObject& after, const QString& text);
    QString ruleId() const { return m_id; }
    QJsonObject before() const { return m_before; }
    QJsonObject after() const { return m_after; }
    void setBefore(const QJsonObject& s) { m_before = s; }
    void setAfter(const QJsonObject& s) { m_after = s; }
    void undo() override {} // applied through the server (RuleHistory)
    void redo() override {}

private:
    QString m_id;
    QJsonObject m_before, m_after;
};

// Separate undo history for rule edits. A step is sent only if the rule still
// looks like the step left it (and the server checks the version), so undo never
// overwrites a newer edit made by someone else.
class RuleHistory : public QObject {
    Q_OBJECT
public:
    RuleHistory(RuleSet* rules, SyncClient* sync, QObject* parent = nullptr);

    QJsonObject state(const QString& ruleId) const; // comparable form; {} if absent
    void submit(RuleCommand* cmd);                    // takes ownership
    bool canUndo() const;
    bool canRedo() const;
    QString undoText() const;
    QString redoText() const;
    bool busy() const { return m_busy; }
    QUndoStack* stack() const { return m_stack; }

public slots:
    void undo();
    void redo();

signals:
    void statusMessage(const QString& message, int timeoutMs);
    void availabilityChanged();

private:
    enum class Step { Do, Undo, Redo };
    void run(RuleCommand* cmd, Step step);

    RuleSet* m_rules = nullptr;   // not owned
    SyncClient* m_sync = nullptr; // not owned
    QUndoStack* m_stack = nullptr;
    bool m_busy = false;
};

} // namespace visio
