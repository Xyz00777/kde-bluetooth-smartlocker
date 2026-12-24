#include "smartlocker/daemon.hpp"

#include "smartlocker/device_rssi_thresholds.hpp"
#include "smartlocker/device_spec.hpp"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRegularExpression>

#include <algorithm>
#include <chrono>
#include <unistd.h>

Q_LOGGING_CATEGORY(smartLockerLog, "org.kde.smartlocker")

namespace smartlocker {

namespace {

TimePoint now() {
    return std::chrono::steady_clock::now();
}

struct LoginSession {
    QString id;
    quint32 uid{0};
    QString path;
};

QList<LoginSession> loginSessions() {
    QList<LoginSession> sessions;
    QDBusInterface login1{"org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                          QDBusConnection::systemBus()};
    login1.setTimeout(2000);
    const QDBusReply<QDBusMessage> listReply = login1.call("ListSessions");
    if (!listReply.isValid() || listReply.value().arguments().isEmpty()) {
        return sessions;
    }
    const QDBusArgument arg = listReply.value().arguments().constFirst().value<QDBusArgument>();
    arg.beginArray();
    while (!arg.atEnd()) {
        LoginSession session;
        QString user;
        QString seat;
        QDBusObjectPath path;
        arg.beginStructure();
        arg >> session.id >> session.uid >> user >> seat >> path;
        arg.endStructure();
        session.path = path.path();
        sessions.append(session);
    }
    arg.endArray();
    return sessions;
}

bool readSessionProperties(const QString& path, QString& type, QString& state, bool& lockedHint, bool& active) {
    QDBusInterface session{"org.freedesktop.login1", path, "org.freedesktop.login1.Session", QDBusConnection::systemBus()};
    session.setTimeout(2000);
    const QVariant typeValue = session.property("Type");
    if (session.lastError().isValid()) {
        qCWarning(smartLockerLog) << "cannot read session Type:" << session.lastError().message();
        return false;
    }
    const QVariant stateValue = session.property("State");
    const QVariant lockedHintValue = session.property("LockedHint");
    const QVariant activeValue = session.property("Active");
    if (session.lastError().isValid()) {
        qCWarning(smartLockerLog) << "cannot read session lock state:" << session.lastError().message();
        return false;
    }
    type = typeValue.toString();
    state = stateValue.toString();
    lockedHint = lockedHintValue.toBool();
    active = activeValue.toBool();
    return true;
}

bool isGraphicalSessionType(const QString& type) {
    return type == QStringLiteral("wayland") || type == QStringLiteral("x11");
}

SessionLockState querySessionLockState() {
    QDBusInterface login1{"org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                          QDBusConnection::systemBus()};
    login1.setTimeout(2000);
    QDBusReply<QDBusObjectPath> reply = login1.call("GetSessionByPID", static_cast<quint32>(QCoreApplication::applicationPid()));
    if (!reply.isValid()) {
        const QString sessionId = qEnvironmentVariable("XDG_SESSION_ID");
        if (!sessionId.isEmpty()) {
            reply = login1.call("GetSession", sessionId);
        }
    }
    QList<QString> sessionPaths;
    if (reply.isValid()) {
        sessionPaths.append(reply.value().path());
    } else {
        const quint32 currentUid = static_cast<quint32>(getuid());
        for (const LoginSession& session : loginSessions()) {
            if (session.uid == currentUid && !session.path.isEmpty()) {
                sessionPaths.append(session.path);
            }
        }
    }
    if (sessionPaths.isEmpty()) {
        qCWarning(smartLockerLog) << "cannot determine session; treating lock state as unknown";
        return SessionLockState::Unknown;
    }
    bool sawGraphical = false;
    for (const QString& path : sessionPaths) {
        QString type;
        QString state;
        bool lockedHint = false;
        bool active = false;
        if (!readSessionProperties(path, type, state, lockedHint, active)) {
            return SessionLockState::Unknown;
        }
        if (sessionPaths.size() > 1 && !isGraphicalSessionType(type)) {
            continue;
        }
        sawGraphical = true;
        if (state == QStringLiteral("locking") || state == QStringLiteral("locked") || lockedHint || !active) {
            return SessionLockState::Locked;
        }
    }
    return sawGraphical ? SessionLockState::Unlocked : SessionLockState::Unknown;
}

std::optional<QString> queryActiveGraphicalSessionId(QString& error) {
    const QList<LoginSession> sessions = loginSessions();
    QMap<QString, QString> pathToId;
    for (const LoginSession& session : sessions) {
        if (!session.path.isEmpty()) {
            pathToId.insert(session.path, session.id);
        }
    }
    QDBusInterface login1{"org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                          QDBusConnection::systemBus()};
    login1.setTimeout(2000);
    QString preferredPath;
    const QDBusReply<QDBusObjectPath> reply = login1.call("GetSessionByPID", static_cast<quint32>(QCoreApplication::applicationPid()));
    if (reply.isValid()) {
        preferredPath = reply.value().path();
    } else {
        const QString sessionId = qEnvironmentVariable("XDG_SESSION_ID");
        if (!sessionId.isEmpty()) {
            const QDBusReply<QDBusObjectPath> byId = login1.call("GetSession", sessionId);
            if (byId.isValid()) {
                preferredPath = byId.value().path();
            }
        }
    }
    const auto describeActiveGraphical = [&pathToId, &error](const QString& path, const QString& fallbackId) -> std::optional<QString> {
        QString type;
        QString state;
        bool lockedHint = false;
        bool active = false;
        if (!readSessionProperties(path, type, state, lockedHint, active)) {
            error = QStringLiteral("cannot read the active graphical session state");
            return std::nullopt;
        }
        if (!isGraphicalSessionType(type) || !active || state == QStringLiteral("locking")
            || state == QStringLiteral("locked") || state == QStringLiteral("closing") || lockedHint) {
            return std::nullopt;
        }
        QString id = pathToId.value(path);
        if (id.isEmpty()) {
            id = fallbackId;
        }
        if (id.isEmpty()) {
            error = QStringLiteral("cannot determine the active graphical session identifier");
            return std::nullopt;
        }
        return id;
    };
    if (!preferredPath.isEmpty()) {
        if (const auto id = describeActiveGraphical(preferredPath, preferredPath.section('/', -1)); id.has_value()) {
            return id;
        }
    }
    const quint32 currentUid = static_cast<quint32>(getuid());
    for (const LoginSession& session : sessions) {
        if (session.uid != currentUid || session.path.isEmpty()) {
            continue;
        }
        if (const auto id = describeActiveGraphical(session.path, session.id); id.has_value()) {
            return id;
        }
    }
    error = QStringLiteral("no active graphical session found for the current user");
    return std::nullopt;
}

QString stateName(const MachineState state) {
    switch (state) {
    case MachineState::Starting:
        return QStringLiteral("starting");
    case MachineState::Monitoring:
        return QStringLiteral("monitoring");
    case MachineState::AwaitingAbsence:
        return QStringLiteral("away");
    case MachineState::Snoozed:
        return QStringLiteral("snoozed");
    case MachineState::Disabled:
        return QStringLiteral("disabled");
    case MachineState::Error:
        return QStringLiteral("error");
    case MachineState::Locked:
        return QStringLiteral("locked");
    }
    return QStringLiteral("error");
}

QString deviceSettingsKeyFor(const QString& mac, const char* name) {
    return QStringLiteral("devices/%1/%2").arg(mac, QString::fromLatin1(name));
}

StateMachineConfiguration makeMachineConfig(const EffectiveConfig& config, const DaemonOptions& options) {
    StateMachineConfiguration machine;
    machine.awayDuration = std::chrono::seconds{config.awaySeconds};
    machine.snoozeDurationCap = std::chrono::seconds{config.snoozeSeconds};
    machine.postResumeGrace = std::chrono::seconds{config.resumeGraceSeconds};
    machine.minimumPresentDevices = static_cast<std::size_t>(config.minimumPresent);
    machine.requireInitialObservation = config.startupMode != QStringLiteral("immediate");
    machine.lockWhenBluetoothUnavailable = config.lockWhenBluetoothOff;
    machine.policyExpression = config.policyExpression;
    machine.policyGroups = config.policyGroups;
    for (const QString& mac : config.declarativeDevices) {
        const DeviceConfigLayer layer = config.deviceSettings.value(mac);
        const int bleThreshold = layer.rssiThreshold.value_or(options.rssiThreshold);
        const int connectionThreshold = layer.connectionRssiThreshold.value_or(bleThreshold);
        machine.devices.push_back(DeviceConfiguration{
            .id = DeviceId{mac.toStdString()},
            .rssiThresholdDbm = bleThreshold,
            .rssiHysteresisDb = layer.rssiHysteresis.value_or(options.rssiHysteresis),
            .rssiSampleCount = static_cast<std::size_t>(layer.rssiSamples.value_or(static_cast<int>(options.rssiSamples))),
            .enabled = layer.enabled.value_or(true),
            .bleEnabled = layer.bleEnabled.value_or(true),
            .connectionEnabled = layer.connectionEnabled.value_or(true),
            .connectionRssiThresholdDbm = connectionThreshold,
        });
    }
    return machine;
}

QString logFilterRules(const QString& level) {
    if (level == QStringLiteral("debug")) {
        return QStringLiteral("org.kde.smartlocker*.debug=true\norg.kde.smartlocker*.info=true");
    }
    if (level == QStringLiteral("info")) {
        return QStringLiteral("org.kde.smartlocker*.debug=false\norg.kde.smartlocker*.info=true");
    }
    if (level == QStringLiteral("critical")) {
        return QStringLiteral("org.kde.smartlocker*.debug=false\norg.kde.smartlocker*.info=false\n"
                              "org.kde.smartlocker*.warning=false");
    }
    return QStringLiteral("org.kde.smartlocker*.debug=false\norg.kde.smartlocker*.info=false");
}

} // namespace

Daemon::Daemon(ConfigStore configStore, DaemonOptions options, QString configError, QObject* parent)
    : QObject(parent), configStore_(std::move(configStore)), effective_(configStore_.effective()), options_(std::move(options)),
      machine_(makeMachineConfig(effective_, options_)), monitor_(this), autoSelect_(effective_.declarativeDevices.isEmpty()),
      prelockNotifications_(effective_.prelockNotify), prelockLeadSeconds_(effective_.prelockLeadSeconds),
      prelockSnoozeAction_(effective_.prelockSnoozeAction), adapter_(effective_.adapter), logLevel_(effective_.logLevel),
      configError_(std::move(configError)), lockCommand_(options_.lockCommand) {
    declarativeMacs_ = QSet<QString>{effective_.declarativeDevices.cbegin(), effective_.declarativeDevices.cend()};
    watchedMacs_ = declarativeMacs_;
    applyNixosMarkerReset();
    machine_.setEnabled(settings_.value(QStringLiteral("enabled"), true).toBool(), now());
    for (const QString& mac : declarativeMacs_) {
        loadRuntimeDeviceSettings(mac);
    }
    monitor_.setAdapter(adapter_);
    monitor_.setActiveProbing(true);
    applyLogLevel(logLevel_);
    deviceSettingsUpdateTimer_.setSingleShot(true);
    deviceSettingsUpdateTimer_.setInterval(100);
    connect(&deviceSettingsUpdateTimer_, &QTimer::timeout, this, [this] { emit SettingsChanged(); });
    rssiExpiryTimer_.setSingleShot(true);
    rssiExpiryTimer_.setInterval(1000);
    connect(&rssiExpiryTimer_, &QTimer::timeout, this, [this] {
        emit SettingsChanged();
        for (const QString& mac : watchedMacs_) {
            const DeviceId id{mac.toStdString()};
            if (machine_.deviceLastBleRssiDbm(id, now()).has_value()
                || machine_.deviceLastConnectionRssiDbm(id, now()).has_value()) {
                rssiExpiryTimer_.start();
                return;
            }
        }
    });
    timer_.setInterval(1000);
    connect(&timer_, &QTimer::timeout, this, &Daemon::advance);
    verifyTimer_.setInterval(3000);
    connect(&verifyTimer_, &QTimer::timeout, this, &Daemon::verifyLockApplied);
    lockWatchdogTimer_.setSingleShot(true);
    lockWatchdogTimer_.setInterval(10000);
    connect(&lockWatchdogTimer_, &QTimer::timeout, this, [this] {
        if (lockProcess_.state() != QProcess::NotRunning) {
            qCWarning(smartLockerLog) << "lock command timed out after 10s; terminating";
            runtimeError_ = tr("The lock command timed out.");
            lockProcess_.kill();
            machine_.clearLocked(now());
            publishState();
        }
    });
    connect(&monitor_, &BluezMonitor::availabilityChanged, this, &Daemon::onAvailabilityChanged);
    connect(&monitor_, &BluezMonitor::deviceObserved, this, &Daemon::onDeviceObserved);
    connect(&monitor_, &BluezMonitor::selectedDevicesChanged, this, &Daemon::onSelectedDevicesChanged);
    connect(&monitor_, &BluezMonitor::deviceNameChanged, this, &Daemon::onDeviceNameChanged);
    connect(&lockProcess_, &QProcess::errorOccurred, this, &Daemon::onLockProcessError);
    connect(&lockProcess_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, &Daemon::onLockProcessFinished);
    const bool connected = QDBusConnection::systemBus().connect("org.freedesktop.login1", "/org/freedesktop/login1",
                                                                "org.freedesktop.login1.Manager", "PrepareForSleep", this,
                                                                SLOT(onPrepareForSleep(bool)));
    if (!connected) {
        qCWarning(smartLockerLog) << "failed to subscribe to PrepareForSleep; resume grace will not apply";
    }
    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "ActionInvoked", this,
                                          SLOT(onActionInvoked(uint,QString)));
}

Daemon::~Daemon() {
    closeNotification();
    settings_.sync();
}

QString Daemon::resolveMac(const QString& spec) const {
    const auto mac = normalizeDeviceSpec(spec.toStdString());
    return mac.has_value() ? QString::fromStdString(*mac) : spec;
}

QString Daemon::deviceSettingsKey(const QString& mac, const char* name) const {
    return deviceSettingsKeyFor(mac, name);
}

void Daemon::persistSettings(const char* context) {
    settings_.sync();
    if (settings_.status() != QSettings::NoError) {
        qCWarning(smartLockerLog) << "failed to persist settings while" << context << "at" << settings_.fileName();
    }
}

void Daemon::applyNixosMarkerReset() {
    if (options_.nixosMarkerPath.isEmpty()) {
        return;
    }
    QFile marker{options_.nixosMarkerPath};
    if (!marker.exists() || !marker.open(QIODevice::ReadOnly)) {
        return;
    }
    const QString generation = QString::fromUtf8(marker.readAll()).trimmed();
    if (generation.isEmpty()) {
        return;
    }
    const QString previous = settings_.value(QStringLiteral("lastNixosMarker")).toString();
    if (previous == generation) {
        return;
    }
    settings_.remove(QStringLiteral("devices"));
    settings_.remove(QStringLiteral("enabled"));
    settings_.setValue(QStringLiteral("lastNixosMarker"), generation);
    settings_.sync();
    qCInfo(smartLockerLog) << "NixOS configuration marker changed; cleared runtime overrides";
}

void Daemon::applyLogLevel(const QString& level) {
    QLoggingCategory::setFilterRules(logFilterRules(level));
}

void Daemon::loadRuntimeDeviceSettings(const QString& mac) {
    const DeviceId id{mac.toStdString()};
    const DeviceConfigLayer layer = effective_.deviceSettings.value(mac);
    machine_.setDeviceEnabled(id, settings_.value(deviceSettingsKey(mac, "enabled"), layer.enabled.value_or(true)).toBool(), now());
    machine_.setDeviceBleEnabled(id, settings_.value(deviceSettingsKey(mac, "bleEnabled"), layer.bleEnabled.value_or(true)).toBool(), now());
    machine_.setDeviceConnectionEnabled(id,
                                        settings_.value(deviceSettingsKey(mac, "connectionEnabled"), layer.connectionEnabled.value_or(true)).toBool(),
                                        now());
    const QString bleKey = deviceSettingsKey(mac, "rssiThreshold");
    const QString connectionThresholdKey = deviceSettingsKey(mac, "connectionRssiThreshold");
    const std::optional<int> savedBle = settings_.contains(bleKey)
        ? std::optional{settings_.value(bleKey).toInt()}
        : (layer.rssiThreshold.has_value() ? std::optional{*layer.rssiThreshold} : std::nullopt);
    const std::optional<int> savedConnection = settings_.contains(connectionThresholdKey)
        ? std::optional{settings_.value(connectionThresholdKey).toInt()}
        : (layer.connectionRssiThreshold.has_value() ? std::optional{*layer.connectionRssiThreshold} : std::nullopt);
    const int fallbackThreshold = layer.rssiThreshold.value_or(options_.rssiThreshold);
    const DeviceRssiThresholds thresholds = resolveDeviceRssiThresholds(savedBle, savedConnection, fallbackThreshold);
    bool repaired = false;
    if (thresholds.repairBle) {
        qCWarning(smartLockerLog) << "repairing out-of-range persisted RSSI threshold for" << mac << ":" << *savedBle;
        settings_.setValue(bleKey, thresholds.bleDbm);
        repaired = true;
    }
    if (savedConnection.has_value() && thresholds.migrateConnection) {
        qCWarning(smartLockerLog) << "ignoring out-of-range persisted connection RSSI threshold for" << mac << ":" << *savedConnection;
    }
    if (thresholds.migrateConnection) {
        settings_.setValue(connectionThresholdKey, thresholds.connectionDbm);
        repaired = true;
    }
    machine_.setDeviceRssiThreshold(id, thresholds.bleDbm, now());
    machine_.setDeviceConnectionRssiThreshold(id, thresholds.connectionDbm, now());

    const QString hysteresisKey = deviceSettingsKey(mac, "hysteresis");
    int hysteresis = settings_.value(hysteresisKey, layer.rssiHysteresis.value_or(options_.rssiHysteresis)).toInt();
    if (hysteresis <= 0) {
        qCWarning(smartLockerLog) << "repairing invalid persisted RSSI hysteresis for" << mac << ":" << hysteresis;
        hysteresis = options_.rssiHysteresis;
        settings_.setValue(hysteresisKey, hysteresis);
        repaired = true;
    }
    machine_.setDeviceRssiHysteresis(id, hysteresis, now());

    const QString samplesKey = deviceSettingsKey(mac, "samples");
    int samples = settings_.value(samplesKey, layer.rssiSamples.value_or(static_cast<int>(options_.rssiSamples))).toInt();
    if (samples <= 0) {
        qCWarning(smartLockerLog) << "repairing invalid persisted RSSI sample count for" << mac << ":" << samples;
        samples = static_cast<int>(options_.rssiSamples);
        settings_.setValue(samplesKey, samples);
        repaired = true;
    }
    machine_.setDeviceRssiSamples(id, static_cast<std::size_t>(samples), now());
    if (repaired) {
        persistSettings("migrating or repairing per-device RSSI settings");
    }
}

void Daemon::addMachineDevice(const QString& mac) {
    if (watchedMacs_.contains(mac)) {
        return;
    }
    watchedMacs_.insert(mac);
    const DeviceConfigLayer layer = effective_.deviceSettings.value(mac);
    const int bleThreshold = layer.rssiThreshold.value_or(options_.rssiThreshold);
    const int connectionThreshold = layer.connectionRssiThreshold.value_or(bleThreshold);
    machine_.addDevice(DeviceConfiguration{
        .id = DeviceId{mac.toStdString()},
        .rssiThresholdDbm = bleThreshold,
        .rssiHysteresisDb = layer.rssiHysteresis.value_or(options_.rssiHysteresis),
        .rssiSampleCount = static_cast<std::size_t>(layer.rssiSamples.value_or(static_cast<int>(options_.rssiSamples))),
        .enabled = layer.enabled.value_or(true),
        .bleEnabled = layer.bleEnabled.value_or(true),
        .connectionEnabled = layer.connectionEnabled.value_or(true),
        .connectionRssiThresholdDbm = connectionThreshold,
    }, now());
    loadRuntimeDeviceSettings(mac);
}

void Daemon::applyDeviceSelection() {
    declarativeMacs_ = QSet<QString>{effective_.declarativeDevices.cbegin(), effective_.declarativeDevices.cend()};
    const bool nextAutoSelect = declarativeMacs_.isEmpty();
    if (nextAutoSelect) {
        for (const QString& mac : watchedMacs_) {
            machine_.removeDevice(DeviceId{mac.toStdString()}, now());
        }
        watchedMacs_.clear();
        autoSelect_ = true;
        monitor_.updateSelection({}, true);
        return;
    }
    autoSelect_ = false;
    for (const QString& mac : declarativeMacs_ - watchedMacs_) {
        addMachineDevice(mac);
    }
    for (const QString& mac : watchedMacs_ - declarativeMacs_) {
        machine_.removeDevice(DeviceId{mac.toStdString()}, now());
        watchedMacs_.remove(mac);
    }
    monitor_.updateSelection(declarativeMacs_, false);
}

bool Daemon::applyEffectiveConfig(const EffectiveConfig& config) {
    const QSet<QString> nextDeclarative{config.declarativeDevices.cbegin(), config.declarativeDevices.cend()};
    const bool devicesChanged = nextDeclarative != declarativeMacs_ || nextDeclarative.isEmpty() != autoSelect_;
    try {
        machine_.setAwayDuration(std::chrono::seconds{config.awaySeconds}, now());
        machine_.setSnoozeDurationCap(std::chrono::seconds{config.snoozeSeconds}, now());
        machine_.setPostResumeGrace(std::chrono::seconds{config.resumeGraceSeconds}, now());
        if (!config.policyExpression.has_value()) {
            machine_.setMinimumPresentDevices(static_cast<std::size_t>(config.minimumPresent), now());
        }
        machine_.setRequireInitialObservation(config.startupMode != QStringLiteral("immediate"), now());
        machine_.setLockWhenBluetoothUnavailable(config.lockWhenBluetoothOff, now());
        if (config.policyExpression.has_value()) {
            machine_.setAdvancedPolicy(config.policyExpression, config.policyGroups, now());
        } else {
            machine_.setAdvancedPolicy(std::nullopt, {}, now());
        }
    } catch (const std::exception& error) {
        return failWith(QString::fromUtf8(error.what()));
    }
    effective_ = config;
    prelockNotifications_ = config.prelockNotify;
    prelockLeadSeconds_ = config.prelockLeadSeconds;
    prelockSnoozeAction_ = config.prelockSnoozeAction;
    adapter_ = config.adapter;
    logLevel_ = config.logLevel;
    applyLogLevel(logLevel_);
    monitor_.setAdapter(adapter_);
    if (!prelockNotifications_) {
        closeNotification();
    }
    if (devicesChanged) {
        applyDeviceSelection();
    } else {
        for (const QString& mac : declarativeMacs_) {
            loadRuntimeDeviceSettings(mac);
        }
    }
    emit SettingsChanged();
    publishState();
    return true;
}

bool Daemon::failWith(const QString& message) {
    runtimeError_ = message;
    qCWarning(smartLockerLog) << message;
    updateErrorMessage();
    return false;
}

bool Daemon::requireUnlocked() {
    if (querySessionLockState() != SessionLockState::Unlocked) {
        return failWith(tr("The change was refused because the session is locked or inactive."));
    }
    return true;
}

bool Daemon::saveUserValue(const QString& dottedKey, const QJsonValue& value, const char* context) {
    QString error;
    if (!configStore_.setUserValue(dottedKey, value, &error)) {
        return failWith(error);
    }
    runtimeError_.clear();
    if (!applyEffectiveConfig(configStore_.effective())) {
        return false;
    }
    qCDebug(smartLockerLog) << "configuration updated while" << context << ":" << dottedKey;
    return true;
}

void Daemon::start() {
    if (started_) {
        return;
    }
    started_ = true;
    monitor_.start(watchedMacs_, autoSelect_);
    timer_.start();
    verifyTimer_.start();
    publishState();
}

QString Daemon::State() const {
    return stateName(machine_.state());
}

QStringList Daemon::Devices() const {
    QStringList devices = watchedMacs_.values();
    devices.sort();
    return devices;
}

int Daemon::AwaySeconds() const {
    return static_cast<int>(machine_.awayDuration().count());
}

int Daemon::SnoozeSeconds() const {
    return static_cast<int>(machine_.snoozeDurationCap().count());
}

int Daemon::ResumeGraceSeconds() const {
    return static_cast<int>(machine_.postResumeGrace().count());
}

int Daemon::MinimumPresent() const {
    return static_cast<int>(machine_.minimumPresentDevices());
}

QString Daemon::PolicyJson() const {
    return configStore_.policyJson();
}

bool Daemon::StrictMode() const {
    return effective_.strict;
}

bool Daemon::PrelockNotificationsEnabled() const {
    return prelockNotifications_;
}

int Daemon::PrelockLeadSeconds() const {
    return prelockLeadSeconds_;
}

bool Daemon::PrelockSnoozeAction() const {
    return prelockSnoozeAction_;
}

QString Daemon::StartupMode() const {
    return machine_.requireInitialObservation() ? QStringLiteral("wait") : QStringLiteral("immediate");
}

QString Daemon::Adapter() const {
    return adapter_;
}

QStringList Daemon::AvailableAdapters() const {
    return monitor_.availableAdapters();
}

QString Daemon::LogLevel() const {
    return logLevel_;
}

QString Daemon::LastError() const {
    return lastError_;
}

QVariantList Daemon::AvailableDevices() const {
    QVariantList result;
    for (const QVariantMap& entry : monitor_.availableDevices()) {
        QVariantMap copy = entry;
        copy.insert(QStringLiteral("watched"), watchedMacs_.contains(copy.value(QStringLiteral("address")).toString()));
        result.append(copy);
    }
    return result;
}

QString Daemon::AvailableDevicesJson() const {
    QJsonArray array;
    for (const QVariant& item : AvailableDevices()) {
        array.append(QJsonObject::fromVariantMap(item.toMap()));
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

bool Daemon::DeviceEnabled(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) && machine_.deviceEnabled(DeviceId{mac.toStdString()});
}

bool Daemon::DeviceBleEnabled(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac)
        && settings_.value(deviceSettingsKey(mac, "bleEnabled"), effective_.deviceSettings.value(mac).bleEnabled.value_or(true)).toBool();
}

bool Daemon::DeviceConnectionEnabled(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac)
        && settings_.value(deviceSettingsKey(mac, "connectionEnabled"),
                           effective_.deviceSettings.value(mac).connectionEnabled.value_or(true))
               .toBool();
}

int Daemon::DeviceRssiThreshold(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) ? machine_.deviceRssiThreshold(DeviceId{mac.toStdString()}) : -70;
}

int Daemon::DeviceConnectionRssiThreshold(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) ? machine_.deviceConnectionRssiThreshold(DeviceId{mac.toStdString()}) : -70;
}

