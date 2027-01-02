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
    objectName: "activityDetailsPage"
    property WalletQmlModel wallet: null
    readonly property TransactionActivityModel activityModel: wallet ? wallet.transactionActivityModel : null
    property string transactionId: ""
    onWalletChanged: {
        paymentRequestModal.cancelForWalletChange()
        editNotePopup.targetAddress = ""
        editNotePopup.saving = false
        if (editNotePopup.opened) editNotePopup.close()
    }
    property int outputIndex: -1
    property real bottomFeedbackInset: 0
    property bool detailsExpanded: false
    readonly property bool hideAmounts: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.amountsHidden : true
    onTxidChanged: detailsExpanded = false
    readonly property bool liveModelUpdates: root.visible && (root.StackView.view === null
        || root.StackView.status === StackView.Activating
        || root.StackView.status === StackView.Active)
    readonly property alias details: detailsObject
    readonly property int detailStatus: detailsObject.detailStatus
    readonly property bool hasTransactionData: detailsObject.hasDetails
    readonly property string txid: transactionId.length > 0 ? transactionId : detailsObject.txid
    readonly property bool detailsLoading: detailsObject.detailsLoading
    readonly property string detailsError: detailsObject.detailsError
    readonly property string amount: detailsObject.amount
    readonly property int depth: detailsObject.depth
    readonly property bool statusKnown: detailsObject.statusKnown
    readonly property bool inactive: detailsObject.isInactive
    readonly property bool incoming: detailsObject.netAmountSat > 0
    readonly property string replacedByTxid: inactive && depth <= 0 ? detailsObject.replacedByTxid : ""
    readonly property bool canBump: statusKnown && depth === 0 && !inactive && detailsObject.canBump
    readonly property bool canRebroadcast: detailsObject.canRebroadcast
    readonly property var flow: detailsObject.flow
    readonly property string inactiveLabel: replacedByTxid ? qsTr("Replaced")
        : detailsObject.status === Transaction.Abandoned ? qsTr("Cancelled")
        : detailsObject.status === Transaction.Conflicted ? qsTr("Conflicted")
        : detailsObject.status === Transaction.NotAccepted ? qsTr("Not accepted") : ""
    readonly property string actionLabel: {
        switch (detailsObject.activityType) {
        case TransactionActivityModel.Send: return qsTr("Sent")
        case TransactionActivityModel.Receive: return qsTr("Received")
        case TransactionActivityModel.Multiple: return qsTr("Multiple actions")
        case TransactionActivityModel.Consolidation: return qsTr("Consolidation")
        case TransactionActivityModel.Split: return qsTr("Split")
        case TransactionActivityModel.InternalTransfer: return qsTr("Sent to yourself")
        case TransactionActivityModel.Mined: return qsTr("Mining reward")
        default: return qsTr("Transaction")
        }
    }
    readonly property real sidePadding: SizeClass.isCompact(width) ? Theme.space.pageCompact : Theme.space.pageRegular
    readonly property real detailContentWidth: Math.max(0, Math.min(1100, width - sidePadding * 2))
    signal showTransaction(string txid)
    signal backRequested()
    signal repeatPaymentRequestRequested(WalletQmlModel requestWallet, string requestId)

    function retryDetails() {
        detailsObject.retry()
    }

    TransactionActivityDetails {
        id: detailsObject
        activityModel: root.activityModel
        txid: root.transactionId
        active: root.liveModelUpdates
    }

    background: Rectangle { color: Theme.color.background }
    padding: 0
    title: qsTr("Transaction")

    header: NavigationBar2 {
        objectName: "transactionDetailNavigation"
        leftPadding: (root.width - root.detailContentWidth) / 2
        rightPadding: leftPadding
        topPadding: 24
        bottomPadding: 4
        showBackButton: true
        backButtonObjectName: "activityDetailsBackButton"
        backButtonText: SizeClass.isCompact(root.width) ? "" : qsTr("Activity")
        backButtonAccessibleName: qsTr("Back to Activity")
        onBackClicked: root.backRequested()
        title: root.title
        titleObjectName: "transactionDetailTitle"
        rightItem: OverflowMenuButton {
            id: moreButton
            objectName: "transactionDetailMoreButton"
            checked: moreMenu.opened
            onClicked: moreMenu.openBelow(moreButton, Theme.space.m)
            TransactionActionsMenu {
                id: moreMenu
                objectName: "transactionDetailMoreMenu"
                txid: root.txid
                canRebroadcast: root.canRebroadcast
                rebroadcastPending: root.wallet !== null
                    && root.txid.length > 0
                    && root.wallet.pendingRebroadcastTxids.indexOf(root.txid) >= 0
                hideAmounts: root.hideAmounts
                copyAmount: function(txid) {
                    return root.activityModel ? root.activityModel.transactionAmount(txid) : ""
                }
                copyDetails: function(txid, hideAmounts) {
                    return root.activityModel ? root.activityModel.transactionSummary(txid, hideAmounts) : ""
                }
                rawTransaction: function(txid) {
                    return root.activityModel ? root.activityModel.rawTransaction(txid) : ""
                }
                onExplorerLinkRequested: function(url) { root.openExternalLink(url) }
                onRebroadcastRequested: function(txid) {
                    if (root.wallet && txid.length > 0) root.wallet.rebroadcastTransaction(txid)
                }
            }
        }
    }

    function openPaymentRequestDetail(requestId) {
        if (requestId) paymentRequestModal.openRequest(requestId)
    }

    PaymentRequestModal {
        id: paymentRequestModal
        objectName: "transactionPaymentRequestModal"
        parent: Overlay.overlay
        wallet: root.wallet
        onClosedWithOutcome: function(outcome, completedWallet, requestId) {
            if (outcome === PaymentRequestModal.Outcome.Repeat && completedWallet !== null && requestId !== "") {
                root.repeatPaymentRequestRequested(completedWallet, requestId)
            }
        }
    }

    function openExternalLink(link) {
        externalLinkPopup.link = link
        externalLinkPopup.open()
    }

    ExternalPopup {
        id: externalLinkPopup
        objectName: "transactionExternalLinkPopup"
        parent: Overlay.overlay
    }

    ScrollView {
        id: scroll
        objectName: "transactionDetailScroll"
        anchors.fill: parent
        anchors.bottomMargin: root.bottomFeedbackInset
        clip: true
        contentWidth: availableWidth
        contentHeight: content.height + 64
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        Item {
            width: scroll.availableWidth
            height: scroll.contentHeight
            ColumnLayout {
                id: content
                x: (parent.width - width) / 2
                y: 24
                width: root.detailContentWidth
                spacing: 28

                TransactionSummary {
                    visible: root.amount.length > 0
                    Layout.fillWidth: true
                    Layout.bottomMargin: 8
                    amount: root.amount
                    amountHidden: root.hideAmounts
                    amountColor: root.inactive ? Theme.color.neutral7 : root.incoming ? Theme.color.txIncoming : Theme.color.neutral9
                    subtitle: root.actionLabel + (detailsObject.timestampKnown
                        ? " · " + LocaleFormat.formatShortDateTime(new Date(detailsObject.timestamp * 1000)) : "")
                    iconComponent: ActivityIcon {
                        objectName: "transactionDetailIcon"
                        iconSize: 48
                        activityType: detailsObject.activityType
                        incoming: root.incoming
                        pending: root.statusKnown && root.depth === 0
                        inactive: root.inactive
                    }
                    statusComponent: RowLayout {
                        spacing: 8
                        StatusPill {
                            objectName: "transactionConfirmationPill"
                            readonly property bool neutralStatus: !root.statusKnown || root.inactive || root.depth <= 0
                            accentColor: neutralStatus ? Theme.color.neutral7
                                : root.depth < 6 ? Theme.color.warning : Theme.color.success
                            backgroundColor: neutralStatus ? Theme.color.surface2 : Theme.color.tint(accentColor)
                            text: !root.statusKnown ? qsTr("Status unavailable")
                                : !root.inactive && root.depth === 0 ? qsTr("Unconfirmed")
                                : root.depth === 1 ? qsTr("1 confirmation") : qsTr("%1 confirmations").arg(Math.max(0, root.depth))
                        }
                        Rectangle {
                            visible: root.inactiveLabel.length > 0
                            implicitWidth: inactiveText.implicitWidth + 24
                            implicitHeight: 30
                            radius: height / 2
                            color: Theme.color.surface2
                            CoreText {
                                id: inactiveText
                                anchors.centerIn: parent
                                text: root.inactiveLabel
                                color: Theme.color.neutral7
                                textStyle: Theme.text.captionStrong
                            }
                        }
                    }
                }

                SpinningIndicator {
                    objectName: "transactionDetailsLoading"
                    size: 32
                    color: Theme.color.neutral7
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.detailsLoading
                    running: visible
                    Accessible.name: qsTr("Loading transaction details")
                }
                ToastBanner {
                    objectName: "transactionDetailsError"
                    Layout.fillWidth: true
                    shown: root.detailsError.length > 0
                    tone: ToastBanner.Error
                    text: root.detailsError
                    actionText: qsTr("Try again")
                    onActionTriggered: root.retryDetails()
                }
                InfoBanner {
                    objectName: "speedUpBanner"
                    visible: root.canBump
                    Layout.fillWidth: true
                    bannerLayout: SizeClass.isCompact(width) ? InfoBanner.Layout.Vertical : InfoBanner.Layout.Horizontal
                    message: qsTr("This transaction is still unconfirmed. You can speed it up by increasing the fee.")
                    primaryButtonText: qsTr("Speed up")
                    onPrimaryClicked: speedUpOverlay.open()
                }
                InfoBanner {
                    objectName: "replacedBanner"
                    visible: root.replacedByTxid.length > 0
                    Layout.fillWidth: true
                    bannerLayout: SizeClass.isCompact(width) ? InfoBanner.Layout.Vertical : InfoBanner.Layout.Horizontal
                    title: qsTr("Replaced by a newer transaction")
                    message: root.replacedByTxid.substring(0, 12) + "…" + root.replacedByTxid.slice(-12)
                    primaryButtonText: qsTr("View replacement")
                    primaryButtonOutlined: true
                    onPrimaryClicked: root.showTransaction(root.replacedByTxid)
                }
                InfoBanner {
                    objectName: "transactionMaturityBanner"
                    visible: !root.inactive && detailsObject.blocksToMaturity > 0
                    Layout.fillWidth: true
                    message: qsTr("This mining reward will be spendable after %1 more blocks.").arg(detailsObject.blocksToMaturity)
                }

                TransactionFlow {
                    objectName: "transactionDetailFlow"
                    Layout.fillWidth: true
                    visible: !!root.flow.inputs && !!root.flow.outputs
                    flow: root.flow
                    transactionId: root.txid
                    displayUnit: ApplicationModels.optionsModel.displayUnit
                    amountsHidden: root.hideAmounts
                    walletName: root.wallet && root.wallet.name ? root.wallet.name : qsTr("Your wallet")
                    canEditNotes: root.wallet !== null
                    selectedEntryId: root.outputIndex >= 0 ? "output:" + root.outputIndex : ""
                    onPaymentRequestRequested: function(requestId) { root.openPaymentRequestDetail(requestId) }
                    onEditNoteRequested: function(address, currentLabel) {
                        editNotePopup.targetAddress = address
                        editNoteField.text = currentLabel
                        editNotePopup.errorText = ""
                        editNotePopup.open()
                    }
                }
                DropdownButton {
                    objectName: "transactionDetailsToggle"
                    Layout.alignment: Qt.AlignHCenter
                    text: root.detailsExpanded ? qsTr("Hide details") : qsTr("Show details")
                    opened: root.detailsExpanded
                    onClicked: root.detailsExpanded = !root.detailsExpanded
                }
                TransactionDetailsSection {
                    visible: root.detailsExpanded
                    Layout.fillWidth: true
                    amountsHidden: root.hideAmounts
                    txid: root.txid
                    timestampKnown: detailsObject.timestampKnown
                    timestamp: detailsObject.timestamp
                    feeKnown: detailsObject.feeKnown
                    feeSat: detailsObject.feeSat
                    feeRateKnown: detailsObject.feeRateKnown
                    feeRateSatPerVb: detailsObject.feeRateSatPerVb
                    statusKnown: root.statusKnown
                    blockHeightKnown: detailsObject.blockHeightKnown
                    blockHeight: detailsObject.blockHeight
                    depth: root.depth
                    size: detailsObject.size
                    virtualSize: detailsObject.virtualSize
                    weight: detailsObject.weight
                    versionKnown: detailsObject.versionKnown
                    version: detailsObject.version
                    lockTimeKnown: detailsObject.lockTimeKnown
                    lockTime: detailsObject.lockTime
                    signalsRbfKnown: detailsObject.signalsRbfKnown
                    signalsRbf: detailsObject.signalsRbf
                    coinbase: detailsObject.coinbase
                    rawTransaction: detailsObject.rawTransaction
                }
            }
        }
    }

    Connections {
        target: root.wallet
        function onAddressLabelUpdated(address, success, error) {
            if (address !== editNotePopup.targetAddress) return
            editNotePopup.saving = false
            if (success) {
                editNotePopup.close()
            } else {
                //: Fallback error shown when saving a note for a recipient address fails.
                editNotePopup.errorText = error.length > 0 ? error : qsTr("Could not save note.")
            }
        }
    }

    AlertPopup {
        id: editNotePopup
        objectName: "transactionEditNotePopup"
        parent: Overlay.overlay
        property string targetAddress: ""
        property bool saving: false
        onClosed: saving = false
        //: Dialog title for editing a private wallet note on an outgoing recipient address.
        title: qsTr("Note to self")
        //: Dialog description explaining that the note is stored privately in the local wallet.
        message: qsTr("Save a private note for this recipient address in your wallet.")
        initialFocusItem: editNoteField.field
        implicitWidth: Math.max(420, horizontalActionsWidth + 40)

        content: LabeledTextField {
            id: editNoteField
            objectName: "transactionEditNoteField"
            Layout.fillWidth: true
            enabled: !editNotePopup.saving
            //: Field label for the private note input in the edit-note dialog.
            label: qsTr("Note")
            fieldObjectName: "transactionEditNoteInput"
            //: Placeholder text for the private note input in the edit-note dialog.
            placeholderText: qsTr("Add a note for yourself")
            fieldBackgroundColor: Theme.color.surface2
        }

        AlertAction {
            //: Dismiss button in the edit-note dialog.
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "transactionEditNoteCancelButton"
        }
        AlertAction {
            //: Confirm button in the edit-note dialog that persists the note.
            text: qsTr("Save note")
            enabled: !editNotePopup.saving
            closesPopup: false
            buttonObjectName: "transactionEditNoteConfirmButton"
            onTriggered: {
                if (!root.wallet || editNotePopup.targetAddress.length === 0 || editNotePopup.saving) return
                editNotePopup.errorText = ""
                editNotePopup.saving = true
                if (!root.wallet.updateAddressLabel(editNotePopup.targetAddress, editNoteField.text)) {
                    editNotePopup.saving = false
                }
            }
        }
    }

    SpeedUpOverlay {
        id: speedUpOverlay
        parent: Overlay.overlay
        txid: root.txid
        bumpModel: root.wallet ? root.wallet.bumpModel : null
        onBumpSucceeded: {
            speedUpComplete.txid = speedUpOverlay.newTxid
            speedUpComplete.open()
        }
        onBumpFailed: detailsObject.refreshBumpEligibility()
    }

    SpeedUpComplete {
        id: speedUpComplete
        parent: Overlay.overlay
        onClosed: if (root.activityModel) root.activityModel.reload()
        onDone: close()
        onViewNewTransaction: function(txid) {
            close()
            root.showTransaction(txid)
        }
    }
}
