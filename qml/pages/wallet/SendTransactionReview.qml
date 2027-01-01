// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"

Page {
    id: root
    objectName: "sendTransactionReviewPage"
    background: Rectangle { color: Theme.color.background }
    title: qsTr("Review transaction")

    property WalletQmlModel wallet: null
    readonly property WalletQmlModelTransaction transaction: wallet ? wallet.payment.currentTransaction : null
    readonly property var reviewedRecipients: root.transaction ? root.transaction.reviewedRecipients : []
    readonly property var walletOwnedOutputs: root.transaction ? root.transaction.walletOwnedOutputs : []
    readonly property var dataOutputs: root.transaction ? root.transaction.dataOutputs : []
    readonly property bool importedPsbt: wallet && wallet.payment.currentTransactionIsImportedPsbt === true
    readonly property bool canSend: wallet && wallet.payment.currentTransactionCanSend && wallet.keySchemeKind !== WalletQmlModel.WatchOnly
    readonly property bool canBroadcast: wallet && wallet.payment.currentTransactionCanBroadcast
    readonly property bool canEdit: wallet !== null && wallet.payment.currentTransactionCanEdit === true
    readonly property bool showBroadcast: importedPsbt && canBroadcast
    readonly property bool showSend: !showBroadcast && canSend
    readonly property int visibleActionCount: 1 + (canEdit ? 1 : 0)
        + (((showSend && !externalSignerActions.visible) || showBroadcast) ? 1 : 0)
    readonly property string reviewMessage: wallet ? wallet.payment.currentTransactionReviewMessage : ""
    readonly property bool showWarning: reviewMessage.length > 0
        || (wallet && wallet.keySchemeKind === WalletQmlModel.WatchOnly && !canBroadcast)
    readonly property real sidePadding: SizeClass.isCompact(width) ? Theme.space.pageCompact : Theme.space.pageRegular
    readonly property real reviewContentWidth: Math.max(0, Math.min(1100, width - sidePadding * 2))
    readonly property bool operationBusy: wallet !== null && wallet.payment.transactionOperationBusy
    readonly property bool sendingWithPassphrase: wallet !== null && wallet.payment.transactionOperation === WalletPayment.SendingWithPassphrase
    readonly property bool busy: paymentCompleted || operationBusy
    property bool paymentCompleted: false
    property string saveStatus: ""
    property bool saveError: false

    function resetScrollPosition() {
        const flickable = scroll.contentItem as Flickable
        if (flickable) flickable.contentY = 0
        if (recipientList.count > 0) recipientList.positionViewAtBeginning()
        if (walletOwnedList.count > 0) walletOwnedList.positionViewAtBeginning()
        if (dataOutputsList.count > 0) dataOutputsList.positionViewAtBeginning()
    }

    function openScriptInspector(titleText, hexText) {
        scriptInspectPopup.scriptTitle = titleText
        scriptInspectPopup.scriptHex = hexText
        scriptInspectPopup.open()
    }

    onVisibleChanged: {
        if (!visible) {
            sweepAlert.close()
            editReplaceAlert.close()
            scriptInspectPopup.close()
            paymentCompleted = false
            saveStatus = ""
            saveError = false
        }
        resetScrollPosition()
    }

    signal back()
    signal edited()
    signal transactionSent(string txid)

    // The review is a full-window sheet: Escape goes back like its close button.
    Keys.onEscapePressed: function(event) {
        if (!root.busy) root.back()
        event.accepted = true
    }

    function focusInitialControl() {
        reviewHeader.closeButton.forceActiveFocus(Qt.TabFocusReason)
    }

    Component {
        id: readyStatus
        StatusPill {
            objectName: "sendTransactionReviewReadyPill"
            text: root.showBroadcast ? qsTr("Ready to broadcast") : qsTr("Ready to send")
            accentColor: Theme.color.accent
        }
    }

    onWalletChanged: {
        sweepAlert.close()
        editReplaceAlert.close()
        scriptInspectPopup.close()
        sendPassphrasePopup.close()
    }
    onTransactionChanged: {
        sweepAlert.close()
        editReplaceAlert.close()
        scriptInspectPopup.close()
        resetScrollPosition()
    }

    function requestEdit() {
        if (busy || !wallet || !canEdit) return
        if (wallet.editCurrentPsbtReplacesDraft()) {
            editReplaceAlert.reviewedTransaction = wallet.payment.currentTransaction
            editReplaceAlert.open()
        } else {
            commitEdit()
        }
    }

    function commitEdit() {
        if (busy || !wallet || !canEdit) return
        wallet.editCurrentPsbt()
    }

    function requestSend() {
        if (busy || !wallet) return
        if (wallet.payment.currentTransactionSweepsWallet) {
            sweepAlert.reviewedTransaction = wallet.payment.currentTransaction
            sweepAlert.open()
        } else {
            commitSend()
        }
    }

    function commitSend() {
        if (busy || !wallet) return
        wallet.payment.sendTransaction()
    }

    // The send confirmations authorize the transaction that was shown when
    // they opened. A new review or PSBT import replaces the transaction
    // object, which closes them and makes a pending submit stale; signing
    // updates the same object.
    function isCurrentTransaction(reviewed) {
        return wallet !== null && reviewed !== null && reviewed === wallet.payment.currentTransaction
    }

    function finishPayment(txid) {
        root.paymentCompleted = true
        root.transactionSent(txid.length > 0 ? txid : (root.transaction ? root.transaction.txid : ""))
    }

    Connections {
        target: root.wallet ? root.wallet.payment : null
        function onCurrentTransactionChanged() {
            if (!root.isCurrentTransaction(sweepAlert.reviewedTransaction)) sweepAlert.close()
            if (!root.isCurrentTransaction(editReplaceAlert.reviewedTransaction)) editReplaceAlert.close()
            if (!root.isCurrentTransaction(sendPassphrasePopup.reviewedTransaction)) sendPassphrasePopup.close()
        }
        function onEditPsbtFinished(success, error) {
            if (root.visible && success) {
                root.edited()
            }
        }
        function onSendTransactionFinished(success, txid, needsUnlock, error) {
            if (sendPassphrasePopup.visible) {
                if (success) {
                    sendPassphrasePopup.close()
                    root.finishPayment(txid)
                } else {
                    sendPassphrasePopup.errorText = error
                }
                return
            }
            if (!root.visible) return
            if (success) {
                root.finishPayment(txid)
            } else if (needsUnlock) {
                sendPassphrasePopup.reviewedTransaction = root.wallet.payment.currentTransaction
                sendPassphrasePopup.errorText = ""
                sendPassphrasePopup.open()
            }
        }
        function onBroadcastTransactionFinished(success, txid, error) {
            if (!root.visible) return
            if (success) {
                root.finishPayment(txid)
            }
        }
        function onPsbtSaveFinished(error) {
            root.saveStatus = error.length ? error : qsTr("Saved.")
            root.saveError = error.length > 0
        }
    }

    function commitBroadcast() {
        if (busy || !wallet) return
        wallet.payment.broadcastCurrentTransaction()
    }

    function defaultSavePsbtFileUrl() {
        const stamp = Qt.formatDateTime(new Date(), "yyyy-MM-dd-HHmm")
        return FilePaths.fileUrlInFolder(savePsbtDialog.currentFolder, "transaction-" + stamp + ".psbt")
    }

    function savePsbt(path) {
        if (!wallet || !String(path).length) return
        wallet.payment.saveCurrentTransactionAsPsbt(String(path))
    }

    function startSavePsbt() {
        saveStatus = ""
        saveError = false
        if (savePsbtAutomationPath.text.length) {
            const path = savePsbtAutomationPath.text
            savePsbtAutomationPath.text = ""
            savePsbt(path)
        } else {
            savePsbtDialog.currentFile = defaultSavePsbtFileUrl()
            savePsbtDialog.targetWallet = wallet
            savePsbtDialog.open()
        }
    }

    header: NavigationBar2 {
        id: reviewHeader
        objectName: "sendTransactionReviewHeader"
        z: 1
        background: Rectangle { color: Theme.color.background }
        implicitWidth: 0
        leftPadding: (root.width - root.reviewContentWidth) / 2
        rightPadding: leftPadding
        topPadding: 16
        bottomPadding: 12
        title: root.title
        titleObjectName: "sendTransactionReviewTitle"
        showCloseButton: true
        closeButtonEnabled: !root.busy
        closeButtonObjectName: "sendTransactionReviewCloseButton"
        closeButtonSize: CloseButton.Large
        onCloseClicked: if (!root.busy) root.back()
    }

    AppFileDialog {
        id: savePsbtDialog
        objectName: "sendTransactionReviewSaveDialog"
        title: qsTr("Save transaction as PSBT")
        fileMode: AppFileDialog.SaveFile
        currentFolder: FilePaths.homeFolderUrl
        defaultSuffix: "psbt"
        nameFilters: [qsTr("Partially Signed Bitcoin Transactions (*.psbt)"), qsTr("All files (*)")]
        property var targetWallet: null
        onAccepted: {
            const target = targetWallet
            targetWallet = null
            if (target && target === root.wallet) root.savePsbt(selectedFile.toString())
        }
        onRejected: targetWallet = null
    }

    Item {
        id: savePsbtAutomationPath
        objectName: "sendTransactionReviewSavePsbtPathField"
        property string text: ""
        width: 0
        height: 0
    }

    ScrollView {
        id: scroll
        objectName: "sendTransactionReviewScrollView"
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: content
            x: (scroll.availableWidth - width) / 2
            width: root.reviewContentWidth
            spacing: 24

            Item { Layout.preferredHeight: 8 }

            TransactionSummary {
                objectName: "sendTransactionReviewSummary"
                Layout.fillWidth: true
                amount: root.transaction ? root.transaction.total : ""
                statusComponent: root.showSend || root.showBroadcast ? readyStatus : null
                iconComponent: ActivityIcon {
                    objectName: "sendTransactionReviewIcon"
                    activityType: TransactionActivityModel.Send
                    incoming: false
                    pending: true
                    iconSize: 48
                }
            }

            InfoBanner {
                objectName: "sendTransactionReviewWarning"
                visible: root.showWarning
                Layout.fillWidth: true
                message: root.reviewMessage.length ? root.reviewMessage
                    : qsTr("This wallet does not have the keys to sign this transaction.")
            }

            FormSection {
                objectName: "sendTransactionReviewRecipients"
                Layout.fillWidth: true
                title: qsTr("Recipients")
                ListView {
                    id: recipientList
                    objectName: "sendTransactionReviewRecipientList"
                    readonly property int maxViewportHeight: 420
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight > 0 ? contentHeight : count * 72, maxViewportHeight)
                    implicitHeight: Layout.preferredHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentHeight > height
                    cacheBuffer: 144
                    model: root.reviewedRecipients
                    ScrollBar.vertical: ScrollBar {
                        policy: recipientList.contentHeight > recipientList.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    }
                    delegate: FormRow {
                        id: recipientRow
                        required property int index
                        required property var modelData
                        readonly property string scriptHex: modelData && modelData.scriptHex ? modelData.scriptHex : ""
                        readonly property bool hasScript: scriptHex.length > 0
                        objectName: "sendTransactionReviewRecipient" + index
                        width: recipientList.width
                        showDivider: index < recipientList.count - 1
                        minimumRowHeight: 72
                        bodySpacing: hasScript ? Theme.space.m : 0
                        title: modelData && modelData.label ? modelData.label : ""
                        description: modelData && modelData.formattedAddress ? modelData.formattedAddress : ""
                        titleTextStyle: Theme.text.subheading
                        descriptionTextStyle: Theme.text.monoCaption
                        descriptionColor: Theme.color.neutral9
                        descriptionWrapMode: Text.Wrap
                        showLeadingItem: Boolean(modelData && modelData.hasPaymentRequest)
                        leadingItem: ActivityRequestBadge {
                            objectName: "sendTransactionReviewRecipient" + recipientRow.index + "RequestBadge"
                            inactive: true
                            surfaceColor: Theme.color.surface1
                            statusText: qsTr("Payment request recipient")
                        }
                        trailingItem: BitcoinAmountDisplayLabel {
                            objectName: "sendTransactionReviewRecipient" + recipientRow.index + "Amount"
                            text: recipientRow.modelData && recipientRow.modelData.amount ? recipientRow.modelData.amount : ""
                            animateUnitChanges: false
                            textStyle: Theme.text.amountDescription
                            color: Theme.color.neutral9
                        }
                        bodyItem: RowLayout {
                            visible: recipientRow.hasScript
                            Layout.preferredHeight: visible ? implicitHeight : 0
                            spacing: Theme.space.m
                            LinkButton {
                                objectName: "sendTransactionReviewRecipient" + recipientRow.index + "InspectScriptButton"
                                text: qsTr("Inspect script")
                                onClicked: root.openScriptInspector(recipientRow.title, recipientRow.scriptHex)
                            }
                            CopyButton {
                                objectName: "sendTransactionReviewRecipient" + recipientRow.index + "CopyScriptButton"
                                copyText: qsTr("Copy script")
                                onCopyRequested: Clipboard.setText(recipientRow.scriptHex)
                            }
                        }
                    }
                }
            }

            FormSection {
                objectName: "sendTransactionReviewWalletOwnedOutputs"
                visible: root.walletOwnedOutputs.length > 0
                Layout.fillWidth: true
                title: qsTr("Your wallet outputs")
                description: qsTr("These outputs belong to this wallet, but the wallet cannot confirm whether they are change or receive addresses. They are excluded from the recipient total.")
                ListView {
                    id: walletOwnedList
                    objectName: "sendTransactionReviewWalletOwnedList"
                    readonly property int maxViewportHeight: 280
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight > 0 ? contentHeight : count * 72, maxViewportHeight)
                    implicitHeight: Layout.preferredHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentHeight > height
                    cacheBuffer: 144
                    model: root.walletOwnedOutputs
                    ScrollBar.vertical: ScrollBar {
                        policy: walletOwnedList.contentHeight > walletOwnedList.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    }
                    delegate: FormRow {
                        id: walletOwnedRow
                        required property int index
                        required property var modelData
                        objectName: "sendTransactionReviewWalletOwned" + index
                        width: walletOwnedList.width
                        showDivider: index < walletOwnedList.count - 1
                        minimumRowHeight: 72
                        title: modelData && modelData.label && modelData.label.length > 0 ? modelData.label : qsTr("Your wallet")
                        description: modelData && modelData.formattedAddress ? modelData.formattedAddress : ""
                        titleTextStyle: Theme.text.subheading
                        descriptionTextStyle: Theme.text.monoCaption
                        descriptionColor: Theme.color.neutral9
                        descriptionWrapMode: Text.Wrap
                        trailingItem: BitcoinAmountDisplayLabel {
                            objectName: "sendTransactionReviewWalletOwned" + walletOwnedRow.index + "Amount"
                            text: walletOwnedRow.modelData && walletOwnedRow.modelData.amount ? walletOwnedRow.modelData.amount : ""
                            animateUnitChanges: false
                            textStyle: Theme.text.amountDescription
                            color: Theme.color.neutral9
                        }
                    }
                }
            }

            FormSection {
                objectName: "sendTransactionReviewDataOutputs"
                visible: root.dataOutputs.length > 0
                Layout.fillWidth: true
                title: qsTr("Data outputs")
                ListView {
                    id: dataOutputsList
                    objectName: "sendTransactionReviewDataOutputsList"
                    readonly property int maxViewportHeight: 280
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight > 0 ? contentHeight : count * 72, maxViewportHeight)
                    implicitHeight: Layout.preferredHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentHeight > height
                    cacheBuffer: 144
                    model: root.dataOutputs
                    ScrollBar.vertical: ScrollBar {
                        policy: dataOutputsList.contentHeight > dataOutputsList.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    }
                    delegate: FormRow {
                        id: dataOutputRow
                        required property int index
                        required property var modelData
                        readonly property string scriptHex: modelData && modelData.scriptHex ? modelData.scriptHex : ""
                        objectName: "sendTransactionReviewDataOutput" + index
                        width: dataOutputsList.width
                        showDivider: index < dataOutputsList.count - 1
                        minimumRowHeight: 72
                        title: modelData && modelData.label ? modelData.label : qsTr("Data output")
                        description: modelData && modelData.formattedAddress ? modelData.formattedAddress : ""
                        titleTextStyle: Theme.text.subheading
                        descriptionTextStyle: Theme.text.monoCaption
                        descriptionColor: Theme.color.neutral9
                        descriptionWrapMode: Text.Wrap
                        trailingItem: BitcoinAmountDisplayLabel {
                            objectName: "sendTransactionReviewDataOutput" + dataOutputRow.index + "Amount"
                            text: dataOutputRow.modelData && dataOutputRow.modelData.amount ? dataOutputRow.modelData.amount : ""
                            animateUnitChanges: false
                            textStyle: Theme.text.amountDescription
                            color: Theme.color.neutral9
                        }
                        bodyItem: RowLayout {
                            visible: dataOutputRow.scriptHex.length > 0
                            Layout.preferredHeight: visible ? implicitHeight : 0
                            spacing: Theme.space.m
                            LinkButton {
                                objectName: "sendTransactionReviewDataOutput" + dataOutputRow.index + "InspectScriptButton"
                                text: qsTr("Inspect script")
                                onClicked: root.openScriptInspector(dataOutputRow.title, dataOutputRow.scriptHex)
                            }
                            CopyButton {
                                objectName: "sendTransactionReviewDataOutput" + dataOutputRow.index + "CopyScriptButton"
                                copyText: qsTr("Copy script")
                                onCopyRequested: Clipboard.setText(dataOutputRow.scriptHex)
                            }
                        }
                    }
                }
            }

            FormSection {
                objectName: "sendTransactionReviewNetworkFee"
                visible: root.wallet && !root.importedPsbt
                Layout.fillWidth: true
                title: qsTr("Network fee")
                ValueRow {
                    objectName: "sendTransactionReviewTargetBlocks"
                    Layout.fillWidth: true
                    title: qsTr("Targeting blocks")
                    value: root.transaction ? (root.transaction.reviewTargetBlocks >= 50
                        ? qsTr("50+ blocks") : qsTr("%1 blocks").arg(root.transaction.reviewTargetBlocks)) : ""
                }
                ValueRow {
                    objectName: "sendTransactionReviewFeeRate"
                    Layout.fillWidth: true
                    title: qsTr("Fee rate")
                    value: root.transaction && root.transaction.reviewFeeRate.length > 0
                        ? qsTr("%1 sat/vB").arg(root.transaction.reviewFeeRate) : "—"
                    valueTextStyle: Theme.text.monoDescription
                    showDivider: false
                }
            }

            FormSection {
                objectName: "sendTransactionReviewTotals"
                Layout.fillWidth: true
                ValueRow {
                    objectName: "sendTransactionReviewFee"
                    amountValue: true
                    animateUnitChanges: false
                    Layout.fillWidth: true
                    title: qsTr("Total fees")
                    value: root.transaction ? root.transaction.fee : ""
                    dividerColor: Theme.color.surfaceDivider
                }
                ValueRow {
                    objectName: "sendTransactionReviewTotal"
                    amountValue: true
                    animateUnitChanges: false
                    Layout.fillWidth: true
                    title: qsTr("Total amount")
                    value: root.transaction ? root.transaction.total : ""
                    showDivider: false
                }
            }

            TransactionFlow {
                objectName: "sendTransactionReviewFlow"
                Layout.fillWidth: true
                flow: root.wallet && root.wallet.payment.currentTransactionFlow ? root.wallet.payment.currentTransactionFlow : ({})
                transactionId: root.transaction ? root.transaction.txid : ""
                displayUnit: ApplicationModels.optionsModel.displayUnit
                walletName: root.wallet && root.wallet.name ? root.wallet.name : qsTr("Your wallet")
                interactive: false
            }

            Separator { Layout.fillWidth: true }

            ExternalSignerReviewActions {
                id: externalSignerActions
                statusObjectName: "sendTransactionReviewSignerStatus"
                buttonObjectName: "sendTransactionReviewSignerButton"
                visible: root.showSend && root.wallet && root.wallet.hasExternalSigner
                Layout.fillWidth: true
                wallet: root.wallet
                canSend: root.canSend
                onSendRequested: root.requestSend()
            }

            ToastBanner {
                objectName: "sendTransactionSavedBanner"
                shown: root.saveStatus.length > 0
                Layout.fillWidth: true
                tone: root.saveError ? ToastBanner.Error : ToastBanner.Success
                text: root.saveStatus
                showsCloseButton: root.saveError
                dismissAfter: root.saveError ? 0 : 3
                onDismissed: root.saveStatus = ""
            }

            Flow {
                id: actionButtons
                objectName: "sendTransactionReviewActionButtons"
                Layout.fillWidth: true
                spacing: 12
                readonly property real buttonWidth: width < SizeClass.stackColumnsMax || root.visibleActionCount <= 1
                    ? width
                    : (width - spacing * (root.visibleActionCount - 1)) / root.visibleActionCount
                NeutralButton {
                    objectName: "sendTransactionReviewSaveButton"
                    buttonSize: NeutralButton.Large
                    enabled: !!root.transaction && !root.busy
                    width: actionButtons.buttonWidth
                    height: Math.max(Theme.size.controlLarge, implicitHeight)
                    text: qsTr("Save transaction…")
                    onClicked: root.startSavePsbt()
                }
                NeutralButton {
                    objectName: "sendTransactionReviewEditButton"
                    visible: root.canEdit
                    buttonSize: NeutralButton.Large
                    enabled: !!root.transaction && !root.busy
                    width: actionButtons.buttonWidth
                    height: Math.max(Theme.size.controlLarge, implicitHeight)
                    text: qsTr("Edit")
                    onClicked: root.requestEdit()
                }
                PrimaryButton {
                    objectName: "sendTransactionReviewSendButton"
                    visible: (root.showSend && !externalSignerActions.visible) || root.showBroadcast
                    enabled: !root.busy
                    width: actionButtons.buttonWidth
                    height: Math.max(Theme.size.controlLarge, implicitHeight)
                    text: root.showBroadcast ? qsTr("Broadcast transaction") : qsTr("Send transaction")
                    onClicked: root.showBroadcast ? root.commitBroadcast() : root.requestSend()
                }
            }

            ToastBanner {
                objectName: "sendTransactionErrorBanner"
                shown: text.length > 0
                Layout.fillWidth: true
                tone: ToastBanner.Error
                text: root.wallet ? root.wallet.payment.transactionError : ""
            }

            Item { Layout.preferredHeight: 24 }
        }
    }

    AlertPopup {
        id: scriptInspectPopup
        objectName: "sendTransactionReviewScriptPopup"
        parent: Overlay.overlay
        property string scriptTitle: ""
        property string scriptHex: ""
        title: scriptTitle.length > 0 ? scriptTitle : qsTr("Output script")
        message: qsTr("%1 bytes").arg(Math.floor(scriptHex.length / 2))
        content: ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.space.m
            Rectangle {
                id: scriptInspectFrame
                objectName: "sendTransactionReviewScriptFrame"
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space.ml
                Layout.rightMargin: Theme.space.ml
                Layout.preferredHeight: Math.min(220, Math.max(48, scriptInspectText.contentHeight)) + Theme.space.ml * 2
                color: Theme.color.surface2
                radius: Theme.radius.s

                ScrollView {
                    id: scriptInspectScroll
                    anchors.fill: parent
                    anchors.margins: Theme.space.ml
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    SelectableText {
                        id: scriptInspectText
                        objectName: "sendTransactionReviewScriptText"
                        width: scriptInspectScroll.availableWidth
                        text: scriptInspectPopup.scriptHex
                        wrapMode: TextEdit.WrapAnywhere
                        textStyle: Theme.text.monoCaption
                        Accessible.name: qsTr("Output script")
                    }
                }
            }
            CopyButton {
                objectName: "sendTransactionReviewScriptCopyButton"
                Layout.alignment: Qt.AlignHCenter
                copyText: qsTr("Copy full script")
                enabled: scriptInspectPopup.scriptHex.length > 0
                onCopyRequested: Clipboard.setText(scriptInspectPopup.scriptHex)
            }
        }
        AlertAction {
            text: qsTr("Close")
            role: AlertAction.Cancel
            buttonObjectName: "sendTransactionReviewScriptCloseButton"
        }
    }

    AlertPopup {
        id: sweepAlert
        objectName: "sendSweepAlert"
        parent: Overlay.overlay
        confirmOnReturn: false
        property WalletQmlModelTransaction reviewedTransaction: null
        //: Final confirmation before sending a transaction that uses all available wallet funds.
        title: qsTr("Send all available funds?")
        //: Warns that a full-wallet send cannot be undone after confirmation on the network.
        //: %1 is the prepared transaction's recipient amount with its unit, excluding the fee.
        message: qsTr("This will send all available funds (%1) from this wallet. Once confirmed, the transaction cannot be undone.").arg(root.transaction ? root.transaction.amountAmount.localizedDisplayWithUnit : "—")
        AlertAction {
            //: Dismiss the full-wallet send confirmation and keep the prepared transaction open for review.
            text: qsTr("Back to review")
            role: AlertAction.Cancel
            buttonObjectName: "sendSweepCancelButton"
        }
        AlertAction {
            //: Confirm and send the prepared transaction using all available wallet funds.
            text: qsTr("Send all funds")
            buttonObjectName: "sendSweepConfirmButton"
            onTriggered: {
                if (root.isCurrentTransaction(sweepAlert.reviewedTransaction)) root.commitSend()
            }
        }
    }

    AlertPopup {
        id: editReplaceAlert
        objectName: "sendEditReplaceAlert"
        parent: Overlay.overlay
        confirmOnReturn: false
        property WalletQmlModelTransaction reviewedTransaction: null
        //: Confirmation before overwriting an existing unsent Send draft with an imported PSBT.
        title: qsTr("Overwrite existing Send draft?")
        //: Explains that a different unsent draft is waiting on the Send screen and will be lost.
        message: qsTr("You already have an unsent draft on the Send screen. Editing this PSBT will overwrite it.")
        AlertAction {
            //: Dismiss the confirmation and keep both the PSBT review and the existing Send draft.
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "sendEditReplaceCancelButton"
        }
        AlertAction {
            //: Overwrite the existing Send draft with the contents of the imported PSBT.
            text: qsTr("Overwrite")
            buttonObjectName: "sendEditReplaceConfirmButton"
            onTriggered: {
                if (root.isCurrentTransaction(editReplaceAlert.reviewedTransaction)) root.commitEdit()
            }
        }
    }

    WalletPassphrasePopup {
        id: sendPassphrasePopup
        popupObjectName: "sendTransactionPassphrasePopup"
        parent: Overlay.overlay
        titleText: qsTr("Enter wallet password")
        descriptionText: qsTr("Enter your wallet password to send this transaction.")
        confirmText: qsTr("Unlock and send")
        busyConfirmText: qsTr("Unlocking…")
        busy: root.sendingWithPassphrase
        property WalletQmlModelTransaction reviewedTransaction: null
        onSubmitted: (passphrase) => {
            if (!root.isCurrentTransaction(reviewedTransaction)) {
                close()
                return
            }
            root.wallet.payment.sendTransactionWithPassphrase(passphrase)
        }
    }
}
