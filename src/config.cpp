#include "smartlocker/config.hpp"

#include "smartlocker/device_spec.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#include <cmath>
#include <limits>

namespace smartlocker {

namespace {

bool jsonInt(const QJsonValue& value, int& out) {
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number
        || number < static_cast<double>(std::numeric_limits<int>::min())
        || number > static_cast<double>(std::numeric_limits<int>::max())) {
        return false;
    }
    out = static_cast<int>(number);
    return true;
}

QString normalizeMacOrError(const QString& raw, QString& error, const QString& context) {
    const auto mac = normalizeDeviceSpec(raw.trimmed().toStdString());
    if (!mac.has_value()) {
        error = QStringLiteral("%1 contains an invalid Bluetooth address: %2").arg(context, raw);
        return {};
    }
    return QString::fromStdString(*mac);
}

bool parseGroupsObject(const QJsonValue& value, QJsonObject& normalized, QString& error) {
    if (!value.isObject()) {
        error = QStringLiteral("policy.groups must be an object");
        return false;
    }
    const QJsonObject groups = value.toObject();
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        if (it.key().trimmed().isEmpty()) {
            error = QStringLiteral("policy group names must not be empty");
            return false;
        }
        if (!it.value().isArray()) {
            error = QStringLiteral("policy group '%1' must be an array of Bluetooth addresses").arg(it.key());
            return false;
        }
        QJsonArray devices;
        QSet<QString> seen;
        for (const QJsonValue& item : it.value().toArray()) {
            if (!item.isString()) {
                error = QStringLiteral("policy group '%1' must contain only address strings").arg(it.key());
                return false;
            }
            const QString mac = normalizeMacOrError(item.toString(), error, QStringLiteral("policy group '%1'").arg(it.key()));
            if (mac.isEmpty()) {
                return false;
            }
            if (!seen.contains(mac)) {
                seen.insert(mac);
                devices.append(mac);
            }
        }
        if (devices.isEmpty()) {
            error = QStringLiteral("policy group '%1' must not be empty").arg(it.key());
            return false;
        }
        normalized.insert(it.key(), devices);
    }
    return true;
}

void appendDeviceArray(const QJsonValue& value, QStringList& devices, QString& error, const QString& context) {
    if (!value.isArray()) {
        error = QStringLiteral("%1 must be an array of Bluetooth addresses").arg(context);
        return;
    }
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString()) {
            error = QStringLiteral("%1 must contain only address strings").arg(context);
            return;
        }
        const QString mac = normalizeMacOrError(item.toString(), error, context);
        if (mac.isEmpty()) {
            return;
        }
        if (!devices.contains(mac)) {
            devices.append(mac);
        }
    }
}

bool parseDeviceSettings(const QJsonValue& value, QMap<QString, QJsonValue>& flat, QString& error) {
    if (!value.isObject()) {
        error = QStringLiteral("deviceSettings must be an object");
        return false;
    }
    const QJsonObject settings = value.toObject();
    for (auto device = settings.constBegin(); device != settings.constEnd(); ++device) {
        const QString mac = normalizeMacOrError(device.key(), error, QStringLiteral("deviceSettings"));
        if (mac.isEmpty()) {
            return false;
        }
        if (!device.value().isObject()) {
            error = QStringLiteral("deviceSettings.%1 must be an object").arg(mac);
            return false;
        }
        const QJsonObject fields = device.value().toObject();
        for (auto field = fields.constBegin(); field != fields.constEnd(); ++field) {
            const QString key = QStringLiteral("deviceSettings.%1.%2").arg(mac, field.key());
            if (field.key() == QStringLiteral("enabled") || field.key() == QStringLiteral("bleEnabled")
                || field.key() == QStringLiteral("connectionEnabled")) {
                if (!field.value().isBool()) {
                    error = QStringLiteral("%1 must be a boolean").arg(key);
                    return false;
                }
            } else if (field.key() == QStringLiteral("rssiThreshold")
                       || field.key() == QStringLiteral("connectionRssiThreshold")) {
                int threshold = 0;
                if (!jsonInt(field.value(), threshold) || threshold < -100 || threshold > 0) {
                    error = QStringLiteral("%1 must be an integer within -100..0").arg(key);
                    return false;
                }
            } else if (field.key() == QStringLiteral("rssiHysteresis")) {
                int hysteresis = 0;
                if (!jsonInt(field.value(), hysteresis) || hysteresis <= 0) {
                    error = QStringLiteral("%1 must be a positive integer").arg(key);
                    return false;
                }
            } else if (field.key() == QStringLiteral("rssiSamples")) {
                int samples = 0;
                if (!jsonInt(field.value(), samples) || samples <= 0) {
                    error = QStringLiteral("%1 must be a positive integer").arg(key);
                    return false;
                }
            } else {
                error = QStringLiteral("%1 is not a supported device setting").arg(key);
                return false;
            }
            flat.insert(key, field.value());
        }
    }
    return true;
}

