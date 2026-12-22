#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QMap>
#include <QQmlExtensionPlugin>
#include <QVariantList>
#include <qqml.h>

#include <utility>

namespace {

constexpr int kCallTimeoutMs = 2000;
constexpr int kDefaultRssiThresholdDbm = -70;
constexpr int kDefaultRssiHysteresisDb = 5;
constexpr int kDefaultRssiSamples = 3;
constexpr const char* kService = "org.kde.SmartLocker1";
constexpr const char* kPath = "/SmartLocker";

template <typename... Args>
QDBusPendingCall asyncDaemonCall(const QString& method, Args&&... args) {
    QDBusInterface daemon{QLatin1StringView{kService}, QLatin1StringView{kPath}, QLatin1StringView{kService}, QDBusConnection::sessionBus()};
    daemon.setTimeout(kCallTimeoutMs);
    return daemon.asyncCall(method, std::forward<Args>(args)...);
}

} // namespace

class SmartLockerClient : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QStringList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(int snoozeSeconds READ snoozeSeconds NOTIFY settingsChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY errorOccurred)
    Q_PROPERTY(int awaySeconds READ awaySeconds NOTIFY settingsChanged)
    Q_PROPERTY(int resumeGraceSeconds READ resumeGraceSeconds NOTIFY settingsChanged)
    Q_PROPERTY(int minimumPresent READ minimumPresent NOTIFY settingsChanged)
    Q_PROPERTY(QString policyJson READ policyJson NOTIFY settingsChanged)
    Q_PROPERTY(bool prelockNotify READ prelockNotify NOTIFY settingsChanged)
    Q_PROPERTY(int prelockLeadSeconds READ prelockLeadSeconds NOTIFY settingsChanged)
    Q_PROPERTY(bool prelockSnoozeAction READ prelockSnoozeAction NOTIFY settingsChanged)
    Q_PROPERTY(QString startupMode READ startupMode NOTIFY settingsChanged)
    Q_PROPERTY(QString adapter READ adapter NOTIFY settingsChanged)
    Q_PROPERTY(QString logLevel READ logLevel NOTIFY settingsChanged)
    Q_PROPERTY(bool strictMode READ strictMode NOTIFY settingsChanged)
    Q_PROPERTY(QStringList availableAdapters READ availableAdapters NOTIFY availableDevicesChanged)
    Q_PROPERTY(QVariantList availableDevices READ availableDevices NOTIFY availableDevicesChanged)

