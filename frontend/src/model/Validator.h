#pragma once
// Network validation: evaluates ValidationRules against the diagram.
// Pure model code (no Qt widgets / scene) so it is easy to test; graphViewOf()
// builds the input from a VisioScene. Linear in the size of the diagram (hash
// maps per rule), so it re-runs in milliseconds on 6000+ objects.

#include "model/ValidationRules.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace visio {

class VisioScene;

struct GraphView {
    struct Node {
        QString id, label, shape;
        bool container = false;
        QJsonObject data; // Shape Data
    };
    struct Edge {
        QString id, label, source, target;
        QJsonObject data; // Connector Data
    };
    QVector<Node> nodes;
    QVector<Edge> edges;
};

GraphView graphViewOf(const VisioScene* scene);

struct ValidationIssue {
    QString ruleId;
    QString ruleName;
    QString severity;   // error | warning | info
    QString objectId;   // shape or connector with the problem ("" = the rule itself is broken)
    bool connector = false;
    QString message;    // human readable, e.g. "speed: 1 Gbps vs 10 Gbps"
    QStringList related; // other objects involved (duplicates, other end, ...)
};

QVector<ValidationIssue> validate(const GraphView& graph, const QVector<ValidationRule>& rules);

// Text of a Shape/Connector Data value ("" if missing); numbers without ".0".
QString dataText(const QJsonObject& data, const QString& key);

} // namespace visio
