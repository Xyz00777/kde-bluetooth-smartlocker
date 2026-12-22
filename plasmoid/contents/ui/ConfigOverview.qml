pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import org.kde.plasma.components as PlasmaComponents3
import org.kde.plasma.extras as PlasmaExtras
import org.kde.kirigami as Kirigami

ColumnLayout {
    id: root

    required property var daemonClient
    signal backRequested()

    property bool syncing: false
    property var pendingPolicy: ({})

    readonly property bool daemonAvailable: root.daemonClient.state !== "unavailable"

    spacing: Kirigami.Units.largeSpacing

    function syncFromClient() {
        root.syncing = true;
        policyModeCombo.currentIndex = root.daemonClient.policyJson.indexOf("\"advanced\"") >= 0 ? 1 : 0;
        minimumPresentSpin.value = root.daemonClient.minimumPresent;
        if (!policyJsonEdit.activeFocus) {
            policyJsonEdit.text = root.daemonClient.policyJson;
        }
        awaySpin.value = root.daemonClient.awaySeconds;
        snoozeSpin.value = root.daemonClient.snoozeSeconds;
        resumeSpin.value = root.daemonClient.resumeGraceSeconds;
        prelockNotifySwitch.checked = root.daemonClient.prelockNotify;
        prelockLeadSpin.value = root.daemonClient.prelockLeadSeconds;
        prelockSnoozeSwitch.checked = root.daemonClient.prelockSnoozeAction;
        startupCombo.currentIndex = root.daemonClient.startupMode === "immediate" ? 1 : 0;
        var adapterIndex = root.daemonClient.availableAdapters.indexOf(root.daemonClient.adapter);
        if (root.daemonClient.adapter === "") {
            adapterCombo.currentIndex = 0;
        } else if (adapterIndex >= 0) {
            adapterCombo.currentIndex = adapterIndex + 1;
        } else {
            adapterCombo.currentIndex = 0;
        }
        var logLevels = ["debug", "info", "warning", "critical"];
        var levelIndex = logLevels.indexOf(root.daemonClient.logLevel);
        logLevelCombo.currentIndex = levelIndex >= 0 ? levelIndex : 2;
        root.syncing = false;
    }

    Component.onCompleted: root.syncFromClient()

    Connections {
        target: root.daemonClient
        function onSettingsChanged() { root.syncFromClient(); }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Kirigami.Units.smallSpacing

        PlasmaComponents3.Button {
            text: "Back"
            icon.name: "go-previous"
            Accessible.name: "Back to status"
            onClicked: root.backRequested()
        }

        PlasmaExtras.Heading {
            level: 3
            Layout.fillWidth: true
            text: "Configuration"
            elide: Text.ElideRight
            Accessible.name: "Configuration"
        }

        PlasmaComponents3.Button {
            text: "Reload"
            icon.name: "view-refresh"
            enabled: root.daemonAvailable
            Accessible.name: "Reload configuration from disk"
            onClicked: root.daemonClient.reloadConfig()
        }
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: root.daemonClient.lastError.length > 0
        type: Kirigami.MessageType.Warning
        text: root.daemonClient.lastError
        Accessible.name: "Configuration error: " + root.daemonClient.lastError
    }

    PlasmaComponents3.ScrollView {
        id: scroll

        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(configColumn.implicitHeight, Kirigami.Units.gridUnit * 28)
        Layout.minimumWidth: 0
        contentWidth: availableWidth
        clip: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
        QQC2.ScrollBar.vertical.policy: QQC2.ScrollBar.AsNeeded

        ColumnLayout {
            id: configColumn
            width: scroll.availableWidth
            spacing: Kirigami.Units.largeSpacing

            PlasmaExtras.Heading {
                level: 4
                text: "Watched devices"
                Accessible.name: "Watched devices"
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing

                QQC2.TextField {
                    id: manualDeviceField
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    placeholderText: "AA:BB:CC:DD:EE:FF"
                    Accessible.name: "Bluetooth address to add"
                }

                PlasmaComponents3.Button {
                    text: "Add"
                    enabled: root.daemonAvailable && manualDeviceField.text.length > 0
                    Accessible.name: "Add manual Bluetooth device"
                    onClicked: {
                        root.daemonClient.addDevice(manualDeviceField.text);
                        manualDeviceField.text = "";
                    }
                }
            }

            PlasmaComponents3.Label {
                Layout.fillWidth: true
                text: "Pair or trust a device in Bluetooth settings, then add it from the list below."
                font: Kirigami.Theme.smallFont
                color: Kirigami.Theme.disabledTextColor
                wrapMode: Text.Wrap
                Accessible.ignored: true
            }

            Repeater {
                model: root.daemonClient.availableDevices

                PlasmaComponents3.Frame {
                    id: availableDeviceFrame
                    required property var modelData
                    Layout.fillWidth: true
                    contentItem: RowLayout {
                        spacing: Kirigami.Units.smallSpacing
                        PlasmaComponents3.Label {
                            Layout.fillWidth: true
                            text: (availableDeviceFrame.modelData.name && availableDeviceFrame.modelData.name.length > 0
                                ? availableDeviceFrame.modelData.name : availableDeviceFrame.modelData.address)
                                + " · " + availableDeviceFrame.modelData.address
                            elide: Text.ElideMiddle
                            Accessible.name: "Available device " + availableDeviceFrame.modelData.address
                        }
                        PlasmaComponents3.Button {
                            text: availableDeviceFrame.modelData.watched ? "Watched" : "Add"
                            enabled: root.daemonAvailable && !availableDeviceFrame.modelData.watched
                            Accessible.name: (availableDeviceFrame.modelData.watched ? "Watched " : "Add ")
                                + availableDeviceFrame.modelData.address
                            onClicked: root.daemonClient.addDevice(availableDeviceFrame.modelData.address)
                        }
                    }
                }
            }

            Repeater {
                model: root.daemonClient.devices

                RowLayout {
                    id: watchedDeviceRow
                    required property string modelData
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    PlasmaComponents3.Label {
                        Layout.fillWidth: true
                        text: watchedDeviceRow.modelData
                        font: Kirigami.Theme.smallFont
                        elide: Text.ElideMiddle
                        Accessible.name: "Watched device " + watchedDeviceRow.modelData
                    }
                    PlasmaComponents3.Button {
                        text: "Remove"
                        visible: root.daemonAvailable && !root.daemonClient.deviceDeclarative(watchedDeviceRow.modelData)
                        Accessible.name: "Remove user-added device " + watchedDeviceRow.modelData
                        onClicked: root.daemonClient.removeDevice(watchedDeviceRow.modelData)
                    }
                }
            }

            PlasmaExtras.Heading {
                level: 4
                text: "Presence policy"
                Accessible.name: "Presence policy"
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Mode"
                    Accessible.ignored: true
                }
                QQC2.ComboBox {
                    id: policyModeCombo
                    model: ["simple", "advanced"]
                    enabled: root.daemonAvailable
                    Accessible.name: "Presence policy mode"
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                visible: policyModeCombo.currentIndex === 0
                PlasmaComponents3.Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                    text: "Required devices"
                    Accessible.ignored: true
                }
                QQC2.SpinBox {
                    id: minimumPresentSpin
                    from: 1
                    to: 64
                    editable: false
                    enabled: root.daemonAvailable
                    Accessible.name: "Minimum present devices"
                }
                PlasmaComponents3.Button {
                    text: "Apply"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply minimum present devices"
                    onClicked: root.daemonClient.setMinimumPresent(minimumPresentSpin.value)
                }
            }

            PlasmaComponents3.Label {
                Layout.fillWidth: true
                visible: policyModeCombo.currentIndex === 0
                text: "Any-of is 1; all-of equals the device count; intermediate values are N-of-M."
                font: Kirigami.Theme.smallFont
                color: Kirigami.Theme.disabledTextColor
                wrapMode: Text.Wrap
                Accessible.ignored: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: policyModeCombo.currentIndex === 1
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    Layout.fillWidth: true
                    text: "Advanced policy JSON (named groups with nested and/or/device/group nodes)"
                    wrapMode: Text.Wrap
                    Accessible.ignored: true
                }
                QQC2.TextArea {
                    id: policyJsonEdit
                    Layout.fillWidth: true
                    Layout.preferredHeight: Kirigami.Units.gridUnit * 6
                    wrapMode: TextEdit.WrapAnywhere
                    enabled: root.daemonAvailable
                    Accessible.name: "Advanced policy JSON"
                }
                PlasmaComponents3.Button {
                    text: "Apply policy"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply advanced policy JSON"
                    onClicked: root.daemonClient.setPolicyJson(policyJsonEdit.text)
                }
            }

            PlasmaExtras.Heading {
                level: 4
                text: "Timing"
                Accessible.name: "Timing"
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Away"
                    Accessible.ignored: true
                }
                QQC2.SpinBox {
                    id: awaySpin
                    from: 0
                    to: 86400
                    editable: false
                    enabled: root.daemonAvailable
                    Accessible.name: "Away seconds"
                }
                PlasmaComponents3.Button {
                    text: "Apply"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply away duration"
                    onClicked: root.daemonClient.setAwaySeconds(awaySpin.value)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Snooze"
                    Accessible.ignored: true
                }
                QQC2.SpinBox {
                    id: snoozeSpin
                    from: 1
                    to: 3600
                    editable: false
                    enabled: root.daemonAvailable
                    Accessible.name: "Snooze seconds"
                }
                PlasmaComponents3.Button {
                    text: "Apply"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply snooze duration"
                    onClicked: root.daemonClient.setSnoozeSeconds(snoozeSpin.value)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Resume grace"
                    Accessible.ignored: true
                }
                QQC2.SpinBox {
                    id: resumeSpin
                    from: 0
                    to: 3600
                    editable: false
                    enabled: root.daemonAvailable
                    Accessible.name: "Resume grace seconds"
                }
                PlasmaComponents3.Button {
                    text: "Apply"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply resume grace"
                    onClicked: root.daemonClient.setResumeGraceSeconds(resumeSpin.value)
                }
            }

            PlasmaExtras.Heading {
                level: 4
                text: "Pre-lock notification"
                Accessible.name: "Pre-lock notification"
            }

            PlasmaComponents3.Switch {
                id: prelockNotifySwitch
                text: "Enabled"
                enabled: root.daemonAvailable
                Accessible.name: "Enable pre-lock notifications"
                onToggled: if (!root.syncing) root.daemonClient.setPrelockNotify(checked)
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                    text: "Lead time (s, 0 = start)"
                    Accessible.ignored: true
                }
                QQC2.SpinBox {
                    id: prelockLeadSpin
                    from: 0
                    to: 3600
                    editable: false
                    enabled: root.daemonAvailable
                    Accessible.name: "Notification lead seconds"
                }
                PlasmaComponents3.Button {
                    text: "Apply"
                    enabled: root.daemonAvailable
                    Accessible.name: "Apply notification lead time"
                    onClicked: root.daemonClient.setPrelockLeadSeconds(prelockLeadSpin.value)
                }
            }

            PlasmaComponents3.Switch {
                id: prelockSnoozeSwitch
                text: "Include Snooze action"
                enabled: root.daemonAvailable
                Accessible.name: "Include Snooze action in notifications"
                onToggled: if (!root.syncing) root.daemonClient.setPrelockSnoozeAction(checked)
            }

            PlasmaExtras.Heading {
                level: 4
                text: "Startup, adapter, and logging"
                Accessible.name: "Startup, adapter, and logging"
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Startup"
                    Accessible.ignored: true
                }
                QQC2.ComboBox {
                    id: startupCombo
                    model: ["wait", "immediate"]
                    enabled: root.daemonAvailable
                    Accessible.name: "Startup mode"
                    onActivated: if (!root.syncing) root.daemonClient.setStartupMode(currentText)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Adapter"
                    Accessible.ignored: true
                }
                QQC2.ComboBox {
                    id: adapterCombo
                    model: ["auto"].concat(root.daemonClient.availableAdapters)
                    enabled: root.daemonAvailable
                    Accessible.name: "Bluetooth adapter"
                    onActivated: {
                        if (root.syncing) return;
                        root.daemonClient.setAdapter(currentIndex === 0 ? "" : currentText);
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                PlasmaComponents3.Label {
                    text: "Log level"
                    Accessible.ignored: true
                }
                QQC2.ComboBox {
                    id: logLevelCombo
                    model: ["debug", "info", "warning", "critical"]
                    enabled: root.daemonAvailable
                    Accessible.name: "Log level"
                    onActivated: if (!root.syncing) root.daemonClient.setLogLevel(currentText)
                }
            }

            PlasmaComponents3.Label {
                Layout.fillWidth: true
                text: root.daemonClient.strictMode
                    ? "Strict configuration mode: system-enforced fields cannot be changed here."
                    : "System baseline plus user overrides; device lists always extend."
                font: Kirigami.Theme.smallFont
                color: Kirigami.Theme.disabledTextColor
                wrapMode: Text.Wrap
                Accessible.name: text
            }
        }
    }
}
