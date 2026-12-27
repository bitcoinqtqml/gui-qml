// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"

ColumnLayout {
    id: root

    property var wallet: null
    property var clipboard: Clipboard
    readonly property var descriptorsModel: root.wallet ? root.wallet.descriptors : null
    // Descriptors that importdescriptors can't take without private keys.
    readonly property int omittedCount: descriptorsModel ? descriptorsModel.omittedImportCount : 0
    readonly property string importJson: descriptorsModel ? descriptorsModel.importJson : ""
    readonly property bool importDataLoading: !!descriptorsModel && descriptorsModel.importDataLoading
    readonly property bool exportBusy: !!root.wallet && !!root.wallet.backup && root.wallet.backup.exportingWatchOnly

    // Counting means exporting every descriptor, so request it only while shown.
    function requestImportData() {
        if (visible && descriptorsModel && typeof descriptorsModel.ensureImportData === "function") {
            descriptorsModel.ensureImportData()
        }
    }

    function copyAll() {
        if (importJson === "" || !clipboard) return
        clipboard.setText(importJson)
        copyAllTimer.restart()
    }

    spacing: Theme.space.l

    Component.onCompleted: requestImportData()
    onDescriptorsModelChanged: requestImportData()
    onVisibleChanged: requestImportData()

    Timer {
        id: copyAllTimer
        interval: 1000
    }

    NeutralButton {
        objectName: "descriptorsCopyAll"
        buttonSize: NeutralButton.Large
        enabled: !root.exportBusy && !root.importDataLoading && root.importJson.length > 0
        Layout.fillWidth: true
        //: Copies every descriptor as JSON for Bitcoin Core's importdescriptors command.
        text: copyAllTimer.running ? qsTr("Copied") : qsTr("Copy all for Bitcoin Core")
        onClicked: root.copyAll()
    }

    CoreText {
        objectName: "descriptorsCopyAllNote"
        Layout.fillWidth: true
        //: "importdescriptors" is a Bitcoin Core command and is not translated.
        text: qsTr("Copies every descriptor, with when it was created, as JSON for importdescriptors. Import it into a Bitcoin Core wallet without private keys.")
            + (root.omittedCount === 0 ? ""
               : " " + (root.omittedCount === 1
                   ? qsTr("1 older descriptor needs private keys to find its addresses, so it is left out. To keep it, save a watch-only copy from Back up or export wallet.")
                   //: %1 is a number of descriptors.
                   : qsTr("%1 older descriptors need private keys to find their addresses, so they are left out. To keep them, save a watch-only copy from Back up or export wallet.").arg(root.omittedCount)))
        textStyle: Theme.text.caption
        color: Theme.color.neutral7
        horizontalAlignment: Text.AlignLeft
    }
}
