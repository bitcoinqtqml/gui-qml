// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0
import "../../controls"
import "../../components"

PageStack {
    id: stackView
    objectName: "activityStack"
    property WalletQmlModel wallet: null
    readonly property TransactionActivityModel activityModel: wallet ? wallet.transactionActivityModel : null
    readonly property TransactionDetail currentDetail: stackView.currentItem as TransactionDetail
    property WalletQmlModel boundWallet: null
    property bool hadDetailOpen: false
    property bool transitioningDetail: false

    signal repeatPaymentRequestRequested(WalletQmlModel requestWallet, string requestId)

    replaceEnter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.motion.fade(Theme.motion.exit); easing.type: Theme.motion.easing.enter }
    }
    replaceExit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: Theme.motion.fade(Theme.motion.exit); easing.type: Theme.motion.easing.exit }
    }

    Component {
        id: transactionDetailComponent
        TransactionDetail {}
    }

    function openPaymentRequest(requestId) {
        stackView.returnToList()
        paymentRequestModal.openRequest(requestId)
    }

    function prepareTransactionDetail(txid, outputIndex) {
        const targetOutput = outputIndex === undefined ? -1 : outputIndex
        stackView.activityModel.requestTransactionDetails(txid)
        if (stackView.activityModel.detailTxid !== txid) return null
        return {
            wallet: stackView.wallet,
            transactionId: txid,
            outputIndex: targetOutput
        }
    }

    function openTransaction(txid, outputIndex) {
        if (!stackView.activityModel || !txid || txid.length === 0) return
        if (stackView.currentDetail !== null) {
            stackView.replaceTransaction(txid, outputIndex)
            return
        }
        stackView.transitioningDetail = true
        try {
            const detailProps = stackView.prepareTransactionDetail(txid, outputIndex)
            if (!detailProps) return
            if (stackView.depth > 1) {
                stackView.pop(null)
            }
            stackView.push(transactionDetailComponent, detailProps)
        } finally {
            stackView.transitioningDetail = false
        }
    }

    function replaceTransaction(txid, outputIndex) {
        if (!stackView.activityModel || !txid || txid.length === 0) return
        const targetOutput = outputIndex === undefined ? -1 : outputIndex
        const previousDetail = stackView.currentDetail
        if (previousDetail === null) {
            stackView.openTransaction(txid, targetOutput)
            return
        }
        if (previousDetail.txid === txid) {
            previousDetail.outputIndex = targetOutput
            if (stackView.activityModel.detailTxid !== txid || previousDetail.detailsError.length > 0) {
                stackView.activityModel.requestTransactionDetails(txid)
            }
            return
        }
        stackView.transitioningDetail = true
        try {
            const detailProps = stackView.prepareTransactionDetail(txid, targetOutput)
            if (!detailProps) {
                stackView.activityModel.requestTransactionDetails(previousDetail.txid)
                return
            }
            // Remove the old detail and insert the new one in the same stack
            // position, without briefly revealing the list or sliding pages.
            stackView.replace(previousDetail, transactionDetailComponent, detailProps, StackView.ReplaceTransition)
        } finally {
            stackView.transitioningDetail = false
        }
    }

    function returnToList() {
        if (stackView.transitioningDetail) return
        stackView.transitioningDetail = true
        try {
            if (stackView.depth > 1) {
                stackView.pop(null)
            }
            if (stackView.activityModel) {
                stackView.activityModel.clearTransactionDetails()
            }
        } finally {
            stackView.transitioningDetail = false
        }
    }

    function navigateToTransaction(txid, outputIndex) {
        if (stackView.currentDetail !== null) {
            stackView.replaceTransaction(txid, outputIndex)
        } else {
            stackView.openTransaction(txid, outputIndex)
        }
    }

    onCurrentDetailChanged: {
        const hasDetail = stackView.currentDetail !== null
        if (stackView.hadDetailOpen && !hasDetail && !stackView.transitioningDetail && stackView.activityModel) {
            stackView.activityModel.clearTransactionDetails()
        }
        stackView.hadDetailOpen = hasDetail
    }

    property alias rebroadcastSuccessDismissSeconds: rebroadcastFeedback.successDismissSeconds

    Component.onCompleted: stackView.boundWallet = stackView.wallet

    onWalletChanged: {
        if (stackView.boundWallet && stackView.boundWallet !== stackView.wallet) {
            stackView.boundWallet.transactionActivityModel.clearTransactionDetails()
        }
        stackView.boundWallet = stackView.wallet
        paymentRequestModal.cancelForWalletChange()
        if (stackView.depth > 1) {
            stackView.returnToList()
        }
    }

    Connections {
        target: stackView.currentDetail
        function onShowTransaction(txid) { stackView.replaceTransaction(txid) }
        function onBackRequested() { stackView.returnToList() }
        function onRepeatPaymentRequestRequested(requestWallet, requestId) {
            stackView.repeatPaymentRequestRequested(requestWallet, requestId)
        }
    }
    Connections {
        target: stackView.activityModel
        function onDetailStatusChanged() {
            if (stackView.transitioningDetail) return
            const detail = stackView.currentDetail
            if (!detail) return
            if (stackView.activityModel.detailTxid === detail.txid
                && stackView.activityModel.detailStatus === TransactionActivityModel.DetailRemoved) {
                stackView.returnToList()
            }
        }
    }
    Binding {
        target: stackView.wallet
        property: "displayUnit"
        value: ApplicationModels.optionsModel.displayUnit
        when: stackView.wallet !== null
    }

    PaymentRequestModal {
        id: paymentRequestModal
        parent: Overlay.overlay
        wallet: stackView.wallet
        onClosedWithOutcome: function(outcome, completedWallet, requestId) {
            if (outcome === PaymentRequestModal.Outcome.Repeat && completedWallet !== null && requestId !== "") {
                stackView.repeatPaymentRequestRequested(completedWallet, requestId)
            }
        }
    }

    RebroadcastFeedback {
        id: rebroadcastFeedback
        z: 10
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        width: Math.min(480, parent.width - 32)
        wallet: stackView.wallet
        active: stackView.visible
        currentTxid: stackView.currentDetail ? stackView.currentDetail.txid : ""
    }

    initialItem: ActivityListPage {
        wallet: stackView.wallet
        onTransactionRequested: function(txid) { stackView.openTransaction(txid) }
        onPaymentRequestRequested: function(requestId) {
            paymentRequestModal.openRequest(requestId)
        }
    }
}
