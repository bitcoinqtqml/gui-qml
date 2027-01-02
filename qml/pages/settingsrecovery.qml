// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0
import "../controls"

// Shown before the main window exists when settings.json cannot be parsed.
ApplicationWindow {
    id: root
    objectName: "settingsRecoveryWindow"

    property bool resetConfirmed: false
    readonly property string summaryMessage: ApplicationModels.startupError
    readonly property string detailsText: ApplicationModels.startupErrorDetails

    visible: true
    //: Window title for the settings recovery dialog shown at startup.
    title: qsTr("Bitcoin Core App")
    width: 540
    height: Math.max(300, recoveryAlert.implicitHeight + 80)
    minimumWidth: 500
    minimumHeight: 280
    color: Theme.color.background
    LayoutMirroring.enabled: AppLocale.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true

    AlertPopup {
        id: recoveryAlert
        objectName: "settingsRecoveryPopup"
        dim: false
        tone: AlertPopup.Warning
        confirmOnReturn: false
        //: Alert heading shown when settings.json cannot be parsed at startup.
        title: qsTr("Unable to read settings file")
        message: root.summaryMessage.length > 0
            //: Prompt asking whether to back up and reset an unreadable settings.json file or quit without modifying it.
            ? root.summaryMessage + "\n\n" + qsTr("Do you want to back up and reset settings to default values, or quit without making changes?")
            //: Prompt asking whether to back up and reset an unreadable settings.json file or quit without modifying it.
            : qsTr("Do you want to back up and reset settings to default values, or quit without making changes?")
        messageObjectName: "settingsRecoveryMessage"
        messageTextFormat: Text.PlainText
        messageWrapMode: Text.WrapAnywhere
        messageAlignment: Text.AlignLeft

        content: CoreText {
            objectName: "settingsRecoveryDetails"
            Layout.fillWidth: true
            visible: root.detailsText.length > 0
            text: root.detailsText
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            color: Theme.color.neutral6
            textStyle: Theme.text.caption
            horizontalAlignment: Text.AlignLeft
        }

        AlertAction {
            //: Button that exits the app without modifying the unreadable settings file.
            text: qsTr("Quit")
            role: AlertAction.Cancel
            buttonObjectName: "settingsRecoveryQuitButton"
            onTriggered: root.resetConfirmed = false
        }

        AlertAction {
            //: Button that backs up the unreadable settings file and resets settings to defaults.
            text: qsTr("Back up and reset")
            role: AlertAction.Destructive
            buttonObjectName: "settingsRecoveryResetButton"
            onTriggered: root.resetConfirmed = true
        }

        onClosed: root.close()
        Component.onCompleted: open()
    }
}
