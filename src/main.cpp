#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <QDir>
#include <QSet>
#include <QJsonArray>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QStandardPaths>

#include <iostream>
#include <optional>

#include "smartlocker/config.hpp"
#include "smartlocker/daemon.hpp"
#include "smartlocker/device_spec.hpp"

Q_LOGGING_CATEGORY(smartLockerMainLog, "org.kde.smartlocker.main")

int main(int argc, char* argv[]) {
    QCoreApplication application{argc, argv};
    application.setApplicationName("kde-bluetooth-smartlocker");
    application.setApplicationVersion("0.20.1");

    QCommandLineParser parser;
    parser.setApplicationDescription("Lock-only Bluetooth presence daemon for desktop environments");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"device", "Bluetooth address or legacy BlueZ device object path to watch (repeatable, or set SMARTLOCKER_DEVICES).", "device"});
    parser.addOption({"away-seconds", "Absence duration before locking.", "seconds", "30"});
    parser.addOption({"snooze-seconds", "Maximum snooze duration.", "seconds", "30"});
    parser.addOption({"resume-grace-seconds", "Post-resume lock grace duration.", "seconds", "30"});
    parser.addOption({"minimum-present", "Required present devices for the simple policy.", "count", "1"});
    parser.addOption({"rssi-threshold", "Default per-device RSSI threshold in dBm.", "dBm", "-70"});
    parser.addOption({"rssi-hysteresis", "Default per-device RSSI hysteresis in dB.", "dB", "5"});
    parser.addOption({"rssi-samples", "Default per-device RSSI averaging window size.", "count", "3"});
    parser.addOption({"prelock-notify", "Notify when the pre-lock lead time is reached."});
    parser.addOption({"prelock-lead-seconds", "Pre-lock notification lead time before locking; 0 notifies when the away countdown starts.", "seconds", "0"});
    parser.addOption({"prelock-snooze-action", "Include a Snooze action in the pre-lock notification (information-only by default)."});
    parser.addOption({"startup-mode", "Startup policy: wait for the first observation or immediate absence countdown.", "mode", "wait"});
    parser.addOption({"adapter", "Bluetooth adapter identifier (for example hci0), or auto.", "adapter", "auto"});
    parser.addOption({"log-level", "Structured logging verbosity: debug, info, warning, or critical.", "level", "warning"});
    parser.addOption({"system-config", "System/default JSON configuration file.", "path", "/etc/kde-bluetooth-smartlocker/config.json"});
    parser.addOption({"user-config", "User JSON configuration layer written by the daemon's validated API.", "path", "~/.config/kde-bluetooth-smartlocker/config.json"});
    parser.addOption({"nixos-marker", "NixOS generation marker; changing it clears runtime overrides.", "path", "/etc/kde-bluetooth-smartlocker/generation"});
    parser.addOption({"lock-command", "Command used to lock the session.", "command", "loginctl"});
    parser.addOption({"lock-when-bluetooth-off", "Allow Bluetooth adapter unavailability to count toward locking (fail-secure startup opt-in)."});
    parser.process(application);

    const auto positive = [&parser](const QString& name) -> std::optional<int> {
        bool valid = false;
        const int value = parser.value(name).toInt(&valid);
        return valid && value > 0 ? std::optional{value} : std::nullopt;
    };
    const auto nonNegative = [&parser](const QString& name) -> std::optional<int> {
        bool valid = false;
        const int value = parser.value(name).toInt(&valid);
        return valid && value >= 0 ? std::optional{value} : std::nullopt;
    };
    const auto fail = [](const QString& message) {
        std::cerr << message.toStdString() << '\n';
    };
    const auto requirePositive = [&parser, &fail](std::initializer_list<const char*> names) -> bool {
        for (const char* name : names) {
            bool valid = false;
            const int value = parser.value(name).toInt(&valid);
            if (!valid || value <= 0) {
                fail(QStringLiteral("--%1 must be an integer greater than zero; got %2")
                         .arg(QString::fromLatin1(name), parser.value(name)));
                return false;
            }
        }
        return true;
    };
    const auto requireNonNegative = [&parser, &fail](std::initializer_list<const char*> names) -> bool {
        for (const char* name : names) {
            bool valid = false;
            const int value = parser.value(name).toInt(&valid);
            if (!valid || value < 0) {
                fail(QStringLiteral("--%1 must be a non-negative integer; got %2")
                         .arg(QString::fromLatin1(name), parser.value(name)));
                return false;
            }
        }
        return true;
    };
    if (!requireNonNegative({"away-seconds", "resume-grace-seconds"})
        || !requireNonNegative({"prelock-lead-seconds"})
        || !requirePositive({"snooze-seconds", "minimum-present", "rssi-hysteresis", "rssi-samples"})) {
        return 2;
    }
    const int awaySeconds = *nonNegative("away-seconds");
    const int snoozeSeconds = *positive("snooze-seconds");
    const int resumeGraceSeconds = *nonNegative("resume-grace-seconds");
    const int minimumPresent = *positive("minimum-present");
    const int rssiHysteresis = *positive("rssi-hysteresis");
    const int rssiSamples = *positive("rssi-samples");
    const int prelockLeadSeconds = *nonNegative("prelock-lead-seconds");
    bool rssiValid = false;
    const int rssiThreshold = parser.value("rssi-threshold").toInt(&rssiValid);
    if (!rssiValid) {
        fail(QStringLiteral("--rssi-threshold must be an integer; got %1").arg(parser.value("rssi-threshold")));
        return 2;
    }
    if (rssiThreshold < -100 || rssiThreshold > 0) {
        fail(QStringLiteral("--rssi-threshold must be within -100..0 dBm; got %1").arg(rssiThreshold));
        return 2;
    }
    const QString startupMode = parser.value("startup-mode");
    if (startupMode != QStringLiteral("wait") && startupMode != QStringLiteral("immediate")) {
        fail(QStringLiteral("--startup-mode must be wait or immediate; got %1").arg(startupMode));
        return 2;
    }
    const QString logLevel = parser.value("log-level");
    if (logLevel != QStringLiteral("debug") && logLevel != QStringLiteral("info") && logLevel != QStringLiteral("warning")
        && logLevel != QStringLiteral("critical")) {
        fail(QStringLiteral("--log-level must be debug, info, warning, or critical; got %1").arg(logLevel));
        return 2;
    }
    const QString adapterValue = parser.value("adapter");
    if (!adapterValue.isEmpty() && adapterValue != QStringLiteral("auto")
        && !QRegularExpression(QStringLiteral("^hci[0-9]+$")).match(adapterValue).hasMatch()) {
        fail(QStringLiteral("--adapter must be auto or an identifier such as hci0; got %1").arg(adapterValue));
        return 2;
    }

    QStringList specs = parser.values("device");
    specs.append(qEnvironmentVariable("SMARTLOCKER_DEVICES").split(';', Qt::SkipEmptyParts));
    QJsonArray deviceArray;
    QSet<QString> watchedMacs;
    for (const QString& rawSpec : specs) {
        const QString spec = rawSpec.trimmed();
        if (spec.isEmpty()) {
            continue;
        }
        const auto mac = smartlocker::normalizeDeviceSpec(spec.toStdString());
        if (!mac.has_value()) {
            fail(QStringLiteral("invalid Bluetooth device address or BlueZ device object path: %1").arg(spec));
            return 2;
        }
        const QString id = QString::fromStdString(*mac);
        if (watchedMacs.contains(id)) {
            fail(QStringLiteral("duplicate Bluetooth device address: %1").arg(id));
            return 2;
        }
        watchedMacs.insert(id);
        deviceArray.append(id);
    }
    if (!watchedMacs.isEmpty() && static_cast<qsizetype>(minimumPresent) > watchedMacs.size()) {
        fail(QStringLiteral("--minimum-present (%1) cannot exceed the configured device count (%2)")
                 .arg(minimumPresent)
                 .arg(static_cast<int>(watchedMacs.size())));
        return 2;
    }

    QJsonObject policy;
    policy.insert(QStringLiteral("mode"), QStringLiteral("simple"));
    policy.insert(QStringLiteral("minimumPresent"), minimumPresent);
    QJsonObject notifications;
    notifications.insert(QStringLiteral("enabled"), parser.isSet("prelock-notify"));
    notifications.insert(QStringLiteral("leadSeconds"), prelockLeadSeconds);
    notifications.insert(QStringLiteral("snoozeAction"), parser.isSet("prelock-snooze-action"));
    QJsonObject startup;
    startup.insert(QStringLiteral("mode"), startupMode);
    QJsonObject cliDefaults;
    cliDefaults.insert(QStringLiteral("awaySeconds"), awaySeconds);
    cliDefaults.insert(QStringLiteral("snoozeSeconds"), snoozeSeconds);
    cliDefaults.insert(QStringLiteral("resumeGraceSeconds"), resumeGraceSeconds);
    cliDefaults.insert(QStringLiteral("policy"), policy);
    cliDefaults.insert(QStringLiteral("notifications"), notifications);
    cliDefaults.insert(QStringLiteral("startup"), startup);
    cliDefaults.insert(QStringLiteral("adapter"), adapterValue == QStringLiteral("auto") ? QString{} : adapterValue);
    cliDefaults.insert(QStringLiteral("logLevel"), logLevel);
    cliDefaults.insert(QStringLiteral("lockWhenBluetoothOff"), parser.isSet("lock-when-bluetooth-off"));
    cliDefaults.insert(QStringLiteral("devices"), deviceArray);

    const QString systemConfigPath = parser.value("system-config");
    QString userConfigPath = parser.value("user-config");
    if (userConfigPath.startsWith(QStringLiteral("~/"))) {
        userConfigPath = QDir::homePath() + userConfigPath.mid(1);
    }
    smartlocker::ConfigStore configStore{systemConfigPath, userConfigPath};
    const smartlocker::ConfigLoadResult loaded = configStore.load(cliDefaults);
    const QString configError = loaded.valid ? QString{} : loaded.error;
    if (!configError.isEmpty()) {
        qWarning().noquote() << "configuration rejected; keeping CLI defaults:" << configError;
    }

    smartlocker::DaemonOptions daemonOptions;
    daemonOptions.systemConfigPath = systemConfigPath;
    daemonOptions.userConfigPath = userConfigPath;
    daemonOptions.nixosMarkerPath = parser.value("nixos-marker");
    daemonOptions.cliDefaults = cliDefaults;
    daemonOptions.rssiThreshold = rssiThreshold;
    daemonOptions.rssiHysteresis = rssiHysteresis;
    daemonOptions.rssiSamples = static_cast<std::size_t>(rssiSamples);
    daemonOptions.lockCommand = parser.value("lock-command");

    smartlocker::Daemon daemon{std::move(configStore), std::move(daemonOptions), configError};
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        fail(QStringLiteral("cannot connect to the session bus; is DBUS_SESSION_BUS_ADDRESS set?"));
        return 1;
    }
    if (!bus.registerObject("/SmartLocker", &daemon,
                            QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals)) {
        fail(QStringLiteral("failed to export /SmartLocker: %1").arg(bus.lastError().message()));
        return 1;
    }
    daemon.start();
    if (!bus.registerService("org.kde.SmartLocker1")) {
        fail(QStringLiteral("failed to register org.kde.SmartLocker1: %1").arg(bus.lastError().message()));
        return 1;
    }
    return application.exec();
}