bool parsePositiveInt(const QJsonValue& value, int& out, const QString& context, QString& error) {
    if (!jsonInt(value, out) || out <= 0) {
        error = QStringLiteral("%1 must be a positive integer").arg(context);
        return false;
    }
    return true;
}

bool parseNonNegativeInt(const QJsonValue& value, int& out, const QString& context, QString& error) {
    if (!jsonInt(value, out) || out < 0) {
        error = QStringLiteral("%1 must be a non-negative integer").arg(context);
        return false;
    }
    return true;
}

struct MutableLayer {
    QMap<QString, QJsonValue> flat;
    QStringList devices;
};

bool parseLayerInternal(const QJsonObject& object, const QMap<QString, QJsonValue>& existing,
                        MutableLayer& layer, QString& error, const QString& prefix) {
    layer.flat = existing;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QString& key = it.key();
        const QJsonValue& value = it.value();
        if (key == QStringLiteral("strict") || key == QStringLiteral("lockWhenBluetoothOff")) {
            if (!value.isBool()) {
                error = QStringLiteral("%1%2 must be a boolean").arg(prefix, key);
                return false;
            }
            layer.flat.insert(key, value);
        } else if (key == QStringLiteral("awaySeconds") || key == QStringLiteral("resumeGraceSeconds")) {
            int number = 0;
            if (!parseNonNegativeInt(value, number, prefix + key, error)) {
                return false;
            }
            layer.flat.insert(key, number);
        } else if (key == QStringLiteral("snoozeSeconds")) {
            int number = 0;
            if (!parsePositiveInt(value, number, prefix + key, error)) {
                return false;
            }
            layer.flat.insert(key, number);
        } else if (key == QStringLiteral("adapter")) {
            if (!value.isString()) {
                error = QStringLiteral("%1adapter must be a string").arg(prefix);
                return false;
            }
            layer.flat.insert(key, value.toString());
        } else if (key == QStringLiteral("logLevel")) {
            if (!value.isString()) {
                error = QStringLiteral("%1logLevel must be a string").arg(prefix);
                return false;
            }
            const QString level = value.toString();
            if (level != QStringLiteral("debug") && level != QStringLiteral("info") && level != QStringLiteral("warning")
                && level != QStringLiteral("critical")) {
                error = QStringLiteral("%1logLevel must be debug, info, warning, or critical").arg(prefix);
                return false;
            }
            layer.flat.insert(key, level);
        } else if (key == QStringLiteral("policy")) {
            if (!value.isObject()) {
                error = QStringLiteral("%1policy must be an object").arg(prefix);
                return false;
            }
            const QJsonObject policy = value.toObject();
            for (auto field = policy.constBegin(); field != policy.constEnd(); ++field) {
                const QString fieldKey = QStringLiteral("policy.%1").arg(field.key());
                if (field.key() == QStringLiteral("mode")) {
                    if (!field.value().isString()
                        || (field.value().toString() != QStringLiteral("simple")
                            && field.value().toString() != QStringLiteral("advanced"))) {
                        error = QStringLiteral("%1%2 must be simple or advanced").arg(prefix, fieldKey);
                        return false;
                    }
                    layer.flat.insert(fieldKey, field.value());
                } else if (field.key() == QStringLiteral("minimumPresent")) {
                    int minimum = 0;
                    if (!parsePositiveInt(field.value(), minimum, prefix + fieldKey, error)) {
                        return false;
                    }
                    layer.flat.insert(fieldKey, minimum);
                } else if (field.key() == QStringLiteral("groups")) {
                    QJsonObject groups;
                    if (!parseGroupsObject(field.value(), groups, error)) {
                        error = prefix + error;
                        return false;
                    }
                    layer.flat.insert(fieldKey, groups);
                } else if (field.key() == QStringLiteral("expression")) {
                    layer.flat.insert(fieldKey, field.value());
                } else {
                    error = QStringLiteral("%1%2 is not a supported policy field").arg(prefix, fieldKey);
                    return false;
                }
            }
        } else if (key == QStringLiteral("notifications")) {
            if (!value.isObject()) {
                error = QStringLiteral("%1notifications must be an object").arg(prefix);
                return false;
            }
            const QJsonObject notifications = value.toObject();
            for (auto field = notifications.constBegin(); field != notifications.constEnd(); ++field) {
                const QString fieldKey = QStringLiteral("notifications.%1").arg(field.key());
                if (field.key() == QStringLiteral("enabled") || field.key() == QStringLiteral("snoozeAction")) {
                    if (!field.value().isBool()) {
                        error = QStringLiteral("%1%2 must be a boolean").arg(prefix, fieldKey);
                        return false;
                    }
                    layer.flat.insert(fieldKey, field.value());
                } else if (field.key() == QStringLiteral("leadSeconds")) {
                    int lead = 0;
                    if (!parseNonNegativeInt(field.value(), lead, prefix + fieldKey, error)) {
                        return false;
                    }
                    layer.flat.insert(fieldKey, lead);
                } else {
                    error = QStringLiteral("%1%2 is not a supported notification field").arg(prefix, fieldKey);
                    return false;
                }
            }
        } else if (key == QStringLiteral("startup")) {
            if (!value.isObject()) {
                error = QStringLiteral("%1startup must be an object").arg(prefix);
                return false;
            }
            const QJsonObject startup = value.toObject();
            for (auto field = startup.constBegin(); field != startup.constEnd(); ++field) {
                if (field.key() != QStringLiteral("mode")) {
                    error = QStringLiteral("%1startup.%2 is not supported").arg(prefix, field.key());
                    return false;
                }
                if (!field.value().isString()
                    || (field.value().toString() != QStringLiteral("wait")
                        && field.value().toString() != QStringLiteral("immediate"))) {
                    error = QStringLiteral("%1startup.mode must be wait or immediate").arg(prefix);
                    return false;
                }
                layer.flat.insert(QStringLiteral("startup.mode"), field.value());
            }
        } else if (key == QStringLiteral("devices")) {
            QStringList devices;
            appendDeviceArray(value, devices, error, prefix + QStringLiteral("devices"));
            if (!error.isEmpty()) {
                return false;
            }
            QJsonArray array;
            for (const QString& mac : devices) {
                array.append(mac);
            }
            layer.flat.insert(QStringLiteral("devices"), array);
        } else if (key == QStringLiteral("deviceSettings")) {
            if (!parseDeviceSettings(value, layer.flat, error)) {
                error = prefix + error;
                return false;
            }
        } else {
            error = QStringLiteral("%1%2 is not a supported configuration key").arg(prefix, key);
            return false;
        }
    }
    return true;
}