public:
    explicit SmartLockerClient(QObject* parent = nullptr)
        : QObject(parent),
          serviceWatcher_(QString::fromLatin1(kService), QDBusConnection::sessionBus(),
                          QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration, this) {
        connect(&serviceWatcher_, &QDBusServiceWatcher::serviceRegistered, this, &SmartLockerClient::onServiceRegistered);
        connect(&serviceWatcher_, &QDBusServiceWatcher::serviceUnregistered, this, &SmartLockerClient::onServiceUnregistered);
        QDBusConnection::sessionBus().connect(kService, kPath, kService, "StateChanged", this, SLOT(onDaemonStateChanged(QString)));
        QDBusConnection::sessionBus().connect(kService, kPath, kService, "SettingsChanged", this, SLOT(onDaemonSettingsChanged()));
        QDBusConnection::sessionBus().connect(kService, kPath, kService, "ErrorChanged", this, SLOT(onDaemonErrorChanged(QString)));
        refresh();
    }

    [[nodiscard]] QString state() const { return state_; }
    [[nodiscard]] QStringList devices() const { return devices_; }
    [[nodiscard]] int snoozeSeconds() const { return snoozeSeconds_; }
    [[nodiscard]] QString lastError() const { return localError_.isEmpty() ? daemonError_ : localError_; }
    [[nodiscard]] int awaySeconds() const { return awaySeconds_; }
    [[nodiscard]] int resumeGraceSeconds() const { return resumeGraceSeconds_; }
    [[nodiscard]] int minimumPresent() const { return minimumPresent_; }
    [[nodiscard]] QString policyJson() const { return policyJson_; }
    [[nodiscard]] bool prelockNotify() const { return prelockNotify_; }
    [[nodiscard]] int prelockLeadSeconds() const { return prelockLeadSeconds_; }
    [[nodiscard]] bool prelockSnoozeAction() const { return prelockSnoozeAction_; }
    [[nodiscard]] QString startupMode() const { return startupMode_; }
    [[nodiscard]] QString adapter() const { return adapter_; }
    [[nodiscard]] QString logLevel() const { return logLevel_; }
    [[nodiscard]] bool strictMode() const { return strictMode_; }
    [[nodiscard]] QStringList availableAdapters() const { return availableAdapters_; }
    [[nodiscard]] QVariantList availableDevices() const { return availableDevices_; }

    Q_INVOKABLE void clearError() {
        localError_.clear();
        emit errorOccurred();
    }

    Q_INVOKABLE void refresh() {
        const quint64 generation = ++refreshGeneration_;
        watchReply<QString>(asyncDaemonCall(QStringLiteral("State")), [this, generation](const QDBusPendingReply<QString>& reply) {
            if (generation != refreshGeneration_) return;
            const QString next = reply.isValid() ? reply.value() : QStringLiteral("unavailable");
            if (state_ != next) {
                state_ = next;
                emit stateChanged();
            }
        });
        refreshInt(QStringLiteral("SnoozeSeconds"), snoozeSeconds_, generation);
        refreshInt(QStringLiteral("AwaySeconds"), awaySeconds_, generation);
        refreshInt(QStringLiteral("ResumeGraceSeconds"), resumeGraceSeconds_, generation);
        refreshInt(QStringLiteral("MinimumPresent"), minimumPresent_, generation);
        refreshInt(QStringLiteral("PrelockLeadSeconds"), prelockLeadSeconds_, generation);
        refreshString(QStringLiteral("PolicyJson"), policyJson_, generation);
        refreshString(QStringLiteral("StartupMode"), startupMode_, generation);
        refreshString(QStringLiteral("Adapter"), adapter_, generation);
        refreshString(QStringLiteral("LogLevel"), logLevel_, generation);
        refreshBool(QStringLiteral("PrelockNotificationsEnabled"), prelockNotify_, generation);
        refreshBool(QStringLiteral("PrelockSnoozeAction"), prelockSnoozeAction_, generation);
        refreshBool(QStringLiteral("StrictMode"), strictMode_, generation);
        watchReply<QString>(asyncDaemonCall(QStringLiteral("LastError")), [this, generation](const QDBusPendingReply<QString>& reply) {
            if (generation != refreshGeneration_) return;
            const QString next = reply.isValid() ? reply.value() : QString{};
            if (daemonError_ != next) {
                daemonError_ = next;
                emit errorOccurred();
            }
        });
        watchReply<QStringList>(asyncDaemonCall(QStringLiteral("AvailableAdapters")),
                                [this, generation](const QDBusPendingReply<QStringList>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid()) return;
            if (availableAdapters_ != reply.value()) {
                availableAdapters_ = reply.value();
                emit availableDevicesChanged();
            }
        });
        watchReply<QVariantList>(asyncDaemonCall(QStringLiteral("AvailableDevices")),
                                 [this, generation](const QDBusPendingReply<QVariantList>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid()) return;
            if (availableDevices_ != reply.value()) {
                availableDevices_ = reply.value();
                emit availableDevicesChanged();
            }
        });
        refreshDevices(generation);
    }

    Q_INVOKABLE void refreshDevices() { refreshDevices(++refreshGeneration_); }

    Q_INVOKABLE void setEnabled(const bool enabled) { watchMutation(asyncDaemonCall(QStringLiteral("SetEnabled"), enabled)); }

    Q_INVOKABLE void snooze(const int seconds) { watchMutation(asyncDaemonCall(QStringLiteral("Snooze"), seconds)); }

    Q_INVOKABLE void setAwaySeconds(const int seconds) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetAwaySeconds"), seconds));
    }

    Q_INVOKABLE void setSnoozeSeconds(const int seconds) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetSnoozeSeconds"), seconds));
    }

    Q_INVOKABLE void setResumeGraceSeconds(const int seconds) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetResumeGraceSeconds"), seconds));
    }

    Q_INVOKABLE void setMinimumPresent(const int count) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetMinimumPresent"), count));
    }

    Q_INVOKABLE void setPolicyJson(const QString& json) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetPolicyJson"), json));
    }

    Q_INVOKABLE void setPrelockNotify(const bool enabled) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetPrelockNotifications"), enabled));
    }

    Q_INVOKABLE void setPrelockLeadSeconds(const int seconds) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetPrelockLeadSeconds"), seconds));
    }

    Q_INVOKABLE void setPrelockSnoozeAction(const bool enabled) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetPrelockSnoozeAction"), enabled));
    }

    Q_INVOKABLE void setStartupMode(const QString& mode) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetStartupMode"), mode));
    }

    Q_INVOKABLE void setAdapter(const QString& adapter) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetAdapter"), adapter));
    }

    Q_INVOKABLE void setLogLevel(const QString& level) {
        watchMutation(asyncDaemonCall(QStringLiteral("SetLogLevel"), level));
    }

    Q_INVOKABLE void reloadConfig() { watchMutation(asyncDaemonCall(QStringLiteral("ReloadConfig"))); }

    Q_INVOKABLE void addDevice(const QString& path) {
        watchMutation(asyncDaemonCall(QStringLiteral("AddDevice"), path));
    }

    Q_INVOKABLE void removeDevice(const QString& path) {
        watchMutation(asyncDaemonCall(QStringLiteral("RemoveDevice"), path));
    }

    Q_INVOKABLE void setDeviceEnabled(const QString& path, const bool enabled) {
        enabledCache_.insert(path, enabled);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceEnabled"), path, enabled), [this, path] { enabledCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceBleEnabled(const QString& path, const bool enabled) {
        bleEnabledCache_.insert(path, enabled);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceBleEnabled"), path, enabled),
                      [this, path] { bleEnabledCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceConnectionEnabled(const QString& path, const bool enabled) {
        connectionEnabledCache_.insert(path, enabled);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceConnectionEnabled"), path, enabled),
                      [this, path] { connectionEnabledCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceRssiThreshold(const QString& path, const int thresholdDbm) {
        thresholdCache_.insert(path, thresholdDbm);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceRssiThreshold"), path, thresholdDbm),
                      [this, path] { thresholdCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceConnectionRssiThreshold(const QString& path, const int thresholdDbm) {
        connectionThresholdCache_.insert(path, thresholdDbm);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceConnectionRssiThreshold"), path, thresholdDbm),
                      [this, path] { connectionThresholdCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceRssiHysteresis(const QString& path, const int hysteresisDb) {
        hysteresisCache_.insert(path, hysteresisDb);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceRssiHysteresis"), path, hysteresisDb),
                      [this, path] { hysteresisCache_.remove(path); });
    }

    Q_INVOKABLE void setDeviceRssiSamples(const QString& path, const int sampleCount) {
        samplesCache_.insert(path, sampleCount);
        watchMutation(asyncDaemonCall(QStringLiteral("SetDeviceRssiSamples"), path, sampleCount),
                      [this, path] { samplesCache_.remove(path); });
    }

    Q_INVOKABLE bool deviceEnabled(const QString& path) { return enabledCache_.value(path, true); }
    Q_INVOKABLE bool deviceBleEnabled(const QString& path) { return bleEnabledCache_.value(path, true); }
    Q_INVOKABLE bool deviceConnectionEnabled(const QString& path) { return connectionEnabledCache_.value(path, true); }
    Q_INVOKABLE int deviceRssiThreshold(const QString& path) { return thresholdCache_.value(path, kDefaultRssiThresholdDbm); }
    Q_INVOKABLE int deviceConnectionRssiThreshold(const QString& path) {
        return connectionThresholdCache_.value(path, kDefaultRssiThresholdDbm);
    }
    Q_INVOKABLE int deviceRssiHysteresis(const QString& path) { return hysteresisCache_.value(path, kDefaultRssiHysteresisDb); }
    Q_INVOKABLE int deviceRssiSamples(const QString& path) { return samplesCache_.value(path, kDefaultRssiSamples); }
    Q_INVOKABLE bool deviceBleRssiAvailable(const QString& path) { return bleRssiAvailableCache_.value(path, false); }
    Q_INVOKABLE int deviceBleRssiDbm(const QString& path) { return bleRssiDbmCache_.value(path, 0); }
    Q_INVOKABLE bool deviceConnectionRssiAvailable(const QString& path) { return connectionRssiAvailableCache_.value(path, false); }
    Q_INVOKABLE int deviceConnectionRssiDbm(const QString& path) { return connectionRssiDbmCache_.value(path, 0); }
    Q_INVOKABLE QString deviceName(const QString& path) { return nameCache_.value(path); }
    Q_INVOKABLE bool deviceDeclarative(const QString& path) { return declarativeCache_.value(path, false); }

signals:
    void stateChanged();
    void devicesChanged();
    void settingsChanged();
    void errorOccurred();
    void availableDevicesChanged();

private:
    template <typename Reply, typename Handler>
    void watchReply(const QDBusPendingCall& pending, Handler&& handler) {
        auto* watcher = new QDBusPendingCallWatcher{pending, this};
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, handler = std::forward<Handler>(handler)]() mutable {
            const QDBusPendingReply<Reply> reply = *watcher;
            watcher->deleteLater();
            handler(reply);
        });
    }

    template <typename Handler>
    void watchMutationImpl(const QDBusPendingCall& pending, Handler&& onRejected, const bool clearLocalOnSuccess) {
        auto* watcher = new QDBusPendingCallWatcher{pending, this};
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, watcher, onRejected = std::forward<Handler>(onRejected), clearLocalOnSuccess]() {
            const QDBusPendingReply<bool> reply = *watcher;
            const bool failed = reply.isError() || !reply.value();
            const QString reason =
                reply.isError() ? reply.error().message() : tr("the change was refused (the session may be locked or the value is invalid)");
            watcher->deleteLater();
            if (failed) {
                onRejected();
                watchReply<QString>(asyncDaemonCall(QStringLiteral("LastError")),
                                    [this, reason](const QDBusPendingReply<QString>& errorReply) {
                    const QString detail = errorReply.isValid() && !errorReply.value().isEmpty() ? errorReply.value() : reason;
                    setLocalError(tr("The daemon rejected the change: %1").arg(detail));
                });
            } else if (clearLocalOnSuccess) {
                setLocalError(QString{});
            }
            refresh();
        });
    }

    template <typename OnRejected>
    void watchMutation(const QDBusPendingCall& pending, OnRejected&& onRejected) {
        watchMutationImpl(pending, std::forward<OnRejected>(onRejected), true);
    }

    void watchMutation(const QDBusPendingCall& pending) { watchMutationImpl(pending, [] {}, true); }

    void refreshDevices(const quint64 generation) {
        watchReply<QStringList>(asyncDaemonCall(QStringLiteral("Devices")), [this, generation](const QDBusPendingReply<QStringList>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid()) return;
            if (devices_ != reply.value()) {
                devices_ = reply.value();
                emit devicesChanged();
            }
        });
        watchReply<QVariantMap>(asyncDaemonCall(QStringLiteral("DeviceSettings")),
                                [this, generation](const QDBusPendingReply<QVariantMap>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid()) return;
            enabledCache_.clear();
            bleEnabledCache_.clear();
            connectionEnabledCache_.clear();
            thresholdCache_.clear();
            connectionThresholdCache_.clear();
            hysteresisCache_.clear();
            samplesCache_.clear();
            declarativeCache_.clear();
            bleRssiAvailableCache_.clear();
            bleRssiDbmCache_.clear();
            connectionRssiAvailableCache_.clear();
            connectionRssiDbmCache_.clear();
            nameCache_.clear();
            for (auto it = reply.value().constBegin(); it != reply.value().constEnd(); ++it) {
                const QVariantMap entry = it.value().toMap();
                enabledCache_.insert(it.key(), entry.value(QStringLiteral("enabled")).toBool());
                bleEnabledCache_.insert(it.key(), entry.value(QStringLiteral("bleEnabled")).toBool());
                connectionEnabledCache_.insert(it.key(), entry.value(QStringLiteral("connectionEnabled")).toBool());
                thresholdCache_.insert(it.key(), entry.value(QStringLiteral("rssiThreshold")).toInt());
                connectionThresholdCache_.insert(it.key(), entry.value(QStringLiteral("connectionRssiThreshold")).toInt());
                hysteresisCache_.insert(it.key(), entry.value(QStringLiteral("hysteresis"), kDefaultRssiHysteresisDb).toInt());
                samplesCache_.insert(it.key(), entry.value(QStringLiteral("samples"), kDefaultRssiSamples).toInt());
                declarativeCache_.insert(it.key(), entry.value(QStringLiteral("declarative")).toBool());
                bleRssiAvailableCache_.insert(it.key(), entry.value(QStringLiteral("bleRssiAvailable")).toBool());
                bleRssiDbmCache_.insert(it.key(), entry.value(QStringLiteral("bleRssiDbm")).toInt());
                connectionRssiAvailableCache_.insert(it.key(), entry.value(QStringLiteral("connectionRssiAvailable")).toBool());
                connectionRssiDbmCache_.insert(it.key(), entry.value(QStringLiteral("connectionRssiDbm")).toInt());
                const QString name = entry.value(QStringLiteral("name")).toString();
                if (!name.isEmpty()) {
                    nameCache_.insert(it.key(), name);
                }
            }
            emit settingsChanged();
        });
    }

    void refreshInt(const QString& method, int& target, const quint64 generation) {
        watchReply<int>(asyncDaemonCall(method), [this, method, &target, generation](const QDBusPendingReply<int>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid() || target == reply.value()) return;
            target = reply.value();
            emit settingsChanged();
            Q_UNUSED(method);
        });
    }

    void refreshBool(const QString& method, bool& target, const quint64 generation) {
        watchReply<bool>(asyncDaemonCall(method), [this, method, &target, generation](const QDBusPendingReply<bool>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid() || target == reply.value()) return;
            target = reply.value();
            emit settingsChanged();
            Q_UNUSED(method);
        });
    }

    void refreshString(const QString& method, QString& target, const quint64 generation) {
        watchReply<QString>(asyncDaemonCall(method), [this, method, &target, generation](const QDBusPendingReply<QString>& reply) {
            if (generation != refreshGeneration_ || !reply.isValid() || target == reply.value()) return;
            target = reply.value();
            emit settingsChanged();
            Q_UNUSED(method);
        });
    }

    void setLocalError(const QString& message) {
        if (localError_ == message) return;
        localError_ = message;
        emit errorOccurred();
    }

    void clearCaches() {
        enabledCache_.clear();
        bleEnabledCache_.clear();
        connectionEnabledCache_.clear();
        thresholdCache_.clear();
        connectionThresholdCache_.clear();
        hysteresisCache_.clear();
        samplesCache_.clear();
        declarativeCache_.clear();
        bleRssiAvailableCache_.clear();
        bleRssiDbmCache_.clear();
        connectionRssiAvailableCache_.clear();
        connectionRssiDbmCache_.clear();
        nameCache_.clear();
    }

