#pragma once

#include <chrono>
#include <compare>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace smartlocker {

using TimePoint = std::chrono::steady_clock::time_point;
inline constexpr std::chrono::seconds kRssiFreshness{10};

enum class Action {
    None,
    Lock,
};

enum class MachineState {
    Starting,
    Monitoring,
    AwaitingAbsence,
    Snoozed,
    Disabled,
    Error,
    Locked,
};

struct DeviceId {
    std::string value;

    auto operator<=>(const DeviceId&) const = default;
};

struct DeviceObservation {
    bool connected;
    std::optional<int> rssiDbm;
};

struct DeviceSignal {
    int rssiDbm;
    bool connected;
};

// Advanced multi-device policy expressions (owner decision Q26): named device
// groups combined with nested AND/OR expressions. A group is satisfied when any
// of its member devices is present. No separate required/optional roles exist.
struct PolicyExpression {
    enum class Kind {
        Device,
        Group,
        And,
        Or,
    };

    Kind kind{Kind::Device};
    std::string name;
    std::vector<PolicyExpression> children;

    static PolicyExpression device(std::string deviceId) {
        return PolicyExpression{Kind::Device, std::move(deviceId), {}};
    }
    static PolicyExpression group(std::string groupName) {
        return PolicyExpression{Kind::Group, std::move(groupName), {}};
    }
    static PolicyExpression allOf(std::vector<PolicyExpression> nodes) {
        return PolicyExpression{Kind::And, {}, std::move(nodes)};
    }
    static PolicyExpression anyOf(std::vector<PolicyExpression> nodes) {
        return PolicyExpression{Kind::Or, {}, std::move(nodes)};
    }
};

enum class StartupMode {
    WaitForObservation,
    Immediate,
};

struct DeviceConfiguration {
    DeviceId id;
    std::optional<int> rssiThresholdDbm;
    int rssiHysteresisDb;
    std::size_t rssiSampleCount;
    bool enabled{true};
    bool bleEnabled{true};
    bool connectionEnabled{true};
    std::optional<int> connectionRssiThresholdDbm{};
};

struct StateMachineConfiguration {
    std::chrono::seconds awayDuration;
    std::chrono::seconds snoozeDurationCap;
    std::chrono::seconds postResumeGrace;
    std::size_t minimumPresentDevices;
    std::vector<DeviceConfiguration> devices;
    bool enabled{true};
    // Startup behaviour (owner decision Q14). The safe default waits until the device
    // policy has been observed once before absence-locking begins. Immediate mode begins
    // the away countdown as soon as Bluetooth is available, even without a first reading.
    // Startup/controller failure still waits and retries without locking (Q22).
    bool requireInitialObservation{true};

    // Owner decision Q22-RUNTIME: after a previously healthy observation, an unavailable
    // adapter reports the error and uses the normal configured away duration before locking.
    // This opt-in additionally treats an unavailable adapter as absence during startup
    // (fail-secure mode; off by default so startup failures never lock).
    bool lockWhenBluetoothUnavailable{false};

    // Owner decision Q26: when set, presence uses this named-group boolean expression
    // instead of the flat N-of-M threshold. Validated against the configured devices.
    std::optional<PolicyExpression> policyExpression{};
    std::map<std::string, std::vector<DeviceId>> policyGroups{};
};

class StateMachine {
public:
    explicit StateMachine(StateMachineConfiguration configuration);