bool parseExpressionNode(const QJsonValue& value, PolicyExpression& expression, QString& error) {
    if (!value.isObject()) {
        error = QStringLiteral("policy expression nodes must be objects");
        return false;
    }
    const QJsonObject object = value.toObject();
    const bool hasDevice = object.contains(QStringLiteral("device"));
    const bool hasGroup = object.contains(QStringLiteral("group"));
    const bool hasAnd = object.contains(QStringLiteral("and"));
    const bool hasOr = object.contains(QStringLiteral("or"));
    const int kinds = static_cast<int>(hasDevice) + static_cast<int>(hasGroup) + static_cast<int>(hasAnd)
        + static_cast<int>(hasOr);
    if (kinds != 1) {
        error = QStringLiteral("policy expression node must have exactly one of device, group, and, or");
        return false;
    }
    if (hasDevice) {
        if (!object.value(QStringLiteral("device")).isString()) {
            error = QStringLiteral("policy expression device must be a string");
            return false;
        }
        expression = PolicyExpression::device(object.value(QStringLiteral("device")).toString().toStdString());
        return true;
    }
    if (hasGroup) {
        if (!object.value(QStringLiteral("group")).isString()) {
            error = QStringLiteral("policy expression group must be a string");
            return false;
        }
        expression = PolicyExpression::group(object.value(QStringLiteral("group")).toString().toStdString());
        return true;
    }
    const QString key = hasAnd ? QStringLiteral("and") : QStringLiteral("or");
    if (!object.value(key).isArray()) {
        error = QStringLiteral("policy expression %1 must be an array").arg(key);
        return false;
    }
    const QJsonArray children = object.value(key).toArray();
    if (children.isEmpty()) {
        error = QStringLiteral("policy expression %1 must not be empty").arg(key);
        return false;
    }
    std::vector<PolicyExpression> nodes;
    nodes.reserve(static_cast<std::size_t>(children.size()));
    for (const QJsonValue& child : children) {
        PolicyExpression node;
        if (!parseExpressionNode(child, node, error)) {
            return false;
        }
        nodes.push_back(std::move(node));
    }
    expression = hasAnd ? PolicyExpression::allOf(std::move(nodes)) : PolicyExpression::anyOf(std::move(nodes));
    return true;
}

void validateExpressionDevices(const PolicyExpression& expression, const QSet<QString>& devices,
                               const QJsonObject& groups, QString& error) {
    switch (expression.kind) {
    case PolicyExpression::Kind::Device:
        if (!devices.contains(QString::fromStdString(expression.name))) {
            error = QStringLiteral("policy expression references a device that is not configured: %1")
                        .arg(QString::fromStdString(expression.name));
        }
        return;
    case PolicyExpression::Kind::Group:
        if (!groups.contains(QString::fromStdString(expression.name))) {
            error = QStringLiteral("policy expression references an unknown group: %1")
                        .arg(QString::fromStdString(expression.name));
        }
        return;
    case PolicyExpression::Kind::And:
    case PolicyExpression::Kind::Or:
        for (const PolicyExpression& child : expression.children) {
            validateExpressionDevices(child, devices, groups, error);
            if (!error.isEmpty()) {
                return;
            }
        }
        return;
    }
}

