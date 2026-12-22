#pragma once

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QMap>
#include <QVariantMap>
#include <QObject>
#include <QSet>
#include <QDBusServiceWatcher>
#include <QTimer>

namespace smartlocker {

class BluezMonitor final : public QObject {
    Q_OBJECT

public:
    explicit BluezMonitor(QObject* parent = nullptr, QDBusConnection bus = QDBusConnection::systemBus());
    void start(const QSet<QString>& watchedMacs, bool autoSelect);
    void setRefreshInterval(int milliseconds);
    void setAdapter(const QString& adapter);
    [[nodiscard]] QString adapter() const { return adapter_; }
    void setActiveProbing(bool enabled);
    void setProbeInterval(int milliseconds);
    void reinitialize();
    void updateSelection(const QSet<QString>& watchedMacs, bool autoSelect);
    [[nodiscard]] QString deviceName(const QString& mac) const;
    [[nodiscard]] QList<QVariantMap> availableDevices() const { return availableDevices_; }
    [[nodiscard]] QStringList availableAdapters() const { return availableAdapters_; }

signals:
    void availabilityChanged(bool available);
    void deviceObserved(const QString& mac, bool connected, int rssiDbm, bool hasRssi);
    void selectedDevicesChanged(const QStringList& macs);
    void deviceNameChanged(const QString& mac, const QString& name);
    void availableDevicesChanged();
    void availableAdaptersChanged();

private slots:
    void onPropertiesChanged(const QString& interface, const QVariantMap& changed, const QStringList& invalidated,
                             const QDBusMessage& message);
    void onInterfacesRemoved(const QDBusObjectPath& path, const QStringList& interfaces);
    void onInterfacesAdded();
    void onServiceRegistered(const QString& service);
    void onServiceUnregistered(const QString& service);

private:
    void enumerateDevices();
    void probeDevices();
    void stopDiscovery();
    [[nodiscard]] bool macConnected(const QString& mac) const;
    [[nodiscard]] bool deviceAdmittedByAdapter(const QString& path) const;

    QDBusConnection bus_;
    QMap<QString, bool> connectionStates_;
    QMap<QString, bool> pathConnectionStates_;
    QMap<QString, bool> everConnected_;
    QMap<QString, int> lastRssi_;
    QSet<QString> awaitingFreshRssi_;
    QMap<QString, QStringList> macToPaths_;
    QMap<QString, QString> pathToMac_;
    QMap<QString, QString> deviceNames_;
    QSet<QString> watchedMacs_;
    QSet<QString> reportedAbsent_;
    QList<QVariantMap> availableDevices_;
    QStringList availableAdapters_;
    QSet<QString> probingInFlight_;
    QSet<QString> discoveringAdapters_;
    QString adapter_;
    bool autoSelect_{false};
    bool started_{false};
    bool activeProbing_{false};
    QTimer refreshTimer_;
    QTimer probeTimer_;
    QTimer discoveryStopTimer_;
    int pinnedRefreshIntervalMs_{0};
    int probeIntervalMs_{30000};
    QDBusServiceWatcher serviceWatcher_;
};

}
