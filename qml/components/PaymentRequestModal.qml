// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0
import "../controls"

DialogPopup {
    id: root
    objectName: "paymentRequestModal"

    enum Outcome {
        Dismissed,
        Deleted,
        Repeat
    }

    property WalletQmlModel wallet: null
    property WalletQmlModel openedWallet: null
    property real originY: -1
    property int closeOutcome: PaymentRequestModal.Dismissed
    property string deletedRequestId: ""
    property string repeatRequestId: ""
    readonly property alias card: card

    signal completed(int outcome, WalletQmlModel requestWallet, string requestId)

    property bool closeAfterUpdate: false
    busy: card.pendingUpdateId !== ""
    // Outside presses must never throw away an edit. Handle Escape in the sheet.
    dismissible: !card.modified

    function requestClose() {
        if (busy || closePrompt.visible || !opened) return
        if (card.modified) closePrompt.open()
        else close()
    }

    property AlertPopup closePrompt: AlertPopup {
        objectName: "paymentRequestClosePrompt"
        parent: root.parent
        title: qsTr("Save changes before closing?")
        message: qsTr("If you discard your changes, the saved payment request will stay the same.")

        AlertAction {
            text: qsTr("Keep editing")
            role: AlertAction.Cancel
            buttonObjectName: "paymentRequestKeepEditingButton"
        }
        AlertAction {
            text: qsTr("Discard")
            role: AlertAction.Neutral
            buttonObjectName: "paymentRequestDiscardButton"
            onTriggered: root.close()
        }
        AlertAction {
            text: qsTr("Save")
            buttonObjectName: "paymentRequestSaveCloseButton"
            enabled: card.canUpdate
            onTriggered: {
                // Submission can fail immediately or complete on the wallet strand.
                root.closeAfterUpdate = true
                if (!card.saveFields()) root.closeAfterUpdate = false
            }
        }
    }

    title: qsTr("Payment request")
    sheet: true
    implicitWidth: 560
    implicitHeight: card.implicitHeight
    padding: 0
    horizontalPadding: 0
    // The card draws the sheet surface.
    background: null
    // Opening from a row rises from that row; the exit only fades.
    enterOffset: originY >= 0 && parent ? originY - Math.round((parent.height - height) / 2) : 16
    exitOffset: 0

    function openRequest(requestId, fromY) {
        if (busy || (visible && card.modified)) return false
        if (!wallet || !wallet.loadPaymentRequestDetail(requestId)) return false
        originY = fromY === undefined ? -1 : fromY
        closeOutcome = PaymentRequestModal.Dismissed
        deletedRequestId = ""
        repeatRequestId = ""
        card.resetFields()
        openedWallet = wallet
        open()
        return true
    }
    onAboutToShow: if (scroll.contentItem) scroll.contentItem.contentY = 0
    onAboutToHide: {
        closePrompt.close()
        closeAfterUpdate = false
    }
    onClosed: {
        const outcome = closeOutcome
        const requestWallet = openedWallet
        const deletedId = deletedRequestId
        const requestId = outcome === PaymentRequestModal.Repeat ? repeatRequestId
            : (outcome === PaymentRequestModal.Deleted ? deletedId : "")

        closeOutcome = PaymentRequestModal.Dismissed
        deletedRequestId = ""
        repeatRequestId = ""
        openedWallet = null
        card.resetFields()

        if (outcome === PaymentRequestModal.Deleted && requestWallet && requestWallet === wallet && deletedId) {
            if (requestWallet.currentPaymentRequest && requestWallet.currentPaymentRequest.id === deletedId) {
                requestWallet.currentPaymentRequest.clear()
            }
            if (requestWallet.detailPaymentRequest && requestWallet.detailPaymentRequest.id === deletedId) {
                requestWallet.detailPaymentRequest.clear()
            }
        }

        if (outcome === PaymentRequestModal.Repeat && (!requestWallet || requestWallet !== wallet)) {
            root.completed(PaymentRequestModal.Dismissed, requestWallet, "")
            return
        }

        root.completed(outcome, requestWallet, requestId)
    }
    onWalletChanged: {
        if (openedWallet && wallet !== openedWallet) {
            closeOutcome = PaymentRequestModal.Dismissed
            deletedRequestId = ""
            repeatRequestId = ""
            card.pendingUpdateId = ""
            close()
        }
    }

    contentItem: ScrollView {
        id: scroll
        Keys.onEscapePressed: function(event) {
            event.accepted = true
            if (!event.isAutoRepeat) root.requestClose()
        }
        clip: true
        contentWidth: availableWidth
        contentHeight: card.implicitHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        PaymentRequestCard {
            id: card
            visible: root.visible
            width: scroll.availableWidth
            wallet: root.wallet
            request: root.wallet ? root.wallet.detailPaymentRequest : null
            modalView: true
            enabled: !root.busy
            onCloseRequested: root.requestClose()
            onModifiedChanged: if (!modified && root.closePrompt) root.closePrompt.close()
            onUpdateFinished: function(success) {
                if (!root.closeAfterUpdate) return
                root.closeAfterUpdate = false
                if (success) root.close()
            }
            onRequestAgain: function(requestId) {
                root.closeOutcome = PaymentRequestModal.Repeat
                root.repeatRequestId = requestId
                root.close()
            }
            onDeleted: function(requestId) {
                root.closeOutcome = PaymentRequestModal.Deleted
                root.deletedRequestId = requestId
                root.close()
            }
        }
    }
}