    void setBluetoothAvailable(bool available, TimePoint now);
    void setEnabled(bool enabled, TimePoint now);
    void setDeviceEnabled(const DeviceId& id, bool enabled, TimePoint now);
    void setDeviceRssiThreshold(const DeviceId& id, int thresholdDbm, TimePoint now);
    void setDeviceConnectionRssiThreshold(const DeviceId& id, int thresholdDbm, TimePoint now);
    void setDeviceBleEnabled(const DeviceId& id, bool enabled, TimePoint now);
    void setDeviceConnectionEnabled(const DeviceId& id, bool enabled, TimePoint now);
    void setDeviceRssiHysteresis(const DeviceId& id, int hysteresisDb, TimePoint now);
    void setDeviceRssiSamples(const DeviceId& id, std::size_t sampleCount, TimePoint now);
    void setAwayDuration(std::chrono::seconds duration, TimePoint now);
    void setSnoozeDurationCap(std::chrono::seconds duration, TimePoint now);
    void setPostResumeGrace(std::chrono::seconds duration, TimePoint now);
    void setMinimumPresentDevices(std::size_t minimum, TimePoint now);
    void setRequireInitialObservation(bool require, TimePoint now);
    void setLockWhenBluetoothUnavailable(bool enabled, TimePoint now);
    // Passing std::nullopt returns to the simple N-of-M policy.
    void setAdvancedPolicy(std::optional<PolicyExpression> expression,
                           std::map<std::string, std::vector<DeviceId>> groups, TimePoint now);
    void addDevice(DeviceConfiguration configuration, TimePoint now);
    void removeDevice(const DeviceId& id, TimePoint now);
    void snooze(std::chrono::seconds duration, TimePoint now);
    void resume(TimePoint now);
    void observe(const DeviceId& id, DeviceObservation observation, TimePoint now);
    void clearLocked(TimePoint now);
    [[nodiscard]] Action advanceTo(TimePoint now);
    [[nodiscard]] MachineState state() const;
    [[nodiscard]] std::chrono::seconds awayDuration() const;
    [[nodiscard]] std::chrono::seconds snoozeDurationCap() const;
    [[nodiscard]] std::chrono::seconds postResumeGrace() const;
    [[nodiscard]] std::size_t minimumPresentDevices() const;
    [[nodiscard]] bool requireInitialObservation() const;
    [[nodiscard]] bool lockWhenBluetoothUnavailable() const;
    [[nodiscard]] bool usesAdvancedPolicy() const;
    [[nodiscard]] const std::optional<PolicyExpression>& policyExpression() const;
    [[nodiscard]] const std::map<std::string, std::vector<DeviceId>>& policyGroups() const;
    [[nodiscard]] bool policySatisfied(TimePoint now) const;
    [[nodiscard]] std::optional<std::chrono::seconds> awayRemaining(TimePoint now) const;
    [[nodiscard]] bool awayCountdownActive() const;
    [[nodiscard]] bool deviceEnabled(const DeviceId& id) const;
    [[nodiscard]] int deviceRssiThreshold(const DeviceId& id) const;
    [[nodiscard]] int deviceConnectionRssiThreshold(const DeviceId& id) const;
    [[nodiscard]] int deviceRssiHysteresis(const DeviceId& id) const;
    [[nodiscard]] std::size_t deviceRssiSamples(const DeviceId& id) const;
    [[nodiscard]] std::optional<DeviceSignal> deviceLastSignal(const DeviceId& id, TimePoint now) const;
    [[nodiscard]] std::optional<int> deviceLastBleRssiDbm(const DeviceId& id, TimePoint now) const;
    [[nodiscard]] std::optional<int> deviceLastConnectionRssiDbm(const DeviceId& id, TimePoint now) const;

private:
    struct DeviceRuntime {
        bool observed{false};
        bool connected{false};
        std::optional<bool> rssiPresent;
        std::optional<TimePoint> rssiObservedAt;
        bool rssiObservedConnected{false};
        std::vector<int> rssiSamples;
        std::optional<int> lastBleRssiDbm;
        std::optional<TimePoint> lastBleRssiObservedAt;
        std::optional<int> lastConnectionRssiDbm;
        std::optional<TimePoint> lastConnectionRssiObservedAt;
    };

    [[nodiscard]] bool isPresent(const DeviceConfiguration& configuration, const DeviceRuntime& runtime, TimePoint now) const;
    void updateRssiPresence(const DeviceConfiguration& configuration, DeviceRuntime& runtime);
    [[nodiscard]] std::size_t presentDeviceCount(TimePoint now) const;
    [[nodiscard]] bool evaluateExpression(const PolicyExpression& expression, TimePoint now) const;
    void validateAdvancedPolicy(const std::optional<PolicyExpression>& expression,
                                const std::map<std::string, std::vector<DeviceId>>& groups) const;
    void updateState(TimePoint now);

    StateMachineConfiguration configuration_;
    std::map<DeviceId, DeviceConfiguration> deviceConfigurations_;
    std::map<DeviceId, DeviceRuntime> devices_;
    bool bluetoothAvailable_{false};
    bool enabled_{true};
    bool observedAtLeastOneDevice_{false};
    bool locked_{false};
    std::optional<TimePoint> awaySince_;
    std::optional<TimePoint> snoozedUntil_;
    std::optional<TimePoint> resumeGraceUntil_;
    MachineState state_{MachineState::Starting};
};

}
