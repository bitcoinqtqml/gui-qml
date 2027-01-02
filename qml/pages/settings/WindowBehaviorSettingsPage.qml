// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"

SettingsPage {
    id: root
    objectName: "windowBehaviorSettingsPage"
    title: qsTr("Window behavior")
    showBackButton: false

    property var windowBehaviorModel: ApplicationModels.desktopWindowBehaviorModel

    FormSection {
        Layout.fillWidth: true
        title: qsTr("Window behavior")

        SwitchRow {
            objectName: "showTrayIconRow"
            Layout.fillWidth: true
            title: qsTr("Show tray icon")
            description: qsTr("Keep the app available in the system tray.")
            enabled: root.windowBehaviorModel.desktopPlatform
            switchObjectName: "showTrayIconSwitch"
            checked: root.windowBehaviorModel.showTrayIcon
            onToggled: root.windowBehaviorModel.showTrayIcon = checked
        }

        SwitchRow {
            objectName: "minimizeToTrayRow"
            Layout.fillWidth: true
            title: qsTr("Minimize to tray")
            description: qsTr("Hide the window in the tray when minimized.")
            enabled: root.windowBehaviorModel.desktopPlatform
                && root.windowBehaviorModel.showTrayIcon
            switchObjectName: "minimizeToTraySwitch"
            checked: root.windowBehaviorModel.minimizeToTray
            onToggled: root.windowBehaviorModel.minimizeToTray = checked
        }

        SwitchRow {
            objectName: "minimizeOnCloseRow"
            Layout.fillWidth: true
            title: qsTr("Minimize on close")
            description: qsTr("Keep the node running when the window is closed.")
            enabled: root.windowBehaviorModel.desktopPlatform
            showDivider: root.windowBehaviorModel.startOnLoginSupported
            switchObjectName: "minimizeOnCloseSwitch"
            checked: root.windowBehaviorModel.minimizeOnClose
            onToggled: root.windowBehaviorModel.minimizeOnClose = checked
        }

        SwitchRow {
            objectName: "startOnLoginRow"
            visible: root.windowBehaviorModel.startOnLoginSupported
            Layout.fillWidth: true
            //: Window behavior toggle that launches Bitcoin Core App automatically at OS login.
            title: qsTr("Start at system login")
            //: Description explaining the Start at system login toggle in Window behavior settings.
            description: qsTr("Automatically launch Bitcoin Core App when you sign in.")
            enabled: root.windowBehaviorModel.desktopPlatform && root.windowBehaviorModel.startOnLoginSupported
            showDivider: false
            switchObjectName: "startOnLoginSwitch"
            checked: root.windowBehaviorModel.startOnLogin
            onToggled: root.windowBehaviorModel.startOnLogin = checked
        }

        CoreText {
            objectName: "startOnLoginErrorText"
            visible: root.windowBehaviorModel.startOnLoginError.length > 0
            Layout.fillWidth: true
            text: root.windowBehaviorModel.startOnLoginError
            textStyle: Theme.text.caption
            color: Theme.color.dangerText
            wrap: true
        }
    }

    FormSection {
        Layout.fillWidth: true

        SwitchRow {
            objectName: "desktopNotificationsRow"
            Layout.fillWidth: true
            //: Window behavior setting for native operating system notifications.
            title: qsTr("Desktop notifications")
            description: !enabled
                //: Explain why desktop notifications are unavailable in Window behavior.
                ? qsTr("Requires a visible tray icon and a desktop that supports notifications.")
                : AppMode.walletEnabled
                    //: Explain which private details can appear on the lock screen and how to pause wallet notifications.
                    ? qsTr("Show node messages and new transactions. Amounts and wallet names may appear on your lock screen. Turn on Hide amounts to pause transaction alerts.")
                    //: Description of desktop notifications when wallet support is disabled.
                    : qsTr("Show node messages on your desktop.")
            enabled: root.windowBehaviorModel.desktopPlatform && ApplicationModels.desktopTrayIconController.notificationsAvailable
            showDivider: false
            switchObjectName: "desktopNotificationsSwitch"
            checked: root.windowBehaviorModel.desktopNotifications
            onToggled: root.windowBehaviorModel.desktopNotifications = checked
        }
    }
}
