// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"

DialogPopup {
    id: root
    objectName: "speedUpOverlay"

    property string txid: ""
    property var bumpModel: null
    property int bumpState: root.bumpModel ? root.bumpModel.state : BumpTransactionModel.Idle
    property string bumpErrorText: root.bumpModel ? root.bumpModel.errorText : ""
    property bool psbtMode: root.bumpModel ? root.bumpModel.psbtMode === true : false
    property bool canSignWithExternalSigner: root.bumpModel ? root.bumpModel.canSignWithExternalSigner === true : false
    property bool readyToConfirm: root.bumpModel
        && root.bumpModel.state === BumpTransactionModel.NeedsConfirmation
    property string psbtStatusText: ""
    property bool psbtStatusIsError: false

    signal done()
    signal viewNewTransaction(string newTxid)

    title: qsTr("Speed up transaction")
    implicitWidth: 640
    horizontalPadding: width < SizeClass.stackColumnsMax ? Theme.space.xl : Theme.space.page
    busy: root.bumpModel !== null
        && (root.bumpModel.state === BumpTransactionModel.Committing || root.bumpModel.savingPsbt === true)

    onOpened: {
        root.psbtStatusText = ""
        root.psbtStatusIsError = false
        if (root.bumpModel) {
            root.bumpModel.prepareFeeBump(root.txid, 1)
        }
    }

    onClosed: {
        speedUpPassphrasePopup.awaitingPassphraseResult = false
        root.psbtStatusText = ""
        root.psbtStatusIsError = false
        if (root.bumpModel) {
            root.bumpModel.reset()
        }
    }

    function requestSavePsbt() {
        if (!root.bumpModel || !root.readyToConfirm) return
        saveBumpPsbtDialog.open()
    }

    property string newTxid: ""

    signal bumpSucceeded()
    signal bumpFailed()

    Connections {
        target: root.bumpModel
        function onNeedsUnlockChanged() {
            if (!root.bumpModel || !root.bumpModel.needsUnlock) return
            if (!speedUpPassphrasePopup.opened) {
                speedUpPassphrasePopup.awaitingPassphraseResult = false
                speedUpPassphrasePopup.errorText = ""
                speedUpPassphrasePopup.open()
            }
        }
        function onStateChanged() {
            if (!root.bumpModel) return
            if (root.bumpModel.state === BumpTransactionModel.Succeeded) {
                speedUpPassphrasePopup.awaitingPassphraseResult = false
                speedUpPassphrasePopup.close()
                root.newTxid = root.bumpModel.newTxid
                root.close()
                root.bumpSucceeded()
            } else if (root.bumpModel.state === BumpTransactionModel.NeedsConfirmation) {
                if (speedUpPassphrasePopup.awaitingPassphraseResult) {
                    speedUpPassphrasePopup.awaitingPassphraseResult = false
                    if (speedUpPassphrasePopup.opened && root.bumpModel.errorText.length > 0) {
                        speedUpPassphrasePopup.errorText = root.bumpModel.errorText
                    }
                }
            } else if (root.bumpModel.state === BumpTransactionModel.Failed) {
                speedUpPassphrasePopup.awaitingPassphraseResult = false
                speedUpPassphrasePopup.close()
                root.bumpFailed()
            }
        }
        function onPsbtSaveFinished(error) {
            root.psbtStatusIsError = error.length > 0
            root.psbtStatusText = error.length > 0
                ? error
                //: Confirmation shown after saving an unsigned fee-bump PSBT file.
                : qsTr("Fee-bump PSBT saved. Sign it offline and import the signed PSBT to broadcast.")
        }
    }

    AppFileDialog {
        id: saveBumpPsbtDialog
        objectName: "speedUpSavePsbtDialog"
        //: File save dialog title for exporting an unsigned fee-bump PSBT.
        title: qsTr("Save fee-bump transaction as PSBT")
        fileMode: AppFileDialog.SaveFile
        currentFolder: FilePaths.homeFolderUrl
        defaultSuffix: "psbt"
        nameFilters: [
            //: File filter for PSBT files in the fee-bump save dialog.
            qsTr("Partially Signed Bitcoin Transactions (*.psbt)"),
            //: Catch-all file filter in the fee-bump save dialog.
            qsTr("All files (*)")
        ]
        onAccepted: {
            if (root.bumpModel && selectedFile.toString().length > 0) {
                root.bumpModel.saveBumpPsbt(selectedFile.toString())
            }
        }
    }

    contentItem: ScrollView {
        id: contentScroll
        contentWidth: availableWidth
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: contentScroll.availableWidth
            spacing: 0

            DialogHeader {
                Layout.fillWidth: true
                Layout.bottomMargin: Theme.space.xxl
                title: root.title
                description: root.psbtMode && !root.canSignWithExternalSigner
                    //: Description shown in the Speed up overlay for watch-only wallets that export an unsigned PSBT.
                    ? qsTr("This wallet does not hold private keys. Save or copy the unsigned fee-bump PSBT to sign it offline, then import the signed PSBT to broadcast.")
                    : qsTr("Set a higher transaction fee if you want your transaction to be confirmed faster.")
                closeButtonObjectName: "speedUpCloseButton"
                onCloseRequested: if (!root.busy) root.close()
            }

            FormSection {
                objectName: "speedUpFeeSection"
                Layout.fillWidth: true
                backgroundColor: Theme.color.surface2
                ValueRow {
                    objectName: "speedUpOriginalFeeRow"
                    amountValue: true
                    animateUnitChanges: false
                    Layout.fillWidth: true
                    title: qsTr("Original fee")
                    value: root.bumpModel ? root.bumpModel.oldFee : ""
                    valueTextStyle: Theme.text.amountCaption
                    valueMaximumWidth: root.availableWidth * 0.6
                    dividerColor: Theme.color.surfaceDivider
                }
                ValueRow {
                    objectName: "speedUpNewFeeRow"
                    amountValue: true
                    animateUnitChanges: false
                    Layout.fillWidth: true
                    title: qsTr("New fee")
                    value: root.bumpModel ? root.bumpModel.newFee : ""
                    valueTextStyle: Theme.text.amountCaption
                    valueMaximumWidth: root.availableWidth * 0.6
                    showDivider: false
                }
            }

            CoreText {
                objectName: "speedUpErrorText"
                visible: root.bumpModel && root.bumpModel.state === BumpTransactionModel.Failed
                text: root.bumpModel ? root.bumpModel.errorText : ""
                textStyle: Theme.text.description
                color: Theme.color.dangerText
                Layout.fillWidth: true
                Layout.topMargin: 10
                wrap: true
            }

            CoreText {
                objectName: "speedUpPsbtStatusText"
                visible: root.psbtStatusText.length > 0
                text: root.psbtStatusText
                textStyle: Theme.text.description
                color: root.psbtStatusIsError ? Theme.color.dangerText : Theme.color.successText
                Layout.fillWidth: true
                Layout.topMargin: 10
                wrap: true
            }

            GridLayout {
                Layout.fillWidth: true
                Layout.topMargin: 24
                columns: root.width < SizeClass.stackColumnsMax ? 1 : (root.psbtMode ? 3 : 2)
                columnSpacing: 12
                rowSpacing: 12

                NeutralButton {
                    objectName: "speedUpCancelButton"
                    buttonSize: NeutralButton.Large
                    text: qsTr("Cancel")
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    enabled: !root.busy
                    onClicked: root.close()
                }

                NeutralButton {
                    objectName: "speedUpCopyPsbtButton"
                    visible: root.psbtMode
                    buttonSize: NeutralButton.Large
                    //: Button in the Speed up overlay that copies the base64 unsigned fee-bump PSBT to the clipboard.
                    text: qsTr("Copy PSBT")
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    enabled: root.readyToConfirm && root.bumpModel && root.bumpModel.psbtBase64.length > 0 && !root.busy
                    onClicked: {
                        if (!root.bumpModel || root.bumpModel.psbtBase64.length === 0) return
                        Clipboard.setText(root.bumpModel.psbtBase64)
                        root.psbtStatusIsError = false
                        //: Status text shown after copying the unsigned fee-bump PSBT to the clipboard.
                        root.psbtStatusText = qsTr("Fee-bump PSBT copied to clipboard.")
                    }
                }

                PrimaryButton {
                    objectName: "speedUpSavePsbtButton"
                    visible: root.psbtMode && !root.canSignWithExternalSigner
                    //: Primary button in the Speed up overlay for watch-only wallets to save an unsigned PSBT file.
                    text: qsTr("Save PSBT…")
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    enabled: root.readyToConfirm && !root.busy
                    onClicked: root.requestSavePsbt()
                }

                PrimaryButton {
                    objectName: "updateTransactionButton"
                    visible: !root.psbtMode || root.canSignWithExternalSigner
                    text: qsTr("Update transaction")
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    enabled: root.readyToConfirm && !root.busy
                    onClicked: {
                        if (!root.bumpModel) {
                            return
                        }
                        root.bumpModel.confirmFeeBump()
                    }
                }
            }

            NeutralButton {
                objectName: "speedUpSavePsbtSecondaryButton"
                visible: root.psbtMode && root.canSignWithExternalSigner
                buttonSize: NeutralButton.Large
                //: Secondary button in the Speed up overlay for external-signer wallets to save an unsigned PSBT file.
                text: qsTr("Save PSBT…")
                Layout.fillWidth: true
                Layout.topMargin: 12
                enabled: root.readyToConfirm && !root.busy
                onClicked: root.requestSavePsbt()
            }
        }
    }

    WalletPassphrasePopup {
        id: speedUpPassphrasePopup
        property bool awaitingPassphraseResult: false
        parent: Overlay.overlay
        popupObjectName: "speedUpPassphrasePopup"
        passphraseFieldObjectName: "speedUpPassphraseField"
        errorTextObjectName: "speedUpPassphraseErrorText"
        cancelButtonObjectName: "speedUpPassphraseCancelButton"
        confirmButtonObjectName: "speedUpPassphraseConfirmButton"
        titleText: qsTr("Enter wallet password")
        descriptionText: qsTr("Enter your wallet password to update this transaction.")
        confirmText: qsTr("Unlock and update")
        busyConfirmText: qsTr("Unlocking…")
        busy: root.bumpModel !== null && root.bumpModel.state === BumpTransactionModel.Committing
        onClosed: awaitingPassphraseResult = false
        onSubmitted: (passphrase) => {
            if (!root.bumpModel) {
                return
            }
            speedUpPassphrasePopup.errorText = ""
            speedUpPassphrasePopup.awaitingPassphraseResult = true
            if (!root.bumpModel.confirmFeeBumpWithPassphrase(passphrase)) {
                speedUpPassphrasePopup.awaitingPassphraseResult = false
                speedUpPassphrasePopup.errorText = root.bumpModel.errorText
            }
        }
    }

}