private slots:
    void onDaemonStateChanged(const QString& state) {
        if (state_ != state) {
            state_ = state;
            emit stateChanged();
        }
    }

    void onDaemonSettingsChanged() { refresh(); }

    void onDaemonErrorChanged(const QString& message) {
        if (daemonError_ != message) {
            daemonError_ = message;
            emit errorOccurred();
        }
    }

    void onServiceRegistered(const QString&) { refresh(); }

    void onServiceUnregistered(const QString&) {
        clearCaches();
        setLocalError(tr("The daemon is not running."));
        if (state_ != QStringLiteral("unavailable")) {
            state_ = QStringLiteral("unavailable");
            emit stateChanged();
        }
        if (!devices_.isEmpty()) {
            devices_.clear();
            emit devicesChanged();
        }
        if (!availableAdapters_.isEmpty()) {
            availableAdapters_.clear();
            emit availableDevicesChanged();
        }
        if (!availableDevices_.isEmpty()) {
            availableDevices_.clear();
            emit availableDevicesChanged();
        }
    }

private:
    QDBusServiceWatcher serviceWatcher_;
    QString state_{"unavailable"};
    QStringList devices_{};
    int snoozeSeconds_{30};
    int awaySeconds_{30};
    int resumeGraceSeconds_{30};
    int minimumPresent_{1};
    QString policyJson_{};
    bool prelockNotify_{false};
    int prelockLeadSeconds_{0};
    bool prelockSnoozeAction_{false};
    QString startupMode_{"wait"};
    QString adapter_{};
    QString logLevel_{"warning"};
    bool strictMode_{false};
    QStringList availableAdapters_{};
    QVariantList availableDevices_{};
    QString localError_{};
    QString daemonError_{};
    quint64 refreshGeneration_{0};
    QMap<QString, bool> enabledCache_{};
    QMap<QString, bool> bleEnabledCache_{};
    QMap<QString, bool> connectionEnabledCache_{};
    QMap<QString, int> thresholdCache_{};
    QMap<QString, int> connectionThresholdCache_{};
    QMap<QString, int> hysteresisCache_{};
    QMap<QString, int> samplesCache_{};
    QMap<QString, bool> declarativeCache_{};
    QMap<QString, bool> bleRssiAvailableCache_{};
    QMap<QString, int> bleRssiDbmCache_{};
    QMap<QString, bool> connectionRssiAvailableCache_{};
    QMap<QString, int> connectionRssiDbmCache_{};
    QMap<QString, QString> nameCache_{};
};

class SmartLockerPlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char* uri) override {
        qmlRegisterType<SmartLockerClient>(uri, 1, 0, "SmartLockerClient");
    }
};

#include "qml_plugin.moc"