int Daemon::DeviceRssiHysteresis(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) ? machine_.deviceRssiHysteresis(DeviceId{mac.toStdString()}) : options_.rssiHysteresis;
}

int Daemon::DeviceRssiSamples(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) ? static_cast<int>(machine_.deviceRssiSamples(DeviceId{mac.toStdString()}))
                                      : static_cast<int>(options_.rssiSamples);
}

QString Daemon::DeviceName(const QString& path) const {
    const QString mac = resolveMac(path);
    return watchedMacs_.contains(mac) ? monitor_.deviceName(mac) : QString{};
}

QVariantMap Daemon::DeviceSettings() const {
    QVariantMap all;
    for (const QString& mac : watchedMacs_) {
        const DeviceId id{mac.toStdString()};
        const std::optional<int> bleRssi = machine_.deviceLastBleRssiDbm(id, now());
        const std::optional<int> connectionRssi = machine_.deviceLastConnectionRssiDbm(id, now());
        all.insert(mac, QVariantMap{
                        {QStringLiteral("name"), DeviceName(mac)},
                        {QStringLiteral("enabled"), DeviceEnabled(mac)},
                        {QStringLiteral("bleEnabled"), DeviceBleEnabled(mac)},
                        {QStringLiteral("connectionEnabled"), DeviceConnectionEnabled(mac)},
                        {QStringLiteral("rssiThreshold"), DeviceRssiThreshold(mac)},
                        {QStringLiteral("connectionRssiThreshold"), DeviceConnectionRssiThreshold(mac)},
                        {QStringLiteral("hysteresis"), DeviceRssiHysteresis(mac)},
                        {QStringLiteral("samples"), DeviceRssiSamples(mac)},
                        {QStringLiteral("declarative"), declarativeMacs_.contains(mac)},
                        {QStringLiteral("bleRssiAvailable"), bleRssi.has_value()},
                        {QStringLiteral("bleRssiDbm"), bleRssi.value_or(0)},
                        {QStringLiteral("connectionRssiAvailable"), connectionRssi.has_value()},
                        {QStringLiteral("connectionRssiDbm"), connectionRssi.value_or(0)},
                    });
    }
    return all;
}

