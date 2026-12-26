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
    property var wallet: null

    replaceEnter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.motion.fade(Theme.motion.exit); easing.type: Theme.motion.easing.enter }
    }
    replaceExit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: Theme.motion.fade(Theme.motion.exit); easing.type: Theme.motion.easing.exit }
    }

    function openPaymentRequest(requestId) {
        stackView.pop(null)
        paymentRequestModal.openRequest(requestId)
    }

    function detailProperties(txid, outputIndex) {
        if (!wallet) return {}
        const transaction = wallet.transactionActivityModel.transactionDetails(txid, true)
        if (!transaction.txid) return {}
        return {
            transactionData: transaction,
            wallet: stackView.wallet,
            outputIndex: outputIndex === undefined ? -1 : outputIndex
        }
    }

    function navigateToTransaction(txid, outputIndex) {
        if (!wallet) return
        wallet.transactionActivityModel.requestTransactionDetails(txid)
        const details = detailProperties(txid, outputIndex)
        if (!details.transactionData) return
        let page
        if (stackView.currentItem && stackView.currentItem.objectName === "activityDetailsPage") {
            // Remove the old detail and insert the new one in the same stack
            // position, without briefly revealing the list or sliding pages.
            page = stackView.replace(stackView.currentItem, "TransactionDetail.qml", details, StackView.ReplaceTransition)
        } else {
            stackView.pop(null)
            page = stackView.push("TransactionDetail.qml", details)
        }
        page.showTransaction.connect(stackView.navigateToTransaction)
    }

    function refreshOpenDetails() {
        const page = stackView.currentItem as TransactionDetail
        if (!page || page.objectName !== "activityDetailsPage") return
        const details = detailProperties(page.txid, page.outputIndex)
        if (!details.transactionData) {
            stackView.pop(null)
            return
        }
        for (const key in details) page[key] = details[key]
    }

    function clearStaleTransactionDetails() {
        if (stackView && stackView.currentItem && stackView.currentItem.objectName === "activityPage" && stackView.wallet)
            stackView.wallet.transactionActivityModel.requestTransactionDetails("")
    }

    onCurrentItemChanged: {
        refreshOpenDetails()
        // Navigation can briefly pop to the list before pushing a new detail.
        Qt.callLater(stackView.clearStaleTransactionDetails)
    }

    property var activeRebroadcastFeedback: null
    property var displayedRebroadcastFeedback: null
    property var pendingRebroadcastFeedback: []
    property int rebroadcastSuccessDismissSeconds: 4

    onActiveRebroadcastFeedbackChanged: {
        if (activeRebroadcastFeedback) {
            displayedRebroadcastFeedback = activeRebroadcastFeedback
        } else if (!rebroadcastFeedbackToast.visible) {
            displayedRebroadcastFeedback = null
        }
    }

    function shortTxid(txid) {
        return txid.length > 16 ? txid.substring(0, 8) + "…" + txid.slice(-8) : txid
    }

    function rebroadcastMessageFor(entry) {
        if (!entry) return ""
        const detail = stackView.currentItem as TransactionDetail
        const otherOpenDetail = detail !== null
            && detail.objectName === "activityDetailsPage"
            && detail.txid.length > 0
            && entry.txid.length > 0
            && detail.txid !== entry.txid
        if (entry.isError) {
            if (otherOpenDetail) {
                return entry.error.length > 0
                    //: Error toast when rebroadcasting a different transaction than the one currently open. %1 is a shortened txid; %2 is the localized reason.
                    ? qsTr("Could not rebroadcast transaction %1: %2").arg(shortTxid(entry.txid)).arg(entry.error)
                    //: Error toast when rebroadcasting a different transaction than the one currently open. %1 is a shortened txid.
                    : qsTr("Could not rebroadcast transaction %1.").arg(shortTxid(entry.txid))
            }
            return entry.error.length > 0
                //: Error toast when rebroadcasting a wallet transaction fails. %1 is the localized reason.
                ? qsTr("Could not rebroadcast transaction: %1").arg(entry.error)
                //: Error toast when rebroadcasting a wallet transaction fails without a specific reason.
                : qsTr("Could not rebroadcast transaction.")
        }
        if (otherOpenDetail) {
            //: Confirmation toast when a different transaction than the one currently open is submitted for rebroadcast. %1 is a shortened txid.
            return qsTr("Transaction %1 submitted for rebroadcast.").arg(shortTxid(entry.txid))
        }
        //: Confirmation toast when a wallet transaction is submitted for rebroadcast.
        return qsTr("Transaction submitted for rebroadcast.")
    }

    function clearRebroadcastFeedback() {
        pendingRebroadcastFeedback = []
        activeRebroadcastFeedback = null
        if (!rebroadcastFeedbackToast.visible) {
            displayedRebroadcastFeedback = null
        }
    }

    function enqueueRebroadcastFeedback(txid, error) {
        const entry = { txid: txid, error: error, isError: error.length > 0 }
        if (!activeRebroadcastFeedback && !rebroadcastFeedbackToast.visible) {
            activeRebroadcastFeedback = entry
            return
        }
        const nextQueue = pendingRebroadcastFeedback.slice()
        nextQueue.push(entry)
        pendingRebroadcastFeedback = nextQueue
        // When visible, dismiss the active toast so consecutive results restart
        // ToastBanner's timer cleanly and an older success timer can never dismiss
        // a newer error. While hidden, preserve the queue until the tab returns.
        if (stackView.visible && activeRebroadcastFeedback) {
            activeRebroadcastFeedback = null
        }
    }

    function advanceRebroadcastFeedback() {
        if (!stackView || !stackView.visible || activeRebroadcastFeedback || rebroadcastFeedbackToast.visible) return
        if (pendingRebroadcastFeedback.length === 0) return
        const nextQueue = pendingRebroadcastFeedback.slice()
        const next = nextQueue.shift()
        pendingRebroadcastFeedback = nextQueue
        activeRebroadcastFeedback = next
    }

    onVisibleChanged: {
        if (visible && !activeRebroadcastFeedback && pendingRebroadcastFeedback.length > 0) {
            Qt.callLater(stackView.advanceRebroadcastFeedback)
        }
    }

    onWalletChanged: {
        paymentRequestModal.close()
        clearRebroadcastFeedback()
        stackView.pop(null)
    }

    Connections {
        target: stackView.wallet
        function onTransactionRebroadcastFinished(txid, error) {
            stackView.enqueueRebroadcastFeedback(txid, error)
        }
        function onWalletUnloaded() {
            stackView.clearRebroadcastFeedback()
        }
    }

    Connections {
        target: ApplicationModels.walletController
        function onClosePaymentRequestDetailRequested(wallet) {
            if (wallet === stackView.wallet) paymentRequestModal.requestClose()
        }
    }
    Connections {
        target: stackView.wallet ? stackView.wallet.transactionActivityModel : null
        function onTransactionDetailsChanged() { stackView.refreshOpenDetails() }
    }
    Binding {
        target: stackView.wallet
        property: "displayUnit"
        value: ApplicationModels.optionsModel.displayUnit
        when: stackView.wallet !== null
    }

    PaymentRequestModal { id: paymentRequestModal; parent: Overlay.overlay; wallet: stackView.wallet }

    Rectangle {
        visible: rebroadcastFeedbackToast.visible
        z: 9
        anchors.fill: rebroadcastFeedbackToast
        radius: rebroadcastFeedbackToast.radius
        color: Theme.color.background
    }

    ToastBanner {
        id: rebroadcastFeedbackToast
        objectName: "activityRebroadcastToast"
        z: 10
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        width: Math.min(480, parent.width - 32)
        shown: stackView.visible && stackView.activeRebroadcastFeedback !== null
        tone: stackView.displayedRebroadcastFeedback && stackView.displayedRebroadcastFeedback.isError
            ? ToastBanner.Error
            : ToastBanner.Success
        text: stackView.rebroadcastMessageFor(stackView.displayedRebroadcastFeedback)
        textObjectName: "activityRebroadcastToastText"
        showsCloseButton: true
        dismissAfter: stackView.activeRebroadcastFeedback && !stackView.activeRebroadcastFeedback.isError
            ? stackView.rebroadcastSuccessDismissSeconds
            : 0
        onDismissed: {
            stackView.activeRebroadcastFeedback = null
            if (!visible) Qt.callLater(stackView.advanceRebroadcastFeedback)
        }
        onVisibleChanged: {
            if (!visible && !stackView.activeRebroadcastFeedback) {
                stackView.displayedRebroadcastFeedback = null
                if (stackView.pendingRebroadcastFeedback.length > 0) {
                    Qt.callLater(stackView.advanceRebroadcastFeedback)
                }
            }
        }
    }

    initialItem: ActivityListPage {
        wallet: stackView.wallet
        onTransactionRequested: function(txid) { stackView.navigateToTransaction(txid) }
        onPaymentRequestRequested: function(requestId) {
            paymentRequestModal.openRequest(requestId)
        }
    }
}
