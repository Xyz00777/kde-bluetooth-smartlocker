#pragma once

#include "smartlocker/bluez_monitor.hpp"
#include "smartlocker/config.hpp"
#include "smartlocker/session_lock_state.hpp"
#include "smartlocker/state_machine.hpp"

#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

namespace smartlocker {

struct DaemonOptions {
    QString systemConfigPath;
    QString userConfigPath;
    QString nixosMarkerPath;
    QJsonObject cliDefaults;
    int rssiThreshold{-70};
    int rssiHysteresis{5};
    std::size_t rssiSamples{3};
    QString lockCommand{QStringLiteral("loginctl")};
};

class Daemon final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.SmartLocker1")

public:
    Daemon(ConfigStore configStore, DaemonOptions options, QString configError, QObject* parent = nullptr);
    ~Daemon() override;
    void start();

public slots:
    Q_SCRIPTABLE [[nodiscard]] QString State() const;
    Q_SCRIPTABLE [[nodiscard]] QStringList Devices() const;
    Q_SCRIPTABLE [[nodiscard]] int AwaySeconds() const;
    Q_SCRIPTABLE [[nodiscard]] int SnoozeSeconds() const;
    Q_SCRIPTABLE [[nodiscard]] int ResumeGraceSeconds() const;
    Q_SCRIPTABLE [[nodiscard]] int MinimumPresent() const;
    Q_SCRIPTABLE [[nodiscard]] QString PolicyJson() const;
    Q_SCRIPTABLE [[nodiscard]] bool StrictMode() const;
    Q_SCRIPTABLE [[nodiscard]] bool PrelockNotificationsEnabled() const;
    Q_SCRIPTABLE [[nodiscard]] int PrelockLeadSeconds() const;
    Q_SCRIPTABLE [[nodiscard]] bool PrelockSnoozeAction() const;
    Q_SCRIPTABLE [[nodiscard]] QString StartupMode() const;
    Q_SCRIPTABLE [[nodiscard]] QString Adapter() const;
    Q_SCRIPTABLE [[nodiscard]] QStringList AvailableAdapters() const;
    Q_SCRIPTABLE [[nodiscard]] QString LogLevel() const;
    Q_SCRIPTABLE [[nodiscard]] QString LastError() const;
    Q_SCRIPTABLE [[nodiscard]] QVariantList AvailableDevices() const;
    Q_SCRIPTABLE [[nodiscard]] QString AvailableDevicesJson() const;
    Q_SCRIPTABLE [[nodiscard]] bool DeviceEnabled(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] bool DeviceBleEnabled(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] bool DeviceConnectionEnabled(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] int DeviceRssiThreshold(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] int DeviceConnectionRssiThreshold(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] int DeviceRssiHysteresis(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] int DeviceRssiSamples(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] QString DeviceName(const QString& path) const;
    Q_SCRIPTABLE [[nodiscard]] QVariantMap DeviceSettings() const;

    Q_SCRIPTABLE bool SetEnabled(bool enabled);
    Q_SCRIPTABLE bool SetAwaySeconds(int seconds);
    Q_SCRIPTABLE bool SetSnoozeSeconds(int seconds);
    Q_SCRIPTABLE bool SetResumeGraceSeconds(int seconds);
    Q_SCRIPTABLE bool SetMinimumPresent(int count);
    Q_SCRIPTABLE bool SetPolicyJson(const QString& json);
    Q_SCRIPTABLE bool SetPrelockNotifications(bool enabled);
    Q_SCRIPTABLE bool SetPrelockLeadSeconds(int seconds);
    Q_SCRIPTABLE bool SetPrelockSnoozeAction(bool enabled);
    Q_SCRIPTABLE bool SetStartupMode(const QString& mode);
    Q_SCRIPTABLE bool SetAdapter(const QString& adapter);
    Q_SCRIPTABLE bool SetLogLevel(const QString& level);
    Q_SCRIPTABLE bool ReloadConfig();
    Q_SCRIPTABLE bool AddDevice(const QString& path);
    Q_SCRIPTABLE bool RemoveDevice(const QString& path);
    Q_SCRIPTABLE bool SetDeviceEnabled(const QString& path, bool enabled);
    Q_SCRIPTABLE bool SetDeviceBleEnabled(const QString& path, bool enabled);
    Q_SCRIPTABLE bool SetDeviceConnectionEnabled(const QString& path, bool enabled);
    Q_SCRIPTABLE bool SetDeviceRssiThreshold(const QString& path, int thresholdDbm);
    Q_SCRIPTABLE bool SetDeviceConnectionRssiThreshold(const QString& path, int thresholdDbm);
    Q_SCRIPTABLE bool SetDeviceRssiHysteresis(const QString& path, int hysteresisDb);
    Q_SCRIPTABLE bool SetDeviceRssiSamples(const QString& path, int sampleCount);
    Q_SCRIPTABLE bool Snooze(int seconds);

signals:
    Q_SCRIPTABLE void StateChanged(const QString& state);
    Q_SCRIPTABLE void SettingsChanged();
    Q_SCRIPTABLE void ErrorChanged(const QString& message);

private slots:
    void onAvailabilityChanged(bool available);
    void onDeviceObserved(const QString& path, bool connected, int rssiDbm, bool hasRssi);
    void onSelectedDevicesChanged(const QStringList& macs);
    void onDeviceNameChanged(const QString& mac, const QString& name);
    void onPrepareForSleep(bool sleeping);
    void onLockProcessError(QProcess::ProcessError error);
    void onLockProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void verifyLockApplied();
    void advance();
    void onActionInvoked(uint id, const QString& actionKey);

private:
    void publishState();
    void persistSettings(const char* context);
    bool applyEffectiveConfig(const EffectiveConfig& config);
    void applyDeviceSelection();
    void applyNixosMarkerReset();
    void applyLogLevel(const QString& level);
    void loadRuntimeDeviceSettings(const QString& mac);
    void addMachineDevice(const QString& mac);
    void updateErrorMessage();
    void maybeNotify();
    void closeNotification();
    bool failWith(const QString& message);
    bool requireUnlocked();
    bool saveUserValue(const QString& dottedKey, const QJsonValue& value, const char* context);
    QString resolveMac(const QString& spec) const;
    QString deviceSettingsKey(const QString& mac, const char* name) const;

    ConfigStore configStore_;
    EffectiveConfig effective_;
    DaemonOptions options_;
    StateMachine machine_;
    BluezMonitor monitor_;
    QSet<QString> watchedMacs_;
    QSet<QString> declarativeMacs_;
    bool autoSelect_{false};
    QTimer timer_;
    QTimer deviceSettingsUpdateTimer_;
    QTimer rssiExpiryTimer_;
    QTimer verifyTimer_;
    QTimer lockWatchdogTimer_;
    QProcess lockProcess_;
    QSettings settings_{"kde-bluetooth-smartlocker", "daemon"};
    bool prelockNotifications_{false};
    int prelockLeadSeconds_{0};
    bool prelockSnoozeAction_{false};
    QString adapter_;
    QString logLevel_{QStringLiteral("warning")};
    QString configError_;
    QString runtimeError_;
    QString lastError_;
    bool notificationSentForEpisode_{false};
    bool bluetoothAvailable_{false};
    QString lockCommand_;
    QString previousState_;
    uint notificationId_{0};
    bool started_{false};
    bool unverifiableLockLogged_{false};
};

} // namespace smartlocker
