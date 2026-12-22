#pragma once

#include "smartlocker/state_machine.hpp"

#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <vector>

namespace smartlocker {

struct DeviceConfigLayer {
    std::optional<bool> enabled;
    std::optional<bool> bleEnabled;
    std::optional<bool> connectionEnabled;
    std::optional<int> rssiThreshold;
    std::optional<int> connectionRssiThreshold;
    std::optional<int> rssiHysteresis;
    std::optional<int> rssiSamples;
};

struct EffectiveConfig {
    bool strict{false};
    int awaySeconds{30};
    int snoozeSeconds{30};
    int resumeGraceSeconds{30};
    int minimumPresent{1};
    QString policyMode{QStringLiteral("simple")};
    QJsonObject policyObject;
    std::optional<PolicyExpression> policyExpression;
    std::map<std::string, std::vector<DeviceId>> policyGroups;
    bool prelockNotify{false};
    int prelockLeadSeconds{0};
    bool prelockSnoozeAction{false};
    QString startupMode{QStringLiteral("wait")};
    QString adapter;
    QString logLevel{QStringLiteral("warning")};
    bool lockWhenBluetoothOff{false};
    QStringList declarativeDevices;
    QMap<QString, DeviceConfigLayer> deviceSettings;
};

struct ConfigLoadResult {
    bool valid{true};
    QString error;
    EffectiveConfig config;
};

class ConfigStore {
public:
    ConfigStore(QString systemConfigPath, QString userConfigPath);

    ConfigLoadResult load(const QJsonObject& cliDefaults);
    ConfigLoadResult reload();
    bool setUserValue(const QString& dottedKey, const QJsonValue& value, QString* error = nullptr);
    bool setPolicy(const QJsonObject& policy, QString* error = nullptr);
    bool addUserDevice(const QString& mac, QString* error = nullptr);
    bool removeUserDevice(const QString& mac, QString* error = nullptr);
    bool saveUser(QString* error = nullptr);
    [[nodiscard]] const EffectiveConfig& effective() const { return effective_; }
    [[nodiscard]] bool isEnforced(const QString& dottedKey) const;
    [[nodiscard]] QStringList userDevices() const;
    [[nodiscard]] QStringList systemDevices() const;
    [[nodiscard]] QString lastError() const { return lastError_; }
    [[nodiscard]] QString policyJson() const;

private:
    bool parseLayer(const QJsonObject& object, QMap<QString, QJsonValue>& flat, QString& error) const;
    bool rebuildEffective(QString& error);
    bool writeUserLayer(QString& error) const;
    bool readJsonFile(const QString& path, QJsonObject& object, QString& error, bool& exists) const;

    QString systemConfigPath_;
    QString userConfigPath_;
    QJsonObject cliDefaults_;
    QMap<QString, QJsonValue> cliFlat_;
    QMap<QString, QJsonValue> systemFlat_;
    QMap<QString, QJsonValue> userFlat_;
    EffectiveConfig effective_;
    QString lastError_;
};

bool parsePolicyExpressionJson(const QJsonValue& value, PolicyExpression& expression, QString& error);
QJsonObject policyObjectFromComponents(const QString& mode, int minimumPresent, const QJsonObject& groups,
                                       const QJsonValue& expression);

} // namespace smartlocker