bool Daemon::SetEnabled(const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    machine_.setEnabled(enabled, now());
    settings_.setValue(QStringLiteral("enabled"), enabled);
    persistSettings("disabling monitoring");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetAwaySeconds(const int seconds) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("awaySeconds"), seconds, "changing away duration");
}

bool Daemon::SetSnoozeSeconds(const int seconds) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("snoozeSeconds"), seconds, "changing snooze duration");
}

bool Daemon::SetResumeGraceSeconds(const int seconds) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("resumeGraceSeconds"), seconds, "changing resume grace");
}

bool Daemon::SetMinimumPresent(const int count) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("policy.minimumPresent"), count, "changing minimum present devices");
}

bool Daemon::SetPolicyJson(const QString& json) {
    if (!requireUnlocked()) {
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return failWith(QStringLiteral("invalid policy JSON: %1").arg(parseError.errorString()));
    }
    QString error;
    if (!configStore_.setPolicy(document.object(), &error)) {
        return failWith(error);
    }
    runtimeError_.clear();
    return applyEffectiveConfig(configStore_.effective());
}

bool Daemon::SetPrelockNotifications(const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("notifications.enabled"), enabled, "changing pre-lock notifications");
}

bool Daemon::SetPrelockLeadSeconds(const int seconds) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("notifications.leadSeconds"), seconds, "changing notification lead time");
}

