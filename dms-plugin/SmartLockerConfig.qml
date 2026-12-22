pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import qs.Common
import qs.Widgets

ColumnLayout {
    id: root

    required property var bridge
    signal backRequested()

    spacing: Theme.spacingS
    property bool syncing: false

    function syncFromBridge() {
        root.syncing = true;
        awaySpin.value = root.bridge.awaySeconds;
        snoozeSpin.value = root.bridge.snoozeSeconds;
        resumeSpin.value = root.bridge.resumeGraceSeconds;
        minimumSpin.value = root.bridge.minimumPresent;
        policyMode.currentIndex = root.bridge.policyJson.indexOf("\"advanced\"") >= 0 ? 1 : 0;
        if (!policyText.activeFocus) policyText.text = root.bridge.policyJson;
        notifyToggle.checked = root.bridge.prelockNotify;
        leadSpin.value = root.bridge.prelockLeadSeconds;
        snoozeActionToggle.checked = root.bridge.prelockSnoozeAction;
        startupCombo.currentIndex = root.bridge.startupMode === "immediate" ? 1 : 0;
        var adapterIndex = root.bridge.availableAdapters.indexOf(root.bridge.adapter);
        adapterCombo.currentIndex = root.bridge.adapter === "" ? 0 : (adapterIndex >= 0 ? adapterIndex + 1 : 0);
        var levels = ["debug", "info", "warning", "critical"];
        var levelIndex = levels.indexOf(root.bridge.logLevel);
        logCombo.currentIndex = levelIndex >= 0 ? levelIndex : 2;
        root.syncing = false;
    }

    Component.onCompleted: root.syncFromBridge()

    Connections {
        target: root.bridge
        function onChanged() { root.syncFromBridge(); }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS

        DankButton {
            iconName: "arrow_back"
            text: "Back"
            onClicked: root.backRequested()
            Accessible.name: "Back to status"
        }

        StyledText {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: "Settings"
            elide: Text.ElideRight
            font.pixelSize: Theme.fontSizeLarge
            font.weight: Font.Bold
            color: Theme.surfaceText
        }

        DankButton {
            iconName: "refresh"
            text: "Reload"
            enabled: root.bridge.available
            onClicked: root.bridge.reloadConfig()
            Accessible.name: "Reload configuration"
        }
    }

    StyledRect {
        Layout.fillWidth: true
        visible: (root.bridge.lastError || "").length > 0
        implicitHeight: configErrorText.implicitHeight + Theme.spacingM * 2
        radius: Theme.cornerRadius
        color: Theme.withAlpha(Theme.error, 0.14)

        StyledText {
            id: configErrorText
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: Theme.spacingM
            anchors.rightMargin: Theme.spacingM
            text: root.bridge.lastError
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.surfaceText
            wrapMode: Text.WordWrap
        }
    }

    StyledText {
        Layout.fillWidth: true
        text: "Watched devices"
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Font.Bold
        color: Theme.surfaceText
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        QQC2.TextField {
            id: manualDevice
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            placeholderText: "AA:BB:CC:DD:EE:FF"
            Accessible.name: "Bluetooth address to add"
        }
        DankButton {
            text: "Add"
            enabled: root.bridge.available && manualDevice.text.length > 0
            onClicked: {
                root.bridge.addDevice(manualDevice.text);
                manualDevice.text = "";
            }
            Accessible.name: "Add manual Bluetooth device"
        }
    }

    Repeater {
        model: root.bridge.availableDevices || []
        StyledRect {
            required property var modelData
            Layout.fillWidth: true
            implicitHeight: availableRow.implicitHeight + Theme.spacingS * 2
            radius: Theme.cornerRadius
            color: Theme.surfaceContainerHigh

            RowLayout {
                id: availableRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Theme.spacingM
                anchors.rightMargin: Theme.spacingM
                spacing: Theme.spacingS

                StyledText {
                    Layout.fillWidth: true
                    text: (modelData.name && modelData.name.length > 0 ? modelData.name : modelData.address) + " · " + modelData.address
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.surfaceText
                    elide: Text.ElideMiddle
                }

                DankButton {
                    text: modelData.watched ? "Watched" : "Add"
                    enabled: root.bridge.available && !modelData.watched
                    onClicked: root.bridge.addDevice(modelData.address)
                }
            }
        }
    }

    Repeater {
        model: root.bridge.devices || []
        RowLayout {
            required property string modelData
            Layout.fillWidth: true
            spacing: Theme.spacingS
            StyledText {
                Layout.fillWidth: true
                text: modelData
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.surfaceVariantText
                elide: Text.ElideMiddle
            }
            DankButton {
                text: "Remove"
                visible: root.bridge.available && !root.bridge.deviceDeclarative(modelData)
                onClicked: root.bridge.removeDevice(modelData)
            }
        }
    }

    StyledText {
        Layout.fillWidth: true
        text: "Presence policy"
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Font.Bold
        color: Theme.surfaceText
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Mode" }
        QQC2.ComboBox {
            id: policyMode
            model: ["simple", "advanced"]
            enabled: root.bridge.available
            Accessible.name: "Presence policy mode"
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        visible: policyMode.currentIndex === 0
        StyledText { text: "Minimum present" }
        QQC2.SpinBox {
            id: minimumSpin
            from: 1
            to: 64
            editable: false
            enabled: root.bridge.available
            Accessible.name: "Minimum present devices"
        }
        DankButton {
            text: "Apply"
            enabled: root.bridge.available
            onClicked: root.bridge.setMinimumPresent(minimumSpin.value)
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: policyMode.currentIndex === 1
        spacing: Theme.spacingS
        QQC2.TextArea {
            id: policyText
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.spacingM * 12
            wrapMode: TextEdit.WrapAnywhere
            enabled: root.bridge.available
            Accessible.name: "Advanced policy JSON"
        }
        DankButton {
            text: "Apply policy"
            enabled: root.bridge.available
            onClicked: root.bridge.setPolicyJson(policyText.text)
        }
    }

    StyledText {
        Layout.fillWidth: true
        text: "Timing"
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Font.Bold
        color: Theme.surfaceText
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Away" }
        QQC2.SpinBox {
            id: awaySpin
            from: 0
            to: 86400
            editable: false
            enabled: root.bridge.available
        }
        DankButton { text: "Apply"; enabled: root.bridge.available; onClicked: root.bridge.setAwaySeconds(awaySpin.value) }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Snooze" }
        QQC2.SpinBox {
            id: snoozeSpin
            from: 1
            to: 3600
            editable: false
            enabled: root.bridge.available
        }
        DankButton { text: "Apply"; enabled: root.bridge.available; onClicked: root.bridge.setSnoozeSeconds(snoozeSpin.value) }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Resume grace" }
        QQC2.SpinBox {
            id: resumeSpin
            from: 0
            to: 3600
            editable: false
            enabled: root.bridge.available
        }
        DankButton { text: "Apply"; enabled: root.bridge.available; onClicked: root.bridge.setResumeGraceSeconds(resumeSpin.value) }
    }

    StyledText {
        Layout.fillWidth: true
        text: "Pre-lock notification"
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Font.Bold
        color: Theme.surfaceText
    }

    DankToggle {
        id: notifyToggle
        width: parent.width
        text: "Enabled"
        checked: root.bridge.prelockNotify
        enabled: root.bridge.available
        onToggled: isChecked => {
            if (!root.syncing) root.bridge.setPrelockNotify(isChecked);
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            wrapMode: Text.Wrap
            text: "Lead time (s, 0 = start)"
        }
        QQC2.SpinBox {
            id: leadSpin
            from: 0
            to: 3600
            editable: false
            enabled: root.bridge.available
        }
        DankButton { text: "Apply"; enabled: root.bridge.available; onClicked: root.bridge.setPrelockLeadSeconds(leadSpin.value) }
    }

    DankToggle {
        id: snoozeActionToggle
        width: parent.width
        text: "Include Snooze action"
        checked: root.bridge.prelockSnoozeAction
        enabled: root.bridge.available
        onToggled: isChecked => {
            if (!root.syncing) root.bridge.setPrelockSnoozeAction(isChecked);
        }
    }

    StyledText {
        Layout.fillWidth: true
        text: "Startup, adapter, and logging"
        font.pixelSize: Theme.fontSizeMedium
        font.weight: Font.Bold
        color: Theme.surfaceText
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Startup" }
        QQC2.ComboBox {
            id: startupCombo
            model: ["wait", "immediate"]
            enabled: root.bridge.available
            onActivated: if (!root.syncing) root.bridge.setStartupMode(currentText)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Adapter" }
        QQC2.ComboBox {
            id: adapterCombo
            model: ["auto"].concat(root.bridge.availableAdapters || [])
            enabled: root.bridge.available
            onActivated: if (!root.syncing) root.bridge.setAdapter(currentIndex === 0 ? "" : currentText)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingS
        StyledText { text: "Log level" }
        QQC2.ComboBox {
            id: logCombo
            model: ["debug", "info", "warning", "critical"]
            enabled: root.bridge.available
            onActivated: if (!root.syncing) root.bridge.setLogLevel(currentText)
        }
    }

    StyledText {
        Layout.fillWidth: true
        text: root.bridge.strictMode
            ? "Strict configuration mode: system-enforced fields cannot be changed here."
            : "System baseline plus user overrides; device lists always extend."
        font.pixelSize: Theme.fontSizeSmall
        color: Theme.surfaceVariantText
        wrapMode: Text.WordWrap
    }
}
