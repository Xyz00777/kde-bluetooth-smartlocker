// Pure-QML bridge for kde-bluetooth-smartlocker. This deliberately avoids
// org.kde.smartlocker so it works with Quickshell's system Qt; all daemon
// access goes through busctl over the session bus.
import QtQuick
import Quickshell.Io

Item {
    id: root

    // Deliberately not named `state`: Item.state is a state-machine property,
    // and assigning state names that have no matching State object resets it.
    property string stateName: "unavailable"
    property var devices: []
    property int snoozeSeconds: 30
    property int awaySeconds: 30
    property int resumeGraceSeconds: 30
    property int minimumPresent: 1
    property string policyJson: ""
    property bool prelockNotify: false
    property int prelockLeadSeconds: 0
    property bool prelockSnoozeAction: false
    property string startupMode: "wait"
    property string adapter: ""
    property var availableAdapters: []
    property string logLevel: "warning"
    property bool strictMode: false
    property var availableDevices: []
    property string lastError: ""
    property int refreshIntervalSec: 2
    readonly property bool available: stateName !== "unavailable"
    readonly property bool monitoring: stateName === "monitoring" || stateName === "away" || stateName === "snoozed"
    signal changed()

    // Daemon truth and optimistic values are keyed by canonical MAC address.
    property var internalSettings: ({})
    property var pendingEnabled: ({})
    property var pendingBleEnabled: ({})
    property var pendingConnectionEnabled: ({})
    property var pendingThresholds: ({})
    property var pendingConnectionThresholds: ({})
    property var pendingHysteresis: ({})
    property var pendingSamples: ({})
    property var pendingState: null
    property var mutationQueue: []
    property var currentMutation: null
    property int mutationSeq: 0
    property var pendingEnabledToken: ({})
    property var pendingBleToken: ({})
    property var pendingConnectionToken: ({})
    property var pendingThresholdToken: ({})
    property var pendingConnectionThresholdToken: ({})
    property var pendingHysteresisToken: ({})
    property var pendingSamplesToken: ({})
    property int pendingStateToken: 0
    property bool refreshAgain: false
    property bool refreshExpected: false
    property bool refreshStarted: false

    readonly property string readScript:
        "if ! command -v busctl >/dev/null 2>&1; then printf '__SL_ERROR__busctl is not installed\\n'; exit 127; fi; " +
        "printf '__SL_STATE__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 State; printf '\\n'; " +
        "printf '__SL_DEVICES__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 Devices; printf '\\n'; " +
        "printf '__SL_SETTINGS__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 DeviceSettings; printf '\\n'; " +
        "printf '__SL_SNOOZE__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 SnoozeSeconds; printf '\\n'; " +
        "printf '__SL_AWAY__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 AwaySeconds; printf '\\n'; " +
        "printf '__SL_RESUME__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 ResumeGraceSeconds; printf '\\n'; " +
        "printf '__SL_MINIMUM__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 MinimumPresent; printf '\\n'; " +
        "printf '__SL_POLICY__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 PolicyJson; printf '\\n'; " +
        "printf '__SL_PRE_NOTIFY__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 PrelockNotificationsEnabled; printf '\\n'; " +
        "printf '__SL_PRE_LEAD__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 PrelockLeadSeconds; printf '\\n'; " +
        "printf '__SL_PRE_SNOOZE__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 PrelockSnoozeAction; printf '\\n'; " +
        "printf '__SL_STARTUP__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 StartupMode; printf '\\n'; " +
        "printf '__SL_ADAPTER__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 Adapter; printf '\\n'; " +
        "printf '__SL_ADAPTERS__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 AvailableAdapters; printf '\\n'; " +
        "printf '__SL_LOG__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 LogLevel; printf '\\n'; " +
        "printf '__SL_STRICT__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 StrictMode; printf '\\n'; " +
        "printf '__SL_AVAILABLE__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 AvailableDevicesJson; printf '\\n'; " +
        "printf '__SL_LASTERROR__\\n'; busctl --user --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 LastError"

    Timer {
        interval: Math.max(2, root.refreshIntervalSec) * 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.refresh()
    }
    Process {
        id: refreshProcess
        running: false
        command: ["/bin/sh", "-c", root.readScript]
        stdout: StdioCollector { id: refreshStdout; waitForEnd: true }
        stderr: StdioCollector { id: refreshStderr; waitForEnd: true }
        onStarted: root.refreshStarted = true
        onRunningChanged: root.checkRefreshStartFailure()
        onExited: (exitCode) => {
            root.refreshExpected = false;
            root.refreshStarted = false;
            root.applyRefresh(refreshStdout.text || "", refreshStderr.text || "", exitCode);
            if (root.refreshAgain) { root.refreshAgain = false; root.refresh(); }
            else root.pumpMutation();
        }
    }
    Process {
        id: mutationProcess
        running: false
        command: []
        stdout: StdioCollector { id: mutationStdout; waitForEnd: true }
        stderr: StdioCollector { id: mutationStderr; waitForEnd: true }
        onExited: (exitCode) => { root.finishMutation(exitCode); }
    }

    function refresh() {
        if (refreshProcess.running || mutationProcess.running) { root.refreshAgain = true; return; }
        root.refreshAgain = false;
        root.refreshExpected = true;
        root.refreshStarted = false;
        refreshProcess.running = true;
    }
    function clearError() { root.setLastError(""); }
    function setEnabled(enabled) {
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        var previous = root.stateName;
        root.pendingState = enabled ? "monitoring" : "disabled";
        root.pendingStateToken = token;
        root.stateName = root.pendingState;
        root.changed();
        root.enqueueMutation(root.commandFor("SetEnabled", "b", [enabled ? "true" : "false"]),
            function() { root.clearPendingState(token); },
            function() { root.clearPendingState(token, previous); });
    }
    function snooze(seconds) {
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var value = Math.round(Number(seconds));
        if (!isFinite(value)) return;
        root.enqueueMutation(root.commandFor("Snooze", "i", [String(value)]), function() {}, function() {});
    }
    function setDeviceEnabled(address, enabled) {
        var addr = String(address || "");
        if (addr === "") return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        root.pendingEnabled[addr] = enabled;
        root.pendingEnabledToken[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor("SetDeviceEnabled", "sb", [addr, enabled ? "true" : "false"]),
            function() { root.commitDevice(addr, "enabled", enabled); root.clearPending(root.pendingEnabled, root.pendingEnabledToken, addr, token); },
            function() { root.clearPending(root.pendingEnabled, root.pendingEnabledToken, addr, token); });
    }
    function setDeviceBleEnabled(address, enabled) {
        root.setDeviceScanMode(address, "bleEnabled", enabled, "SetDeviceBleEnabled", root.pendingBleEnabled, root.pendingBleToken);
    }
    function setDeviceConnectionEnabled(address, enabled) {
        root.setDeviceScanMode(address, "connectionEnabled", enabled, "SetDeviceConnectionEnabled", root.pendingConnectionEnabled, root.pendingConnectionToken);
    }
    function setDeviceScanMode(address, key, enabled, method, pending, tokens) {
        var addr = String(address || "");
        if (addr === "") return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        pending[addr] = enabled;
        tokens[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor(method, "sb", [addr, enabled ? "true" : "false"]),
            function() { root.commitDevice(addr, key, enabled); root.clearPending(pending, tokens, addr, token); },
            function() { root.clearPending(pending, tokens, addr, token); });
    }
    function setDeviceRssiThreshold(address, thresholdDbm) {
        var addr = String(address || "");
        var threshold = Math.round(Number(thresholdDbm));
        if (addr === "" || !isFinite(threshold)) return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        root.pendingThresholds[addr] = threshold;
        root.pendingThresholdToken[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor("SetDeviceRssiThreshold", "si", [addr, String(threshold)]),
            function() { root.commitDevice(addr, "rssiThreshold", threshold); root.clearPending(root.pendingThresholds, root.pendingThresholdToken, addr, token); },
            function() { root.clearPending(root.pendingThresholds, root.pendingThresholdToken, addr, token); });
    }
    function setDeviceConnectionRssiThreshold(address, thresholdDbm) {
        var addr = String(address || "");
        var threshold = Math.round(Number(thresholdDbm));
        if (addr === "" || !isFinite(threshold)) return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        root.pendingConnectionThresholds[addr] = threshold;
        root.pendingConnectionThresholdToken[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor("SetDeviceConnectionRssiThreshold", "si", [addr, String(threshold)]),
            function() { root.commitDevice(addr, "connectionRssiThreshold", threshold); root.clearPending(root.pendingConnectionThresholds, root.pendingConnectionThresholdToken, addr, token); },
            function() { root.clearPending(root.pendingConnectionThresholds, root.pendingConnectionThresholdToken, addr, token); });
    }
    function setDeviceRssiHysteresis(address, value) {
        var addr = String(address || "");
        var hysteresis = Math.round(Number(value));
        if (addr === "" || !isFinite(hysteresis)) return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        root.pendingHysteresis[addr] = hysteresis;
        root.pendingHysteresisToken[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor("SetDeviceRssiHysteresis", "si", [addr, String(hysteresis)]),
            function() { root.commitDevice(addr, "hysteresis", hysteresis); root.clearPending(root.pendingHysteresis, root.pendingHysteresisToken, addr, token); },
            function() { root.clearPending(root.pendingHysteresis, root.pendingHysteresisToken, addr, token); });
    }
    function setDeviceRssiSamples(address, value) {
        var addr = String(address || "");
        var samples = Math.round(Number(value));
        if (addr === "" || !isFinite(samples)) return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var token = root.nextMutationId();
        root.pendingSamples[addr] = samples;
        root.pendingSamplesToken[addr] = token;
        root.changed();
        root.enqueueMutation(root.commandFor("SetDeviceRssiSamples", "si", [addr, String(samples)]),
            function() { root.commitDevice(addr, "samples", samples); root.clearPending(root.pendingSamples, root.pendingSamplesToken, addr, token); },
            function() { root.clearPending(root.pendingSamples, root.pendingSamplesToken, addr, token); });
    }
    function setAwaySeconds(seconds) { root.mutateInt("SetAwaySeconds", seconds); }
    function setSnoozeSeconds(seconds) { root.mutateInt("SetSnoozeSeconds", seconds); }
    function setResumeGraceSeconds(seconds) { root.mutateInt("SetResumeGraceSeconds", seconds); }
    function setMinimumPresent(count) { root.mutateInt("SetMinimumPresent", count); }
    function setPrelockNotify(enabled) { root.mutateBool("SetPrelockNotifications", enabled); }
    function setPrelockLeadSeconds(seconds) { root.mutateInt("SetPrelockLeadSeconds", seconds); }
    function setPrelockSnoozeAction(enabled) { root.mutateBool("SetPrelockSnoozeAction", enabled); }
    function setStartupMode(mode) { root.mutateString("SetStartupMode", mode); }
    function setAdapter(adapter) { root.mutateString("SetAdapter", adapter); }
    function setLogLevel(level) { root.mutateString("SetLogLevel", level); }
    function setPolicyJson(json) { root.mutateString("SetPolicyJson", json); }
    function addDevice(address) { root.mutateString("AddDevice", address); }
    function removeDevice(address) { root.mutateString("RemoveDevice", address); }
    function reloadConfig() {
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        var command = ["busctl", "--user", "--json=short", "call", "org.kde.SmartLocker1", "/SmartLocker", "org.kde.SmartLocker1", "ReloadConfig"];
        root.enqueueMutation(command, function() {}, function() {});
    }
    function mutateInt(method, value) {
        var number = Math.round(Number(value));
        if (!isFinite(number)) return;
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        root.enqueueMutation(root.commandFor(method, "i", [String(number)]), function() {}, function() {});
    }
    function mutateBool(method, value) {
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        root.enqueueMutation(root.commandFor(method, "b", [value ? "true" : "false"]), function() {}, function() {});
    }
    function mutateString(method, value) {
        if (!root.available) { root.setLastError("The SmartLocker daemon is not running."); return; }
        root.enqueueMutation(root.commandFor(method, "s", [String(value || "")]), function() {}, function() {});
    }
    function deviceName(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && typeof settings.name === "string" ? settings.name : "";
    }
    function deviceEnabled(address) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(root.pendingEnabled, addr)) return root.pendingEnabled[addr] === true;
        var settings = root.internalSettings[addr];
        return settings && typeof settings.enabled === "boolean" ? settings.enabled : true;
    }
    function deviceRssiThreshold(address) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(root.pendingThresholds, addr)) {
            var pending = root.pendingThresholds[addr];
            if (typeof pending === "number") return pending;
        }
        var settings = root.internalSettings[addr];
        return settings && typeof settings.rssiThreshold === "number" ? settings.rssiThreshold : -70;
    }
    function deviceConnectionRssiThreshold(address) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(root.pendingConnectionThresholds, addr)) {
            var pending = root.pendingConnectionThresholds[addr];
            if (typeof pending === "number") return pending;
        }
        var settings = root.internalSettings[addr];
        if (settings && typeof settings.connectionRssiThreshold === "number") return settings.connectionRssiThreshold;
        return settings && typeof settings.rssiThreshold === "number" ? settings.rssiThreshold : -70;
    }
    function deviceBleRssiAvailable(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && settings.bleRssiAvailable === true;
    }
    function deviceBleRssiDbm(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && typeof settings.bleRssiDbm === "number" ? settings.bleRssiDbm : 0;
    }
    function deviceConnectionRssiAvailable(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && settings.connectionRssiAvailable === true;
    }
    function deviceConnectionRssiDbm(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && typeof settings.connectionRssiDbm === "number" ? settings.connectionRssiDbm : 0;
    }
    function deviceRssiHysteresis(address) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(root.pendingHysteresis, addr)) {
            var pending = root.pendingHysteresis[addr];
            if (typeof pending === "number") return pending;
        }
        var settings = root.internalSettings[addr];
        return settings && typeof settings.hysteresis === "number" ? settings.hysteresis : 5;
    }
    function deviceRssiSamples(address) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(root.pendingSamples, addr)) {
            var pending = root.pendingSamples[addr];
            if (typeof pending === "number") return pending;
        }
        var settings = root.internalSettings[addr];
        return settings && typeof settings.samples === "number" ? settings.samples : 3;
    }
    function deviceDeclarative(address) {
        var settings = root.internalSettings[String(address || "")];
        return settings && settings.declarative === true;
    }
    function deviceBleEnabled(address) { return root.deviceScanEnabled(address, "bleEnabled", root.pendingBleEnabled); }
    function deviceConnectionEnabled(address) { return root.deviceScanEnabled(address, "connectionEnabled", root.pendingConnectionEnabled); }
    function deviceScanEnabled(address, key, pending) {
        var addr = String(address || "");
        if (Object.prototype.hasOwnProperty.call(pending, addr)) return pending[addr] === true;
        var settings = root.internalSettings[addr];
        return settings && typeof settings[key] === "boolean" ? settings[key] : true;
    }
    function applyRefresh(text, stderrText, exitCode) {
        var sections = root.splitSections(text);
        var parsedState = root.parseState((sections.__SL_STATE__ || []).join("\n"));
        var changedNow = false;
        if (parsedState === null) {
            // Unreachable daemon: drop all cached state and report once.
            if (root.stateName !== "unavailable") { root.stateName = "unavailable"; changedNow = true; }
            if (root.devices.length !== 0) { root.devices = []; changedNow = true; }
            if (Object.keys(root.internalSettings).length !== 0) { root.internalSettings = {}; changedNow = true; }
            if (Object.keys(root.pendingEnabled).length !== 0) { root.pendingEnabled = {}; changedNow = true; }
            if (Object.keys(root.pendingBleEnabled).length !== 0) { root.pendingBleEnabled = {}; changedNow = true; }
            if (Object.keys(root.pendingConnectionEnabled).length !== 0) { root.pendingConnectionEnabled = {}; changedNow = true; }
            if (Object.keys(root.pendingThresholds).length !== 0) { root.pendingThresholds = {}; changedNow = true; }
            if (Object.keys(root.pendingConnectionThresholds).length !== 0) { root.pendingConnectionThresholds = {}; changedNow = true; }
            if (Object.keys(root.pendingHysteresis).length !== 0) { root.pendingHysteresis = {}; changedNow = true; }
            if (Object.keys(root.pendingSamples).length !== 0) { root.pendingSamples = {}; changedNow = true; }
            root.pendingEnabledToken = {};
            root.pendingBleToken = {};
            root.pendingConnectionToken = {};
            root.pendingThresholdToken = {};
            root.pendingConnectionThresholdToken = {};
            root.pendingHysteresisToken = {};
            root.pendingSamplesToken = {};
            root.pendingState = null;
            root.pendingStateToken = 0;
            var errorLine = (sections.__SL_ERROR__ || [])[0] || "";
            var message = errorLine !== "" ? errorLine.trim() : "The SmartLocker daemon is not running.";
            if (root.lastError !== message)
                console.warn("SmartLockerBridge: state read failed (exit " + exitCode + "): " + root.firstLine(stderrText));
            root.setLastError(message);
            if (changedNow) root.changed();
            return;
        }
        // State parsed: update each section independently and keep last good data.
        var desired = root.pendingState !== null ? root.pendingState : parsedState;
        if (root.stateName !== desired) { root.stateName = desired; changedNow = true; }
        var newDevices = root.parseDevices((sections.__SL_DEVICES__ || []).join("\n"));
        if (newDevices !== null && JSON.stringify(newDevices) !== JSON.stringify(root.devices)) { root.devices = newDevices; changedNow = true; }
        var newSettings = root.parseSettings((sections.__SL_SETTINGS__ || []).join("\n"));
        if (newSettings !== null && JSON.stringify(newSettings) !== JSON.stringify(root.internalSettings)) { root.internalSettings = newSettings; changedNow = true; }
        var newSnooze = root.parseSnooze((sections.__SL_SNOOZE__ || []).join("\n"));
        if (newSnooze !== null && newSnooze !== root.snoozeSeconds) { root.snoozeSeconds = newSnooze; changedNow = true; }
        root.applyScalarNumber("__SL_AWAY__", sections, "awaySeconds", 30, function(v) { changedNow = true; });
        root.applyScalarNumber("__SL_RESUME__", sections, "resumeGraceSeconds", 30, function(v) { changedNow = true; });
        root.applyScalarNumber("__SL_MINIMUM__", sections, "minimumPresent", 1, function(v) { changedNow = true; });
        root.applyScalarNumber("__SL_PRE_LEAD__", sections, "prelockLeadSeconds", 0, function(v) { changedNow = true; });
        root.applyScalarString("__SL_POLICY__", sections, "policyJson", "", function(v) { changedNow = true; });
        root.applyScalarString("__SL_STARTUP__", sections, "startupMode", "wait", function(v) { changedNow = true; });
        root.applyScalarString("__SL_ADAPTER__", sections, "adapter", "", function(v) { changedNow = true; });
        root.applyScalarString("__SL_LOG__", sections, "logLevel", "warning", function(v) { changedNow = true; });
        root.applyScalarString("__SL_LASTERROR__", sections, "serverError", "", function(v) { changedNow = true; });
        root.applyScalarBool("__SL_PRE_NOTIFY__", sections, "prelockNotify", false, function(v) { changedNow = true; });
        root.applyScalarBool("__SL_PRE_SNOOZE__", sections, "prelockSnoozeAction", false, function(v) { changedNow = true; });
        root.applyScalarBool("__SL_STRICT__", sections, "strictMode", false, function(v) { changedNow = true; });
        var newAdapters = root.parseStringArray((sections.__SL_ADAPTERS__ || []).join("\n"));
        if (newAdapters !== null && JSON.stringify(newAdapters) !== JSON.stringify(root.availableAdapters)) { root.availableAdapters = newAdapters; changedNow = true; }
        var newAvailable = root.parseAvailableDevices((sections.__SL_AVAILABLE__ || []).join("\n"));
        if (newAvailable !== null && JSON.stringify(newAvailable) !== JSON.stringify(root.availableDevices)) { root.availableDevices = newAvailable; changedNow = true; }
        if (changedNow) root.changed();
    }
    function splitSections(text) {
        var sections = {};
        var current = "";
        var lines = String(text || "").split("\n");
        for (var i = 0; i < lines.length; ++i) {
            var line = lines[i];
            if (/^__SL_(STATE|DEVICES|SETTINGS|SNOOZE|AWAY|RESUME|MINIMUM|POLICY|PRE_NOTIFY|PRE_LEAD|PRE_SNOOZE|STARTUP|ADAPTER|ADAPTERS|LOG|STRICT|AVAILABLE|LASTERROR)__$/.test(line)) { current = line; sections[current] = []; }
            else if (line.indexOf("__SL_ERROR__") === 0) { sections.__SL_ERROR__ = [line.substring(12)]; current = "__SL_ERROR__"; }
            else if (current !== "" && line.trim() !== "") sections[current].push(line);
        }
        return sections;
    }
    // busctl --json=short wraps every value as {"type": ..., "data": [...]}.
    function parseData(text) {
        var trimmed = String(text || "").trim();
        if (trimmed === "") return null;
        var payload;
        try { payload = JSON.parse(trimmed); }
        catch (error) { console.warn("SmartLockerBridge: invalid JSON from busctl: " + error); return null; }
        return payload && Array.isArray(payload.data) && payload.data.length > 0 ? payload.data[0] : null;
    }
    function unwrapVariant(value) {
        if (value && typeof value === "object" && !Array.isArray(value)
                && Object.prototype.hasOwnProperty.call(value, "data")) return value.data;
        return value;
    }
    function applyScalarNumber(section, sections, key, fallback, changed) {
        var value = root.parseData((sections[section] || []).join("\n"));
        if (typeof value === "number" && isFinite(value)) {
            var rounded = Math.round(value);
            if (root[key] !== rounded) { root[key] = rounded; changed(rounded); }
        } else if (root[key] !== fallback && root[key] === undefined) {
            root[key] = fallback;
            changed(fallback);
        }
    }
    function applyScalarBool(section, sections, key, fallback, changed) {
        var value = root.parseData((sections[section] || []).join("\n"));
        if (typeof value === "boolean") {
            if (root[key] !== value) { root[key] = value; changed(value); }
        } else if (root[key] === undefined) {
            root[key] = fallback;
            changed(fallback);
        }
    }
    function applyScalarString(section, sections, key, fallback, changed) {
        var value = root.parseData((sections[section] || []).join("\n"));
        if (typeof value === "string") {
            var target = key === "serverError" ? "lastError" : key;
            if (root[target] !== value) { root[target] = value; changed(value); }
        }
    }
    function parseStringArray(text) {
        var values = root.parseData(text);
        if (!Array.isArray(values)) return null;
        var result = [];
        for (var i = 0; i < values.length; ++i) if (typeof values[i] === "string") result.push(values[i]);
        return result;
    }
    function parseAvailableDevices(text) {
        var raw = root.parseData(text);
        if (typeof raw !== "string") return null;
        try {
            var parsed = JSON.parse(raw);
            return Array.isArray(parsed) ? parsed : null;
        } catch (error) {
            return null;
        }
    }
    function parseState(text) {
        var value = root.parseData(text);
        return typeof value === "string" ? value : null;
    }
    function parseDevices(text) {
        var values = root.parseData(text);
        if (!Array.isArray(values)) return null;
        var result = [];
        for (var i = 0; i < values.length; ++i) if (typeof values[i] === "string") result.push(values[i]);
        return result;
    }
    function parseSnooze(text) {
        var value = root.parseData(text);
        return typeof value === "number" && isFinite(value) ? Math.round(value) : null;
    }
    function parseSettings(text) {
        var map = root.parseData(text);
        if (!map || typeof map !== "object" || Array.isArray(map)) return null;
        var result = {};
        var addresses = Object.keys(map);
        for (var i = 0; i < addresses.length; ++i) {
            var address = addresses[i];
            var props = root.unwrapVariant(map[address]);
            if (!props || typeof props !== "object") props = {};
            var name = root.unwrapVariant(props.name);
            var enabled = root.unwrapVariant(props.enabled);
            var threshold = root.unwrapVariant(props.rssiThreshold);
            var connectionThreshold = root.unwrapVariant(props.connectionRssiThreshold);
            var bleRssiAvailable = root.unwrapVariant(props.bleRssiAvailable);
            var bleRssiDbm = root.unwrapVariant(props.bleRssiDbm);
            var connectionRssiAvailable = root.unwrapVariant(props.connectionRssiAvailable);
            var connectionRssiDbm = root.unwrapVariant(props.connectionRssiDbm);
            var bleEnabled = root.unwrapVariant(props.bleEnabled);
            var connectionEnabled = root.unwrapVariant(props.connectionEnabled);
            var hysteresis = root.unwrapVariant(props.hysteresis);
            var samples = root.unwrapVariant(props.samples);
            var declarative = root.unwrapVariant(props.declarative);
            result[address] = { name: typeof name === "string" ? name : "",
                enabled: typeof enabled === "boolean" ? enabled : true,
                bleEnabled: typeof bleEnabled === "boolean" ? bleEnabled : true,
                connectionEnabled: typeof connectionEnabled === "boolean" ? connectionEnabled : true,
                bleRssiAvailable: typeof bleRssiAvailable === "boolean" ? bleRssiAvailable : false,
                bleRssiDbm: typeof bleRssiDbm === "number" && isFinite(bleRssiDbm) ? Math.round(bleRssiDbm) : 0,
                connectionRssiAvailable: typeof connectionRssiAvailable === "boolean" ? connectionRssiAvailable : false,
                connectionRssiDbm: typeof connectionRssiDbm === "number" && isFinite(connectionRssiDbm)
                    ? Math.round(connectionRssiDbm) : 0,
                hysteresis: typeof hysteresis === "number" && isFinite(hysteresis) ? Math.round(hysteresis) : 5,
                samples: typeof samples === "number" && isFinite(samples) ? Math.round(samples) : 3,
                declarative: typeof declarative === "boolean" ? declarative : false,
                connectionRssiThreshold: typeof connectionThreshold === "number" && isFinite(connectionThreshold)
                    ? Math.round(connectionThreshold) : (typeof threshold === "number" && isFinite(threshold) ? Math.round(threshold) : -70),
                rssiThreshold: typeof threshold === "number" && isFinite(threshold) ? Math.round(threshold) : -70 };
        }
        return result;
    }
    function nextMutationId() { root.mutationSeq += 1; return root.mutationSeq; }
    // busctl needs an explicit signature, and `--` keeps a negative integer
    // from being parsed as an option. Arguments are passed without a shell.
    function commandFor(method, signature, args) {
        var command = ["busctl", "--user", "--json=short", "call",
                       "org.kde.SmartLocker1", "/SmartLocker", "org.kde.SmartLocker1", method, signature, "--"];
        for (var i = 0; i < args.length; ++i) command.push(String(args[i]));
        return command;
    }
    function enqueueMutation(command, onSuccess, onFailure) {
        root.mutationQueue.push({ command: command, onSuccess: onSuccess, onFailure: onFailure });
        root.pumpMutation();
    }
    function pumpMutation() {
        if (mutationProcess.running || refreshProcess.running || root.mutationQueue.length === 0) return;
        var item = root.mutationQueue.shift();
        root.currentMutation = item;
        mutationProcess.command = item.command;
        mutationProcess.running = true;
    }
    function finishMutation(exitCode) {
        var item = root.currentMutation;
        root.currentMutation = null;
        var output = mutationStdout.text || "";
        var errors = mutationStderr.text || "";
        if (item) {
            if (exitCode === 0 && root.parseData(output) === true) { item.onSuccess(); root.clearError(); }
            else { item.onFailure(); root.setLastError(root.mutationFailure(exitCode, output, errors)); }
        }
        root.refresh();
        root.pumpMutation();
    }
    function checkRefreshStartFailure() {
        if (!root.refreshExpected || refreshProcess.running || root.refreshStarted) return;
        root.refreshExpected = false; root.refreshAgain = false;
        root.applyRefresh("", "", -1); root.pumpMutation();
    }
    function mutationFailure(exitCode, output, errors) {
        var detail = root.firstLine(errors);
        if (detail !== "") return "The daemon rejected the change: " + detail;
        if (exitCode !== 0) return "The daemon rejected the change (busctl exit code " + exitCode + ").";
        return root.parseData(output) === false
            ? "The daemon rejected the change: the session may be locked."
            : "The daemon rejected the change.";
    }
    function clearPending(values, tokens, address, token) {
        if (tokens[address] !== token) return;
        delete values[address];
        delete tokens[address];
        root.changed();
    }
    // Commit an accepted toggle/threshold so deviceEnabled()/deviceRssiThreshold()
    // do not fall back to the previous daemon value while the refresh is in flight.
    function commitDevice(address, key, value) {
        var current = root.internalSettings[address];
        var settings = current ? Object.assign({}, current) : { name: "", enabled: true, bleEnabled: true, connectionEnabled: true, bleRssiAvailable: false, bleRssiDbm: 0, connectionRssiAvailable: false, connectionRssiDbm: 0, rssiThreshold: -70, connectionRssiThreshold: -70, hysteresis: 5, samples: 3, declarative: false };
        settings[key] = value;
        var next = Object.assign({}, root.internalSettings);
        next[address] = settings;
        root.internalSettings = next;
    }
    function clearPendingState(token, revertTo) {
        if (root.pendingStateToken !== token) return;
        root.pendingStateToken = 0;
        root.pendingState = null;
        if (revertTo !== undefined) root.stateName = revertTo;
        root.changed();
    }
    function setLastError(message) {
        var value = String(message || "");
        if (root.lastError !== value) { root.lastError = value; root.changed(); }
    }
    function firstLine(text) {
        var lines = String(text || "").trim().split("\n").map(function(l) { return l.trim(); })
            .filter(function(l) { return l !== ""; });
        if (lines.length === 0) return "";
        return lines[0].length > 200 ? lines[0].substring(0, 200) : lines[0];
    }
}