QString keyValueString(const QMap<QString, QJsonValue>& flat, const QString& key, const QString& fallback) {
    return flat.value(key, QJsonValue(fallback)).toString(fallback);
}

int keyValueInt(const QMap<QString, QJsonValue>& flat, const QString& key, const int fallback) {
    const auto value = flat.constFind(key);
    if (value == flat.constEnd()) {
        return fallback;
    }
    int result = fallback;
    return jsonInt(value.value(), result) ? result : fallback;
}

bool keyValueBool(const QMap<QString, QJsonValue>& flat, const QString& key, const bool fallback) {
    const auto value = flat.constFind(key);
    if (value == flat.constEnd()) {
        return fallback;
    }
    return value.value().isBool() ? value.value().toBool() : fallback;
}

QJsonObject policyObjectFromFlat(const QMap<QString, QJsonValue>& flat, const int defaultMinimum) {
    QJsonObject policy;
    policy.insert(QStringLiteral("mode"), keyValueString(flat, QStringLiteral("policy.mode"), QStringLiteral("simple")));
    policy.insert(QStringLiteral("minimumPresent"),
                  keyValueInt(flat, QStringLiteral("policy.minimumPresent"), defaultMinimum));
    if (flat.contains(QStringLiteral("policy.groups"))) {
        policy.insert(QStringLiteral("groups"), flat.value(QStringLiteral("policy.groups")));
    }
    if (flat.contains(QStringLiteral("policy.expression"))) {
        policy.insert(QStringLiteral("expression"), flat.value(QStringLiteral("policy.expression")));
    }
    return policy;
}

QJsonObject nestedUserObject(const QMap<QString, QJsonValue>& flat) {
    QJsonObject root;
    QJsonObject policy;
    QJsonObject notifications;
    QJsonObject startup;
    QJsonObject deviceSettings;
    QJsonArray devices;
    for (auto it = flat.constBegin(); it != flat.constEnd(); ++it) {
        const QString& key = it.key();
        if (key == QStringLiteral("strict") || key == QStringLiteral("lockWhenBluetoothOff")
            || key == QStringLiteral("awaySeconds") || key == QStringLiteral("snoozeSeconds")
            || key == QStringLiteral("resumeGraceSeconds") || key == QStringLiteral("adapter")
            || key == QStringLiteral("logLevel")) {
            root.insert(key, it.value());
        } else if (key.startsWith(QStringLiteral("policy."))) {
            policy.insert(key.mid(7), it.value());
        } else if (key.startsWith(QStringLiteral("notifications."))) {
            notifications.insert(key.mid(14), it.value());
        } else if (key == QStringLiteral("startup.mode")) {
            startup.insert(QStringLiteral("mode"), it.value());
        } else if (key == QStringLiteral("devices")) {
            devices = it.value().toArray();
        } else if (key.startsWith(QStringLiteral("deviceSettings."))) {
            const QString rest = key.mid(15);
            const qsizetype dot = rest.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) {
                const QString mac = rest.left(dot);
                const QString field = rest.mid(dot + 1);
                QJsonObject device = deviceSettings.value(mac).toObject();
                device.insert(field, it.value());
                deviceSettings.insert(mac, device);
            }
        }
    }
    if (!policy.isEmpty()) root.insert(QStringLiteral("policy"), policy);
    if (!notifications.isEmpty()) root.insert(QStringLiteral("notifications"), notifications);
    if (!startup.isEmpty()) root.insert(QStringLiteral("startup"), startup);
    if (!devices.isEmpty()) root.insert(QStringLiteral("devices"), devices);
    if (!deviceSettings.isEmpty()) root.insert(QStringLiteral("deviceSettings"), deviceSettings);
    return root;
}

} // namespace

ConfigStore::ConfigStore(QString systemConfigPath, QString userConfigPath)
    : systemConfigPath_(std::move(systemConfigPath)), userConfigPath_(std::move(userConfigPath)) {}

bool ConfigStore::parseLayer(const QJsonObject& object, QMap<QString, QJsonValue>& flat, QString& error) const {
    MutableLayer layer;
    if (!parseLayerInternal(object, {}, layer, error, QString{})) {
        return false;
    }
    flat = std::move(layer.flat);
    return true;
}

bool ConfigStore::readJsonFile(const QString& path, QJsonObject& object, QString& error, bool& exists) const {
    exists = false;
    if (path.isEmpty()) {
        return true;
    }
    QFile file{path};
    if (!file.exists()) {
        return true;
    }
    exists = true;
    if (!file.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("cannot read configuration file %1: %2").arg(path, file.errorString());
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        error = QStringLiteral("invalid JSON in %1: %2").arg(path, parseError.errorString());
        return false;
    }
    if (!document.isObject()) {
        error = QStringLiteral("configuration file %1 must contain a JSON object").arg(path);
        return false;
    }
    object = document.object();
    return true;
}

