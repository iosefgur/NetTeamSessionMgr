#pragma once
// Default Shape Data of a network node (NODE shapes; not containers, not connectors).
//
// Every node offers these properties even if they were never set: they are
// added when a shape is dropped, and shown (with their default value) in the
// Shape Data menu / table of older nodes that lack them. They are stored in
// properties.data like any other Shape Data, so the wire protocol is unchanged.
//
//   vendor      Text    manufacturer, e.g. "Cisco"
//   type        Text    device type / model, e.g. "Core switch"
//   ports       Text    port list, e.g. "Gi1/0/1-48"
//   port_count  Number  number of ports
//   speed       Text    port speed, e.g. "10 Gbps"
//   sfp         Text    SFP slots / modules, e.g. "4x SFP+"

#include <QJsonObject>
#include <QStringList>

#include <algorithm>

namespace visio {

inline const QString kDataVendor = QStringLiteral("vendor");
inline const QString kDataType = QStringLiteral("type");
inline const QString kDataPorts = QStringLiteral("ports");
inline const QString kDataPortCount = QStringLiteral("port_count");
inline const QString kDataSpeed = QStringLiteral("speed");
inline const QString kDataSfp = QStringLiteral("sfp");

// Display order of the default properties.
inline QStringList defaultNodeDataKeys()
{
    return {kDataVendor, kDataType, kDataPorts, kDataPortCount, kDataSpeed, kDataSfp};
}

inline QJsonObject defaultNodeData()
{
    return QJsonObject{{kDataVendor, QString()}, {kDataType, QString()}, {kDataPorts, QString()},
                       {kDataPortCount, 0},      {kDataSpeed, QString()}, {kDataSfp, QString()}};
}

// `data` completed with the default properties it lacks (existing values win).
inline QJsonObject withDefaultNodeData(const QJsonObject& data)
{
    QJsonObject out = defaultNodeData();
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        out.insert(it.key(), it.value());
    return out;
}

// ---- Connector Data (per link): interface at each end, link speed, VLAN ----
inline const QString kLinkSourceInterface = QStringLiteral("source_interface");
inline const QString kLinkTargetInterface = QStringLiteral("target_interface");
inline const QString kLinkSpeed = QStringLiteral("speed");
inline const QString kLinkVlan = QStringLiteral("vlan");

inline QStringList defaultConnectorDataKeys()
{
    return {kLinkSourceInterface, kLinkTargetInterface, kLinkSpeed, kLinkVlan};
}

inline QJsonObject defaultConnectorData()
{
    return QJsonObject{{kLinkSourceInterface, QString()}, {kLinkTargetInterface, QString()},
                       {kLinkSpeed, QString()},           {kLinkVlan, QString()}};
}

inline QJsonObject withDefaultConnectorData(const QJsonObject& data)
{
    QJsonObject out = defaultConnectorData();
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        out.insert(it.key(), it.value());
    return out;
}

// Keys of `data` for display: default properties first (in their order), then the rest A-Z.
inline QStringList orderedDataKeys(const QJsonObject& data)
{
    QStringList keys;
    for (const QString& k : defaultNodeDataKeys())
        if (data.contains(k))
            keys.append(k);
    QStringList rest;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        if (!keys.contains(it.key()))
            rest.append(it.key());
    std::sort(rest.begin(), rest.end());
    return keys + rest;
}

} // namespace visio
