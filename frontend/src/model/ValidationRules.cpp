#include "model/ValidationRules.h"

#include "net/SyncClient.h"

#include <QUndoStack>

#include <algorithm>

namespace visio {

// ---------------------------------------------------------------------------
// Rule records
// ---------------------------------------------------------------------------

ValidationRule ValidationRule::fromJson(const QJsonObject& o)
{
    ValidationRule r;
    r.id = o.value(QStringLiteral("id")).toString();
    r.name = o.value(QStringLiteral("name")).toString();
    r.kind = o.value(QStringLiteral("kind")).toString();
    r.severity = o.value(QStringLiteral("severity")).toString(QStringLiteral("warning"));
    r.enabled = o.value(QStringLiteral("enabled")).toBool(true);
    r.params = o.value(QStringLiteral("params")).toObject();
    r.sortOrder = o.value(QStringLiteral("sort_order")).toInt();
    r.version = o.value(QStringLiteral("version")).toInt();
    r.updatedBy = o.value(QStringLiteral("updated_by")).toString();
    return r;
}

QJsonObject ValidationRule::toJson() const
{
    return QJsonObject{{QStringLiteral("id"), id},           {QStringLiteral("name"), name},
                       {QStringLiteral("kind"), kind},       {QStringLiteral("severity"), severity},
                       {QStringLiteral("enabled"), enabled}, {QStringLiteral("params"), params},
                       {QStringLiteral("sort_order"), sortOrder}};
}

const QVector<RuleKindInfo>& ruleKinds()
{
    static const QVector<RuleKindInfo> kinds = [] {
        const RuleParam appliesTo{QStringLiteral("applies_to"), QObject::tr("Applies to"), QStringLiteral("shapes"),
                                  QObject::tr("Shape kinds checked (none ticked = every shape except containers)"),
                                  QJsonArray()};
        auto prop = [](const QString& key, const QString& label, const QString& def, bool link = false) {
            return RuleParam{key, label, link ? QStringLiteral("link_property") : QStringLiteral("property"),
                             link ? QObject::tr("A Connector Data key") : QObject::tr("A Shape Data key"), def};
        };
        return QVector<RuleKindInfo>{
            {QStringLiteral("unconnected"), QObject::tr("Shape is not connected"),
             QObject::tr("The shape has no connections at all."), false, {appliesTo}},
            {QStringLiteral("required"), QObject::tr("Property must not be empty"),
             QObject::tr("A Shape Data value must be filled in."), false,
             {prop(QStringLiteral("property"), QObject::tr("Property"), QStringLiteral("vendor")), appliesTo}},
            {QStringLiteral("pattern"), QObject::tr("Property must match a format"),
             QObject::tr("A Shape Data value must match a format (IPv4, host name, MAC, ...) or your own regular "
                         "expression."),
             false,
             {prop(QStringLiteral("property"), QObject::tr("Property"), QStringLiteral("ip_address")),
              {QStringLiteral("preset"), QObject::tr("Format"), QStringLiteral("preset"),
               QObject::tr("A named format, or 'custom' to use the pattern below"), QStringLiteral("ipv4")},
              {QStringLiteral("pattern"), QObject::tr("Custom pattern"), QStringLiteral("text"),
               QObject::tr("Regular expression (whole value), used when the format is 'custom'"), QString()},
              {QStringLiteral("allow_empty"), QObject::tr("Empty is OK"), QStringLiteral("bool"),
               QObject::tr("Only check filled-in values"), true},
              appliesTo}},
            {QStringLiteral("port_capacity"), QObject::tr("Not more connections than ports"),
             QObject::tr("The number of connections must not exceed the shape's port count."), false,
             {prop(QStringLiteral("property"), QObject::tr("Port count property"), QStringLiteral("port_count")),
              appliesTo}},
            {QStringLiteral("unique"), QObject::tr("Property must be unique"),
             QObject::tr("No two shapes may have the same value (e.g. IP address, host name)."), false,
             {prop(QStringLiteral("property"), QObject::tr("Property"), QStringLiteral("ip_address")),
              {QStringLiteral("ignore_case"), QObject::tr("Ignore case"), QStringLiteral("bool"), QString(), false},
              appliesTo}},
            {QStringLiteral("ends_equal"), QObject::tr("Both ends must have the same value"),
             QObject::tr("For every connector, a Shape Data value must be equal on the two connected shapes "
                         "(e.g. speed, SFP type)."),
             true,
             {prop(QStringLiteral("property"), QObject::tr("Property"), QStringLiteral("speed")),
              {QStringLiteral("ignore_empty"), QObject::tr("Skip if a value is missing"), QStringLiteral("bool"),
               QString(), true}}},
            {QStringLiteral("same_subnet"), QObject::tr("Both ends in the same subnet"),
             QObject::tr("The IPv4 addresses of the two connected shapes must be in the same subnet. "
                         "A value like 10.0.0.1/30 uses its own prefix."),
             true,
             {prop(QStringLiteral("property"), QObject::tr("IP property"), QStringLiteral("ip_address")),
              {QStringLiteral("prefix"), QObject::tr("Default prefix length"), QStringLiteral("number"),
               QObject::tr("Used when the address has no /n (0-32)"), 24}}},
            {QStringLiteral("link_matches_ends"), QObject::tr("Connector value matches the shapes"),
             QObject::tr("A Connector Data value (e.g. link speed) must equal the same Shape Data value of both "
                         "connected shapes."),
             true,
             {prop(QStringLiteral("link_property"), QObject::tr("Connector property"), QStringLiteral("speed"), true),
              prop(QStringLiteral("device_property"), QObject::tr("Shape property"), QStringLiteral("speed"))}},
            {QStringLiteral("interface_unique"), QObject::tr("Interface used only once"),
             QObject::tr("A shape's interface (Connector Data source_interface / target_interface) may be used by "
                         "one connector only."),
             true, {}},
            {QStringLiteral("link_required"), QObject::tr("Connector value must not be empty"),
             QObject::tr("A Connector Data value must be filled in (e.g. vlan, source_interface)."), true,
             {prop(QStringLiteral("property"), QObject::tr("Connector property"), QStringLiteral("vlan"), true)}},
        };
    }();
    return kinds;
}

const RuleKindInfo* ruleKind(const QString& kind)
{
    for (const RuleKindInfo& k : ruleKinds())
        if (k.kind == kind)
            return &k;
    return nullptr;
}

QStringList patternPresets()
{
    return {QStringLiteral("ipv4"), QStringLiteral("ipv4_cidr"), QStringLiteral("hostname"), QStringLiteral("mac"),
            QStringLiteral("interface"), QStringLiteral("custom")};
}

QString presetRegex(const QString& preset)
{
    static const QString octet = QStringLiteral("(25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)");
    const QString ip = QStringLiteral("%1(\\.%1){3}").arg(octet);
    if (preset == QLatin1String("ipv4"))
        return ip + QStringLiteral("(/(3[0-2]|[12]?\\d))?"); // a prefix is allowed
    if (preset == QLatin1String("ipv4_cidr"))
        return ip + QStringLiteral("/(3[0-2]|[12]?\\d)");
    if (preset == QLatin1String("hostname"))
        return QStringLiteral("(?=.{1,253}$)[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
                              "(\\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*");
    if (preset == QLatin1String("mac"))
        return QStringLiteral("([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}|([0-9A-Fa-f]{4}\\.){2}[0-9A-Fa-f]{4}");
    if (preset == QLatin1String("interface"))
        return QStringLiteral("[A-Za-z][A-Za-z\\-]*\\s?\\d+(/\\d+)*(\\.\\d+)?");
    return {};
}

RuleSet::RuleSet(QObject* parent)
    : QObject(parent)
{
}

const ValidationRule* RuleSet::rule(const QString& id) const
{
    for (const ValidationRule& r : m_rules)
        if (r.id == id)
            return &r;
    return nullptr;
}

int RuleSet::nextSortOrder() const
{
    int m = -1;
    for (const ValidationRule& r : m_rules)
        m = std::max(m, r.sortOrder);
    return m + 1;
}

void RuleSet::setFromJson(const QJsonArray& rules)
{
    m_rules.clear();
    for (const QJsonValue& v : rules)
        m_rules.append(ValidationRule::fromJson(v.toObject()));
    m_loaded = true;
    emit changed();
}

// ---------------------------------------------------------------------------
// Undo history
// ---------------------------------------------------------------------------

RuleCommand::RuleCommand(const QString& ruleId, const QJsonObject& before, const QJsonObject& after,
                         const QString& text)
    : m_id(ruleId)
    , m_before(before)
    , m_after(after)
{
    setText(text);
}

RuleHistory::RuleHistory(RuleSet* rules, SyncClient* sync, QObject* parent)
    : QObject(parent)
    , m_rules(rules)
    , m_sync(sync)
    , m_stack(new QUndoStack(this))
{
    connect(m_stack, &QUndoStack::indexChanged, this, &RuleHistory::availabilityChanged);
}

QJsonObject RuleHistory::state(const QString& ruleId) const
{
    const ValidationRule* r = m_rules->rule(ruleId);
    return r ? r->toJson() : QJsonObject();
}

bool RuleHistory::canUndo() const { return !m_busy && m_stack->canUndo(); }
bool RuleHistory::canRedo() const { return !m_busy && m_stack->canRedo(); }
QString RuleHistory::undoText() const { return m_stack->undoText(); }
QString RuleHistory::redoText() const { return m_stack->redoText(); }

void RuleHistory::submit(RuleCommand* cmd)
{
    if (cmd)
        run(cmd, Step::Do);
}

void RuleHistory::undo()
{
    if (canUndo())
        run(static_cast<RuleCommand*>(const_cast<QUndoCommand*>(m_stack->command(m_stack->index() - 1))), Step::Undo);
}

void RuleHistory::redo()
{
    if (canRedo())
        run(static_cast<RuleCommand*>(const_cast<QUndoCommand*>(m_stack->command(m_stack->index()))), Step::Redo);
}

void RuleHistory::run(RuleCommand* cmd, Step step)
{
    const QString verb = step == Step::Undo   ? tr("Undo %1").arg(cmd->text())
                         : step == Step::Redo ? tr("Redo %1").arg(cmd->text())
                                              : cmd->text();
    auto abort = [this, cmd, step, verb](const QString& why) {
        emit statusMessage(tr("Not saved: %1 (%2)").arg(verb, why), 7000);
        if (step == Step::Do)
            delete cmd;
    };
    if (m_busy) {
        abort(tr("another rule change is still in progress"));
        return;
    }
    const QJsonObject from = step == Step::Undo ? cmd->after() : cmd->before();
    const QJsonObject to = step == Step::Undo ? cmd->before() : cmd->after();
    if (state(cmd->ruleId()) != from) {
        abort(step == Step::Do ? tr("the rules changed meanwhile; please retry")
                               : tr("it was changed by someone else after this step"));
        return;
    }
    if (from == to) {
        if (step == Step::Do)
            delete cmd;
        return;
    }
    const ValidationRule* current = m_rules->rule(cmd->ruleId());
    QJsonObject msg;
    if (to.isEmpty()) {
        msg = {{QStringLiteral("action"), QStringLiteral("RULE_DELETE")},
               {QStringLiteral("id"), cmd->ruleId()},
               {QStringLiteral("expected_version"), current ? current->version : 0}};
    } else {
        msg = {{QStringLiteral("action"), QStringLiteral("RULE_UPSERT")},
               {QStringLiteral("rule"), to},
               {QStringLiteral("expected_version"), current ? current->version : 0}}; // 0: must not exist
    }
    m_busy = true;
    emit availabilityChanged();
    m_sync->sendRuleOp(msg, this, [this, cmd, step, abort, verb](const SyncClient::OpResult& r) {
        m_busy = false;
        if (!r.success) {
            abort(r.errorCode == QLatin1String("CONFLICT") ? tr("it was changed by someone else; rules reloaded")
                                                           : QStringLiteral("%1 %2").arg(r.errorCode, r.message));
            emit availabilityChanged();
            return;
        }
        const QJsonObject now = state(cmd->ruleId()); // the RULES reply already updated the model
        switch (step) {
        case Step::Do:
            cmd->setAfter(now);
            m_stack->push(cmd);
            break;
        case Step::Undo:
            cmd->setBefore(now);
            m_stack->undo();
            break;
        case Step::Redo:
            cmd->setAfter(now);
            m_stack->redo();
            break;
        }
        emit statusMessage(tr("Saved: %1").arg(verb), 4000);
        emit availabilityChanged();
    });
}

} // namespace visio