bool ConfigStore::rebuildEffective(QString& error) {
    QMap<QString, QJsonValue> merged = cliFlat_;
    for (auto it = systemFlat_.constBegin(); it != systemFlat_.constEnd(); ++it) {
        merged.insert(it.key(), it.value());
    }
    const bool strict = systemFlat_.contains(QStringLiteral("strict"))
        ? systemFlat_.value(QStringLiteral("strict")).toBool()
        : keyValueBool(userFlat_, QStringLiteral("strict"), keyValueBool(cliFlat_, QStringLiteral("strict"), false));
    for (auto it = userFlat_.constBegin(); it != userFlat_.constEnd(); ++it) {
        if (strict && systemFlat_.contains(it.key())) {
            continue;
        }
        merged.insert(it.key(), it.value());
    }

    EffectiveConfig config;
    config.strict = strict;
    config.awaySeconds = keyValueInt(merged, QStringLiteral("awaySeconds"), 30);
    config.snoozeSeconds = keyValueInt(merged, QStringLiteral("snoozeSeconds"), 30);
    config.resumeGraceSeconds = keyValueInt(merged, QStringLiteral("resumeGraceSeconds"), 30);
    config.minimumPresent = keyValueInt(merged, QStringLiteral("policy.minimumPresent"), 1);
    config.policyMode = keyValueString(merged, QStringLiteral("policy.mode"), QStringLiteral("simple"));
    config.prelockNotify = keyValueBool(merged, QStringLiteral("notifications.enabled"), false);
    config.prelockLeadSeconds = keyValueInt(merged, QStringLiteral("notifications.leadSeconds"), 0);
    config.prelockSnoozeAction = keyValueBool(merged, QStringLiteral("notifications.snoozeAction"), false);
    config.startupMode = keyValueString(merged, QStringLiteral("startup.mode"), QStringLiteral("wait"));
    config.adapter = keyValueString(merged, QStringLiteral("adapter"), QString{});
    config.logLevel = keyValueString(merged, QStringLiteral("logLevel"), QStringLiteral("warning"));
    config.lockWhenBluetoothOff = keyValueBool(merged, QStringLiteral("lockWhenBluetoothOff"), false);

    QStringList devices;
    for (const auto* layer : {&cliFlat_, &systemFlat_, &userFlat_}) {
        const auto value = layer->constFind(QStringLiteral("devices"));
        if (value != layer->constEnd()) {
            appendDeviceArray(value.value(), devices, error, QStringLiteral("devices"));
            if (!error.isEmpty()) {
                return false;
            }
        }
    }
    QJsonArray mergedDevices;
    for (const QString& device : devices) {
        mergedDevices.append(device);
    }
    merged.insert(QStringLiteral("devices"), mergedDevices);
    config.declarativeDevices = devices;
    const QSet<QString> deviceSet{devices.constBegin(), devices.constEnd()};

    for (auto it = merged.constBegin(); it != merged.constEnd(); ++it) {
        if (!it.key().startsWith(QStringLiteral("deviceSettings."))) {
            continue;
        }
        const QString rest = it.key().mid(15);
        const qsizetype dot = rest.lastIndexOf(QLatin1Char('.'));
        if (dot <= 0) {
            continue;
        }
        const QString mac = rest.left(dot);
        const QString field = rest.mid(dot + 1);
        DeviceConfigLayer& layer = config.deviceSettings[mac];
        if (field == QStringLiteral("enabled")) {
            layer.enabled = it.value().toBool();
        } else if (field == QStringLiteral("bleEnabled")) {
            layer.bleEnabled = it.value().toBool();
        } else if (field == QStringLiteral("connectionEnabled")) {
            layer.connectionEnabled = it.value().toBool();
        } else if (field == QStringLiteral("rssiThreshold")) {
            layer.rssiThreshold = it.value().toInt();
        } else if (field == QStringLiteral("connectionRssiThreshold")) {
            layer.connectionRssiThreshold = it.value().toInt();
        } else if (field == QStringLiteral("rssiHysteresis")) {
            layer.rssiHysteresis = it.value().toInt();
        } else if (field == QStringLiteral("rssiSamples")) {
            layer.rssiSamples = it.value().toInt();
        }
    }

    config.policyObject = policyObjectFromFlat(merged, 1);
    config.policyGroups.clear();
    config.policyExpression.reset();
    if (config.policyMode == QStringLiteral("advanced")) {
        const auto expressionValue = merged.constFind(QStringLiteral("policy.expression"));
        if (expressionValue == merged.constEnd()) {
            error = QStringLiteral("advanced policy requires a policy.expression");
            return false;
        }
        PolicyExpression expression;
        if (!parseExpressionNode(expressionValue.value(), expression, error)) {
            return false;
        }
        const auto groupsValue = merged.constFind(QStringLiteral("policy.groups"));
        if (groupsValue != merged.constEnd() && groupsValue.value().isObject()) {
            QJsonObject groups = groupsValue.value().toObject();
            for (auto group = groups.constBegin(); group != groups.constEnd(); ++group) {
                std::vector<DeviceId> ids;
                for (const QJsonValue& item : group.value().toArray()) {
                    const QString mac = item.toString();
                    if (!deviceSet.contains(mac)) {
                        error = QStringLiteral("policy group '%1' references an unconfigured device %2")
                                    .arg(group.key(), mac);
                        return false;
                    }
                    ids.push_back(DeviceId{mac.toStdString()});
                }
                config.policyGroups.emplace(group.key().toStdString(), std::move(ids));
            }
            QJsonObject normalizedGroups;
            for (const auto& [name, ids] : config.policyGroups) {
                QJsonArray array;
                for (const DeviceId& id : ids) {
                    array.append(QString::fromStdString(id.value));
                }
                normalizedGroups.insert(QString::fromStdString(name), array);
            }
            config.policyObject.insert(QStringLiteral("groups"), normalizedGroups);
        }
        validateExpressionDevices(expression, deviceSet, config.policyObject.value(QStringLiteral("groups")).toObject(), error);
        if (!error.isEmpty()) {
            return false;
        }
        config.policyExpression = std::move(expression);
    } else {
        QJsonObject simplePolicy;
        simplePolicy.insert(QStringLiteral("mode"), config.policyMode);
        simplePolicy.insert(QStringLiteral("minimumPresent"), config.minimumPresent);
        config.policyObject = simplePolicy;
        if (!devices.isEmpty() && config.minimumPresent > devices.size()) {
            error = QStringLiteral("policy.minimumPresent (%1) cannot exceed the configured device count (%2)")
                        .arg(config.minimumPresent)
                        .arg(devices.size());
            return false;
        }
    }

    effective_ = std::move(config);
    return true;
}

