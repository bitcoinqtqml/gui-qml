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
    onWalletChanged: paymentRequestModal.cancelForWalletChange()
    property int outputIndex: -1
    property bool detailsExpanded: false
    onTxidChanged: detailsExpanded = false
    readonly property bool liveModelUpdates: root.StackView.view === null
        || root.StackView.status === StackView.Activating
        || root.StackView.status === StackView.Active
    readonly property bool activeModelBinding: root.activityModel !== null
        && root.transactionId.length > 0
        && root.liveModelUpdates
        && root.activityModel.detailTxid === root.transactionId
    readonly property TransactionActivityDetails activeDetails: root.activityModel
        ? root.activityModel.selectedTransactionDetails : null
    property bool hasTransactionData: false
    property string boundTxid: ""
    readonly property string txid: transactionId.length > 0 ? transactionId : boundTxid
    property bool detailsLoading: false
    property string detailsError: ""
    property string amount: ""
    property bool timestampKnown: false
    property double timestamp: 0
    property int activityType: TransactionActivityModel.Other
    property int status: Transaction.Unconfirmed
    property int depth: 0
    property int blocksToMaturity: 0
    property bool blockHeightKnown: false
    property int blockHeight: 0
    property bool statusKnown: false
    property bool inactive: false
    property double netAmountSat: 0
    property string rawReplacedByTxid: ""
    property bool rawCanBump: false
    property bool canRebroadcast: false
    property bool feeKnown: false
    property double feeSat: 0
    property bool feeRateKnown: false
    property double feeRateSatPerVb: 0
    property double size: 0
    property double virtualSize: 0
    property double weight: 0
    property bool versionKnown: false
    property double version: 0
    property bool lockTimeKnown: false
    property double lockTime: 0
    property bool signalsRbfKnown: false
    property bool signalsRbf: false
    property bool coinbase: false
    property string rawTransaction: ""
    property var flow: ({})
    readonly property bool incoming: netAmountSat > 0
    readonly property string replacedByTxid: inactive && depth <= 0 ? rawReplacedByTxid : ""
    readonly property bool canBump: statusKnown && depth === 0 && !inactive && rawCanBump
    readonly property string inactiveLabel: replacedByTxid ? qsTr("Replaced")
        : status === Transaction.Abandoned ? qsTr("Cancelled")
        : status === Transaction.Conflicted ? qsTr("Conflicted")
        : status === Transaction.NotAccepted ? qsTr("Not accepted") : ""
    readonly property string actionLabel: {
        switch (activityType) {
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

    Binding { target: root; property: "hasTransactionData"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.hasDetails : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "boundTxid"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.txid : ""; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "detailsLoading"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.detailsLoading : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "detailsError"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.detailsError : ""; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "amount"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.amount : ""; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "timestampKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.timestampKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "timestamp"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.timestamp : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "activityType"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.activityType : TransactionActivityModel.Other; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "status"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.status : Transaction.Unconfirmed; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "depth"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.depth : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "blocksToMaturity"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.blocksToMaturity : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "blockHeightKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.blockHeightKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "blockHeight"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.blockHeight : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "statusKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.statusKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "inactive"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.isInactive : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "netAmountSat"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.netAmountSat : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "rawReplacedByTxid"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.replacedByTxid : ""; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "rawCanBump"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.canBump : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "canRebroadcast"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.canRebroadcast : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "feeKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.feeKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "feeSat"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.feeSat : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "feeRateKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.feeRateKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "feeRateSatPerVb"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.feeRateSatPerVb : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "size"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.size : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "virtualSize"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.virtualSize : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "weight"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.weight : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "versionKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.versionKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "version"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.version : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "lockTimeKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.lockTimeKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "lockTime"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.lockTime : 0; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "signalsRbfKnown"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.signalsRbfKnown : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "signalsRbf"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.signalsRbf : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "coinbase"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.coinbase : false; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "rawTransaction"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.rawTransaction : ""; restoreMode: Binding.RestoreNone }
    Binding { target: root; property: "flow"; when: root.activeModelBinding; value: root.activeDetails ? root.activeDetails.flow : ({}); restoreMode: Binding.RestoreNone }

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
                    hidesAmount: true
                    amountColor: root.inactive ? Theme.color.neutral7 : root.incoming ? Theme.color.txIncoming : Theme.color.neutral9
                    subtitle: root.actionLabel + (root.timestampKnown
                        ? " · " + LocaleFormat.formatShortDateTime(new Date(root.timestamp * 1000)) : "")
                    iconComponent: ActivityIcon {
                        objectName: "transactionDetailIcon"
                        iconSize: 48
                        activityType: root.activityType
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
                    onActionTriggered: if (root.activityModel && root.txid.length > 0) root.activityModel.requestTransactionDetails(root.txid)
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
                    visible: !root.inactive && root.blocksToMaturity > 0
                    Layout.fillWidth: true
                    message: qsTr("This mining reward will be spendable after %1 more blocks.").arg(root.blocksToMaturity)
                }

                TransactionFlow {
                    objectName: "transactionDetailFlow"
                    Layout.fillWidth: true
                    visible: !!root.flow.inputs && !!root.flow.outputs
                    flow: root.flow
                    transactionId: root.txid
                    displayUnit: ApplicationModels.optionsModel.displayUnit
                    hidesAmounts: true
                    walletName: root.wallet && root.wallet.name ? root.wallet.name : qsTr("Your wallet")
                    selectedEntryId: root.outputIndex >= 0 ? "output:" + root.outputIndex : ""
                    onPaymentRequestRequested: function(requestId) { root.openPaymentRequestDetail(requestId) }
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
                    hidesAmounts: true
                    txid: root.txid
                    timestampKnown: root.timestampKnown
                    timestamp: root.timestamp
                    feeKnown: root.feeKnown
                    feeSat: root.feeSat
                    feeRateKnown: root.feeRateKnown
                    feeRateSatPerVb: root.feeRateSatPerVb
                    statusKnown: root.statusKnown
                    blockHeightKnown: root.blockHeightKnown
                    blockHeight: root.blockHeight
                    depth: root.depth
                    size: root.size
                    virtualSize: root.virtualSize
                    weight: root.weight
                    versionKnown: root.versionKnown
                    version: root.version
                    lockTimeKnown: root.lockTimeKnown
                    lockTime: root.lockTime
                    signalsRbfKnown: root.signalsRbfKnown
                    signalsRbf: root.signalsRbf
                    coinbase: root.coinbase
                    rawTransaction: root.rawTransaction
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
