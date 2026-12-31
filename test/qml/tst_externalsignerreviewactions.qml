// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0
import "../../qml/components"

TestCase {

    name: "ExternalSignerReviewActions"
    when: windowShown
    width: 500
    height: 300

    Component {
        id: walletComponent

        QtObject {
            id: walletDouble
            readonly property QtObject payment: QtObject {
                property int approveCalls: 0
                property int externalSignerApprovalState: WalletPayment.ExternalSignerInitial
                property string externalSignerApprovalError: ""
                property bool transactionOperationBusy: false
                property string currentTransactionReviewMessage: ""

                function approveExternalSignerTransaction() {
                    if (transactionOperationBusy) return false
                    approveCalls += 1
                    transactionOperationBusy = true
                    externalSignerApprovalState = WalletPayment.ExternalSignerWaiting
                    externalSignerApprovalError = ""
                    return true
                }
            }
        }
    }

    Component {
        id: reviewComponent

        ExternalSignerReviewActions {
            width: 420
            buttonObjectName: "externalSignerApproveButton"
            statusObjectName: "externalSignerStatusText"
        }
    }

    function findObjectByName(root, objectName) {
        if (!root) {
            return null
        }
        if (root.objectName === objectName) {
            return root
        }

        if (root.contentItem) {
            const contentResult = findObjectByName(root.contentItem, objectName)
            if (contentResult) {
                return contentResult
            }
        }

        const children = root.children || []
        for (let i = 0; i < children.length; ++i) {
            const childResult = findObjectByName(children[i], objectName)
            if (childResult) {
                return childResult
            }
        }

        return null
    }

    function test_waiting_state_starts_directly_and_tracks_model_state() {
        const wallet = createTemporaryObject(walletComponent, this)
        verify(wallet !== null)

        const review = createTemporaryObject(reviewComponent, this, {wallet: wallet})
        verify(review !== null)

        const button = findObjectByName(review, "externalSignerApproveButton")
        verify(button !== null)

        compare(review.approvalState, WalletPayment.ExternalSignerInitial)
        compare(review.statusText, "Approve on external signer to broadcast this transaction.")
        compare(review.buttonText, "Approve on external signer")
        verify(button.enabled)

        button.clicked()

        // No timer delay: approval is dispatched synchronously and reflected immediately.
        compare(wallet.payment.approveCalls, 1)
        compare(review.approvalState, WalletPayment.ExternalSignerWaiting)
        compare(review.statusText, "Waiting for approval on external signer.")
        compare(review.buttonText, "Waiting for approval…")
        verify(!button.enabled)

        wallet.payment.transactionOperationBusy = false
        wallet.payment.externalSignerApprovalState = WalletPayment.ExternalSignerSigned

        compare(review.approvalState, WalletPayment.ExternalSignerSigned)
        compare(review.statusText, "Signed on external signer. Ready to send.")
        compare(review.buttonText, "Send")
        verify(button.enabled)

        let sendRequests = 0
        review.sendRequested.connect(function() { sendRequests += 1 })
        button.clicked()
        compare(sendRequests, 1)
        compare(wallet.payment.approveCalls, 1)
    }

    function test_partial_success_shows_more_signatures_message() {
        const wallet = createTemporaryObject(walletComponent, this)
        verify(wallet !== null)
        wallet.payment.currentTransactionReviewMessage = "Signed on external signer. More signatures are required."
        wallet.payment.externalSignerApprovalState = WalletPayment.ExternalSignerPartiallySigned

        const review = createTemporaryObject(reviewComponent, this, {wallet: wallet, canSend: false})
        verify(review !== null)

        const button = findObjectByName(review, "externalSignerApproveButton")
        verify(button !== null)

        compare(review.approvalState, WalletPayment.ExternalSignerPartiallySigned)
        compare(review.statusText, "Signed on external signer. More signatures are required.")
        compare(review.buttonText, "More signatures required")
        verify(!button.enabled)
    }

    function test_error_state_retries_approval() {
        const wallet = createTemporaryObject(walletComponent, this)
        verify(wallet !== null)

        const review = createTemporaryObject(reviewComponent, this, {wallet: wallet})
        verify(review !== null)

        const button = findObjectByName(review, "externalSignerApproveButton")
        verify(button !== null)

        button.clicked()
        compare(wallet.payment.approveCalls, 1)
        wallet.payment.transactionOperationBusy = false
        wallet.payment.externalSignerApprovalError = "External signer not found."
        wallet.payment.externalSignerApprovalState = WalletPayment.ExternalSignerFailed

        compare(review.approvalState, WalletPayment.ExternalSignerFailed)
        compare(review.statusText, "External signer not found.")
        compare(review.buttonText, "Retry external signer")
        verify(button.enabled)

        button.clicked()
        compare(wallet.payment.approveCalls, 2)
        compare(review.approvalState, WalletPayment.ExternalSignerWaiting)
        verify(!button.enabled)

        wallet.payment.transactionOperationBusy = false
        wallet.payment.externalSignerApprovalState = WalletPayment.ExternalSignerSigned
        compare(review.approvalState, WalletPayment.ExternalSignerSigned)
        compare(review.statusText, "Signed on external signer. Ready to send.")
    }

    function test_busy_operation_disables_button() {
        const wallet = createTemporaryObject(walletComponent, this)
        verify(wallet !== null)
        wallet.payment.transactionOperationBusy = true

        const review = createTemporaryObject(reviewComponent, this, {wallet: wallet})
        verify(review !== null)

        const button = findObjectByName(review, "externalSignerApproveButton")
        verify(button !== null)
        verify(!button.enabled)

        wallet.payment.transactionOperationBusy = false
        verify(button.enabled)
    }

    function test_rapid_clicks_only_start_one_approval() {
        const wallet = createTemporaryObject(walletComponent, this)
        verify(wallet !== null)

        const review = createTemporaryObject(reviewComponent, this, {wallet: wallet})
        verify(review !== null)

        const button = findObjectByName(review, "externalSignerApproveButton")
        verify(button !== null)

        button.clicked()
        button.clicked()

        compare(wallet.payment.approveCalls, 1)
        compare(review.approvalState, WalletPayment.ExternalSignerWaiting)
        verify(!button.enabled)
    }
}