ConfigLoadResult ConfigStore::load(const QJsonObject& cliDefaults) {
    cliDefaults_ = cliDefaults;
    systemFlat_.clear();
    userFlat_.clear();
    ConfigLoadResult result;
    QString error;
    if (!parseLayer(cliDefaults, cliFlat_, error)) {
        result.valid = false;
        result.error = error;
        lastError_ = error;
        return result;
    }
    QJsonObject systemObject;
    QJsonObject userObject;
    bool systemExists = false;
    bool userExists = false;
    if (!readJsonFile(systemConfigPath_, systemObject, error, systemExists)) {
        result.valid = false;
        result.error = error;
        lastError_ = error;
        rebuildEffective(error);
        result.config = effective_;
        return result;
    }
    if (systemExists && !parseLayer(systemObject, systemFlat_, error)) {
        result.valid = false;
        result.error = QStringLiteral("system configuration %1: %2").arg(systemConfigPath_, error);
        lastError_ = result.error;
        rebuildEffective(error);
        result.config = effective_;
        return result;
    }
    if (!readJsonFile(userConfigPath_, userObject, error, userExists)) {
        result.valid = false;
        result.error = error;
        lastError_ = error;
        rebuildEffective(error);
        result.config = effective_;
        return result;
    }
    if (userExists && !parseLayer(userObject, userFlat_, error)) {
        result.valid = false;
        result.error = QStringLiteral("user configuration %1: %2").arg(userConfigPath_, error);
        lastError_ = result.error;
        rebuildEffective(error);
        result.config = effective_;
        return result;
    }
    if (!rebuildEffective(error)) {
        result.valid = false;
        result.error = error;
        lastError_ = error;
        systemFlat_.clear();
        userFlat_.clear();
        rebuildEffective(error);
        result.config = effective_;
        return result;
    }
    result.valid = true;
    result.config = effective_;
    lastError_.clear();
    return result;
}

ConfigLoadResult ConfigStore::reload() {
    const QMap<QString, QJsonValue> previousCli = cliFlat_;
    const QMap<QString, QJsonValue> previousSystem = systemFlat_;
    const QMap<QString, QJsonValue> previousUser = userFlat_;
    const EffectiveConfig previousEffective = effective_;
    ConfigLoadResult result = load(cliDefaults_);
    if (!result.valid) {
        cliFlat_ = previousCli;
        systemFlat_ = previousSystem;
        userFlat_ = previousUser;
        effective_ = previousEffective;
    }
    return result;
}

bool ConfigStore::isEnforced(const QString& dottedKey) const {
    const bool strict = systemFlat_.contains(QStringLiteral("strict"))
        ? systemFlat_.value(QStringLiteral("strict")).toBool()
        : keyValueBool(userFlat_, QStringLiteral("strict"), keyValueBool(cliFlat_, QStringLiteral("strict"), false));
    return strict && systemFlat_.contains(dottedKey);
}

