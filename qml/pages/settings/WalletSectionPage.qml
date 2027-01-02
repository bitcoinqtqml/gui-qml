// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"
import "../wallet"

SettingsPage {
    id: root
    objectName: "walletSettingsPage"
    title: qsTr("Wallet settings")
    showBackButton: false

    property var wallet: null
    property string errorText: ""
    property string resultText: ""
    property bool resultSuccess: false
    readonly property bool walletLoaded: root.wallet !== null
    readonly property bool noWalletsAvailable: ApplicationModels.walletManager.noWalletsFound
    readonly property bool canManagePassphrase: root.wallet !== null && root.wallet.canManagePassphrase
    readonly property bool canShowDescriptors: root.walletLoaded && !!root.wallet && !!root.wallet.descriptors && root.wallet.descriptors.canShow
    readonly property bool backupBusy: !!root.wallet && !!root.wallet.backup && root.wallet.backup.busy
    readonly property bool watchOnlyExportPending: !!root.wallet && !!root.wallet.backup && root.wallet.backup.exportingWatchOnly

    signal selectWalletRequested()
    signal passwordRequested()
    signal signVerifyMessageRequested()
    signal addressesRequested()
    signal coinsRequested()
    signal descriptorsRequested()

    function showResult(success, text) {
        root.resultSuccess = success
        root.resultText = text
    }

    function startBackup(watchOnly) {
        if (!root.wallet || !root.wallet.backup) return
        root.errorText = ""
        root.resultText = ""
        root.wallet.clearSettingsError()
        root.wallet.backup.clearError()
        // A backup restored elsewhere loses the state that finishes the import.
        if (root.wallet.historyRecovery === "running") {
            root.errorText = qsTr("This wallet's import hasn't finished, so a backup could be missing older transactions. Back it up once the import is done.")
            return
        }
        if (root.wallet.historyRecovery) {
            incompleteBackupWarning.pendingWatchOnly = watchOnly === true
            incompleteBackupWarning.open()
            return
        }
        root.openBackupPopup(watchOnly)
    }

    function openBackupPopup(watchOnly) {
        if (!root.wallet || !root.wallet.backup) return
        backupPopup.targetWallet = root.wallet
        // Only a wallet with private keys can export a watch-only copy.
        backupPopup.privateKeys = root.wallet.backup.canExportWatchOnly
        backupPopup.canChooseType = root.wallet.backup.canExportWatchOnly
        backupPopup.watchOnly = watchOnly === true && backupPopup.canChooseType
        backupPopup.errorText = ""
        if (backupAutomationPath.text.length > 0) {
            backupPopup.destinationPath = ApplicationModels.walletManager.normalizeWalletPath(backupAutomationPath.text)
            backupAutomationPath.text = ""
        } else {
            backupPopup.destinationPath = root.wallet.backup.defaultFilePath(backupPopup.watchOnly)
        }
        backupPopup.open()
    }

    // A default name follows the chosen type; a name the person picked is kept.
    function followDefaultFileName() {
        const path = backupPopup.destinationPath
        if (!root.wallet || !root.wallet.backup || path.length === 0) return
        const folder = FilePaths.localFilePath(FilePaths.folderUrlFromPath(path).toString())
        if (path === root.wallet.backup.defaultFilePath(!backupPopup.watchOnly, folder)) {
            backupPopup.destinationPath = root.wallet.backup.defaultFilePath(backupPopup.watchOnly, folder)
        }
    }

    function chooseBackupLocation() {
        const path = backupPopup.destinationPath
        backupLocationDialog.defaultSuffix = backupPopup.watchOnly ? "dat" : "bak"
        backupLocationDialog.currentFolder = FilePaths.folderUrlFromPath(path)
        backupLocationDialog.currentFile = FilePaths.fileUrlFromPath(path)
        backupLocationDialog.open()
    }

    function saveBackup() {
        const wallet = backupPopup.targetWallet
        if (!wallet || wallet !== root.wallet || !wallet.backup) return
        backupPopup.errorText = ""
        if (!wallet.backup.saveWalletFile(backupPopup.destinationPath, backupPopup.watchOnly)) {
            backupPopup.errorText = wallet.backup.error
                || (backupPopup.watchOnly ? qsTr("The watch-only copy could not be saved.") : qsTr("Wallet backup failed."))
            wallet.clearSettingsError()
        }
    }

    BackupWalletPopup {
        id: backupPopup
        property var targetWallet: null
        encrypted: !!root.wallet && root.wallet.isEncrypted
        pending: root.backupBusy
        onWatchOnlyChanged: root.followDefaultFileName()
        onLocationChangeRequested: root.chooseBackupLocation()
        onSaveRequested: root.saveBackup()
    }

    AppFileDialog {
        id: backupLocationDialog
        objectName: "walletSettingsBackupDialog"
        fileMode: AppFileDialog.SaveFile
        currentFolder: FilePaths.homeFolderUrl
        currentFile: FilePaths.fileUrlInFolder(currentFolder, root.wallet && root.wallet.backup ? root.wallet.backup.defaultFileName(false) : "wallet.bak")
        // Saving asks before replacing, with what would be lost.
        confirmOverwrite: false
        nameFilters: [qsTr("Wallet files (*.bak *.dat)"), qsTr("All files (*)")]
        onAccepted: {
            if (!backupPopup.visible || selectedFile.toString().length === 0) return
            backupPopup.destinationPath = ApplicationModels.walletManager.normalizeWalletPath(selectedFile.toString())
            backupPopup.errorText = ""
        }
    }

    AlertPopup {
        id: incompleteBackupWarning
        objectName: "walletSettingsIncompleteBackupWarning"
        property bool pendingWatchOnly: false
        parent: Overlay.overlay
        title: qsTr("Back up an incomplete wallet?")
        message: qsTr("This wallet's import didn't finish, so some of its older transactions may be missing. The backup won't have them either, and restoring it won't look for them.")
        messageObjectName: "walletSettingsIncompleteBackupMessage"

        AlertAction {
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "walletSettingsIncompleteBackupCancelButton"
        }

        AlertAction {
            text: qsTr("Back up anyway…")
            role: AlertAction.Normal
            buttonObjectName: "walletSettingsIncompleteBackupConfirmButton"
            onTriggered: root.openBackupPopup(incompleteBackupWarning.pendingWatchOnly)
        }
    }

    AlertPopup {
        id: replaceAlert
        objectName: "backupReplaceAlert"
        parent: Overlay.overlay
        implicitWidth: 440
        readonly property var backupModel: root.wallet ? root.wallet.backup : null
        readonly property bool walletFile: !!backupModel && backupModel.pendingOverwriteIsWalletFile
        readonly property bool watchOnly: !!backupModel && backupModel.pendingOverwriteWatchOnly
        readonly property string fileName: backupModel ? backupModel.pendingOverwriteFileName : ""
        title: walletFile ? qsTr("Replace wallet file?") : qsTr("Replace file?")
        messageObjectName: "backupReplaceMessage"
        //: %1 is the name of a file that already exists.
        message: !walletFile ? qsTr("A file named %1 already exists. Replacing deletes it permanently.").arg(fileName)
            : watchOnly
            //: %1 is the name of a wallet file that already exists.
            ? qsTr("A wallet file named %1 already exists. Replacing deletes it permanently. If it holds private keys from another wallet or an older backup, funds they control could be lost. This copy has no private keys to replace them.").arg(fileName)
            //: %1 is the name of a wallet file that already exists.
            : qsTr("A wallet file named %1 already exists. Replacing deletes it permanently. If it holds private keys from another wallet or an older backup, funds they control could be lost.").arg(fileName)
        onClosed: {
            if (backupModel && backupModel.overwriteConfirmationPending) {
                backupModel.cancelOverwrite()
            }
        }
        content: Rectangle {
            Layout.fillWidth: true
            implicitHeight: replaceRows.implicitHeight + 2 * Theme.space.ml
            radius: Theme.radius.cardInset
            color: Theme.color.surface2

            GridLayout {
                id: replaceRows
                anchors.fill: parent
                anchors.margins: Theme.space.ml
                columns: 2
                columnSpacing: Theme.space.ml
                rowSpacing: Theme.space.s

                CoreText {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Folder")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                    wrap: false
                }
                CoreText {
                    objectName: "backupReplaceFolder"
                    Layout.fillWidth: true
                    text: replaceAlert.backupModel ? replaceAlert.backupModel.pendingOverwriteFolder : ""
                    textFormat: Text.PlainText
                    textStyle: Theme.text.monoCaption
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: Text.WrapAnywhere
                }
                CoreText {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Existing")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                    wrap: false
                }
                CoreText {
                    objectName: "backupReplaceExistingName"
                    Layout.fillWidth: true
                    text: replaceAlert.fileName
                    textFormat: Text.PlainText
                    textStyle: Theme.text.monoCaption
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: Text.WrapAnywhere
                }
                CoreText {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Keep both")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                    wrap: false
                }
                CoreText {
                    objectName: "backupReplaceKeepBothName"
                    Layout.fillWidth: true
                    text: replaceAlert.backupModel ? replaceAlert.backupModel.pendingKeepBothFileName : ""
                    textFormat: Text.PlainText
                    textStyle: Theme.text.monoCaption
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
        AlertAction {
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "backupReplaceCancel"
            onTriggered: if (replaceAlert.backupModel) replaceAlert.backupModel.cancelOverwrite()
        }
        AlertAction {
            //: Saves the new file under another name and keeps the existing one.
            text: qsTr("Keep both")
            buttonObjectName: "backupReplaceKeepBoth"
            closesPopup: false
            onTriggered: {
                if (replaceAlert.backupModel) {
                    backupPopup.destinationPath = replaceAlert.backupModel.pendingKeepBothPath
                    replaceAlert.backupModel.confirmKeepBoth()
                }
            }
        }
        AlertAction {
            text: qsTr("Replace")
            role: AlertAction.Destructive
            buttonObjectName: "backupReplaceConfirm"
            closesPopup: false
            onTriggered: if (replaceAlert.backupModel) replaceAlert.backupModel.confirmOverwrite()
        }
    }

    TextField {
        id: backupAutomationPath
        objectName: "walletSettingsBackupPathField"
        visible: false
    }

    Connections {
        target: root.wallet

        function onSettingsErrorChanged() {
            if (!backupPopup.visible) {
                root.errorText = root.wallet ? root.wallet.settingsError : ""
            }
        }

        function onLockFinished(success, error) {
            if (success) {
                root.errorText = ""
                //: Confirmation shown after locking an encrypted wallet.
                root.showResult(true, qsTr("Wallet locked."))
            } else if (error && error.length > 0) {
                root.showResult(false, error)
            }
        }
    }

    Connections {
        target: root.wallet ? root.wallet.backup : null

        function onOverwriteConfirmationChanged() {
            const backup = root.wallet ? root.wallet.backup : null
            if (!backup) return
            if (backup.overwriteConfirmationPending) {
                backupPopup.destinationPath = backup.pendingOverwritePath
                replaceAlert.open()
            } else if (replaceAlert.visible) {
                replaceAlert.close()
            }
        }

        function onSaveFinished(success, watchOnly, path, error) {
            if (success) {
                backupPopup.close()
                root.errorText = ""
                if (root.wallet) root.wallet.clearSettingsError()
                root.showResult(true, watchOnly
                    //: %1 is the path of the saved watch-only wallet file.
                    ? qsTr("Watch-only copy saved to %1").arg(path)
                    //: %1 is the path of the saved wallet backup.
                    : qsTr("Backup saved to %1").arg(path))
            } else {
                if (backupPopup.visible) {
                    backupPopup.errorText = error
                    if (root.wallet) root.wallet.clearSettingsError()
                } else {
                    root.showResult(false, error)
                }
            }
        }
    }

    onWalletChanged: {
        root.errorText = ""
        root.resultText = ""
        if (incompleteBackupWarning.visible) incompleteBackupWarning.close()
        // Save would refuse a sheet opened for another wallet, so don't leave it open.
        if (backupPopup.targetWallet !== null && backupPopup.targetWallet !== root.wallet) {
            if (backupPopup.targetWallet.backup && backupPopup.targetWallet.backup.overwriteConfirmationPending) {
                backupPopup.targetWallet.backup.cancelOverwrite()
            }
            replaceAlert.close()
            backupLocationDialog.close()
            backupPopup.close()
            backupPopup.targetWallet = null
        }
    }

    PageHeading {
        objectName: "walletSettingsEmptyHeading"
        visible: !root.walletLoaded
        Layout.fillWidth: true
        title: root.noWalletsAvailable ? "" : qsTr("No wallet selected")
        description: root.noWalletsAvailable
            ? qsTr("Add a wallet to manage its settings.")
            : qsTr("Select a wallet to manage wallet-specific settings.")
        titleAlignment: Text.AlignHCenter
    }

    NeutralButton {
        objectName: "walletSettingsEmptyAction"
        buttonSize: NeutralButton.Large
        visible: !root.walletLoaded
        Layout.preferredWidth: 220
        Layout.alignment: Qt.AlignHCenter
        text: root.noWalletsAvailable ? qsTr("Add wallet…") : qsTr("Select wallet…")
        onClicked: root.selectWalletRequested()
    }

    FormSection {
        objectName: "walletInfoSection"
        visible: root.walletLoaded
        Layout.fillWidth: true
        title: qsTr("Wallet info")

        ValueRow {
            objectName: "walletNameRow"
            Layout.fillWidth: true
            title: qsTr("Name")
            value: root.wallet ? root.wallet.displayName : ""
        }

        ValueRow {
            Layout.fillWidth: true
            title: qsTr("Key scheme")
            value: root.wallet ? root.wallet.keyScheme : ""
        }

        ValueRow {
            Layout.fillWidth: true
            title: qsTr("Private keys")
            value: root.wallet ? root.wallet.privateKeysStatus : ""
            showDivider: walletEncryptionStatusRow.visible || walletExternalSignerRow.visible
        }

        ValueRow {
            id: walletEncryptionStatusRow
            objectName: "walletEncryptionStatusRow"
            Layout.fillWidth: true
            visible: root.canManagePassphrase
            //: Label for the wallet's current encryption and lock state in Wallet settings.
            title: qsTr("Encryption")
            value: !root.wallet || !root.wallet.isEncrypted
                //: Value shown when a wallet with private keys has no password set.
                ? qsTr("Not encrypted")
                : (root.wallet.isLocked
                    //: Value shown when an encrypted wallet is locked.
                    ? qsTr("Encrypted · Locked")
                    //: Value shown when an encrypted wallet is currently unlocked.
                    : qsTr("Encrypted · Unlocked"))
            valueColor: root.wallet && root.wallet.isEncrypted && !root.wallet.isLocked
                ? Theme.color.warningText : Theme.color.neutral9
            showDivider: walletExternalSignerRow.visible
        }

        ValueRow {
            id: walletExternalSignerRow
            objectName: "walletExternalSignerRow"
            Layout.fillWidth: true
            visible: BuildInfo.externalSignerSupported
            title: qsTr("External signer")
            value: root.wallet ? root.wallet.externalSignerStatus : ""
            showDivider: false
        }
    }

    FormSection {
        objectName: "walletActionsSection"
        visible: root.walletLoaded
        Layout.fillWidth: true
        title: qsTr("Wallet actions")

        ListRow {
            objectName: "walletAddressesRow"
            Layout.fillWidth: true
            title: qsTr("Addresses")
            showsDisclosureIndicator: true
            onClicked: root.addressesRequested()
        }

        ListRow {
            objectName: "walletDescriptorsRow"
            visible: root.canShowDescriptors
            // Reading descriptors waits for the wallet lock the export holds.
            enabled: !root.watchOnlyExportPending
            Layout.fillWidth: true
            //: Shows the wallet's public output descriptors and extended public keys.
            title: qsTr("Descriptors")
            //: Under the Descriptors row, so people looking for their xpub find it here.
            description: root.watchOnlyExportPending ? qsTr("Saving a watch-only copy…")
                : qsTr("Public descriptors and extended keys (xpub) for watch-only wallets.")
            showsDisclosureIndicator: true
            onClicked: root.descriptorsRequested()
        }

        ListRow {
            objectName: "walletCoinsRow"
            Layout.fillWidth: true
            //: Opens the wallet's unspent coin browser.
            title: qsTr("View coins")
            showsDisclosureIndicator: true
            onClicked: root.coinsRequested()
        }

        ListRow {
            objectName: "walletPasswordRow"
            visible: root.canManagePassphrase
            Layout.fillWidth: true
            title: root.wallet && root.wallet.isEncrypted ? qsTr("Update password") : qsTr("Set password")
            showsDisclosureIndicator: true
            onClicked: root.passwordRequested()
        }

        ListRow {
            objectName: "walletLockRow"
            visible: root.canManagePassphrase && !!root.wallet && root.wallet.isEncrypted && !root.wallet.isLocked
            enabled: !(root.wallet && root.wallet.security && root.wallet.security.busy)
            Layout.fillWidth: true
            //: Action in Wallet settings that immediately locks an unlocked encrypted wallet.
            title: qsTr("Lock wallet")
            //: Subtitle explaining the Lock wallet action.
            description: qsTr("Require your password again before signing or generating addresses.")
            onClicked: {
                if (!root.wallet) return
                root.errorText = ""
                root.resultText = ""
                root.wallet.lockWallet()
            }
        }

        ListRow {
            objectName: "walletBackupRow"
            enabled: !root.watchOnlyExportPending
            Layout.fillWidth: true
            title: qsTr("Back up or export wallet")
            description: root.watchOnlyExportPending ? qsTr("Saving a watch-only copy…") : ""
            showsDisclosureIndicator: true
            onClicked: root.startBackup(false)
        }

        ListRow {
            objectName: "walletSignVerifyMessageRow"
            Layout.fillWidth: true
            title: qsTr("Sign or verify message")
            showDivider: false
            showsDisclosureIndicator: true
            onClicked: root.signVerifyMessageRequested()
        }
    }

    FormRow {
        visible: root.errorText.length > 0
        Layout.fillWidth: true
        errorText: root.errorText
    }

    ToastBanner {
        objectName: "walletSettingsResultBanner"
        shown: root.resultText.length > 0
        Layout.fillWidth: true
        tone: root.resultSuccess ? ToastBanner.Success : ToastBanner.Error
        text: root.resultText
        textObjectName: "walletSettingsResultText"
    }
}
