import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Sendspin

ColumnLayout {
    id: page

    required property QtObject settings

    spacing: 8

    Label { text: qsTr("Device name") }
    TextField {
        id: deviceNameField
        Layout.fillWidth: true
        placeholderText: page.settings.defaultDeviceName
        Accessible.name: qsTr("Device name")
        // Not bound: an emptied field stays empty, and means the default
        Component.onCompleted: text = page.settings.deviceName
        onTextEdited: nameDebounce.restart()
        onEditingFinished: {
            nameDebounce.stop()
            page.settings.deviceName = text
        }
        Component.onDestruction: {
            if (nameDebounce.running) {
                nameDebounce.stop()
                page.settings.deviceName = text
            }
        }
    }
    Timer {
        id: nameDebounce
        interval: 300
        onTriggered: page.settings.deviceName = deviceNameField.text
    }
    Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        opacity: 0.7
        text: page.settings.deviceNameWaits
              ? qsTr("Servers see the new name the next time Sendspin starts.")
              : qsTr("What servers call this PC. A name given to it in Music Assistant still wins there.")
    }

    Label {
        Layout.topMargin: 12
        text: qsTr("Play on")
    }
    ComboBox {
        Layout.fillWidth: true
        model: page.settings.outputs
        textRole: "description"
        valueRole: "name"
        currentIndex: {
            const outputs = page.settings.outputs
            const chosen = page.settings.output
            for (let i = 0; i < outputs.length; i++) {
                if (outputs[i].name === chosen)
                    return i
            }
            return 0
        }
        onActivated: page.settings.output = currentValue
    }
    Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        opacity: 0.7
        text: qsTr("Where music a server plays to this PC is heard.")
    }

    Switch {
        Layout.topMargin: 12
        text: qsTr("Open at login")
        checked: page.settings.openAtLogin
        onToggled: page.settings.openAtLogin = checked
    }

    Switch {
        text: qsTr("Check for updates")
        checked: page.settings.checkForUpdates
        onToggled: page.settings.checkForUpdates = checked
    }
    Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        opacity: 0.7
        text: page.settings.updateStatus || qsTr("Asks GitHub for a newer release, once a day.")
    }
    Button {
        visible: page.settings.updateAction !== SettingsModel.None
        text: page.settings.updateAction === SettingsModel.Install
              ? qsTr("Install update") : qsTr("Open the release's page")
        onClicked: {
            if (page.settings.updateAction === SettingsModel.Install)
                page.settings.installUpdate()
            else
                Qt.openUrlExternally(page.settings.updatePage)
        }
    }

    // The tray menu's Quit, for a desktop with no tray
    Button {
        objectName: "quit"
        Layout.topMargin: 12
        text: qsTr("Quit Sendspin")
        onClicked: Qt.quit()
    }

    Item { Layout.fillHeight: true }
}