QStringList ConfigStore::userDevices() const {
    QStringList devices;
    const auto value = userFlat_.constFind(QStringLiteral("devices"));
    if (value != userFlat_.constEnd()) {
        for (const QJsonValue& item : value.value().toArray()) {
            devices.append(item.toString());
        }
    }
    return devices;
}

QStringList ConfigStore::systemDevices() const {
    QStringList devices;
    const auto value = systemFlat_.constFind(QStringLiteral("devices"));
    if (value != systemFlat_.constEnd()) {
        for (const QJsonValue& item : value.value().toArray()) {
            if (!devices.contains(item.toString())) {
                devices.append(item.toString());
            }
        }
    }
    const auto cliValue = cliFlat_.constFind(QStringLiteral("devices"));
    if (cliValue != cliFlat_.constEnd()) {
        for (const QJsonValue& item : cliValue.value().toArray()) {
            if (!devices.contains(item.toString())) {
                devices.append(item.toString());
            }
        }
    }
    return devices;
}

QString ConfigStore::policyJson() const {
    return QString::fromUtf8(QJsonDocument(effective_.policyObject).toJson(QJsonDocument::Compact));
}

bool ConfigStore::writeUserLayer(QString& error) const {
    if (userConfigPath_.isEmpty()) {
        error = QStringLiteral("no user configuration path is configured");
        return false;
    }
    const QFileInfo info{userConfigPath_};
    if (!QDir().mkpath(info.absolutePath())) {
        error = QStringLiteral("cannot create configuration directory %1").arg(info.absolutePath());
        return false;
    }
    QSaveFile file{userConfigPath_};
    if (!file.open(QIODevice::WriteOnly)) {
        error = QStringLiteral("cannot write user configuration %1: %2").arg(userConfigPath_, file.errorString());
        return false;
    }
    const QJsonObject object = nestedUserObject(userFlat_);
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        error = QStringLiteral("cannot commit user configuration %1: %2").arg(userConfigPath_, file.errorString());
        return false;
    }
    return true;
}

bool ConfigStore::saveUser(QString* error) {
    QString localError;
    if (!writeUserLayer(localError)) {
        if (error != nullptr) *error = localError;
        lastError_ = localError;
        return false;
    }
    return true;
}