bool Daemon::SetPrelockSnoozeAction(const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    return saveUserValue(QStringLiteral("notifications.snoozeAction"), enabled, "changing notification snooze action");
}

bool Daemon::SetStartupMode(const QString& mode) {
    if (!requireUnlocked()) {
        return false;
    }
    if (mode != QStringLiteral("wait") && mode != QStringLiteral("immediate")) {
        return failWith(QStringLiteral("startup mode must be wait or immediate"));
    }
    return saveUserValue(QStringLiteral("startup.mode"), mode, "changing startup mode");
}

bool Daemon::SetAdapter(const QString& adapter) {
    if (!requireUnlocked()) {
        return false;
    }
    if (!adapter.isEmpty() && !QRegularExpression(QStringLiteral("^hci[0-9]+$")).match(adapter).hasMatch()) {
        return failWith(QStringLiteral("adapter must be empty (automatic) or an identifier such as hci0"));
    }
    return saveUserValue(QStringLiteral("adapter"), adapter, "changing adapter selection");
}

bool Daemon::SetLogLevel(const QString& level) {
    if (!requireUnlocked()) {
        return false;
    }
    if (level != QStringLiteral("debug") && level != QStringLiteral("info") && level != QStringLiteral("warning")
        && level != QStringLiteral("critical")) {
        return failWith(QStringLiteral("log level must be debug, info, warning, or critical"));
    }
    return saveUserValue(QStringLiteral("logLevel"), level, "changing log level");
}

