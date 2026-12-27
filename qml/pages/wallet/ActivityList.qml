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

    property alias rebroadcastSuccessDismissSeconds: rebroadcastFeedback.successDismissSeconds

    onWalletChanged: {
        paymentRequestModal.close()
        stackView.pop(null)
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

    RebroadcastFeedback {
        id: rebroadcastFeedback
        z: 10
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        width: Math.min(480, parent.width - 32)
        wallet: stackView.wallet
        active: stackView.visible
        currentTxid: {
            const detail = stackView.currentItem as TransactionDetail
            return detail !== null && detail.objectName === "activityDetailsPage" ? detail.txid : ""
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