bool ConfigStore::setUserValue(const QString& dottedKey, const QJsonValue& value, QString* error) {
    static const QSet<QString> kScalarKeys{
        QStringLiteral("awaySeconds"), QStringLiteral("snoozeSeconds"), QStringLiteral("resumeGraceSeconds"),
        QStringLiteral("policy.mode"), QStringLiteral("policy.minimumPresent"), QStringLiteral("policy.groups"),
        QStringLiteral("policy.expression"), QStringLiteral("notifications.enabled"),
        QStringLiteral("notifications.leadSeconds"), QStringLiteral("notifications.snoozeAction"),
        QStringLiteral("startup.mode"), QStringLiteral("adapter"), QStringLiteral("logLevel"),
        QStringLiteral("lockWhenBluetoothOff"),
    };
    if (!kScalarKeys.contains(dottedKey)) {
        const QString message = QStringLiteral("unsupported configuration key: %1").arg(dottedKey);
        if (error != nullptr) *error = message;
        lastError_ = message;
        return false;
    }
    if (isEnforced(dottedKey)) {
        const QString message = QStringLiteral("%1 is enforced by the system configuration").arg(dottedKey);
        if (error != nullptr) *error = message;
        lastError_ = message;
        return false;
    }
    QMap<QString, QJsonValue> candidate = userFlat_;
    candidate.insert(dottedKey, value);
    // Validate the single key by parsing a nested user object built from the candidate.
    QJsonObject nested = nestedUserObject(candidate);
    QMap<QString, QJsonValue> parsed;
    QString parseError;
    if (!parseLayer(nested, parsed, parseError)) {
        if (error != nullptr) *error = parseError;
        lastError_ = parseError;
        return false;
    }
    const QMap<QString, QJsonValue> previousFlat = userFlat_;
    const EffectiveConfig previousEffective = effective_;
    userFlat_ = std::move(parsed);
    QString rebuildError;
    if (!rebuildEffective(rebuildError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = rebuildError;
        lastError_ = rebuildError;
        return false;
    }
    QString saveError;
    if (!writeUserLayer(saveError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = saveError;
        lastError_ = saveError;
        return false;
    }
    lastError_.clear();
    return true;
}

bool ConfigStore::setPolicy(const QJsonObject& policy, QString* error) {
    static const QSet<QString> kPolicyKeys{QStringLiteral("mode"), QStringLiteral("minimumPresent"),
                                           QStringLiteral("groups"), QStringLiteral("expression")};
    for (auto it = policy.constBegin(); it != policy.constEnd(); ++it) {
        if (!kPolicyKeys.contains(it.key())) {
            const QString message = QStringLiteral("unsupported policy field: %1").arg(it.key());
            if (error != nullptr) *error = message;
            lastError_ = message;
            return false;
        }
    }
    QMap<QString, QJsonValue> candidate = userFlat_;
    const QMap<QString, QString> mapping{
        {QStringLiteral("mode"), QStringLiteral("policy.mode")},
        {QStringLiteral("minimumPresent"), QStringLiteral("policy.minimumPresent")},
        {QStringLiteral("groups"), QStringLiteral("policy.groups")},
        {QStringLiteral("expression"), QStringLiteral("policy.expression")},
    };
    for (auto it = mapping.constBegin(); it != mapping.constEnd(); ++it) {
        if (isEnforced(it.value())) {
            const QString message = QStringLiteral("%1 is enforced by the system configuration").arg(it.value());
            if (error != nullptr) *error = message;
            lastError_ = message;
            return false;
        }
    }
    for (auto it = mapping.constBegin(); it != mapping.constEnd(); ++it) {
        if (policy.contains(it.key())) {
            candidate.insert(it.value(), policy.value(it.key()));
        } else {
            candidate.remove(it.value());
        }
    }
    QJsonObject nested = nestedUserObject(candidate);
    QMap<QString, QJsonValue> parsed;
    QString parseError;
    if (!parseLayer(nested, parsed, parseError)) {
        if (error != nullptr) *error = parseError;
        lastError_ = parseError;
        return false;
    }
    const QMap<QString, QJsonValue> previousFlat = userFlat_;
    const EffectiveConfig previousEffective = effective_;
    userFlat_ = std::move(parsed);
    QString rebuildError;
    if (!rebuildEffective(rebuildError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = rebuildError;
        lastError_ = rebuildError;
        return false;
    }
    QString saveError;
    if (!writeUserLayer(saveError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = saveError;
        lastError_ = saveError;
        return false;
    }
    lastError_.clear();
    return true;
}

bool ConfigStore::addUserDevice(const QString& mac, QString* error) {
    QStringList devices = userDevices();
    if (devices.contains(mac)) {
        return true;
    }
    devices.append(mac);
    QJsonArray array;
    for (const QString& device : devices) {
        array.append(device);
    }
    QMap<QString, QJsonValue> candidate = userFlat_;
    candidate.insert(QStringLiteral("devices"), array);
    const QMap<QString, QJsonValue> previousFlat = userFlat_;
    const EffectiveConfig previousEffective = effective_;
    userFlat_ = std::move(candidate);
    QString rebuildError;
    if (!rebuildEffective(rebuildError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = rebuildError;
        lastError_ = rebuildError;
        return false;
    }
    QString saveError;
    if (!writeUserLayer(saveError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = saveError;
        lastError_ = saveError;
        return false;
    }
    return true;
}

bool ConfigStore::removeUserDevice(const QString& mac, QString* error) {
    QStringList user = userDevices();
    if (!user.contains(mac)) {
        const QString message = QStringLiteral("device is not a user-added device: %1").arg(mac);
        if (error != nullptr) *error = message;
        lastError_ = message;
        return false;
    }
    if (systemDevices().contains(mac)) {
        const QString message = QStringLiteral("declarative devices cannot be removed; disable them instead");
        if (error != nullptr) *error = message;
        lastError_ = message;
        return false;
    }
    user.removeAll(mac);
    QJsonArray array;
    for (const QString& device : user) {
        array.append(device);
    }
    QMap<QString, QJsonValue> candidate = userFlat_;
    if (array.isEmpty()) {
        candidate.remove(QStringLiteral("devices"));
    } else {
        candidate.insert(QStringLiteral("devices"), array);
    }
    const QMap<QString, QJsonValue> previousFlat = userFlat_;
    const EffectiveConfig previousEffective = effective_;
    userFlat_ = std::move(candidate);
    QString rebuildError;
    if (!rebuildEffective(rebuildError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = rebuildError;
        lastError_ = rebuildError;
        return false;
    }
    QString saveError;
    if (!writeUserLayer(saveError)) {
        userFlat_ = previousFlat;
        effective_ = previousEffective;
        if (error != nullptr) *error = saveError;
        lastError_ = saveError;
        return false;
    }
    return true;
}

bool parsePolicyExpressionJson(const QJsonValue& value, PolicyExpression& expression, QString& error) {
    return parseExpressionNode(value, expression, error);
}

QJsonObject policyObjectFromComponents(const QString& mode, const int minimumPresent, const QJsonObject& groups,
                                       const QJsonValue& expression) {
    QJsonObject policy;
    policy.insert(QStringLiteral("mode"), mode);
    policy.insert(QStringLiteral("minimumPresent"), minimumPresent);
    if (!groups.isEmpty()) policy.insert(QStringLiteral("groups"), groups);
    if (!expression.isNull() && !expression.isUndefined()) policy.insert(QStringLiteral("expression"), expression);
    return policy;
}

} // namespace smartlocker