bool Daemon::ReloadConfig() {
    if (!requireUnlocked()) {
        return false;
    }
    const ConfigLoadResult result = configStore_.reload();
    if (!result.valid) {
        configError_ = result.error;
        return failWith(result.error);
    }
    configError_.clear();
    runtimeError_.clear();
    return applyEffectiveConfig(configStore_.effective());
}

bool Daemon::AddDevice(const QString& path) {
    if (!requireUnlocked()) {
        return false;
    }
    const auto mac = normalizeDeviceSpec(path.toStdString());
    if (!mac.has_value()) {
        return failWith(QStringLiteral("invalid Bluetooth device address or BlueZ device object path"));
    }
    const QString canonical = QString::fromStdString(*mac);
    if (watchedMacs_.contains(canonical) && declarativeMacs_.contains(canonical)) {
        return true;
    }
    QString error;
    if (!configStore_.addUserDevice(canonical, &error)) {
        return failWith(error);
    }
    runtimeError_.clear();
    return applyEffectiveConfig(configStore_.effective());
}

bool Daemon::RemoveDevice(const QString& path) {
    if (!requireUnlocked()) {
        return false;
    }
    const auto mac = normalizeDeviceSpec(path.toStdString());
    if (!mac.has_value()) {
        return failWith(QStringLiteral("invalid Bluetooth device address or BlueZ device object path"));
    }
    QString error;
    if (!configStore_.removeUserDevice(QString::fromStdString(*mac), &error)) {
        return failWith(error);
    }
    runtimeError_.clear();
    return applyEffectiveConfig(configStore_.effective());
}

