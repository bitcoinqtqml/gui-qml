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
        Repeat,
        WalletChanged
    }

    property WalletQmlModel wallet: null
    property WalletQmlModel openedWallet: null
    property real originY: -1
    property int pendingOutcome: PaymentRequestModal.Outcome.Dismissed
    property string pendingRequestId: ""
    property string deletedRequestId: ""
    property bool destroying: false
    readonly property alias card: card

    signal closedWithOutcome(int outcome, WalletQmlModel completedWallet, string requestId)

    property bool closeAfterUpdate: false
    busy: card.pendingUpdateId !== ""
    // Outside presses must never throw away an edit. Handle Escape in the sheet.
    dismissible: !card.modified

    function requestClose() {
        if (busy || closePrompt.visible || !opened) return
        if (card.modified) closePrompt.open()
        else close()
    }

    function cancelForWalletChange() {
        if (openedWallet && openedWallet.receiveAddress) {
            openedWallet.receiveAddress.clearDeviceVerification()
        }
        pendingOutcome = PaymentRequestModal.Outcome.WalletChanged
        pendingRequestId = ""
        card.pendingUpdateId = ""
        closeAfterUpdate = false
        closePrompt.close()
        if (visible) close()
    }

    property Connections openedWalletConnections: Connections {
        target: root.openedWallet
        function onAvailableChanged() {
            if (root.openedWallet && !root.openedWallet.available) root.cancelForWalletChange()
        }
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
        if (!wallet || !wallet.available || !wallet.loadPaymentRequestDetail(requestId)) return false
        originY = fromY === undefined ? -1 : fromY
        pendingOutcome = PaymentRequestModal.Outcome.Dismissed
        pendingRequestId = ""
        deletedRequestId = ""
        card.resetFields()
        openedWallet = wallet
        open()
        return true
    }
    onAboutToShow: {
        if (scroll.contentItem) scroll.contentItem.contentY = 0
        if (!openedWallet && wallet) {
            openedWallet = wallet
        }
    }
    onAboutToHide: {
        closePrompt.close()
        closeAfterUpdate = false
    }
    Component.onDestruction: {
        destroying = true
        pendingOutcome = PaymentRequestModal.Outcome.Dismissed
        pendingRequestId = ""
        deletedRequestId = ""
        openedWallet = null
    }
    onClosed: {
        if (destroying) return
        const outcomeWallet = openedWallet
        const sameWallet = outcomeWallet !== null
            && outcomeWallet === wallet
            && outcomeWallet.available
        let outcome = pendingOutcome
        let requestId = pendingRequestId
        const deletedId = deletedRequestId
        if (outcomeWallet !== null && !sameWallet) {
            outcome = PaymentRequestModal.Outcome.WalletChanged
            requestId = ""
        } else if ((outcome === PaymentRequestModal.Outcome.Deleted || outcome === PaymentRequestModal.Outcome.Repeat)
                   && (!sameWallet || requestId === "")) {
            outcome = PaymentRequestModal.Outcome.Dismissed
            requestId = ""
        }
        pendingOutcome = PaymentRequestModal.Outcome.Dismissed
        pendingRequestId = ""
        deletedRequestId = ""
        openedWallet = null
        card.resetFields()

        if (deletedId !== "" && outcomeWallet !== null && outcomeWallet.detailPaymentRequest
            && outcomeWallet.detailPaymentRequest.id === deletedId) {
            outcomeWallet.detailPaymentRequest.clear()
        }
        const completedWallet = sameWallet && outcome !== PaymentRequestModal.Outcome.WalletChanged
            ? outcomeWallet : null
        closedWithOutcome(outcome, completedWallet, requestId)
    }
    onWalletChanged: {
        if (openedWallet && wallet !== openedWallet) {
            cancelForWalletChange()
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
                if (!root.openedWallet || root.openedWallet !== root.wallet || !root.openedWallet.available || !requestId) return
                root.pendingOutcome = PaymentRequestModal.Outcome.Repeat
                root.pendingRequestId = requestId
                root.close()
            }
            onDeleted: function(requestId) {
                if (!root.openedWallet || root.openedWallet !== root.wallet || !root.openedWallet.available || !requestId) return
                root.pendingOutcome = PaymentRequestModal.Outcome.Deleted
                root.pendingRequestId = requestId
                root.deletedRequestId = requestId
                root.close()
            }
        }
    }
}
