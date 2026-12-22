#include "smartlocker/bluez_monitor.hpp"

#include "smartlocker/bluez_types.hpp"
#include "smartlocker/device_spec.hpp"

#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QLoggingCategory>

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

Q_LOGGING_CATEGORY(bluezMonitorLog, "org.kde.smartlocker.bluez")

// Every real state change (connect, disconnect, add, remove, RSSI, adapter power) already
// arrives as a D-Bus signal, so the periodic enumeration is only a watchdog for a missed
// signal. Poll quickly while something is absent or not yet known, and slowly once every
// device is stably present, where there is nothing to detect.
constexpr int kFastRefreshMs = 5000;
constexpr int kSlowRefreshMs = 60000;

}

namespace smartlocker {

BluezMonitor::BluezMonitor(QObject* parent, QDBusConnection bus)
    : QObject(parent), bus_(std::move(bus)),
      serviceWatcher_("org.bluez", bus_, QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration, this) {
    qDBusRegisterMetaType<BluezObjects>();
    refreshTimer_.setInterval(kFastRefreshMs);
    connect(&refreshTimer_, &QTimer::timeout, this, [this] { enumerateDevices(); });
    probeTimer_.setInterval(probeIntervalMs_);
    connect(&probeTimer_, &QTimer::timeout, this, &BluezMonitor::probeDevices);
    discoveryStopTimer_.setSingleShot(true);
    discoveryStopTimer_.setInterval(5000);
    connect(&discoveryStopTimer_, &QTimer::timeout, this, &BluezMonitor::stopDiscovery);
    connect(&serviceWatcher_, &QDBusServiceWatcher::serviceRegistered, this, &BluezMonitor::onServiceRegistered);
    connect(&serviceWatcher_, &QDBusServiceWatcher::serviceUnregistered, this, &BluezMonitor::onServiceUnregistered);
}

void BluezMonitor::onServiceRegistered(const QString&) {
    emit availabilityChanged(true);
    enumerateDevices();
}

void BluezMonitor::onServiceUnregistered(const QString&) {
    const QStringList previouslyResolved = macToPaths_.keys();
    connectionStates_.clear();
    pathConnectionStates_.clear();
    everConnected_.clear();
    lastRssi_.clear();
    awaitingFreshRssi_.clear();
    macToPaths_.clear();
    pathToMac_.clear();
    deviceNames_.clear();
    probingInFlight_.clear();
    discoveringAdapters_.clear();
    probeTimer_.stop();
    discoveryStopTimer_.stop();
    const bool hadDevices = !availableDevices_.isEmpty();
    const bool hadAdapters = !availableAdapters_.isEmpty();
    availableDevices_.clear();
    availableAdapters_.clear();
    for (const QString& mac : previouslyResolved) {
        emit deviceObserved(mac, false, 0, false);
    }
    emit selectedDevicesChanged(autoSelect_ ? QStringList{} : watchedMacs_.values());
    emit availabilityChanged(false);
    if (hadDevices) emit availableDevicesChanged();
    if (hadAdapters) emit availableAdaptersChanged();
}

void BluezMonitor::setRefreshInterval(const int milliseconds) {
    // A positive value pins the watchdog, disabling the adaptive backoff, so tests are not
    // subject to the slow interval once the observed set settles.
    pinnedRefreshIntervalMs_ = milliseconds;
    refreshTimer_.setInterval(milliseconds);
}

void BluezMonitor::setAdapter(const QString& adapter) {
    if (adapter_ == adapter) {
        return;
    }
    adapter_ = adapter;
    if (started_) {
        enumerateDevices();
    }
}

void BluezMonitor::setActiveProbing(const bool enabled) {
    if (activeProbing_ == enabled) {
        return;
    }
    activeProbing_ = enabled;
    if (!activeProbing_) {
        probeTimer_.stop();
        stopDiscovery();
    } else if (started_) {
        probeTimer_.start(probeIntervalMs_);
    }
}

void BluezMonitor::setProbeInterval(const int milliseconds) {
    probeIntervalMs_ = milliseconds;
    if (activeProbing_ && probeTimer_.isActive()) {
        probeTimer_.start(probeIntervalMs_);
    }
}

void BluezMonitor::updateSelection(const QSet<QString>& watchedMacs, const bool autoSelect) {
    watchedMacs_ = watchedMacs;
    autoSelect_ = autoSelect;
    if (started_) {
        enumerateDevices();
    }
}

void BluezMonitor::reinitialize() {
    if (!started_) {
        return;
    }
    stopDiscovery();
    probingInFlight_.clear();
    QDBusConnectionInterface* interface = bus_.interface();
    const bool connected = interface != nullptr && interface->isServiceRegistered("org.bluez");
    if (!connected) {
        emit availabilityChanged(false);
        return;
    }
    connectionStates_.clear();
    pathConnectionStates_.clear();
    everConnected_.clear();
    lastRssi_.clear();
    awaitingFreshRssi_.clear();
    macToPaths_.clear();
    pathToMac_.clear();
    deviceNames_.clear();
    reportedAbsent_.clear();
    emit availabilityChanged(true);
    enumerateDevices();
    if (activeProbing_) {
        probeTimer_.start(probeIntervalMs_);
    }
}

bool BluezMonitor::deviceAdmittedByAdapter(const QString& path) const {
    if (adapter_.isEmpty()) {
        return true;
    }
    const QString prefix = QStringLiteral("/org/bluez/%1/").arg(adapter_);
    return path.startsWith(prefix);
}

QString BluezMonitor::deviceName(const QString& mac) const {
    return deviceNames_.value(mac);
}

void BluezMonitor::start(const QSet<QString>& watchedMacs, const bool autoSelect) {
    if (started_) {
        return;
    }
    started_ = true;
    watchedMacs_ = watchedMacs;
    autoSelect_ = autoSelect;
    QDBusConnectionInterface* interface = bus_.interface();
    if (interface != nullptr) {
        interface->setTimeout(2000);
    }
    const bool connected = interface != nullptr && interface->isServiceRegistered("org.bluez");
    emit availabilityChanged(connected);
    bus_.connect("org.bluez", QString{}, "org.freedesktop.DBus.Properties", "PropertiesChanged", this,
                 SLOT(onPropertiesChanged(QString,QVariantMap,QStringList,QDBusMessage)));
    bus_.connect("org.bluez", QString{}, "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", this,
                 SLOT(onInterfacesRemoved(QDBusObjectPath,QStringList)));
    bus_.connect("org.bluez", QString{}, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", this, SLOT(onInterfacesAdded()));
    refreshTimer_.start();
    if (activeProbing_) {
        probeTimer_.start(probeIntervalMs_);
    }
    if (connected) {
        enumerateDevices();
    }
}

void BluezMonitor::enumerateDevices() {
    QDBusInterface manager{"org.bluez", "/", "org.freedesktop.DBus.ObjectManager", bus_};
    manager.setTimeout(2000);
    const QDBusReply<BluezObjects> reply = manager.call("GetManagedObjects");
    // A typed reply covers both failure modes: an error reply is invalid, and so is a
    // payload that cannot be demarshalled into the object-manager shape. Either way the
    // previous device set is kept, rather than being replaced by a partial read.
    if (!reply.isValid()) {
        qCWarning(bluezMonitorLog) << "failed to enumerate BlueZ objects:" << reply.error().message();
        return;
    }
    const BluezObjects objects = reply.value();
    bool hasAdapter = false;
    QStringList nextAdapters;
    QMap<QString, QVariantMap> availableByMac;
    QMap<QString, QStringList> nextMacToPaths;
    for (auto object = objects.cbegin(); object != objects.cend(); ++object) {
        const QString objectPath = object.key().path();
        const auto adapter = object.value().constFind("org.bluez.Adapter1");
        if (adapter != object.value().cend()) {
            const QString adapterId = objectPath.section('/', -1);
            if (!adapterId.isEmpty() && !nextAdapters.contains(adapterId)) {
                nextAdapters.append(adapterId);
            }
            if ((adapter_.isEmpty() || adapterId == adapter_) && adapter.value().value("Powered", true).toBool()) {
                hasAdapter = true;
            }
        }
        const auto device = object.value().constFind("org.bluez.Device1");
        if (device == object.value().cend() || !deviceAdmittedByAdapter(objectPath)) {
            continue;
        }
        const QVariantMap& properties = device.value();
        const QString rawAddress = properties.value("Address").toString();
        const auto mac = normalizeDeviceSpec(rawAddress.toStdString());
        if (!mac.has_value()) {
            continue;
        }
        const QString macId = QString::fromStdString(*mac);
        const bool paired = properties.value("Paired").toBool();
        const bool trusted = properties.value("Trusted").toBool();
        if (paired || trusted) {
            QVariantMap entry = availableByMac.value(macId);
            if (entry.isEmpty()) {
                entry.insert(QStringLiteral("address"), macId);
                entry.insert(QStringLiteral("name"), QString{});
                entry.insert(QStringLiteral("path"), objectPath);
                entry.insert(QStringLiteral("adapter"), objectPath.section('/', 3, 3));
                entry.insert(QStringLiteral("paired"), false);
                entry.insert(QStringLiteral("trusted"), false);
                entry.insert(QStringLiteral("connected"), false);
            }
            const QString alias = properties.value("Alias").toString();
            const QString displayName = alias.isEmpty() ? properties.value("Name").toString() : alias;
            if (!displayName.isEmpty() && entry.value(QStringLiteral("name")).toString().isEmpty()) {
                entry.insert(QStringLiteral("name"), displayName);
            }
            entry.insert(QStringLiteral("paired"), entry.value(QStringLiteral("paired")).toBool() || paired);
            entry.insert(QStringLiteral("trusted"), entry.value(QStringLiteral("trusted")).toBool() || trusted);
            entry.insert(QStringLiteral("connected"),
                         entry.value(QStringLiteral("connected")).toBool() || properties.value("Connected").toBool());
            entry.insert(QStringLiteral("watched"), watchedMacs_.contains(macId));
            availableByMac.insert(macId, entry);
        }
        if (autoSelect_ ? autoSelectedDevice(paired, trusted) : watchedMacs_.contains(macId)) {
            nextMacToPaths[macId].append(objectPath);
        }
    }
    nextAdapters.sort();
    QList<QVariantMap> nextAvailableDevices;
    for (auto it = availableByMac.cbegin(); it != availableByMac.cend(); ++it) {
        nextAvailableDevices.append(it.value());
    }
    if (nextAdapters != availableAdapters_) {
        availableAdapters_ = nextAdapters;
        emit availableAdaptersChanged();
    }
    if (nextAvailableDevices != availableDevices_) {
        availableDevices_ = nextAvailableDevices;
        emit availableDevicesChanged();
    }
    emit availabilityChanged(hasAdapter);
    QSet<QString> previous;
    QSet<QString> current;
    for (auto it = macToPaths_.cbegin(); it != macToPaths_.cend(); ++it) previous.insert(it.key());
    for (auto it = nextMacToPaths.cbegin(); it != nextMacToPaths.cend(); ++it) current.insert(it.key());
    for (const QString& mac : previous - current) {
        // Drop every per-MAC cache entry, or names and connection state accumulate for
        // devices that are no longer present.
        deviceNames_.remove(mac);
        connectionStates_.remove(mac);
        everConnected_.remove(mac);
        lastRssi_.remove(mac);
        awaitingFreshRssi_.remove(mac);
        emit deviceObserved(mac, false, 0, false);
    }
    if (!autoSelect_) {
        // Edge-triggered: never-present devices must not spam the journal per tick.
        QSet<QString> stillAbsent;
        for (const QString& mac : watchedMacs_ - current) {
            stillAbsent.insert(mac);
            if (!reportedAbsent_.contains(mac)) {
                qCDebug(bluezMonitorLog) << "configured Bluetooth device is currently absent:" << mac;
            }
            // A configured device that BlueZ does not expose is genuinely absent, and this
            // has to be reported: without an observation the state machine never gets past
            // its "seen at least one device" gate, so it would sit in Starting forever and
            // the session would never lock. Absence is only concluded while an adapter is
            // powered, so a controller failure still cannot provoke a lock.
            if (hasAdapter) {
                emit deviceObserved(mac, false, 0, false);
            }
        }
        reportedAbsent_ = stillAbsent;
    } else {
        reportedAbsent_.clear();
    }
    macToPaths_ = nextMacToPaths;
    pathToMac_.clear();
    for (auto it = macToPaths_.cbegin(); it != macToPaths_.cend(); ++it) {
        for (const QString& path : it.value()) {
            pathToMac_.insert(path, it.key());
        }
    }
    const QStringList selected = autoSelect_ ? macToPaths_.keys() : watchedMacs_.values();
    emit selectedDevicesChanged(selected);
    // "Settled" must mean the observed set stopped changing. Comparing against the
    // configured set would wrongly report settled in auto-select mode, where that set is
    // empty, even while devices are appearing and disappearing.
    const bool settled = !current.isEmpty() && previous == current;
    if (pinnedRefreshIntervalMs_ > 0) {
        refreshTimer_.start(pinnedRefreshIntervalMs_);
    } else if (refreshTimer_.isActive()) {
        refreshTimer_.start(settled ? kSlowRefreshMs : kFastRefreshMs);
    }
    for (auto mapping = macToPaths_.cbegin(); mapping != macToPaths_.cend(); ++mapping) {
        const QString mac = mapping.key();
        // One address can be reachable through several Device1 objects (e.g. paired on
        // more than one adapter). Presence is the union over those objects, otherwise a
        // disconnected duplicate would mask a connected one and fabricate an absence.
        bool connected = false;
        QString name;
        bool hasRssi = false;
        int rssiDbm = 0;
        for (const QString& path : mapping.value()) {
            const QVariantMap properties = objects.value(QDBusObjectPath{path}).value("org.bluez.Device1");
            if (name.isEmpty()) {
                const QString alias = properties.value("Alias").toString();
                name = alias.isEmpty() ? properties.value("Name").toString() : alias;
            }
            const bool pathConnected = properties.value("Connected").toBool();
            if (pathConnected && pathConnectionStates_.contains(path) && !pathConnectionStates_.value(path)) {
                lastRssi_.remove(mac);
                awaitingFreshRssi_.insert(mac);
            }
            pathConnectionStates_.insert(path, pathConnected);
            if (pathConnected) {
                connected = true;
                if (!hasRssi && properties.contains("RSSI") && !awaitingFreshRssi_.contains(mac)) {
                    hasRssi = true;
                    rssiDbm = properties.value("RSSI").toInt();
                }
            }
        }
        const QString prev = deviceNames_.value(mac);
        if (name.isEmpty()) {
            deviceNames_.remove(mac);
        } else {
            deviceNames_.insert(mac, name);
        }
        if (name != prev) {
            emit deviceNameChanged(mac, name);
        }
        if (connected) {
            everConnected_.insert(mac, true);
        }
        // The periodic re-enumeration re-reads the same cached properties every tick. Only
        // report a genuine change: re-emitting unchanged values would count one RSSI
        // snapshot as a fresh sample each time, collapsing the averaging window.
        const bool isNew = !connectionStates_.contains(mac);
        const bool presenceChanged = isNew || connectionStates_.value(mac) != connected;
        const bool hasCachedRssi = lastRssi_.contains(mac);
        const bool rssiChanged = connected && (isNew || hasCachedRssi != hasRssi || (hasRssi && lastRssi_.value(mac) != rssiDbm));
        connectionStates_.insert(mac, connected);
        if (connected && hasRssi) {
            lastRssi_.insert(mac, rssiDbm);
        } else if (connected && !awaitingFreshRssi_.contains(mac)) {
            // A device that stops reporting RSSI must not leave a cached reading behind,
            // both for change detection and because stale RSSI must never imply presence.
            lastRssi_.remove(mac);
        }
        if (presenceChanged || rssiChanged) {
            emit deviceObserved(mac, connected, rssiDbm, hasRssi);
        }
    }
    // QMap iterators dereference to the mapped value, so a range-constructed QSet
    // would hold MACs rather than object paths and prune every live entry. Insert keys.
    QSet<QString> livePaths;
    livePaths.reserve(pathToMac_.size());
    for (auto it = pathToMac_.cbegin(); it != pathToMac_.cend(); ++it) {
        livePaths.insert(it.key());
    }
    for (auto it = pathConnectionStates_.begin(); it != pathConnectionStates_.end();) {
        it = livePaths.contains(it.key()) ? std::next(it) : pathConnectionStates_.erase(it);
    }
}

bool BluezMonitor::macConnected(const QString& mac) const {
    const auto it = macToPaths_.constFind(mac);
    if (it == macToPaths_.cend()) {
        return false;
    }
    for (const QString& path : it.value()) {
        if (pathConnectionStates_.value(path, false)) {
            return true;
        }
    }
    return false;
}

void BluezMonitor::onPropertiesChanged(const QString& interface, const QVariantMap& changed, const QStringList& invalidated,
                                       const QDBusMessage& message) {
    if (interface == "org.bluez.Adapter1") {
        if (changed.contains("Powered") || invalidated.contains("Powered")) {
            enumerateDevices();
        }
        return;
    }
    if (interface != "org.bluez.Device1") {
        return;
    }
    const QString path = message.path();
    if (!deviceAdmittedByAdapter(path)) {
        return;
    }
    const auto macIt = pathToMac_.constFind(path);
    if (macIt == pathToMac_.cend()) {
        enumerateDevices();
        return;
    }
    const QString mac = macIt.value();
    const auto connected = changed.constFind("Connected");
    const auto rssi = changed.constFind("RSSI");
    if (connected != changed.cend()) {
        pathConnectionStates_.insert(path, connected->toBool());
        if (connected->toBool()) {
            everConnected_.insert(mac, true);
            lastRssi_.remove(mac);
            awaitingFreshRssi_.insert(mac);
        }
    }
    if (changed.contains("Address") || changed.contains("Paired") || changed.contains("Trusted")
        || changed.contains("Name") || changed.contains("Alias")
        || invalidated.contains("Address") || invalidated.contains("Paired") || invalidated.contains("Trusted")
        || invalidated.contains("Name") || invalidated.contains("Alias")
        || invalidated.contains("Connected") || invalidated.contains("RSSI")) {
        enumerateDevices();
        return;
    }
    if (connected == changed.cend() && rssi == changed.cend()) {
        return;
    }
    const bool isConnected = macConnected(mac);
    connectionStates_.insert(mac, isConnected);
    // The reporting path's own state must authorise the reading: a disconnected duplicate
    // must never refresh the MAC-level RSSI while another path keeps the MAC present.
    const bool pathConnected = pathConnectionStates_.value(path, false);
    if (rssi != changed.cend() && (pathConnected || !isConnected)) {
        lastRssi_.insert(mac, rssi->toInt());
        awaitingFreshRssi_.remove(mac);
        emit deviceObserved(mac, isConnected, rssi->toInt(), true);
    } else {
        if (everConnected_.value(mac, false) && !isConnected) {
            lastRssi_.remove(mac);
        }
        emit deviceObserved(mac, isConnected, 0, false);
    }
}

void BluezMonitor::onInterfacesAdded() {
    enumerateDevices();
}

void BluezMonitor::onInterfacesRemoved(const QDBusObjectPath& path, const QStringList& interfaces) {
    if (interfaces.contains("org.bluez.Adapter1")) {
        enumerateDevices();
        return;
    }
    if (!interfaces.contains("org.bluez.Device1")) {
        return;
    }
    const auto macIt = pathToMac_.constFind(path.path());
    if (macIt == pathToMac_.cend()) {
        // The path is not mapped, so it cannot be attributed to an address, but the object
        // set did change: re-enumerate rather than leaving the caches unreconciled.
        enumerateDevices();
        return;
    }
    const QString mac = macIt.value();
    pathToMac_.erase(macIt);
    pathConnectionStates_.remove(path.path());
    auto paths = macToPaths_.find(mac);
    if (paths != macToPaths_.end()) {
        paths->erase(std::remove(paths->begin(), paths->end(), path.path()), paths->end());
    }
    if (paths == macToPaths_.end() || paths->isEmpty()) {
        // The last path for this address is gone, so BlueZ dropping it is definitive absence.
        // It is reported explicitly because the enumeration below can no longer see the device
        // in its previous-vs-current diff, and without this the away countdown never starts.
        macToPaths_.remove(mac);
        deviceNames_.remove(mac);
        connectionStates_.remove(mac);
        everConnected_.remove(mac);
        lastRssi_.remove(mac);
        awaitingFreshRssi_.remove(mac);
        emit deviceObserved(mac, false, 0, false);
    }
    // When another path for the same address survives, presence is the union over the
    // remaining objects; the enumeration recomputes it and reports only a real change.
    enumerateDevices();
}

void BluezMonitor::probeDevices() {
    if (!activeProbing_ || !started_) {
        return;
    }
    bool needDiscovery = false;
    QSet<QString> candidates = watchedMacs_;
    if (autoSelect_) {
        candidates = QSet<QString>{connectionStates_.keyBegin(), connectionStates_.keyEnd()};
    }
    for (const QString& mac : candidates) {
        if (macConnected(mac)) {
            continue;
        }
        const auto paths = macToPaths_.constFind(mac);
        if (paths == macToPaths_.cend() || paths->isEmpty()) {
            needDiscovery = true;
            continue;
        }
        if (probingInFlight_.contains(mac)) {
            continue;
        }
        const QString path = paths->value(0);
        probingInFlight_.insert(mac);
        QDBusInterface device{QStringLiteral("org.bluez"), path, QStringLiteral("org.bluez.Device1"), bus_};
        device.setTimeout(25000);
        const QDBusPendingCall call = device.asyncCall(QStringLiteral("Connect"));
        auto* watcher = new QDBusPendingCallWatcher{call, this};
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, mac, path]() {
            const QDBusPendingReply<> reply = *watcher;
            watcher->deleteLater();
            probingInFlight_.remove(mac);
            if (reply.isError()) {
                qCDebug(bluezMonitorLog) << "active presence probe failed for" << mac << "via" << path << ":"
                                         << reply.error().message();
            }
        });
    }
    if (needDiscovery) {
        const QStringList adapters = adapter_.isEmpty() ? availableAdapters_ : QStringList{adapter_};
        for (const QString& id : adapters) {
            if (discoveringAdapters_.contains(id)) {
                continue;
            }
            QDBusInterface adapter{QStringLiteral("org.bluez"), QStringLiteral("/org/bluez/%1").arg(id),
                                   QStringLiteral("org.bluez.Adapter1"), bus_};
            adapter.setTimeout(2000);
            adapter.asyncCall(QStringLiteral("StartDiscovery"));
            discoveringAdapters_.insert(id);
        }
        if (!discoveringAdapters_.isEmpty() && !discoveryStopTimer_.isActive()) {
            discoveryStopTimer_.start();
        }
    }
}

void BluezMonitor::stopDiscovery() {
    for (const QString& id : discoveringAdapters_) {
        QDBusInterface adapter{QStringLiteral("org.bluez"), QStringLiteral("/org/bluez/%1").arg(id),
                               QStringLiteral("org.bluez.Adapter1"), bus_};
        adapter.setTimeout(2000);
        adapter.asyncCall(QStringLiteral("StopDiscovery"));
    }
    discoveringAdapters_.clear();
    discoveryStopTimer_.stop();
}

}