bool Daemon::SetDeviceEnabled(const QString& path, const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    machine_.setDeviceEnabled(DeviceId{mac.toStdString()}, enabled, now());
    settings_.setValue(deviceSettingsKey(mac, "enabled"), enabled);
    persistSettings("disabling a device");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceBleEnabled(const QString& path, const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    machine_.setDeviceBleEnabled(DeviceId{mac.toStdString()}, enabled, now());
    settings_.setValue(deviceSettingsKey(mac, "bleEnabled"), enabled);
    persistSettings("changing BLE scanning");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceConnectionEnabled(const QString& path, const bool enabled) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    machine_.setDeviceConnectionEnabled(DeviceId{mac.toStdString()}, enabled, now());
    settings_.setValue(deviceSettingsKey(mac, "connectionEnabled"), enabled);
    persistSettings("changing connection scanning");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceRssiThreshold(const QString& path, const int thresholdDbm) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    if (thresholdDbm < -100 || thresholdDbm > 0) {
        return failWith(QStringLiteral("RSSI threshold must be within -100..0 dBm"));
    }
    if (configStore_.isEnforced(QStringLiteral("deviceSettings.%1.rssiThreshold").arg(mac))) {
        return failWith(QStringLiteral("the BLE RSSI threshold for %1 is enforced by the system configuration").arg(mac));
    }
    machine_.setDeviceRssiThreshold(DeviceId{mac.toStdString()}, thresholdDbm, now());
    settings_.setValue(deviceSettingsKey(mac, "rssiThreshold"), thresholdDbm);
    persistSettings("changing an RSSI threshold");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceConnectionRssiThreshold(const QString& path, const int thresholdDbm) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    if (thresholdDbm < -100 || thresholdDbm > 0) {
        return failWith(QStringLiteral("connection RSSI threshold must be within -100..0 dBm"));
    }
    if (configStore_.isEnforced(QStringLiteral("deviceSettings.%1.connectionRssiThreshold").arg(mac))) {
        return failWith(QStringLiteral("the connection RSSI threshold for %1 is enforced by the system configuration").arg(mac));
    }
    machine_.setDeviceConnectionRssiThreshold(DeviceId{mac.toStdString()}, thresholdDbm, now());
    settings_.setValue(deviceSettingsKey(mac, "connectionRssiThreshold"), thresholdDbm);
    persistSettings("changing a connection RSSI threshold");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceRssiHysteresis(const QString& path, const int hysteresisDb) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    if (hysteresisDb <= 0) {
        return failWith(QStringLiteral("RSSI hysteresis must be positive"));
    }
    if (configStore_.isEnforced(QStringLiteral("deviceSettings.%1.rssiHysteresis").arg(mac))) {
        return failWith(QStringLiteral("the RSSI hysteresis for %1 is enforced by the system configuration").arg(mac));
    }
    machine_.setDeviceRssiHysteresis(DeviceId{mac.toStdString()}, hysteresisDb, now());
    settings_.setValue(deviceSettingsKey(mac, "hysteresis"), hysteresisDb);
    persistSettings("changing RSSI hysteresis");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::SetDeviceRssiSamples(const QString& path, const int sampleCount) {
    if (!requireUnlocked()) {
        return false;
    }
    const QString mac = resolveMac(path);
    if (!watchedMacs_.contains(mac)) {
        return false;
    }
    if (sampleCount <= 0) {
        return failWith(QStringLiteral("RSSI sample count must be positive"));
    }
    if (configStore_.isEnforced(QStringLiteral("deviceSettings.%1.rssiSamples").arg(mac))) {
        return failWith(QStringLiteral("the RSSI averaging window for %1 is enforced by the system configuration").arg(mac));
    }
    machine_.setDeviceRssiSamples(DeviceId{mac.toStdString()}, static_cast<std::size_t>(sampleCount), now());
    settings_.setValue(deviceSettingsKey(mac, "samples"), sampleCount);
    persistSettings("changing RSSI averaging");
    runtimeError_.clear();
    publishState();
    emit SettingsChanged();
    return true;
}

bool Daemon::Snooze(const int seconds) {
    if (!requireUnlocked()) {
        return false;
    }
    if (seconds <= 0 || seconds > machine_.snoozeDurationCap().count()) {
        return false;
    }
    machine_.snooze(std::chrono::seconds{seconds}, now());
    runtimeError_.clear();
    publishState();
    return true;
}

void Daemon::onAvailabilityChanged(const bool available) {
    bluetoothAvailable_ = available;
    machine_.setBluetoothAvailable(available, now());
    publishState();
}

void Daemon::onDeviceObserved(const QString& path, const bool connected, const int rssiDbm, const bool hasRssi) {
    if (!watchedMacs_.contains(path)) {
        return;
    }
    machine_.observe(DeviceId{path.toStdString()}, DeviceObservation{connected, hasRssi ? std::optional{rssiDbm} : std::nullopt}, now());
    deviceSettingsUpdateTimer_.start();
    if (hasRssi) {
        rssiExpiryTimer_.start();
    }
    publishState();
}

void Daemon::onSelectedDevicesChanged(const QStringList& macs) {
    const QSet<QString> selected{macs.cbegin(), macs.cend()};
    for (const QString& mac : selected - watchedMacs_) {
        addMachineDevice(mac);
    }
    const QSet<QString> removed = watchedMacs_ - selected;
    for (const QString& mac : removed) {
        if (!autoSelect_ && declarativeMacs_.contains(mac)) {
            continue;
        }
        machine_.removeDevice(DeviceId{mac.toStdString()}, now());
        watchedMacs_.remove(mac);
    }
    emit SettingsChanged();
    publishState();
}

void Daemon::onDeviceNameChanged(const QString& mac, const QString& name) {
    qCDebug(smartLockerLog) << "device name updated:" << mac << "->" << name;
    emit SettingsChanged();
}

void Daemon::onPrepareForSleep(const bool sleeping) {
    if (!sleeping) {
        monitor_.reinitialize();
        machine_.resume(now());
        publishState();
    }
}

void Daemon::onLockProcessError(const QProcess::ProcessError error) {
    lockWatchdogTimer_.stop();
    qCWarning(smartLockerLog) << "lock command failed to start" << error << lockProcess_.errorString();
    runtimeError_ = tr("The lock command failed to start: %1").arg(lockProcess_.errorString());
    machine_.clearLocked(now());
    publishState();
}

void Daemon::onLockProcessFinished(const int exitCode, const QProcess::ExitStatus exitStatus) {
    lockWatchdogTimer_.stop();
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        const QString standardError = QString::fromLocal8Bit(lockProcess_.readAllStandardError()).trimmed();
        qCWarning(smartLockerLog) << "lock command exited unsuccessfully" << exitCode << exitStatus
                                  << "stderr:" << standardError;
        runtimeError_ = tr("The lock command exited unsuccessfully (code %1): %2")
                            .arg(exitCode)
                            .arg(standardError.isEmpty() ? tr("no error details") : standardError);
        machine_.clearLocked(now());
        publishState();
    }
}

void Daemon::advance() {
    if (lockProcess_.state() == QProcess::NotRunning && machine_.advanceTo(now()) == Action::Lock) {
        QString sessionError;
        const std::optional<QString> sessionId = queryActiveGraphicalSessionId(sessionError);
        if (!sessionId.has_value()) {
            qCWarning(smartLockerLog) << "refusing to lock:" << sessionError;
            runtimeError_ = sessionError;
            machine_.clearLocked(now());
            publishState();
            return;
        }
        qCInfo(smartLockerLog) << "requesting session lock for" << *sessionId;
        runtimeError_.clear();
        lockWatchdogTimer_.start();
        lockProcess_.start(lockCommand_, QStringList{QStringLiteral("lock-session"), *sessionId});
    }
    publishState();
}

void Daemon::verifyLockApplied() {
    if (machine_.state() != MachineState::Locked) {
        unverifiableLockLogged_ = false;
        return;
    }
    if (lockProcess_.state() != QProcess::NotRunning) {
        return;
    }
    const SessionLockState sessionState = querySessionLockState();
    if (sessionState == SessionLockState::Unknown && !unverifiableLockLogged_) {
        qCWarning(smartLockerLog) << "cannot verify that the session locked; will retry";
    }
    unverifiableLockLogged_ = sessionState == SessionLockState::Unknown;
    if (lockIsVerified(sessionState)) {
        return;
    }
    if (sessionState != SessionLockState::Unknown) {
        qCWarning(smartLockerLog) << "lock command succeeded but session is not locked; retrying";
    }
    runtimeError_ = tr("The session did not lock; retrying after the away duration.");
    machine_.clearLocked(now());
    publishState();
}

void Daemon::updateErrorMessage() {
    QString message;
    if (!configError_.isEmpty()) {
        message = configError_;
    } else if (!bluetoothAvailable_) {
        message = adapter_.isEmpty()
            ? tr("Bluetooth adapter is unavailable; waiting for it to recover.")
            : tr("Bluetooth adapter %1 is unavailable; waiting for it to recover.").arg(adapter_);
    } else {
        message = runtimeError_;
    }
    if (lastError_ != message) {
        lastError_ = message;
        emit ErrorChanged(message);
    }
}

void Daemon::maybeNotify() {
    if (!prelockNotifications_) {
        closeNotification();
        notificationSentForEpisode_ = false;
        return;
    }
    const MachineState state = machine_.state();
    const bool counting = state == MachineState::AwaitingAbsence
        || (state == MachineState::Error && machine_.awayCountdownActive());
    if (!counting) {
        closeNotification();
        notificationSentForEpisode_ = false;
        return;
    }
    const TimePoint current = now();
    const std::optional<std::chrono::seconds> remaining = machine_.awayRemaining(current);
    if (!remaining.has_value()) {
        return;
    }
    const long long configuredLead = prelockLeadSeconds_ > 0
        ? prelockLeadSeconds_
        : machine_.awayDuration().count();
    const long long lead = std::min<long long>(configuredLead, machine_.awayDuration().count());
    if (remaining->count() > lead || notificationSentForEpisode_) {
        return;
    }
    notificationSentForEpisode_ = true;
    QDBusInterface notification{"org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                                QDBusConnection::sessionBus()};
    const QStringList actions = prelockSnoozeAction_ ? QStringList{QStringLiteral("snooze"), QStringLiteral("Snooze")}
                                                     : QStringList{};
    const int expireTimeout = static_cast<int>(std::max<long long>(1, remaining->count())) * 1000;
    const QDBusPendingCall call = notification.asyncCall(
        "Notify", "Bluetooth SmartLocker", notificationId_, "", "Bluetooth device away",
        "Screen will lock after the away duration.", actions, QVariantMap{}, expireTimeout);
    auto* watcher = new QDBusPendingCallWatcher{call, this};
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* w) {
        const QDBusPendingReply<uint> reply = *w;
        if (reply.isValid()) {
            notificationId_ = reply.value();
        }
        w->deleteLater();
    });
}

void Daemon::closeNotification() {
    if (notificationId_ == 0) {
        return;
    }
    QDBusInterface notification{"org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                                QDBusConnection::sessionBus()};
    notification.asyncCall("CloseNotification", notificationId_);
    notificationId_ = 0;
}

void Daemon::publishState() {
    updateErrorMessage();
    maybeNotify();
    const QString currentState = State();
    if (currentState != previousState_) {
        previousState_ = currentState;
        emit StateChanged(currentState);
    }
}

void Daemon::onActionInvoked(const uint id, const QString& actionKey) {
    if (id == notificationId_ && actionKey == QStringLiteral("snooze")) {
        Snooze(SnoozeSeconds());
    }
}

} // namespace smartlocker
