// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0
import "../../qml/controls"
import "../../qml/pages/wallet"

TestCase {
    id: testCase
    name: "SendCreate"
    when: windowShown
    width: 900
    height: 700

    property string motionMode: ""

    Component {
        id: sendComponent

        SendCreate { wallet: testWalletModel }
    }

    Component {
        id: reviewComponent

        SendTransactionReview { wallet: testWalletModel }
    }

    Component {
        id: subpageComponent

        Item {}
    }

    function cleanup() {
        Theme.motion.mode = motionMode
        paymentUriHandler.clearForTest()
    }

    function claimRequest(uri) {
        paymentUriHandler.queueForTest(uri)
        compare(paymentUriHandler.beginDelivery(), uri)
        verify(paymentUriHandler.deliveryInFlight)
    }

    function beginTrackedDelivery(page, uri) {
        claimRequest(uri)
        page.applyPaymentRequest(uri, "command line")
    }

    function init() {
        motionMode = Theme.motion.mode
        paymentUriHandler.clearForTest()
        walletManager.setSelectedWallet("send-create-test-wallet")
        testWalletModel.sendDraftSweepsWallet = false
        testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
        testWalletModel.payment.currentTransactionSweepsWallet = false
        testWalletModel.useMaximumCalls = 0
        testWalletModel.clearMaximum()
        testWalletModel.payment.sendTransactionResult = true
        testWalletModel.payment.broadcastTransactionResult = true
        testWalletModel.payment.transactionNeedsUnlock = false
        testWalletModel.feeEstimatePending = false
        testWalletModel.feeEstimationUnavailable = false
        testWalletModel.customFeeEnabled = false
        testWalletModel.customFeeRate = ""
        testWalletModel.targetBlocks = 6
        testWalletModel.payment.prepareTransactionResult = true
        testWalletModel.sendAmountExhaustsBalance = false
        testWalletModel.historyRecovery = ""
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanBroadcast = false
        testWalletModel.payment.currentTransactionCanEdit = false
        testWalletModel.payment.currentTransactionIsImportedPsbt = false
        testWalletModel.payment.currentTransactionReviewMessage = ""
        testWalletModel.payment.transactionError = ""
        testWalletModel.editCurrentPsbtReplacesDraftResult = true
        testWalletModel.editCurrentPsbtCalls = 0
        testWalletModel.editCurrentPsbtResult = true
        testWalletModel.editCurrentPsbtError = ""
        testSendRecipient.address.setAddress("bcrt1qsendtoaddress")
        testSendRecipient.addressError = ""
        testSendRecipient.amount.display = "0.00000000"
        testSendRecipient.amountError = ""
        testSendRecipient.label = ""
        testSendRecipient.hasPaymentRequest = false
        testSendRecipient.paymentRequestLabel = ""
        testSendRecipient.message = ""
        testSendRecipient.isValid = true
        testRecipientsModel.allValid = true
        testRecipientsModel.validationError = ""
        testRecipientsModel.clearToFront()
        testRecipientsModel.totalAmountSatoshi = 0
        testWalletTransaction.reviewedRecipients = [{
            address: "bcrt1qsendtoaddress", formattedAddress: "bcrt1qsendtoaddress",
            label: "recipient-1", amount: "0.00100000 BTC", hasPaymentRequest: false, scriptHex: ""
        }]
        testWalletTransaction.walletOwnedOutputs = []
        testWalletTransaction.dataOutputs = []
        testWalletTransaction.reviewTargetBlocks = 6
        testWalletTransaction.completionTargetBlocks = 6
        testWalletTransaction.reviewFeeRate = "2.5"
        optionsModel.displayUnit = BitcoinAmount.BTC
        testCoinsListModel.reset()
        testWalletModel.manualInputs = false
        Clipboard.currentText = ""
    }

    function pasteShortcut() {
        keyClick(Qt.Key_V, Qt.ControlModifier)
    }

    function makeVisibleSendPage() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        return page
    }

    function test_file_import_holds_incoming_requests_until_completion() {
        testSendRecipient.address.setAddress("")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const statusText = findChild(page, "sendPaymentRequestStatusText")
        verify(statusText !== null)
        sendPage.applyPaymentRequestFromFile("request.txt")
        compare(page.paymentRequestReady, false)
        compare(statusText.visible, true)
        compare(statusText.text, "Reading payment request…")
        compare(page.recipient.address.address, "")
        page.fileImport.complete(BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qfile"))
        compare(page.recipient.address.address, "bcrt1qfile")
        compare(statusText.visible, false)
        compare(page.paymentRequestReady, true)

        sendPage.applyPaymentRequestFromFile("missing.txt")
        compare(statusText.visible, true)
        compare(statusText.text, "Reading payment request…")
        page.fileImport.complete({success: false, error: "Missing file"})
        compare(sendPage.paymentRequestError, "Missing file")
        compare(statusText.visible, true)
        compare(statusText.text, "Missing file")
        compare(page.recipient.address.address, "bcrt1qfile")
        compare(page.paymentRequestReady, true)
    }

    function test_file_import_cannot_overwrite_newer_input() {
        testSendRecipient.address.setAddress("")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const statusText = findChild(page, "sendPaymentRequestStatusText")
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        const staleResult = BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qstale?amount=0.09&label=stale")

        // Unrelated coin list growth refreshes fee estimates without cancelling a pending file read.
        const feeCallsBeforeCoinRefresh = testWalletModel.scheduleFeeEstimatesCalls
        sendPage.applyPaymentRequestFromFile("survives-coin-refresh.txt")
        verify(page.fileImport.pending)
        compare(statusText.visible, true)
        testCoinsListModel.prependCoinForTest()
        verify(testWalletModel.scheduleFeeEstimatesCalls > feeCallsBeforeCoinRefresh)
        verify(page.fileImport.pending)
        page.fileImport.complete(BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qrefreshed?amount=0.02"))
        compare(page.recipient.address.address, "bcrt1qrefreshed")
        compare(page.recipient.amount.satoshi, 2000000)

        // Genuine draft edits cancel the pending read, hide the pending status,
        // and prevent stale results from overwriting them.
        sendPage.applyPaymentRequestFromFile("note-edit.txt")
        verify(page.fileImport.pending)
        compare(statusText.visible, true)
        page.recipient.label = "private note"
        verify(!page.fileImport.pending)
        compare(statusText.visible, false)
        page.fileImport.complete(staleResult)
        compare(page.recipient.address.address, "bcrt1qrefreshed")
        compare(page.recipient.label, "private note")

        sendPage.applyPaymentRequestFromFile("address-edit.txt")
        verify(page.fileImport.pending)
        page.recipient.address.setAddress("bcrt1qtyped", 0)
        verify(!page.fileImport.pending)
        page.fileImport.complete(staleResult)
        compare(page.recipient.address.address, "bcrt1qtyped")

        sendPage.applyPaymentRequestFromFile("amount-edit.txt")
        verify(page.fileImport.pending)
        page.recipient.amount.satoshi = 50000
        testRecipientsModel.totalAmountSatoshi = 50000
        verify(!page.fileImport.pending)
        page.fileImport.complete(staleResult)
        compare(page.recipient.amount.satoshi, 50000)

        sendPage.applyPaymentRequestFromFile("coin-selection-edit.txt")
        verify(page.fileImport.pending)
        testCoinsListModel.toggleCoinSelection(0)
        verify(!page.fileImport.pending)
        page.fileImport.complete(staleResult)
        compare(page.recipient.address.address, "bcrt1qtyped")
        compare(page.recipient.amount.satoshi, 50000)

        sendPage.applyPaymentRequestFromFile("second.txt")
        verify(page.fileImport.pending)
        sendPage.applyPaymentRequestFromText("bitcoin:bcrt1qnewer")
        verify(!page.fileImport.pending)
        tryCompare(overwritePopup, "opened", true)
        findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteConfirmButton").clicked()
        tryCompare(overwritePopup, "opened", false)
        page.fileImport.complete(staleResult)
        compare(page.recipient.address.address, "bcrt1qnewer")

        sendPage.applyPaymentRequestFromFile("third.txt")
        verify(page.fileImport.pending)
        page.visible = false
        verify(!page.fileImport.pending)
        page.visible = true
        sendPage.applyPaymentRequestFromFile("fourth.txt")
        verify(page.fileImport.pending)
        page.wallet = null
        verify(!page.fileImport.pending)
    }

    function test_drop_and_manual_import_confirm_before_overwriting() {
        testSendRecipient.address.setAddress("bcrt1qexisting")
        testSendRecipient.amount.satoshi = 70000000
        testSendRecipient.label = "Existing note"
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        verify(overwritePopup !== null)

        // Dropped payment file conflicts with populated address and amount.
        sendPage.applyPaymentRequestFromFile("other.txt")
        page.fileImport.complete(BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qfileother?amount=0.01"))
        tryCompare(overwritePopup, "opened", true)
        compare(overwritePopup.isClipboardPaste, false)
        compare(page.paymentRequestReady, false)
        compare(testSendRecipient.address.address, "bcrt1qexisting")
        compare(testSendRecipient.amount.satoshi, 70000000)
        findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteCancelButton").clicked()
        tryCompare(overwritePopup, "visible", false)
        compare(page.paymentRequestReady, true)
        compare(testSendRecipient.address.address, "bcrt1qexisting")
        compare(testSendRecipient.amount.satoshi, 70000000)
        compare(testSendRecipient.label, "Existing note")

        // Confirming applies the dropped file.
        sendPage.applyPaymentRequestFromFile("other.txt")
        page.fileImport.complete(BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qfileother?amount=0.01"))
        tryCompare(overwritePopup, "opened", true)
        findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteConfirmButton").clicked()
        tryCompare(overwritePopup, "visible", false)
        compare(testSendRecipient.address.address, "bcrt1qfileother")
        compare(testSendRecipient.amount.satoshi, 1000000)
        compare(sendPage.paymentRequestError, "")

        // Open payment request (manual entry) also confirms before overwriting.
        sendPage.openPaymentRequestImport()
        const manualPopup = findChild(sendPage, "sendUriImportPopup")
        tryCompare(manualPopup, "opened", true)
        findChild(manualPopup.contentItem, "sendUriImportInput").text = "bitcoin:bcrt1qmanual?amount=0.02"
        findChild(manualPopup.contentItem, "sendUriImportApplyButton").clicked()
        tryCompare(manualPopup, "visible", false)
        tryCompare(overwritePopup, "opened", true)
        compare(overwritePopup.isClipboardPaste, false)
        compare(testSendRecipient.address.address, "bcrt1qfileother")
        findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteConfirmButton").clicked()
        tryCompare(overwritePopup, "visible", false)
        compare(testSendRecipient.address.address, "bcrt1qmanual")
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(sendPage.paymentRequestError, "")
    }

    function test_drop_area_is_disabled_while_modal_popup_is_open() {
        testSendRecipient.address.setAddress("bcrt1qexisting")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const dropArea = findChild(page, "sendDropArea")
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        const txReview = findChild(page, "transactionReviewPopup")
        verify(dropArea !== null)
        verify(review !== null)
        verify(overwritePopup !== null)
        verify(txReview !== null)

        compare(dropArea.enabled, true)

        // Another drop can replace a pending file read.
        sendPage.applyPaymentRequestFromFile("slow.txt")
        verify(page.fileImport.pending)
        compare(page.paymentRequestReady, false)
        compare(dropArea.enabled, true)
        page.fileImport.cancel()
        compare(page.paymentRequestReady, true)

        // While an incoming payment link is under review, drops are disabled
        // and cannot open the overwrite prompt or clear the reviewed request.
        page.applyPaymentRequest("bitcoin:bcrt1qsecond?amount=0.01&label=Alice", "command line")
        tryCompare(review, "opened", true)
        compare(dropArea.enabled, false)
        sendPage.applyPaymentRequestFromText("bitcoin:bcrt1qthird?amount=0.02&label=Bob")
        compare(overwritePopup.visible, false)
        compare(review.opened, true)
        findChild(review, "paymentRequestReviewApplyButton").clicked()
        tryCompare(review, "opened", false)
        compare(dropArea.enabled, true)
        compare(testSendRecipient.address.address, "bcrt1qsecond")
        compare(testSendRecipient.amount.satoshi, 1000000)
        compare(testSendRecipient.paymentRequestLabel, "Alice")

        // Drops are also disabled behind an open transaction review.
        page.openTransactionReview()
        tryCompare(txReview, "opened", true)
        compare(dropArea.enabled, false)
        txReview.close()
        tryCompare(txReview, "visible", false)
        compare(dropArea.enabled, true)
    }

    function test_incoming_payment_request_is_reviewed_before_it_is_applied() {
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(sendPage !== null)
        verify(review !== null)

        const address = "bcrt1qreviewaddress"
        const uri = "bitcoin:" + address + "?amount=0.02000000&label=Alice&message=Pay%20me"
        page.applyPaymentRequest(uri, "command line")
        tryCompare(review, "opened", true)

        compare(review.address, address)
        compare(review.hasAmount, true)
        compare(review.amountSatoshi, 2000000)
        compare(review.requestLabel, "Alice")
        compare(review.requestMessage, "Pay me")
        compare(review.source, "command line")
        // The form still holds what it had: nothing is applied before Apply.
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
        compare(testSendRecipient.label, "")

        const applyButton = findChild(review, "paymentRequestReviewApplyButton")
        verify(applyButton !== null)
        applyButton.clicked()
        tryCompare(review, "opened", false)

        compare(testSendRecipient.address.address, address)
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testSendRecipient.paymentRequestLabel, "Alice")
        compare(sendPage.paymentRequestError, "")
    }

    function test_discarded_payment_request_leaves_the_form_untouched() {
        testSendRecipient.amount.satoshi = 100000000
        testSendRecipient.label = "existing label"

        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qother?amount=0.03000000&label=Bob", "command line")
        tryCompare(review, "opened", true)
        // The request replaces populated fields, so the review says so.
        compare(review.replacesValues, true)

        const discardButton = findChild(review, "paymentRequestReviewDiscardButton")
        verify(discardButton !== null)
        discardButton.clicked()
        tryCompare(review, "opened", false)

        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
        compare(testSendRecipient.amount.satoshi, 100000000)
        compare(testSendRecipient.label, "existing label")
    }

    function test_review_takes_keyboard_focus_from_the_form() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        const noteInput = findChild(page, "sendNoteInput")
        verify(review !== null)
        verify(noteInput !== null)

        noteInput.forceActiveFocus()
        verify(noteInput.activeFocus)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress?label=Alice", "command line")
        tryCompare(review, "opened", true)
        verify(review.activeFocus)
        verify(!noteInput.activeFocus)

        keyClick(Qt.Key_X)
        compare(noteInput.text, "")

        keyClick(Qt.Key_Escape)
        tryCompare(review, "opened", false)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
    }

    function test_review_names_the_wallet_it_fills_in() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress", "command line")
        tryCompare(review, "opened", true)
        const wallet = findChild(review, "paymentRequestReviewWallet")
        compare(wallet.text, "testwallet")
        verify(wallet.parent.visible)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
    }

    function test_page_does_not_accept_a_request_while_one_is_under_review() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        compare(page.paymentRequestReady, true)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress?label=Alice", "command line")
        tryCompare(review, "opened", true)
        compare(page.paymentRequestReady, false)

        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
        compare(page.paymentRequestReady, true)
    }

    function test_page_does_not_accept_a_request_during_password_entry() {
        const page = makeVisibleSendPage()
        const prompt = findChild(page, "reviewPassphrasePopup")
        verify(prompt !== null)

        prompt.open()
        tryCompare(prompt, "opened", true)
        compare(page.paymentRequestReady, false)

        prompt.close()
        tryCompare(prompt, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_page_does_not_accept_a_request_during_manual_uri_entry() {
        const page = makeVisibleSendPage()
        const importPopup = findChild(page, "sendUriImportPopup")
        verify(importPopup !== null)

        page.openPaymentRequestImport()
        tryCompare(importPopup, "opened", true)
        compare(page.paymentRequestReady, false)

        importPopup.close()
        tryCompare(importPopup, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_review_with_a_long_message_keeps_its_actions_reachable() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        let longMessage = ""
        for (let i = 0; i < 120; ++i) {
            longMessage += "a message long enough to overflow the dialog "
        }
        page.applyPaymentRequest(
            "bitcoin:bcrt1qreviewaddress?message=" + encodeURIComponent(longMessage),
            "command line")
        tryCompare(review, "opened", true)

        verify(review.height <= page.height)
        const applyButton = findChild(review, "paymentRequestReviewApplyButton")
        verify(applyButton !== null)
        // A synchronous open can precede the first layout pass.
        tryVerify(function() {
            const bottom = applyButton.mapToItem(review.contentItem, 0, applyButton.height).y
            return applyButton.height > 0 && bottom > 0 && bottom <= review.contentItem.height
        })

        applyButton.clicked()
        tryCompare(review, "opened", false)
        compare(testSendRecipient.address.address, "bcrt1qreviewaddress")
    }

    function test_next_review_starts_at_the_top() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        let longMessage = ""
        for (let i = 0; i < 120; ++i) {
            longMessage += "a message long enough to overflow the dialog "
        }
        page.applyPaymentRequest(
            "bitcoin:bcrt1qreviewaddress?message=" + encodeURIComponent(longMessage),
            "command line")
        tryCompare(review, "opened", true)
        const scroller = findChild(review, "paymentRequestReviewScroll").contentItem
        tryVerify(function() { return scroller.height > 0 && scroller.contentHeight > scroller.height })
        scroller.contentY = scroller.contentHeight - scroller.height
        verify(scroller.contentY > 0)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)

        page.applyPaymentRequest(
            "bitcoin:bcrt1qreviewaddress?message=" + encodeURIComponent(longMessage),
            "command line")
        tryCompare(review, "opened", true)
        compare(scroller.contentY, 0)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
    }

    function test_review_keeps_the_address_title_whole_on_a_narrow_window() {
        const scale = Theme.textScale
        Theme.textScale = 1.3
        try {
            const page = makeVisibleSendPage()
            const review = findChild(page, "sendPaymentRequestReviewPopup")
            verify(review !== null)
            review.parent = createTemporaryQmlObject(
                "import QtQuick 2.15; Item { width: 360; height: 700 }", testCase.Window.window.contentItem)

            page.applyPaymentRequest("bitcoin:bcrt1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", "command line")
            tryCompare(review, "opened", true)
            verify(review.compact)
            const title = findChild(review, "paymentRequestReviewAddressRowTitle")
            tryVerify(function() { return title.width > 0 && !title.truncated })
            findChild(review, "paymentRequestReviewDiscardButton").clicked()
            tryCompare(review, "opened", false)
        } finally {
            Theme.textScale = scale
        }
    }

    function test_review_shows_request_markup_literally() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        const label = "<b>Alice</b>"
        // Rich text would reserve the image size and try to load it.
        const message = "<img src=\"http://127.0.0.1:9/pixel.png\" width=\"400\" height=\"400\">"
        page.applyPaymentRequest(
            "bitcoin:bcrt1qreviewaddress?label=" + encodeURIComponent(label)
                + "&message=" + encodeURIComponent(message),
            "command line")
        tryCompare(review, "opened", true)

        const labelText = findChild(review, "paymentRequestReviewLabel")
        const messageText = findChild(review, "paymentRequestReviewMessage")
        verify(labelText !== null)
        verify(messageText !== null)
        compare(labelText.text, label)
        compare(labelText.textFormat, Text.PlainText)
        compare(messageText.text, message)
        compare(messageText.textFormat, Text.PlainText)
        verify(messageText.contentHeight < 400)
    }

    function test_wallet_change_during_review_reports_the_request_as_interrupted() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        beginTrackedDelivery(page, "bitcoin:bcrt1qreviewaddress?label=Alice")
        tryCompare(review, "opened", true)

        page.wallet = testSecondWalletModel
        tryCompare(review, "opened", false)

        compare(paymentUriHandler.deliveryInFlight, false)
        compare(paymentUriHandler.hasPendingRequest, true)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
    }

    function test_hiding_send_during_review_reports_the_request_as_interrupted() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        beginTrackedDelivery(page, "bitcoin:bcrt1qreviewaddress?label=Alice")
        tryCompare(review, "opened", true)

        page.visible = false
        compare(paymentUriHandler.deliveryInFlight, false)
        compare(paymentUriHandler.hasPendingRequest, true)
        review.close()
        tryCompare(review, "opened", false)
        compare(paymentUriHandler.hasPendingRequest, true)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
    }

    function test_apply_interrupted_while_the_review_closes_leaves_the_form() {
        Theme.motion.mode = "full"
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        beginTrackedDelivery(page, "bitcoin:bcrt1qreviewaddress?amount=0.02000000&label=Alice")
        tryCompare(review, "opened", true)

        findChild(review, "paymentRequestReviewApplyButton").clicked()
        verify(review.visible)
        page.visible = false
        tryCompare(review, "visible", false)

        compare(paymentUriHandler.deliveryInFlight, false)
        compare(paymentUriHandler.hasPendingRequest, true)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
        compare(testSendRecipient.paymentRequestLabel, "")
    }

    function test_uri_import_does_not_open_during_review() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        const importPopup = findChild(page, "sendUriImportPopup")
        verify(review !== null)
        verify(importPopup !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress?label=Alice", "command line")
        tryCompare(review, "opened", true)

        page.openPaymentRequestImport()
        wait(50)
        compare(importPopup.visible, false)
        compare(review.opened, true)
    }

    function test_press_outside_review_keeps_the_request() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress?label=Alice", "command line")
        tryCompare(review, "opened", true)

        mouseClick(page, 2, 2)
        wait(50)
        compare(review.opened, true)
        compare(page.paymentRequestReady, false)
    }

    function test_review_warns_before_replacing_an_earlier_request() {
        testSendRecipient.applyPaymentRequest("bcrt1qreviewaddress", "Alice", "Pay me")
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        const cases = [
            ["bitcoin:bcrt1qreviewaddress?label=Alice&message=Pay%20me", false],
            ["bitcoin:bcrt1qreviewaddress?label=Bob&message=Pay%20me", true],
            ["bitcoin:bcrt1qreviewaddress?label=Alice&message=Other", true],
            ["bitcoin:bcrt1qreviewaddress?label=Alice", true],
        ]
        for (const [uri, replaces] of cases) {
            page.applyPaymentRequest(uri, "command line")
            tryCompare(review, "opened", true)
            compare(review.replacesValues, replaces, uri)
            findChild(review, "paymentRequestReviewDiscardButton").clicked()
            tryCompare(review, "opened", false)
        }
    }

    function test_send_pauses_while_import_recovers() {
        try {
            const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
            verify(page !== null)
            page.width = testCase.width
            page.height = testCase.height
            page.visible = true
            const banner = findChild(page, "sendHistoryRecoveryBanner")
            const review = findChild(page, "sendReviewButton")
            testRecipientsModel.allValid = true
            tryCompare(review, "enabled", true)
            verify(!banner.visible)

            for (const state of ["running", "failed"]) {
                testWalletModel.historyRecovery = state
                verify(banner.visible)
                compare(review.enabled, false)
            }
            verify(findChild(page, "sendHistoryRecoveryMessage").text.indexOf("Sending is paused") >= 0)

            testWalletModel.historyRecovery = "incomplete"
            verify(!banner.visible)
            compare(review.enabled, true)
        } finally {
            testWalletModel.historyRecovery = ""
        }
    }

    function test_available_balance_keeps_caption_static() {
        Theme.motion.mode = "full"
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true

        const caption = findChild(page, "sendAvailableCaption")
        const amount = findChild(page, "sendAvailableAmount")
        verify(caption !== null)
        verify(amount !== null)
        compare(caption.text, "Available")
        verify(amount.text.length > 0)
        optionsModel.displayUnit = BitcoinAmount.SAT
        tryCompare(amount, "animating", true)
        tryCompare(amount, "animating", false)
        optionsModel.displayUnit = BitcoinAmount.BTC
        tryCompare(amount, "animating", true)
        tryCompare(amount, "animating", false)
        verify(amount.text.endsWith(" BTC"))
        compare(caption.text, "Available")
    }

    function test_review_only_psbt_closes_and_discards_on_wallet_change() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true

        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        testWalletModel.payment.currentTransactionCanSend = false
        testWalletModel.payment.currentTransactionReviewMessage = "This wallet cannot sign."
        const discardCallsBefore = testWalletModel.payment.discardCurrentTransactionCalls

        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        page.wallet = testSecondWalletModel

        tryCompare(popup, "opened", false)
        tryCompare(testWalletModel.payment, "discardCurrentTransactionCalls", discardCallsBefore + 1)
    }

    function test_closing_unsent_send_draft_review_discards_transaction() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true

        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        const discardCallsBefore = testWalletModel.payment.discardCurrentTransactionCalls
        popup.reviewWallet = testWalletModel
        popup.importedReview = false
        popup.sent = false
        popup.open()
        tryCompare(popup, "opened", true)

        popup.close()
        tryCompare(popup, "opened", false)
        tryCompare(testWalletModel.payment, "discardCurrentTransactionCalls", discardCallsBefore + 1)
    }

    function test_successful_psbt_broadcast_pushes_send_complete() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true

        const reviewPopup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(reviewPopup, "sendTransactionReviewStack")
        verify(reviewPopup !== null)
        verify(reviewStack !== null)

        testWalletModel.payment.currentTransactionCanSend = false
        testWalletModel.payment.currentTransactionCanBroadcast = true
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletTransaction.completionTargetBlocks = 0
        reviewPopup.reviewWallet = testWalletModel
        reviewPopup.importedReview = true
        reviewPopup.open()
        tryCompare(reviewPopup, "opened", true)

        const broadcastButton = findChild(reviewPopup, "sendTransactionReviewSendButton")
        verify(broadcastButton !== null)
        tryCompare(broadcastButton, "visible", true)
        const broadcastCallsBefore = testWalletModel.payment.broadcastCurrentTransactionCalls
        const discardCallsBefore = testWalletModel.payment.discardCurrentTransactionCalls

        broadcastButton.clicked()

        tryCompare(reviewStack, "depth", 2)
        compare(reviewPopup.opened, true)
        const completePage = findChild(reviewStack, "sendCompletePage")
        verify(completePage !== null)
        compare(completePage.targetBlocks, 0)
        verify(completePage.descriptionText.indexOf("fee rate") >= 0)
        tryCompare(testWalletModel.payment, "broadcastCurrentTransactionCalls", broadcastCallsBefore + 1)
        findChild(reviewStack, "sendResultDoneButton").clicked()
        tryCompare(reviewPopup, "opened", false)
        tryCompare(testWalletModel.payment, "discardCurrentTransactionCalls", discardCallsBefore + 1)
    }

    function test_review_recipient_card_handles_one_and_multiple_recipients() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        page.openTransactionReview()
        tryCompare(popup, "opened", true)

        const reviewTitle = findChild(popup.contentItem, "sendTransactionReviewTitle")
        const closeButton = findChild(popup.contentItem, "sendTransactionReviewCloseButton")
        verify(reviewTitle !== null)
        verify(closeButton !== null)
        compare(reviewTitle.text, "Review transaction")
        compare(closeButton.size, Theme.size.iconButton)
        compare(closeButton.iconSize, Theme.size.icon.s)
        compare(closeButton.background.radius, closeButton.size / 2)
        const summary = findChild(popup.contentItem, "sendTransactionReviewSummary")
        compare(summary.amount, testWalletTransaction.total)
        const icon = findChild(summary, "sendTransactionReviewIcon")
        verify(icon.pending)
        verify(icon.dashed)
        const amountText = findChild(summary, "transactionSummaryAmount")
        const amountUnit = findChild(summary, "transactionSummaryUnit")
        tryVerify(function() { return amountText.width > 0 && amountUnit.width > 0 })
        const amountLeft = amountText.mapToItem(summary, 0, 0).x
        const unitRight = amountUnit.mapToItem(summary, amountUnit.width, 0).x
        verify(Math.abs((amountLeft + unitRight) / 2 - summary.width / 2) < 2)
        compare(findChild(popup.contentItem, "sendTransactionReviewReadyPill").text,
                "Ready to send")
        const saveButton = findChild(popup.contentItem, "sendTransactionReviewSaveButton")
        const sendButton = findChild(popup.contentItem, "sendTransactionReviewSendButton")
        tryVerify(function() { return saveButton.x < sendButton.x })
        compare(saveButton.y, sendButton.y)

        const first = findChild(popup.contentItem, "sendTransactionReviewRecipient0")
        verify(first !== null)
        const feeSection = findChild(popup.contentItem, "sendTransactionReviewNetworkFee")
        verify(feeSection !== null)
        compare(feeSection.visible, true)
        compare(findChild(feeSection, "sendTransactionReviewTargetBlocks").value, "6 blocks")
        compare(findChild(feeSection, "sendTransactionReviewFeeRate").value, "2.5 sat/vB")
        testWalletModel.targetBlocks = 10
        testWalletModel.customFeeEnabled = true
        testWalletModel.customFeeRate = "4.2"
        compare(findChild(feeSection, "sendTransactionReviewTargetBlocks").value, "6 blocks")
        compare(findChild(feeSection, "sendTransactionReviewFeeRate").value, "2.5 sat/vB")
        compare(findChild(first, "sendTransactionReviewRecipient0Title").text, "recipient-1")
        compare(findChild(first, "sendTransactionReviewRecipient0Description").text, "bcrt1qsendtoaddress")
        testSendRecipient.amount.display = "1234.00000000"
        compare(findChild(first, "sendTransactionReviewRecipient0Amount").text, "0.00100000 BTC")
        const requestBadge = findChild(first, "sendTransactionReviewRecipient0RequestBadge")
        verify(requestBadge !== null)
        compare(requestBadge.visible, false)
        const recipientTitle = findChild(first, "sendTransactionReviewRecipient0Title")
        const titleX = recipientTitle.mapToItem(first, 0, 0).x
        testSendRecipient.hasPaymentRequest = true
        compare(requestBadge.visible, false)
        compare(recipientTitle.mapToItem(first, 0, 0).x, titleX)
        compare(requestBadge.inactive, true)
        compare(requestBadge.statusText, "Payment request recipient")
        testSendRecipient.hasPaymentRequest = false

        testRecipientsModel.add()
        compare(findChild(popup.contentItem, "sendTransactionReviewRecipient1"), null)
        testWalletTransaction.reviewedRecipients = testWalletTransaction.reviewedRecipients.concat([{
            address: "bcrt1qsecondaddress", formattedAddress: "bcrt1qsecondaddress",
            label: "recipient-2", amount: "0.00200000 BTC", hasPaymentRequest: true, scriptHex: ""
        }])
        tryVerify(function() {
            const item = findChild(popup.contentItem, "sendTransactionReviewRecipient1")
            return item !== null && item.height > 0
        })
        const second = findChild(popup.contentItem, "sendTransactionReviewRecipient1")
        verify(second !== null)
        compare(findChild(second, "sendTransactionReviewRecipient1Title").text, "recipient-2")
        compare(findChild(popup.contentItem, "sendTransactionReviewRecipient0").showDivider, true)
        compare(second.showDivider, false)
        compare(findChild(second, "sendTransactionReviewRecipient1RequestBadge").visible, true)
        popup.close()
    }

    function test_review_content_width_matches_activity_detail() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem)
        verify(review !== null)
        review.width = 1400
        review.height = 800
        review.visible = true
        const recipients = findChild(review, "sendTransactionReviewRecipients")
        tryCompare(recipients, "width", 1100)
        compare(review.header.leftPadding, 150)

        review.width = 390
        tryCompare(recipients, "width", 358)
        compare(review.header.leftPadding, 16)
    }

    function test_imported_psbt_without_signing_keys_only_offers_save() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = false
        testWalletModel.payment.currentTransactionCanBroadcast = false
        testWalletModel.payment.currentTransactionReviewMessage = "This wallet cannot sign."
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        tryCompare(popup, "opened", true)
        compare(findChild(popup, "sendTransactionReviewSendButton").visible, false)
        compare(findChild(popup, "sendTransactionReviewSaveButton").visible, true)
        compare(findChild(popup, "sendTransactionReviewWarning").visible, true)
        compare(findChild(popup, "sendTransactionReviewNetworkFee").visible, false)
        verify(findChild(popup.contentItem, "sendTransactionReviewReadyPill") === null)
        popup.close()
    }

    function test_review_send_pushes_complete_within_modal() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        verify(testWalletModel.prepareTransaction())
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        tryCompare(popup, "opened", true)
        compare(reviewStack.depth, 1)
        const sendButton = findChild(popup.contentItem, "sendTransactionReviewSendButton")
        verify(sendButton !== null)
        compare(sendButton.visible, true)
        compare(sendButton.text, "Send transaction")
        const callsBefore = testWalletModel.payment.sendTransactionCalls
        testWalletModel.manualInputs = true
        testCoinsListModel.toggleCoinSelection(0)
        sendButton.clicked()
        tryCompare(reviewStack, "depth", 2)
        compare(popup.opened, true)
        const completePage = findChild(reviewStack, "sendCompletePage")
        verify(completePage !== null)
        compare(completePage.txid, testWalletTransaction.txid)
        compare(completePage.targetBlocks, 6)
        verify(completePage.descriptionText.indexOf("6 blocks") >= 0)
        compare(testWalletModel.payment.sendTransactionCalls, callsBefore + 1)
        findChild(reviewStack, "sendResultDoneButton").clicked()
        tryCompare(popup, "opened", false)
        compare(page.manualCoinSelection, false)
        compare(testCoinsListModel.selectedCoinsCount, 0)
    }

    function test_losing_the_last_selected_coin_keeps_manual_selection() {
        const page = makeVisibleSendPage()
        const picker = findChild(page, "sendCoinControlPicker")
        const maximum = findChild(page, "sendUseMaximumButton")
        const errorText = findChild(page, "sendPrepareTransactionErrorText")
        const review = findChild(page, "sendReviewButton")
        verify(picker !== null && maximum !== null && errorText !== null && review !== null)
        compare(picker.currentIndex, 0)

        testCoinsListModel.toggleCoinSelectionById("coin-1")
        compare(picker.currentIndex, 1)
        compare(maximum.enabled, true)

        testCoinsListModel.removeCoinForTest("coin-1")
        testWalletModel.sendAmountExhaustsBalance = true
        compare(page.selectedInputsActive, false)
        compare(picker.currentIndex, 1)
        compare(maximum.enabled, false)
        compare(errorText.visible, true)
        compare(errorText.text, "No inputs are selected. Select coins or choose Automatic.")
        compare(review.enabled, false)

        picker.selected(0, "Automatic")
        compare(testWalletModel.manualInputs, false)
        compare(picker.currentIndex, 0)
        compare(maximum.enabled, true)
        testWalletModel.sendAmountExhaustsBalance = false
        compare(errorText.visible, false)
        compare(review.enabled, true)
    }

    function test_closing_review_clears_form_only_after_send() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        testWalletModel.manualInputs = true
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        tryCompare(popup, "opened", true)
        popup.close()
        tryCompare(popup, "visible", false)
        compare(page.manualCoinSelection, true)

        page.prepareTransactionForReview()
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendTransactionReviewSendButton").clicked()
        tryCompare(reviewStack, "depth", 2)
        popup.close()
        tryCompare(popup, "visible", false)
        compare(page.manualCoinSelection, false)
    }

    function test_custom_fee_send_uses_generic_confirmation_text() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        // Even after draftSent resets customFeeEnabled on the form (or a newer
        // preset draft exists), a custom-fee payment's completion screen uses
        // the sent transaction's own completionTargetBlocks (0).
        testWalletModel.customFeeEnabled = false
        testWalletModel.customFeeRate = ""
        testWalletTransaction.reviewTargetBlocks = 6
        testWalletTransaction.completionTargetBlocks = 0
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendTransactionReviewSendButton").clicked()
        tryCompare(reviewStack, "depth", 2)
        const completePage = findChild(reviewStack, "sendCompletePage")
        verify(completePage !== null)
        compare(completePage.targetBlocks, 0)
        compare(completePage.descriptionText,
                "Your transaction was broadcast. Confirmation depends on its fee rate.")
        popup.close()
        tryCompare(popup, "visible", false)

        // Conversely, sending a preset payment while a newer draft uses custom
        // fees keeps the sent payment's preset confirmation target.
        testWalletModel.customFeeEnabled = true
        testWalletModel.customFeeRate = "1"
        testWalletTransaction.reviewTargetBlocks = 10
        testWalletTransaction.completionTargetBlocks = 10
        page.openTransactionReview()
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendTransactionReviewSendButton").clicked()
        tryCompare(reviewStack, "depth", 2)
        const presetCompletePage = findChild(reviewStack, "sendCompletePage")
        verify(presetCompletePage !== null)
        compare(presetCompletePage.targetBlocks, 10)
        verify(presetCompletePage.descriptionText.indexOf("10") >= 0)
        popup.close()
    }

    function test_review_saves_psbt_without_leaving_modal() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        tryCompare(popup, "opened", true)
        const review = popup.contentItem
        const path = findChild(review, "sendTransactionReviewSavePsbtPathField")
        const saveButton = findChild(review, "sendTransactionReviewSaveButton")
        verify(path !== null)
        verify(saveButton !== null)
        saveButton.clicked()
        const dialog = findChild(review, "sendTransactionReviewSaveDialog")
        compare(dialog.currentFolder.toString(), "file:///tmp/a%23b%25c")
        verify(dialog.currentFile.toString().startsWith("file:///tmp/a%23b%25c/transaction-"))
        verify(dialog.currentFile.toString().endsWith(".psbt"))
        dialog.close()
        path.text = "file:///tmp/review-test.psbt"
        saveButton.clicked()
        compare(testWalletModel.payment.lastSavedPsbtPath, "file:///tmp/review-test.psbt")
        compare(popup.opened, true)
        popup.close()
    }

    function test_send_continue_button_tracks_recipient_validity() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const continueButton = findChild(page, "sendReviewButton")
        verify(continueButton !== null)

        testRecipientsModel.allValid = false
        tryCompare(continueButton, "enabled", false)

        testRecipientsModel.allValid = true
        tryCompare(continueButton, "enabled", true)
    }

    function test_send_continue_button_requires_fee_buffer() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const continueButton = findChild(page, "sendReviewButton")
        const prepareError = findChild(page, "sendPrepareTransactionErrorText")
        const prepareErrorText = findChild(page, "sendPrepareTransactionErrorText")
        verify(continueButton !== null)
        verify(prepareError !== null)
        verify(prepareErrorText !== null)

        testWalletModel.sendAmountExhaustsBalance = true

        tryCompare(continueButton, "enabled", false)
        tryCompare(page, "formErrorText", "Amount plus fee exceeds available balance. Some of your coins are locked.")
        compare(prepareErrorText.text, "Amount plus fee exceeds available balance. Some of your coins are locked.")

        testWalletModel.sendAmountExhaustsBalance = false

        tryCompare(continueButton, "enabled", true)
        tryCompare(page, "formErrorText", "")
        compare(prepareErrorText.text, "")

        testCoinsListModel.toggleCoinSelection(0)
        testWalletModel.sendAmountExhaustsBalance = true

        tryCompare(continueButton, "enabled", false)
        tryCompare(page, "formErrorText", "Selected inputs do not cover the amount plus fee")
        compare(prepareErrorText.text, "Selected inputs do not cover the amount plus fee")
    }

    function test_send_requires_custom_fee_when_estimation_unavailable() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const continueButton = findChild(page, "sendReviewButton")
        const feeSection = findChild(page, "sendNetworkFeeSection")
        verify(continueButton !== null)
        verify(feeSection !== null)
        tryCompare(continueButton, "enabled", true)

        testWalletModel.feeEstimationUnavailable = true

        tryCompare(continueButton, "enabled", false)
        tryCompare(feeSection, "footerText", "Your node can't estimate fees yet. Choose Custom and enter a fee rate to continue.")

        testWalletModel.customFeeEnabled = true
        testWalletModel.customFeeRate = "2"

        tryCompare(continueButton, "enabled", true)
        tryCompare(feeSection, "footerText", "")
    }

    function test_unavailable_fee_estimate_footer_stays_visible_while_pending() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        testWalletModel.feeEstimationUnavailable = true
        testWalletModel.feeEstimatePending = true
        compare(findChild(page, "sendNetworkFeeSection").footerText,
                "Your node can't estimate fees yet. Choose Custom and enter a fee rate to continue.")
    }

    function test_wallet_switch_syncs_expanded_recipient() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)
        try {
            testSecondWalletModel.recipients.add()
            compare(testSecondWalletModel.recipients.currentIndex, 2)
            page.wallet = testSecondWalletModel
            tryCompare(page.currentItem, "expandedRecipient", 1)
        } finally {
            testSecondWalletModel.recipients.clear()
        }
    }

    function test_send_shows_recipient_validation_error() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const continueButton = findChild(page, "sendReviewButton")
        const prepareError = findChild(page, "sendPrepareTransactionErrorText")
        const prepareErrorText = findChild(page, "sendPrepareTransactionErrorText")
        verify(continueButton !== null)
        verify(prepareError !== null)
        verify(prepareErrorText !== null)

        testRecipientsModel.allValid = false
        testRecipientsModel.validationError = "Complete every recipient before continuing."

        tryCompare(continueButton, "enabled", false)
        tryCompare(page, "recipientValidationError", "Complete every recipient before continuing.")
        tryCompare(prepareErrorText, "text", "Complete every recipient before continuing.")
    }

    function test_send_prepare_transaction_success_and_failure_paths() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const continueButton = findChild(page, "sendReviewButton")
        const prepareError = findChild(page, "sendPrepareTransactionErrorText")
        const prepareErrorText = findChild(page, "sendPrepareTransactionErrorText")
        verify(continueButton !== null)
        verify(prepareError !== null)
        verify(prepareErrorText !== null)

        testSendRecipient.isValid = true
        const callsBefore = testWalletModel.payment.prepareTransactionCalls
        compare(page.prepareTransactionErrorText, "")
        compare(prepareErrorText.text, "")

        testWalletModel.payment.prepareTransactionResult = false
        continueButton.clicked()
        compare(testWalletModel.payment.prepareTransactionCalls, callsBefore + 1)
        compare(page.prepareTransactionErrorText, "Amount plus fee exceeds available balance. Some of your coins are locked.")
        compare(prepareErrorText.text, "Amount plus fee exceeds available balance. Some of your coins are locked.")

        page.prepareTransactionErrorText = ""
        testCoinsListModel.toggleCoinSelection(0)
        continueButton.clicked()
        compare(testWalletModel.payment.prepareTransactionCalls, callsBefore + 2)
        compare(page.prepareTransactionErrorText, "Selected inputs do not cover the amount plus fee")
        compare(prepareErrorText.text, "Selected inputs do not cover the amount plus fee")

        testWalletModel.payment.prepareTransactionResult = true
        continueButton.clicked()
        compare(testWalletModel.payment.prepareTransactionCalls, callsBefore + 3)
        tryCompare(findChild(page, "transactionReviewPopup"), "opened", true)
        compare(page.prepareTransactionErrorText, "")
        compare(prepareErrorText.text, "")
    }

    function test_send_amount_changes_schedule_live_fee_estimation() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const amountInput = findChild(page, "sendAmountInput")
        verify(amountInput !== null)

        amountInput.text = ""
        amountInput.forceActiveFocus()
        verify(amountInput.activeFocus)
        const callsBefore = testWalletModel.scheduleFeeEstimatesCalls
        keyClick("1")

        tryVerify(function() { return testWalletModel.scheduleFeeEstimatesCalls > callsBefore })
        compare(amountInput.text, "1")
        compare(testSendRecipient.amount.display, "1.00000000")
    }

    function test_finishing_unchanged_amount_does_not_restart_fee_estimation() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)
        const amountInput = findChild(page, "sendAmountInput")
        const review = findChild(page, "sendReviewButton")
        amountInput.forceActiveFocus()
        amountInput.selectAll()
        const callsBeforeEdit = testWalletModel.scheduleFeeEstimatesCalls
        keyClick("1")
        compare(testSendRecipient.amount.display, "1.00000000")
        verify(testWalletModel.scheduleFeeEstimatesCalls > callsBeforeEdit)
        const callsBefore = testWalletModel.scheduleFeeEstimatesCalls
        review.forceActiveFocus()
        verify(!amountInput.activeFocus)
        compare(testWalletModel.scheduleFeeEstimatesCalls, callsBefore)
    }

    function test_send_amount_allows_editing_whole_part_before_decimal() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const amountInput = findChild(page, "sendAmountInput")
        verify(amountInput !== null)

        amountInput.text = "0.00000000"
        amountInput.cursorPosition = 1
        amountInput.forceActiveFocus()
        verify(amountInput.activeFocus)
        keyClick("1")

        compare(amountInput.text, "01.00000000")
        compare(testSendRecipient.amount.display, "1.00000000")

        amountInput.focus = false
        wait(0)
        compare(amountInput.activeFocus, false)
        compare(amountInput.text, "1.00000000")
    }

    function test_send_amount_rejects_extra_decimal_digits_while_editing() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const amountInput = findChild(page, "sendAmountInput")
        verify(amountInput !== null)

        testSendRecipient.amount.display = "0.12345678"
        tryCompare(amountInput, "text", "0.12345678")
        amountInput.cursorPosition = amountInput.text.length
        amountInput.forceActiveFocus()
        verify(amountInput.activeFocus)
        keyClick("9")

        compare(amountInput.text, "0.12345678")
        compare(testSendRecipient.amount.display, "0.12345678")

        amountInput.focus = false
        wait(0)
        compare(amountInput.activeFocus, false)
        compare(amountInput.text, "0.12345678")
    }

    function test_send_amount_rejects_extra_decimal_points_while_editing() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const amountInput = findChild(page, "sendAmountInput")
        verify(amountInput !== null)

        testSendRecipient.amount.display = "1.20000000"
        amountInput.text = "1.2"
        amountInput.cursorPosition = amountInput.text.length
        amountInput.forceActiveFocus()
        verify(amountInput.activeFocus)
        keyClick(".")

        compare(amountInput.text, "1.2")
        compare(testSendRecipient.amount.display, "1.20000000")
    }

    function test_send_uri_import_schedules_fee_estimate() {
        testSendRecipient.address.setAddress("")
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const sendPage = findChild(page, "walletSendPage")
        verify(sendPage !== null)

        const callsBefore = testWalletModel.scheduleFeeEstimatesCalls
        sendPage.applyPaymentRequestFromText(
            "bitcoin:bcrt1qdavt4j2sd7dlhqsavtnfxvzppw6k7qy97tmnu9?amount=0.02000000&label=uri-label"
        )

        // The mocked amount input still emits one schedule request when the
        // imported amount updates the bound field. The explicit URI-import
        // Refreshing the send form should contribute one more call.
        tryVerify(function() { return testWalletModel.scheduleFeeEstimatesCalls > callsBefore })
        compare(testSendRecipient.address.address, "bcrt1qdavt4j2sd7dlhqsavtnfxvzppw6k7qy97tmnu9")
        compare(testSendRecipient.amount.display, "0.02000000")
        compare(testSendRecipient.paymentRequestLabel, "uri-label")
        compare(testSendRecipient.label, "")
        compare(sendPage.paymentRequestError, "")
    }

    function test_send_uri_import_dialog_focuses_field_and_applies_on_return() {
        testSendRecipient.address.setAddress("")
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")
        sendPage.openPaymentRequestImport()
        const popup = findChild(sendPage, "sendUriImportPopup")
        tryCompare(popup, "opened", true)
        const field = findChild(popup.contentItem, "sendUriImportInput")
        tryCompare(field, "activeFocus", true)
        compare(findChild(popup.contentItem, "sendUriImportApplyButton").enabled, false)

        field.text = "bitcoin:bcrt1qdavt4j2sd7dlhqsavtnfxvzppw6k7qy97tmnu9?amount=0.01000000"
        keyClick(Qt.Key_Return)
        tryCompare(popup, "opened", false)
        compare(testSendRecipient.amount.display, "0.01000000")
        compare(sendPage.paymentRequestError, "")
    }

    function test_send_payment_uri_paste_applies_from_each_recipient_field_data() {
        return [
            { tag: "address", inputObjectName: "sendAddressInput" },
            { tag: "label", inputObjectName: "sendNoteInput" },
            { tag: "amount", inputObjectName: "sendAmountInput" },
        ]
    }

    function test_plain_address_paste_into_send_field() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const input = findChild(page, "sendAddressInput")
        verify(input !== null)
        const address = "bcrt1q8rcpp66mqmtsw27mx7awa7yfdrpzytumsapkw4"
        testSendRecipient.address.setAddress("")
        Clipboard.currentText = address
        input.forceActiveFocus()
        verify(input.activeFocus)
        pasteShortcut()

        compare(testSendRecipient.address.address, address)

        const replacement = "bcrt1qreplacementaddress000000000000000000000"
        Clipboard.currentText = replacement
        input.selectAll()
        pasteShortcut()
        compare(testSendRecipient.address.address, replacement)
    }

    function test_send_payment_uri_paste_applies_from_each_recipient_field(data) {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const sendPage = findChild(page, "walletSendPage")
        const input = findChild(page, data.inputObjectName)
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        verify(sendPage !== null)
        verify(input !== null)
        verify(overwritePopup !== null)

        const address = "bcrt1q8rcpp66mqmtsw27mx7awa7yfdrpzytumsapkw4"
        testSendRecipient.address.setAddress(address, 0)
        Clipboard.currentText = "bitcoin:" + address + "?amount=100.00000000&label=Alice&message=Pay%20me"
        input.forceActiveFocus()
        verify(input.activeFocus)
        pasteShortcut()

        compare(overwritePopup.opened, false)
        compare(testSendRecipient.address.address, address)
        compare(testSendRecipient.amount.satoshi, 10000000000)
        compare(testSendRecipient.paymentRequestLabel, "Alice")
        compare(testSendRecipient.label, "Pay me - Alice")
        compare(findChild(page, "sendNoteInput").text, "Pay me - Alice")
        compare(sendPage.paymentRequestError, "")
    }

    function test_send_payment_request_details_data() {
        return [
            { tag: "address-only", params: "", note: "Existing note", payTo: "", message: "" },
            { tag: "amount-only", params: "?amount=0.02", note: "Existing note", payTo: "", message: "" },
            { tag: "empty-details", params: "?label=&message=", note: "Existing note", payTo: "", message: "" },
            { tag: "label-only", params: "?label=Tully", note: "Existing note", payTo: "Tully", message: "" },
            { tag: "message-only", params: "?message=River%20Crossing", note: "River Crossing", payTo: "", message: "River Crossing" },
            { tag: "message-empty-label", params: "?label=&message=River%20Crossing", note: "River Crossing", payTo: "", message: "River Crossing" },
            { tag: "label-empty-message", params: "?label=Tully&message=", note: "Existing note", payTo: "Tully", message: "" },
            { tag: "both-details", params: "?label=Tully&message=River%20Crossing", note: "River Crossing - Tully", payTo: "Tully", message: "River Crossing" },
        ]
    }

    function test_send_payment_request_details(data) {
        testSendRecipient.label = "Existing note"
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: true})
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")
        const section = findChild(page, "sendPaymentRequestSection")
        verify(section !== null)
        compare(section.visible, false)

        sendPage.applyParsedPaymentRequest(
            BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qreplacement" + data.params))
        compare(testSendRecipient.hasPaymentRequest, true)
        compare(testSendRecipient.label, data.note)
        compare(findChild(page, "sendNoteInput").text, data.note)
        compare(section.visible, data.payTo.length > 0 || data.message.length > 0)
        const payTo = findChild(page, "sendPaymentRequestPayTo")
        const message = findChild(page, "sendPaymentRequestMessageText")
        compare(payTo.visible, data.payTo.length > 0)
        compare(payTo.value, data.payTo)
        compare(message.visible, data.message.length > 0)
        compare(message.value, data.message)
        compare(message.title, "Message")

        // The imported note remains editable without changing the public details.
        const noteField = findChild(page, "sendNoteField")
        noteField.text = "My edited note"
        noteField.textEdited()
        compare(testSendRecipient.label, "My edited note")
        compare(testSendRecipient.message, data.message)
        compare(testSendRecipient.paymentRequestLabel, data.payTo)

        // Importing another request without public details hides the section.
        sendPage.applyParsedPaymentRequest(
            BitcoinUri.parseBitcoinUri("bitcoin:bcrt1qreplacement?amount=0.01"))
        compare(section.visible, false)
        compare(testSendRecipient.label, "My edited note")
    }

    function test_imported_payment_request_markup_is_shown_literally() {
        testSendRecipient.address.setAddress("")
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: true})
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")

        const label = "<b>Alice</b>"
        // Rich text would reserve the image size and try to load it.
        const message = "<img src=\"http://127.0.0.1:9/pixel.png\" width=\"400\" height=\"400\">"
        sendPage.applyPaymentRequestFromText(
            "bitcoin:bcrt1qreplacement?label=" + encodeURIComponent(label)
                + "&message=" + encodeURIComponent(message))

        const payToText = findChild(page, "sendPaymentRequestPayToValue")
        const messageText = findChild(page, "sendPaymentRequestMessageTextValue")
        verify(payToText !== null)
        verify(messageText !== null)
        tryCompare(payToText, "text", label)
        compare(payToText.textFormat, Text.PlainText)
        tryCompare(messageText, "text", message)
        compare(messageText.textFormat, Text.PlainText)
        verify(messageText.contentHeight < 400)
    }

    function test_send_payment_uri_paste_confirms_overwriting_note() {
        testSendRecipient.label = "My private note"
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: true})
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")
        const popup = findChild(page, "sendPaymentUriOverwritePopup")
        const uri = "bitcoin:bcrt1qsendtoaddress?label=Tully&message=River%20Crossing"

        sendPage.handlePaymentUriPaste(uri, "address")
        tryCompare(popup, "opened", true)
        compare(testSendRecipient.label, "My private note")
        findChild(popup.contentItem, "sendPaymentUriOverwriteCancelButton").clicked()
        tryCompare(popup, "opened", false)
        compare(testSendRecipient.label, "My private note")

        sendPage.handlePaymentUriPaste(uri, "address")
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendPaymentUriOverwriteConfirmButton").clicked()
        tryCompare(popup, "opened", false)
        compare(testSendRecipient.label, "River Crossing - Tully")
        compare(findChild(page, "sendNoteInput").text, "River Crossing - Tully")

        // Pasting the same details again does not prompt for a matching note.
        sendPage.handlePaymentUriPaste(uri, "address")
        compare(popup.opened, false)
    }

    function test_send_payment_uri_paste_confirms_overwriting_other_fields() {
        testSendRecipient.amount.satoshi = 100000000
        testSendRecipient.label = "existing label"

        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true

        const sendPage = findChild(page, "walletSendPage")
        const addressInput = findChild(page, "sendAddressInput")
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        verify(sendPage !== null)
        verify(addressInput !== null)
        verify(overwritePopup !== null)

        const uri = "bitcoin:bcrt1qreplacement?amount=0.02000000&label=replacement-label"
        Clipboard.currentText = uri
        sendPage.handleClipboardPaste("address")
        tryCompare(overwritePopup, "opened", true)

        verify(addressInput.text !== uri)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
        compare(testSendRecipient.amount.satoshi, 100000000)
        compare(testSendRecipient.label, "existing label")

        const cancelButton = findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteCancelButton")
        verify(cancelButton !== null)
        cancelButton.clicked()
        tryCompare(overwritePopup, "opened", false)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
        compare(testSendRecipient.amount.satoshi, 100000000)
        compare(testSendRecipient.label, "existing label")

        sendPage.handleClipboardPaste("address")
        tryCompare(overwritePopup, "opened", true)
        const confirmButton = findChild(overwritePopup.contentItem, "sendPaymentUriOverwriteConfirmButton")
        verify(confirmButton !== null)
        confirmButton.clicked()
        tryCompare(overwritePopup, "opened", false)

        compare(testSendRecipient.address.address, "bcrt1qreplacement")
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testSendRecipient.paymentRequestLabel, "replacement-label")
        compare(testSendRecipient.label, "existing label")
    }

    function test_clipboard_request_is_offered_until_the_form_has_it() {
        testSendRecipient.address.setAddress("")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const offered = () => findChild(page, "clipboardUriPasteButton").visible
        const uri = "bitcoin:bcrt1qoffered?amount=0.02&label=Alice"

        compare(offered(), false)
        Clipboard.currentText = uri
        sendPage.checkClipboard()
        compare(offered(), true)

        sendPage.applyPaymentRequestFromText(uri)
        compare(offered(), false)
        testSendRecipient.label = "private note"
        compare(offered(), false)

        // Offered again as soon as the form says something else, and not after that is undone.
        testSendRecipient.amount.satoshi = 1000000
        compare(offered(), true)
        testSendRecipient.amount.satoshi = 2000000
        compare(offered(), false)
    }

    function test_clipboard_request_with_other_details_is_offered_data() {
        return [
            {tag: "other-message", params: "?amount=0.02&label=Alice&message=Invoice456"},
            {tag: "no-message", params: "?amount=0.02&label=Alice"},
            {tag: "other-label", params: "?amount=0.02&label=Bob&message=Invoice123"},
            {tag: "no-label", params: "?amount=0.02&message=Invoice123"}
        ]
    }

    function test_clipboard_request_with_other_details_is_offered(data) {
        testSendRecipient.address.setAddress("")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const offered = () => findChild(page, "clipboardUriPasteButton").visible
        const uri = "bitcoin:bcrt1qoffered?amount=0.02&label=Alice&message=Invoice123"

        Clipboard.currentText = uri
        sendPage.applyPaymentRequestFromText(uri)
        compare(offered(), false)
        Clipboard.currentText = "bitcoin:bcrt1qoffered" + data.params
        sendPage.checkClipboard()
        compare(offered(), true)
    }

    function test_clipboard_request_is_offered_while_sending_the_maximum() {
        testSendRecipient.address.setAddress("")
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const offered = () => findChild(page, "clipboardUriPasteButton").visible
        const uri = "bitcoin:bcrt1qoffered?amount=0.02"

        Clipboard.currentText = uri
        sendPage.applyPaymentRequestFromText(uri)
        compare(offered(), false)

        // The amount stays the same, but only the request makes it a fixed one.
        testWalletModel.useMaximum()
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(offered(), true)
        testWalletModel.clearMaximum()
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(offered(), false)

        // Without an amount, applying the request keeps the maximum.
        testWalletModel.useMaximum()
        Clipboard.currentText = "bitcoin:bcrt1qoffered"
        sendPage.checkClipboard()
        compare(offered(), false)
    }

    function test_send_payment_uri_model_label_is_not_reparsed() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)

        const sendPage = findChild(page, "walletSendPage")
        const addressInput = findChild(page, "sendAddressInput")
        verify(sendPage !== null)
        verify(addressInput !== null)

        const address = "bcrt1q8rcpp66mqmtsw27mx7awa7yfdrpzytumsapkw4"
        const nestedUri = "bitcoin:" + address + "?amount=1.00000000"
        Clipboard.currentText = "bitcoin:" + address + "?label=" + encodeURIComponent(nestedUri)
        addressInput.forceActiveFocus()
        verify(addressInput.activeFocus)
        pasteShortcut()

        compare(testSendRecipient.address.address, address)
        compare(testSendRecipient.paymentRequestLabel, nestedUri)
        compare(testSendRecipient.label, "")
        compare(testSendRecipient.amount.satoshi, 0)
    }

    function test_send_payment_uri_paste_preserves_omitted_fields() {
        testSendRecipient.amount.satoshi = 100000000
        testSendRecipient.label = "existing label"

        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")
        const overwritePopup = findChild(page, "sendPaymentUriOverwritePopup")
        verify(sendPage !== null)
        verify(overwritePopup !== null)

        sendPage.handlePaymentUriPaste("bitcoin:bcrt1qreplacement", "address")

        compare(overwritePopup.opened, false)
        compare(testSendRecipient.address.address, "bcrt1qreplacement")
        compare(testSendRecipient.amount.satoshi, 100000000)
        compare(testSendRecipient.label, "existing label")
    }

    function test_recipients_are_available_by_default_and_stack() {
        const page = createTemporaryObject(sendComponent, this, {width: 1000, height: 900})
        verify(page !== null)
        const add = findChild(page, "sendAddRecipientButton")
        verify(add !== null)
        compare(testRecipientsModel.count, 1)
        add.clicked()
        compare(testRecipientsModel.count, 2)
        tryCompare(findChild(page, "sendRecipientCard_0"), "expanded", false)
        tryCompare(findChild(page, "sendRecipientCard_1"), "expanded", true)
        findChild(page, "sendRemoveRecipient_1").clicked()
        compare(testRecipientsModel.count, 1)
        verify(findChild(page, "sendAddressInput") !== null)
    }

    function test_fee_presets_and_custom_rate_validation() {
        const page = createTemporaryObject(sendComponent, this)
        const review = findChild(page, "sendReviewButton")
        const fee = findChild(page, "feeSelectionControl")
        const picker = findChild(page, "feeSelectionPicker")
        function selectFee(index) {
            picker.open()
            picker.itemAtIndex(index).clicked()
        }
        compare(fee.currentTarget, 6)
        selectFee(0)
        compare(testWalletModel.targetBlocks, 2)
        selectFee(2)
        compare(testWalletModel.targetBlocks, 10)
        selectFee(3)
        compare(testWalletModel.customFeeEnabled, true)
        testWalletModel.customFeeRate = "0"
        compare(review.enabled, false)
        testWalletModel.customFeeRate = "0.099"
        compare(review.enabled, false)
        testWalletModel.customFeeRate = "0.1"
        compare(review.enabled, true)
        testWalletModel.customFeeRate = "2.5"
        compare(review.enabled, true)
        selectFee(1)
        compare(testWalletModel.customFeeEnabled, false)
        compare(testWalletModel.targetBlocks, 6)
    }

    function test_maximum_fills_immediately_without_warning() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.payment.currentTransactionSweepsWallet = true
        findChild(page, "sendUseMaximumButton").clicked()
        compare(testWalletModel.useMaximumCalls, 1)
        compare(findChild(page, "sendReviewSweepAlert").opened, false)
    }

    function test_reviewing_sweep_requires_confirmation_regardless_of_maximum_action() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.sendDraftSweepsWallet = true
        testRecipientsModel.totalAmountSatoshi = 12345678
        testSendRecipient.amount.satoshi = 12345678
        const alert = findChild(page, "sendReviewSweepAlert")
        const review = findChild(page, "transactionReviewPopup")
        const prepareCalls = testWalletModel.payment.prepareTransactionCalls
        const calls = testWalletModel.payment.sendTransactionCalls
        const amount = testSendRecipient.amount.satoshi
        findChild(page, "sendReviewButton").clicked()
        tryCompare(alert, "opened", true)
        compare(alert.title, "Use all available funds?")
        compare(alert.message, "You’re preparing to send all available funds (" + testSendRecipient.amount.displayWithUnit + ") from this wallet. Do you want to proceed?")
        compare(review.opened, false)
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls)
        compare(testWalletModel.useMaximumCalls, 0)
        findChild(alert.contentItem, "sendReviewSweepCancelButton").clicked()
        tryCompare(alert, "visible", false)
        compare(review.opened, false)
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls)
        compare(testSendRecipient.amount.satoshi, amount)
        compare(testWalletModel.payment.sendTransactionCalls, calls)
        findChild(page, "sendReviewButton").clicked()
        tryCompare(alert, "opened", true)
        findChild(alert.contentItem, "sendReviewSweepConfirmButton").clicked()
        tryCompare(review, "opened", true)
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls + 1)
        compare(testWalletModel.useMaximumCalls, 0)
        compare(testWalletModel.payment.sendTransactionCalls, calls)
    }

    function test_reviewing_partial_send_opens_review_directly() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        findChild(page, "sendReviewButton").clicked()
        compare(findChild(page, "sendReviewSweepAlert").opened, false)
        tryCompare(findChild(page, "transactionReviewPopup"), "opened", true)
    }

    function test_review_sweep_requires_confirmation_and_keeps_draft_on_cancel() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.payment.currentTransactionSweepsWallet = true
        const calls = testWalletModel.payment.sendTransactionCalls
        const discardCalls = testWalletModel.payment.discardCurrentTransactionCalls
        const alert = findChild(review, "sendSweepAlert")
        findChild(review, "sendTransactionReviewSendButton").clicked()
        tryCompare(alert, "opened", true)
        compare(alert.title, "Send all available funds?")
        compare(alert.message, "This will send all available funds (" + testWalletTransaction.amountAmount.displayWithUnit + ") from this wallet. Once confirmed, the transaction cannot be undone.")
        compare(testWalletModel.payment.sendTransactionCalls, calls)
        findChild(alert.contentItem, "sendSweepCancelButton").clicked()
        tryCompare(alert, "visible", false)
        compare(testWalletModel.payment.sendTransactionCalls, calls)
        compare(testWalletModel.payment.discardCurrentTransactionCalls, discardCalls)
        findChild(review, "sendTransactionReviewSendButton").clicked()
        tryCompare(alert, "opened", true)
        findChild(alert.contentItem, "sendSweepConfirmButton").clicked()
        compare(testWalletModel.payment.sendTransactionCalls, calls + 1)
    }

    function test_review_sweep_alert_closes_when_wallet_changes() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.payment.currentTransactionSweepsWallet = true
        const calls = testWalletModel.payment.sendTransactionCalls
        const alert = findChild(review, "sendSweepAlert")
        findChild(review, "sendTransactionReviewSendButton").clicked()
        tryCompare(alert, "opened", true)
        review.wallet = null
        tryCompare(alert, "visible", false)
        compare(testWalletModel.payment.sendTransactionCalls, calls)
    }

    // A confirmation for one payment draft must not survive the draft being
    // replaced, for example by File > Open URI.
    function test_review_sweep_alert_closes_when_draft_is_replaced() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.sendDraftSweepsWallet = true
        testRecipientsModel.totalAmountSatoshi = 200000000
        const alert = findChild(page, "sendReviewSweepAlert")
        const prepareCalls = testWalletModel.payment.prepareTransactionCalls

        findChild(page, "sendReviewButton").clicked()
        tryCompare(alert, "opened", true)
        testRecipientsModel.totalAmountSatoshi = 10000000
        tryCompare(alert, "visible", false)
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls)

        // Switching off Use maximum is a different draft too.
        testWalletModel.useMaximum()
        findChild(page, "sendReviewButton").clicked()
        tryCompare(alert, "opened", true)
        // A maximum amount following fee estimates is not an edit.
        testRecipientsModel.totalAmountSatoshi = 199990000
        wait(50)
        compare(alert.visible, true)
        testWalletModel.clearMaximum()
        tryCompare(alert, "visible", false)
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls)
    }

    function test_stale_review_sweep_confirmation_is_ignored() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        testWalletModel.sendDraftSweepsWallet = true
        testRecipientsModel.totalAmountSatoshi = 200000000
        const alert = findChild(page, "sendReviewSweepAlert")
        const prepareCalls = testWalletModel.payment.prepareTransactionCalls
        findChild(page, "sendReviewButton").clicked()
        tryCompare(alert, "opened", true)
        const confirmButton = findChild(alert.contentItem, "sendReviewSweepConfirmButton")
        verify(confirmButton !== null)
        testRecipientsModel.totalAmountSatoshi = 10000000
        tryCompare(alert, "visible", false)
        confirmButton.clicked()
        compare(testWalletModel.payment.prepareTransactionCalls, prepareCalls)
        compare(findChild(page, "transactionReviewPopup").opened, false)
    }

    function test_prepare_passphrase_busy_tracks_wallet_transaction_operation() {
        const page = makeVisibleSendPage()
        const prompt = findChild(page, "reviewPassphrasePopup")
        const reviewButton = findChild(page, "sendReviewButton")
        verify(prompt !== null)
        verify(reviewButton !== null)
        try {
            prompt.open()
            tryCompare(prompt, "opened", true)
            compare(prompt.busy, false)
            compare(reviewButton.enabled, true)
            compare(page.paymentRequestReady, false)

            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.PreparingWithPassphrase)
            compare(prompt.busy, true)
            compare(reviewButton.enabled, false)

            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            compare(prompt.busy, false)
            compare(reviewButton.enabled, true)
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            prompt.close()
        }
    }

    function test_send_and_broadcast_busy_track_wallet_transaction_operation() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        const sendButton = findChild(review, "sendTransactionReviewSendButton")
        const saveButton = findChild(review, "sendTransactionReviewSaveButton")
        const prompt = findChild(review, "sendTransactionPassphrasePopup")
        verify(sendButton !== null)
        verify(saveButton !== null)
        verify(prompt !== null)
        try {
            compare(sendButton.enabled, true)
            compare(saveButton.enabled, true)
            compare(prompt.busy, false)

            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.SendingWithPassphrase)
            compare(prompt.busy, true)
            compare(sendButton.enabled, false)
            compare(saveButton.enabled, false)

            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Broadcasting)
            compare(prompt.busy, false)
            compare(sendButton.enabled, false)
            compare(saveButton.enabled, false)

            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            compare(sendButton.enabled, true)
            compare(saveButton.enabled, true)
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
        }
    }

    function test_review_cannot_close_during_send_or_broadcast_and_completes_data() {
        return [
            { tag: "sending", operation: WalletPayment.Sending, imported: false },
            { tag: "broadcasting", operation: WalletPayment.Broadcasting, imported: true },
        ]
    }

    function test_review_cannot_close_during_send_or_broadcast_and_completes(data) {
        const page = makeVisibleSendPage()
        page.width = testCase.width
        page.height = testCase.height
        testWalletModel.manualInputs = true
        testCoinsListModel.toggleCoinSelection(0)
        testWalletModel.payment.currentTransactionIsImportedPsbt = data.imported
        testWalletModel.payment.currentTransactionCanBroadcast = data.imported
        testWalletModel.payment.currentTransactionCanSend = !data.imported
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        tryCompare(popup, "opened", true)
        const reviewHeader = findChild(popup.contentItem, "sendTransactionReviewHeader")
        const closeButton = findChild(popup.contentItem, "sendTransactionReviewCloseButton")
        const sendButton = findChild(popup.contentItem, "sendTransactionReviewSendButton")
        const saveButton = findChild(popup.contentItem, "sendTransactionReviewSaveButton")
        verify(reviewHeader !== null)
        verify(closeButton !== null)
        verify(sendButton !== null)
        verify(saveButton !== null)
        try {
            compare(closeButton.enabled, true)

            testWalletModel.payment.setTransactionOperationForTest(data.operation)
            compare(closeButton.enabled, false)
            compare(sendButton.enabled, false)
            compare(saveButton.enabled, false)

            // Neither Escape nor the header close button (click or direct signal) may dismiss while busy.
            mouseClick(closeButton)
            reviewHeader.closeClicked()
            keyClick(Qt.Key_Escape)
            wait(20)
            compare(popup.opened, true)
            compare(reviewStack.depth, 1)

            // Completing the operation pushes SendComplete; Done preserves unrelated
            // imported-PSBT drafts and finishes with a clean form for matching sends.
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            if (data.imported) {
                testWalletModel.payment.currentTransactionCanBroadcast = false
                testWalletModel.payment.broadcastTransactionFinished(true, testWalletTransaction.txid, "")
            } else {
                testRecipientsModel.clearToFront()
                testWalletModel.clearSelectedCoins()
                testWalletModel.payment.sendTransactionFinished(true, testWalletTransaction.txid, false, "")
            }
            tryCompare(reviewStack, "depth", 2)
            compare(popup.opened, true)
            findChild(reviewStack, "sendResultDoneButton").clicked()
            tryCompare(popup, "opened", false)
            compare(page.manualCoinSelection, data.imported)
            compare(testCoinsListModel.selectedCoinsCount, data.imported ? 1 : 0)
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            if (popup.opened) popup.close()
        }
    }

    function test_imported_psbt_review_and_completion_preserve_send_draft_data() {
        return [
            { tag: "walletCanSign", result: WalletPayment.WalletCanSign, amount: 1500 },
            { tag: "walletCannotSign", result: WalletPayment.WalletCannotSign, amount: 1500 },
            { tag: "exceedsLoadedWalletBalance", result: WalletPayment.WalletCannotSign, amount: 2500000000 },
        ]
    }

    function test_imported_psbt_review_and_completion_preserve_send_draft(data) {
        const page = makeVisibleSendPage()
        page.width = testCase.width
        page.height = testCase.height
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        verify(popup !== null)
        verify(reviewStack !== null)
        try {
            // Pre-existing form draft, Send Max, coin selection, and presentation state.
            testSendRecipient.address.setAddress("bcrt1qolddraft")
            testSendRecipient.amount.satoshi = 50000000
            testWalletModel.manualInputs = true
            testCoinsListModel.toggleCoinSelection(0)
            compare(testCoinsListModel.selectedCoinsCount, 1)
            page.prepareTransactionErrorText = "Keep draft error"

            if (data.tag === "exceedsLoadedWalletBalance") {
                verify(data.amount > testWalletModel.balanceSatoshi)
            }
            page.startPsbtImport(testWalletModel, "file:///tmp/test.psbt")
            compare(testWalletModel.payment.transactionOperation, WalletPayment.ImportingPsbt)
            testWalletModel.payment.completePsbtImportForTest(data.result, "bcrt1qimportedpaid", data.amount)
            tryCompare(popup, "opened", true)
            // Imported PSBT review must never modify the Send draft or coin selection.
            compare(page.recipient.address.address, "bcrt1qolddraft")
            compare(page.recipient.amount.satoshi, 50000000)
            compare(page.manualCoinSelection, true)
            compare(testCoinsListModel.selectedCoinsCount, 1)
            compare(testWalletModel.payment.currentTransaction.reviewedRecipients[0].address, "bcrt1qimportedpaid")

            const actionButton = findChild(popup, "sendTransactionReviewSendButton")
            verify(actionButton !== null)
            actionButton.clicked()
            tryCompare(reviewStack, "depth", 2)

            findChild(reviewStack, "sendResultDoneButton").clicked()
            tryCompare(popup, "opened", false)
            compare(page.recipient.address.address, "bcrt1qolddraft")
            compare(page.recipient.amount.satoshi, 50000000)
            compare(page.manualCoinSelection, true)
            compare(testCoinsListModel.selectedCoinsCount, 1)
            compare(page.prepareTransactionErrorText, "Keep draft error")
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            if (popup.opened) popup.close()
        }
    }

    function test_cancelling_imported_psbt_review_returns_to_untouched_send_draft() {
        const page = makeVisibleSendPage()
        page.width = testCase.width
        page.height = testCase.height
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        try {
            testSendRecipient.address.setAddress("bcrt1qkeepdraft")
            testSendRecipient.amount.satoshi = 50000000
            testWalletModel.manualInputs = true
            testCoinsListModel.toggleCoinSelection(0)

            page.startPsbtImport(testWalletModel, "file:///tmp/test.psbt")
            testWalletModel.payment.completePsbtImportForTest(WalletPayment.WalletCannotSign, "bcrt1qimportedpaid", 1500)
            tryCompare(popup, "opened", true)
            compare(page.recipient.address.address, "bcrt1qkeepdraft")
            compare(page.recipient.amount.satoshi, 50000000)

            const closeButton = findChild(popup.contentItem, "sendTransactionReviewCloseButton")
            verify(closeButton !== null)
            closeButton.clicked()
            tryCompare(popup, "opened", false)
            compare(page.recipient.address.address, "bcrt1qkeepdraft")
            compare(page.recipient.amount.satoshi, 50000000)
            compare(page.manualCoinSelection, true)
            compare(testCoinsListModel.selectedCoinsCount, 1)
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            if (popup.opened) popup.close()
        }
    }

    function test_retry_after_failed_send_or_broadcast_handles_draft_by_origin_data() {
        return [
            { tag: "send", imported: false },
            { tag: "broadcast", imported: true },
        ]
    }

    function test_retry_after_failed_send_or_broadcast_handles_draft_by_origin(data) {
        const page = makeVisibleSendPage()
        page.width = testCase.width
        page.height = testCase.height
        const popup = findChild(page, "transactionReviewPopup")
        const reviewStack = findChild(popup, "sendTransactionReviewStack")
        verify(popup !== null)
        verify(reviewStack !== null)
        try {
            testSendRecipient.address.setAddress("bcrt1qretrysend")
            testSendRecipient.amount.satoshi = 10000
            testWalletModel.manualInputs = true
            testCoinsListModel.toggleCoinSelection(0)
            if (data.imported) {
                page.startPsbtImport(testWalletModel, "file:///tmp/test.psbt")
                testWalletModel.payment.completePsbtImportForTest(WalletPayment.WalletCannotSign, "bcrt1qimportedpaid", 1500)
                testWalletModel.payment.broadcastTransactionResult = false
            } else {
                page.prepareTransactionForReview()
                testWalletModel.payment.sendTransactionResult = false
            }
            tryCompare(popup, "opened", true)
            const prepareCallsBeforeRetry = testWalletModel.payment.prepareTransactionCalls

            const actionButton = findChild(popup, "sendTransactionReviewSendButton")
            verify(actionButton !== null)
            actionButton.clicked()
            wait(20)
            compare(popup.opened, true)
            compare(reviewStack.depth, 1)
            compare(page.recipient.address.address, "bcrt1qretrysend")
            compare(page.recipient.amount.satoshi, 10000)
            compare(testCoinsListModel.selectedCoinsCount, 1)

            // Retry from the same review without re-preparing.
            if (data.imported) {
                testWalletModel.payment.broadcastTransactionResult = true
            } else {
                testWalletModel.payment.sendTransactionResult = true
            }
            actionButton.clicked()
            tryCompare(reviewStack, "depth", 2)
            compare(testWalletModel.payment.prepareTransactionCalls, prepareCallsBeforeRetry)

            findChild(reviewStack, "sendResultDoneButton").clicked()
            tryCompare(popup, "opened", false)
            compare(page.recipient.address.address, data.imported ? "bcrt1qretrysend" : "")
            compare(page.recipient.amount.satoshi, data.imported ? 10000 : 0)
            compare(page.manualCoinSelection, data.imported)
            compare(testCoinsListModel.selectedCoinsCount, data.imported ? 1 : 0)
        } finally {
            testWalletModel.payment.sendTransactionResult = true
            testWalletModel.payment.broadcastTransactionResult = true
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            if (popup.opened) popup.close()
        }
    }

    function test_wallet_switch_during_send_clears_form_on_return() {
        const page = makeVisibleSendPage()
        page.width = testCase.width
        page.height = testCase.height
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        try {
            testSendRecipient.address.setAddress("bcrt1qfirstwallet")
            testSendRecipient.amount.satoshi = 100000000
            testWalletModel.manualInputs = true
            testCoinsListModel.toggleCoinSelection(0)
            compare(testCoinsListModel.selectedCoinsCount, 1)

            page.openTransactionReview()
            tryCompare(popup, "opened", true)
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Sending)

            // Switching to another wallet closes the review.
            page.wallet = testSecondWalletModel
            tryCompare(popup, "visible", false)
            compare(page.manualCoinSelection, false)

            // Wallet A's send completes in the background while wallet B is selected.
            testRecipientsModel.clearToFront()
            testSendRecipient.address.setAddress("")
            testSendRecipient.amount.satoshi = 0
            testWalletModel.clearSelectedCoins()
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            testWalletModel.payment.sendTransactionFinished(true, testWalletTransaction.txid, false, "")

            // Returning to wallet A shows a cleared form ready for a new payment.
            page.wallet = testWalletModel
            compare(page.recipient.address.address, "")
            compare(page.recipient.amount.satoshi, 0)
            compare(page.manualCoinSelection, false)
            compare(testCoinsListModel.selectedCoinsCount, 0)
        } finally {
            testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
            page.wallet = testWalletModel
            if (popup.opened) popup.close()
        }
    }

    // A password prompt authorizes only the transaction it was opened for.
    // Importing another PSBT behind it closes it and rejects a submit.
    function test_send_password_prompt_rejects_replaced_transaction() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        const prompt = findChild(review, "sendTransactionPassphrasePopup")
        const replacement = testSecondWalletModel.payment.currentTransaction
        verify(prompt !== null)
        verify(replacement !== testWalletModel.payment.currentTransaction)
        const reviewed = testWalletModel.payment.currentTransaction
        testWalletModel.payment.sendTransactionResult = false
        testWalletModel.payment.transactionNeedsUnlock = true
        const calls = testWalletModel.payment.sendTransactionWithPassphraseCalls
        try {
            review.commitSend()
            tryCompare(prompt, "opened", true)
            // Signing status updates keep the same transaction object.
            testWalletModel.payment.replaceCurrentTransactionForTest(reviewed)
            wait(50)
            compare(prompt.visible, true)

            testWalletModel.payment.replaceCurrentTransactionForTest(replacement)
            tryCompare(prompt, "visible", false)

            testWalletModel.payment.replaceCurrentTransactionForTest(reviewed)
            review.commitSend()
            tryCompare(prompt, "opened", true)
            prompt.reviewedTransaction = replacement
            prompt.submitted("password")
            compare(testWalletModel.payment.sendTransactionWithPassphraseCalls, calls)
            tryCompare(prompt, "visible", false)

            review.commitSend()
            tryCompare(prompt, "opened", true)
            testWalletModel.payment.sendTransactionResult = true
            prompt.submitted("password")
            compare(testWalletModel.payment.sendTransactionWithPassphraseCalls, calls + 1)
        } finally {
            testWalletModel.payment.replaceCurrentTransactionForTest(reviewed)
            testWalletModel.payment.transactionNeedsUnlock = false
        }
    }

    function test_review_sweep_alert_closes_when_transaction_is_replaced() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        const reviewed = testWalletModel.payment.currentTransaction
        testWalletModel.payment.currentTransactionSweepsWallet = true
        const calls = testWalletModel.payment.sendTransactionCalls
        const alert = findChild(review, "sendSweepAlert")
        try {
            findChild(review, "sendTransactionReviewSendButton").clicked()
            tryCompare(alert, "opened", true)
            testWalletModel.payment.replaceCurrentTransactionForTest(testSecondWalletModel.payment.currentTransaction)
            tryCompare(alert, "visible", false)
            compare(testWalletModel.payment.sendTransactionCalls, calls)
        } finally {
            testWalletModel.payment.replaceCurrentTransactionForTest(reviewed)
        }
    }

    function test_review_subset_sends_without_sweep_alert() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem)
        const calls = testWalletModel.payment.sendTransactionCalls
        findChild(review, "sendTransactionReviewSendButton").clicked()
        compare(findChild(review, "sendSweepAlert").opened, false)
        compare(testWalletModel.payment.sendTransactionCalls, calls + 1)
    }

    function test_maximum_label_tracks_selection_and_no_fee_checkbox() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        page.visible = true
        compare(findChild(page, "sendDeductFeeCheckbox"), null)
        const maximum = findChild(page, "sendUseMaximumButton")
        const status = findChild(page, "sendAmountStatusText")
        compare(maximum.text, "Use maximum")
        compare(maximum.enabled, true)
        compare(status.visible, false)
        maximum.clicked()
        compare(maximum.enabled, false)
        compare(status.text, "Sending maximum available")
        compare(status.visible, true)
        testSendRecipient.amount.satoshi = 1000
        compare(maximum.enabled, true)
        compare(status.visible, false)
        testCoinsListModel.toggleCoinSelection(0)
        compare(maximum.text, "Use maximum from selected coins")
        maximum.clicked()
        compare(maximum.enabled, false)
        compare(status.text, "Sending maximum from selected coins")
        testWalletModel.clearSelectedCoins()
        compare(maximum.enabled, true)
        compare(status.visible, false)
    }

    function test_coin_selection_body_fits_small_window_with_large_text() {
        const window = testCase.Window.window
        const originalHeight = window.height
        const originalScale = Theme.textScale
        window.height = 720
        Theme.textScale = 1.3
        try {
            const page = createTemporaryObject(sendComponent, window.contentItem, {width: 1000, height: 720})
            const popup = findChild(page, "coinSelectionPopup")
            popup.open()
            tryCompare(popup, "opened", true)
            verify(waitForRendering(popup.contentItem))
            const body = findChild(popup.contentItem, "coinSelectionBodyScroll")
            const footer = findChild(popup.contentItem, "coinSelectionDoneButton")
            verify(body.y + body.height <= footer.mapToItem(popup.contentItem, 0, 0).y)
            verify(findChild(body, "sendCoinsList").height >= body.availableHeight)
            popup.close()
        } finally {
            window.height = originalHeight
            Theme.textScale = originalScale
        }
    }

    function test_coin_selection_cancel_and_apply() {
        testSendRecipient.amount.satoshi = 0
        testWalletModel.feeEstimatePending = true
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        const popup = findChild(page, "coinSelectionPopup")
        popup.open(); tryCompare(popup, "opened", true)
        const apply = findChild(popup.contentItem, "coinSelectionDoneButton")
        compare(apply.enabled, false)
        testCoinsListModel.toggleCoinSelection(0)
        tryCompare(apply, "enabled", true)
        popup.close(); tryCompare(popup, "visible", false)
        compare(testCoinsListModel.selectedCoinsCount, 0)
        popup.open(); tryCompare(popup, "opened", true)
        testCoinsListModel.toggleCoinSelection(0)
        apply.clicked(); tryCompare(popup, "visible", false)
        compare(testCoinsListModel.selectedCoinsCount, 1)
        popup.open(); tryCompare(popup, "opened", true)
        testCoinsListModel.toggleCoinSelection(1)
        popup.close(); tryCompare(popup, "visible", false)
        compare(testCoinsListModel.selectedCoinsCount, 1)
    }

    function test_review_popup_keeps_keyboard_focus_off_send_form() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        const addressInput = findChild(page, "sendAddressInput")
        const reviewButton = findChild(page, "sendReviewButton")
        const originalAddress = addressInput.text
        reviewButton.forceActiveFocus()
        keyClick(Qt.Key_Space)

        const popup = findChild(page, "transactionReviewPopup")
        tryCompare(popup, "opened", true)
        const closeButton = findChild(popup.contentItem, "sendTransactionReviewCloseButton")
        tryCompare(closeButton, "activeFocus", true)
        for (let i = 0; i < 4; ++i) {
            keyClick(Qt.Key_Tab)
            let focusItem = testCase.Window.window.activeFocusItem
            let insideReview = false
            while (focusItem) {
                if (focusItem === popup.contentItem) insideReview = true
                focusItem = focusItem.parent
            }
            verify(insideReview)
        }
        keyClick(Qt.Key_A, Qt.ControlModifier)
        keyClick("x")
        compare(addressInput.text, originalAddress)

        keyClick(Qt.Key_Escape)
        tryCompare(popup, "opened", false)
        tryCompare(reviewButton, "activeFocus", true)
    }

    function test_fast_send_completion_before_popup_open_gets_done_focus() {
        // The completion must arrive while the popup's enter transition runs.
        Theme.motion.mode = "full"
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        page.width = testCase.width
        page.height = testCase.height
        page.visible = true
        page.openTransactionReview()
        const popup = findChild(page, "transactionReviewPopup")
        const stack = popup.contentItem
        compare(popup.opened, false)
        verify(stack.currentItem !== null)
        stack.currentItem.transactionSent("fast-completion")
        tryVerify(function() { return stack.currentItem && stack.currentItem.objectName === "sendCompletePage" })
        tryCompare(popup, "opened", true)
        const done = findChild(stack.currentItem, "sendResultDoneButton")
        verify(done !== null)
        tryCompare(done, "activeFocus", true)
        keyClick(Qt.Key_Space)
        tryCompare(popup, "visible", false)
    }

    function test_locked_coin_confirmation_uses_identity_after_refresh() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, {width: 1000, height: 900})
        const popup = findChild(page, "coinSelectionPopup")
        popup.open()
        tryCompare(popup, "opened", true)
        tryVerify(function() { return findChild(popup.contentItem, "coinSelectionItem_2") !== null })
        findChild(popup.contentItem, "coinSelectionItem_2").clicked()
        const alert = findChild(page, "lockedCoinSelectionAlert")
        tryCompare(alert, "opened", true)

        testCoinsListModel.prependCoinForTest()
        findChild(alert.contentItem, "lockedCoinSelectionConfirmButton").clicked()
        compare(testCoinsListModel.isCoinSelected("coin-3"), true)
        compare(testCoinsListModel.isCoinSelected("new-coin"), false)

        tryCompare(alert, "visible", false)
        testCoinsListModel.toggleCoinSelectionById("coin-3")
        findChild(popup.contentItem, "coinSelectionItem_3").clicked()
        tryCompare(alert, "opened", true)
        testCoinsListModel.removeCoinForTest("coin-3")
        findChild(alert.contentItem, "lockedCoinSelectionConfirmButton").clicked()
        compare(testCoinsListModel.isCoinSelected("new-coin"), false)
        compare(findChild(popup.contentItem, "sendCoinsList").errorText,
                "This coin is no longer available. Try again.")
        popup.close()
    }

    function test_review_resets_scroll_and_prevents_header_bleed() {
        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem, { width: 900, height: 360 })
        verify(review !== null)
        verify(waitForRendering(review))

        const header = findChild(review, "sendTransactionReviewHeader")
        verify(header !== null)
        verify(header.z >= 1)
        verify(header.background !== null)
        compare(header.background.color, Theme.color.background)

        const scroll = findChild(review, "sendTransactionReviewScrollView")
        verify(scroll !== null)
        const flickable = scroll.contentItem
        verify(flickable !== null)
        verify(flickable.contentHeight > flickable.height)

        flickable.contentY = 120
        compare(flickable.contentY, 120)

        review.visible = false
        review.visible = true
        compare(flickable.contentY, 0)

        const reviewed = testWalletModel.payment.currentTransaction
        try {
            flickable.contentY = 120
            compare(flickable.contentY, 120)
            testWalletModel.payment.replaceCurrentTransactionForTest(testSecondWalletModel.payment.currentTransaction)
            compare(flickable.contentY, 0)
        } finally {
            testWalletModel.payment.replaceCurrentTransactionForTest(reviewed)
        }
    }

    function test_coins_list_keeps_horizontal_gap_between_details_and_amount() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem, { width: 900, height: 700 })
        verify(page !== null)
        const popup = findChild(page, "coinSelectionPopup")
        verify(popup !== null)
        popup.open()
        tryCompare(popup, "opened", true)
        const coinsList = findChild(popup.contentItem, "sendCoinsList")
        verify(coinsList !== null)
        tryVerify(function() { return findChild(coinsList, "coinTrailingRow") !== null })
        const details = findChild(coinsList, "coinDetailsColumn")
        const trailing = findChild(coinsList, "coinTrailingRow")
        verify(details !== null)
        verify(trailing !== null)
        verify(trailing.x - (details.x + details.width) >= Theme.space.m)
        popup.close()
    }

    function test_rejected_incoming_request_names_its_source() {
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        verify(sendPage !== null)

        page.applyPaymentRequest("bitcoin://bcrt1qreviewaddress", "command line")
        verify(sendPage.paymentRequestError.indexOf("Payment request from command line rejected: ") === 0,
               sendPage.paymentRequestError)
        verify(sendPage.paymentRequestError.indexOf("bitcoin://") >= 0, sendPage.paymentRequestError)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
    }

    function test_send_incoming_payment_request_interrupted_when_wallet_leaves_before_delivery() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: true})
        verify(page !== null)

        const uri = "bitcoin:bcrt1qdeferredaddress"
        claimRequest(uri)
        page.wallet = null
        page.applyPaymentRequest(uri, "command line")
        compare(findChild(page, "sendPaymentRequestReviewPopup").visible, false)

        compare(paymentUriHandler.deliveryInFlight, false)
        compare(paymentUriHandler.hasPendingRequest, true)
        wait(0)
        compare(paymentUriHandler.hasPendingRequest, true)
        compare(testSendRecipient.address.address, "bcrt1qsendtoaddress")
    }

    function test_send_clipboard_payment_request_reports_no_outcome() {
        testSendRecipient.address.setAddress("")
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: true})
        verify(page !== null)
        const sendPage = findChild(page, "walletSendPage")
        const popup = findChild(page, "sendPaymentUriOverwritePopup")
        paymentUriHandler.queueForTest("bitcoin:bcrt1qqueuedaddress")

        sendPage.handlePaymentUriPaste("bitcoin:bcrt1qclipboardaddress", "address")
        compare(testSendRecipient.address.address, "bcrt1qclipboardaddress")
        sendPage.handlePaymentUriPaste("not a payment request", "address")
        sendPage.handlePaymentUriPaste("bitcoin:bcrt1qotheraddress", "label")
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendPaymentUriOverwriteCancelButton").clicked()
        tryCompare(popup, "opened", false)

        compare(paymentUriHandler.hasPendingRequest, true)
        compare(paymentUriHandler.pendingRequest(), "bitcoin:bcrt1qqueuedaddress")
    }

    function test_review_shows_the_amount_a_request_without_one_keeps() {
        testSendRecipient.amount.satoshi = 10000000
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress", "command line")
        tryCompare(review, "opened", true)
        compare(review.keptAmountSatoshi, 10000000)
        const amountText = findChild(review, "paymentRequestReviewAmount").text
        verify(amountText.indexOf("Not specified, keeps") === 0, amountText)
        verify(amountText.indexOf("0.10000000") >= 0, amountText)
        findChild(review, "paymentRequestReviewApplyButton").clicked()
        tryCompare(review, "opened", false)
        compare(testSendRecipient.amount.satoshi, 10000000)

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress?amount=0.02", "command line")
        tryCompare(review, "opened", true)
        compare(review.keptAmountSatoshi, 0)
        compare(findChild(review, "paymentRequestReviewAmount").text.indexOf("Not specified"), -1)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
    }

    function test_review_says_a_request_without_amount_keeps_use_maximum() {
        testSendRecipient.amount.satoshi = 0
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)
        testWalletModel.useMaximum()

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress", "command line")
        tryCompare(review, "opened", true)
        compare(review.keepsMaximum, true)
        const amountText = findChild(review, "paymentRequestReviewAmount")
        compare(amountText.text, "Not specified, keeps the maximum amount")
        verify(amountText.parent.visible)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
    }

    function test_review_warns_that_an_amount_turns_off_use_maximum() {
        testSendRecipient.address.setAddress("bcrt1qkeptaddress")
        testSendRecipient.label = ""
        testSendRecipient.paymentRequestLabel = ""
        testSendRecipient.message = ""
        testSendRecipient.amount.satoshi = 0
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)
        testWalletModel.useMaximum()

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress?amount=0.02", "command line")
        tryCompare(review, "opened", true)
        compare(review.replacesValues, true)
        findChild(review, "paymentRequestReviewApplyButton").clicked()
        tryCompare(review, "opened", false)
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testWalletModel.maximumRecipient, null)
    }

    function test_request_for_the_maximum_amount_turns_off_use_maximum() {
        testSendRecipient.address.setAddress("bcrt1qkeptaddress")
        testSendRecipient.label = ""
        testSendRecipient.paymentRequestLabel = ""
        testSendRecipient.message = ""
        testSendRecipient.amount.satoshi = 2000000
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)
        testWalletModel.useMaximum()
        compare(testWalletModel.maximumRecipient, testSendRecipient)

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress?amount=0.02", "command line")
        tryCompare(review, "opened", true)
        compare(review.replacesValues, true)
        findChild(review, "paymentRequestReviewApplyButton").clicked()
        tryCompare(review, "opened", false)
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testWalletModel.maximumRecipient, null)
    }

    function test_request_amount_keeps_use_maximum_on_another_recipient() {
        testSendRecipient.address.setAddress("")
        testSendRecipient.label = ""
        testSendRecipient.paymentRequestLabel = ""
        testSendRecipient.message = ""
        testSendRecipient.amount.satoshi = 0
        const otherRecipient = testSecondWalletModel.recipients.current
        testRecipientsModel.setCurrent(otherRecipient)
        testWalletModel.useMaximum()
        testRecipientsModel.setCurrent(testSendRecipient)
        compare(testWalletModel.maximumRecipient, otherRecipient)
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        verify(review !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qkeptaddress?amount=0.02", "command line")
        tryCompare(review, "opened", true)
        findChild(review, "paymentRequestReviewApplyButton").clicked()
        tryCompare(review, "opened", false)
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testWalletModel.maximumRecipient, otherRecipient)
    }

    function test_pasted_request_for_the_maximum_amount_turns_off_use_maximum() {
        testSendRecipient.address.setAddress("")
        testSendRecipient.label = ""
        testSendRecipient.paymentRequestLabel = ""
        testSendRecipient.message = ""
        testSendRecipient.amount.satoshi = 2000000
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        testWalletModel.useMaximum()
        compare(testWalletModel.maximumRecipient, testSendRecipient)

        sendPage.handlePaymentUriPaste("bitcoin:bcrt1qkeptaddress?amount=0.02", "address")
        const popup = findChild(page, "sendPaymentUriOverwritePopup")
        tryCompare(popup, "opened", true)
        findChild(popup.contentItem, "sendPaymentUriOverwriteConfirmButton").clicked()
        tryCompare(popup, "opened", false)
        compare(testSendRecipient.address.address, "bcrt1qkeptaddress")
        compare(testSendRecipient.amount.satoshi, 2000000)
        compare(testWalletModel.maximumRecipient, null)
    }

    function test_psbt_import_does_not_open_during_review() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(review !== null)
        verify(psbtDialog !== null)

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress?label=Alice", "command line")
        tryCompare(review, "opened", true)

        page.openPsbtFileImport()
        wait(50)
        compare(psbtDialog.targetWallet, null)
        compare(review.opened, true)
        findChild(review, "paymentRequestReviewDiscardButton").clicked()
        tryCompare(review, "opened", false)
    }

    function test_transaction_review_holds_a_request_until_it_closes() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")
        const transactionReview = findChild(page, "transactionReviewPopup")
        verify(transactionReview !== null)

        // The form is taken between the claim and presentation.
        const uri = "bitcoin:bcrt1qreviewaddress"
        claimRequest(uri)
        page.openTransactionReview()
        tryCompare(transactionReview, "opened", true)
        page.applyPaymentRequest(uri, "command line")
        tryCompare(paymentUriHandler, "deliveryInFlight", false)
        compare(paymentUriHandler.hasPendingRequest, true)
        compare(review.opened, false)
        compare(page.paymentRequestReady, false)

        transactionReview.close()
        tryCompare(transactionReview, "opened", false)
        compare(page.paymentRequestReady, true)
    }

    function test_async_psbt_import_holds_a_request_until_it_finishes() {
        const page = makeVisibleSendPage()
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        const transactionReview = findChild(page, "transactionReviewPopup")
        verify(psbtDialog !== null)
        verify(transactionReview !== null)

        compare(page.paymentRequestReady, true)
        page.openPsbtFileImport()
        tryCompare(psbtDialog, "visible", true)
        compare(page.paymentRequestReady, false)

        psbtDialog.selectAndAccept("file:///tmp/delayed.psbt")
        tryCompare(psbtDialog, "visible", false)
        compare(testWalletModel.payment.transactionOperation, WalletPayment.ImportingPsbt)
        compare(page.psbtImportPending, true)
        compare(page.paymentRequestReady, false)

        testWalletModel.payment.psbtImportFinished(WalletPayment.WalletCanSign)
        compare(testWalletModel.payment.transactionOperation, WalletPayment.Idle)
        compare(page.psbtImportPending, false)
        tryCompare(transactionReview, "opened", true)
        compare(page.paymentRequestReady, false)

        transactionReview.close()
        tryCompare(transactionReview, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function holdsRequestUntilClosed(alertName) {
        const page = makeVisibleSendPage()
        const alert = findChild(page, alertName)
        verify(alert !== null)

        alert.open()
        tryCompare(alert, "opened", true)
        compare(page.paymentRequestReady, false)

        alert.close()
        tryCompare(alert, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_unsupported_psbt_alert_holds_a_request_until_it_closes() {
        holdsRequestUntilClosed("unsupportedPsbtPopup")
    }

    function test_known_psbt_alert_holds_a_request_until_it_closes() {
        holdsRequestUntilClosed("knownPsbtTxPopup")
    }

    function test_review_closed_after_an_interruption_releases_the_form() {
        const page = makeVisibleSendPage()
        const review = findChild(page, "sendPaymentRequestReviewPopup")

        page.applyPaymentRequest("bitcoin:bcrt1qreviewaddress", "command line")
        tryCompare(review, "opened", true)
        page.visible = false
        page.visible = true
        compare(page.paymentRequestReady, false)

        review.close()
        tryCompare(review, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_coin_selection_holds_a_request_until_it_closes() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "coinSelectionPopup")

        popup.open()
        tryCompare(popup, "opened", true)
        compare(page.paymentRequestReady, false)

        popup.close()
        tryCompare(popup, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_sweep_and_password_prompts_hold_a_request_until_they_close() {
        const page = makeVisibleSendPage()
        const prompts = [findChild(page, "sendReviewSweepAlert"), findChild(page, "reviewPassphrasePopup")]

        for (const prompt of prompts) {
            verify(prompt !== null)
            prompt.open()
            tryCompare(prompt, "opened", true)
            compare(page.paymentRequestReady, false)

            prompt.close()
            tryCompare(prompt, "visible", false)
            compare(page.paymentRequestReady, true)
        }
    }

    function test_clipboard_confirmation_releases_the_form_when_it_closes() {
        testSendRecipient.label = "existing label"
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const popup = findChild(page, "sendPaymentUriOverwritePopup")

        sendPage.handlePaymentUriPaste("bitcoin:bcrt1qotheraddress?message=Other", "label")
        tryCompare(popup, "opened", true)
        compare(page.paymentRequestReady, false)

        findChild(popup.contentItem, "sendPaymentUriOverwriteCancelButton").clicked()
        tryCompare(popup, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_deferred_uri_importer_opens_when_shown_without_ready_glitch() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: false})
        verify(page !== null)
        const importPopup = findChild(page, "sendUriImportPopup")
        verify(importPopup !== null)

        page.push(subpageComponent, {}, StackView.Immediate)
        compare(page.depth, 2)
        compare(page.paymentRequestReady, false)

        let becameReadyDuringTransition = false
        let aboutToShowCount = 0
        let openedCount = 0
        page.paymentRequestReadyChanged.connect(function() {
            if (page.paymentRequestReady) becameReadyDuringTransition = true
        })
        importPopup.aboutToShow.connect(function() { ++aboutToShowCount })
        importPopup.openedChanged.connect(function() {
            if (importPopup.opened) ++openedCount
        })

        page.openPaymentRequestImport()
        compare(page.depth, 1)
        compare(page.pendingImporter, SendCreate.UriImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)
        compare(importPopup.visible, false)
        compare(aboutToShowCount, 0)

        page.visible = true
        tryCompare(importPopup, "opened", true)
        compare(aboutToShowCount, 1)
        compare(openedCount, 1)
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)

        importPopup.close()
        tryCompare(importPopup, "visible", false)
        compare(page.paymentRequestReady, true)
    }

    function test_deferred_psbt_importer_opens_when_shown_without_ready_glitch() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: false})
        verify(page !== null)
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(psbtDialog !== null)

        page.push(subpageComponent, {}, StackView.Immediate)
        compare(page.depth, 2)
        compare(page.paymentRequestReady, false)

        let becameReadyDuringTransition = false
        const openCallsBefore = psbtDialog.openCalls
        page.paymentRequestReadyChanged.connect(function() {
            if (page.paymentRequestReady) becameReadyDuringTransition = true
        })

        page.openPsbtFileImport()
        compare(page.depth, 1)
        compare(page.pendingImporter, SendCreate.PsbtImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)
        compare(psbtDialog.visible, false)
        compare(psbtDialog.openCalls, openCallsBefore)

        page.visible = true
        compare(psbtDialog.visible, true)
        compare(psbtDialog.openCalls, openCallsBefore + 1)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)

        psbtDialog.close()
        compare(psbtDialog.visible, false)
        compare(page.paymentRequestReady, true)
    }

    function test_importer_from_subpage_while_visible_opens_once_without_ready_glitch() {
        const page = makeVisibleSendPage()
        const importPopup = findChild(page, "sendUriImportPopup")
        const uriInput = findChild(importPopup.contentItem, "sendUriImportInput")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(importPopup !== null)
        verify(uriInput !== null)
        verify(psbtDialog !== null)

        let becameReadyDuringTransition = false
        let aboutToShowCount = 0
        let openedCount = 0
        page.paymentRequestReadyChanged.connect(function() {
            if (page.paymentRequestReady) becameReadyDuringTransition = true
        })
        importPopup.aboutToShow.connect(function() {
            ++aboutToShowCount
            uriInput.text = "bitcoin:bcrt1qsentinel"
        })
        importPopup.openedChanged.connect(function() {
            if (importPopup.opened) ++openedCount
        })

        // Starting at depth > 1 while visible fires onImporterHostReadyChanged
        // during returnToSendForm() before requestImporter() calls
        // openPendingImporter(); the dialog must open once with no ready glitch.
        page.push(subpageComponent, {}, StackView.Immediate)
        compare(page.depth, 2)
        compare(page.paymentRequestReady, false)
        compare(page.importerHostReady, false)
        becameReadyDuringTransition = false

        page.openPaymentRequestImport()
        tryCompare(importPopup, "opened", true)
        compare(page.depth, 1)
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)
        compare(aboutToShowCount, 1)
        compare(openedCount, 1)
        compare(uriInput.text, "bitcoin:bcrt1qsentinel")

        importPopup.close()
        tryCompare(importPopup, "visible", false)
        compare(page.paymentRequestReady, true)

        page.push(subpageComponent, {}, StackView.Immediate)
        compare(page.depth, 2)
        compare(page.paymentRequestReady, false)
        compare(page.importerHostReady, false)
        becameReadyDuringTransition = false
        const openCallsBefore = psbtDialog.openCalls

        page.openPsbtFileImport()
        compare(page.depth, 1)
        compare(psbtDialog.visible, true)
        compare(psbtDialog.openCalls, openCallsBefore + 1)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)
        compare(becameReadyDuringTransition, false)

        psbtDialog.close()
        compare(psbtDialog.visible, false)
        compare(page.paymentRequestReady, true)
    }

    function test_open_importer_guards_against_stacking_and_resetting_text() {
        const page = makeVisibleSendPage()
        const sendPage = findChild(page, "walletSendPage")
        const importPopup = findChild(page, "sendUriImportPopup")
        const uriInput = findChild(importPopup.contentItem, "sendUriImportInput")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(sendPage !== null)
        verify(importPopup !== null)
        verify(uriInput !== null)
        verify(psbtDialog !== null)

        let aboutToShowCount = 0
        importPopup.aboutToShow.connect(function() { ++aboutToShowCount })
        const psbtOpenCallsBefore = psbtDialog.openCalls

        // Requesting PSBT or URI again while the URI importer is open must not
        // stack the PSBT dialog, reopen the popup, or reset entered text.
        page.openPaymentRequestImport()
        tryCompare(importPopup, "opened", true)
        compare(aboutToShowCount, 1)
        uriInput.text = "bitcoin:bcrt1qdraft?amount=0.05"

        page.openPsbtFileImport()
        compare(psbtDialog.visible, false)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore)
        compare(psbtDialog.targetWallet, null)
        compare(importPopup.visible, true)
        compare(importPopup.opened, true)
        compare(uriInput.text, "bitcoin:bcrt1qdraft?amount=0.05")
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)

        page.openPaymentRequestImport()
        sendPage.openPaymentRequestImport()
        sendPage.openPsbtFileImport()
        compare(psbtDialog.visible, false)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore)
        compare(importPopup.visible, true)
        compare(importPopup.opened, true)
        compare(aboutToShowCount, 1)
        compare(uriInput.text, "bitcoin:bcrt1qdraft?amount=0.05")
        compare(page.pendingImporter, SendCreate.NoImport)

        importPopup.close()
        tryCompare(importPopup, "visible", false)
        compare(psbtDialog.visible, false)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore)
        compare(page.paymentRequestReady, true)

        // Requesting URI or PSBT again while the PSBT importer is open must not
        // stack the URI popup or re-open the PSBT file dialog.
        page.openPsbtFileImport()
        compare(psbtDialog.visible, true)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore + 1)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.paymentRequestReady, false)

        page.openPaymentRequestImport()
        compare(importPopup.visible, false)
        compare(aboutToShowCount, 1)
        compare(psbtDialog.visible, true)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore + 1)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.pendingImporter, SendCreate.NoImport)
        compare(page.paymentRequestReady, false)

        page.openPsbtFileImport()
        sendPage.openPaymentRequestImport()
        sendPage.openPsbtFileImport()
        compare(importPopup.visible, false)
        compare(aboutToShowCount, 1)
        compare(psbtDialog.visible, true)
        compare(psbtDialog.openCalls, psbtOpenCallsBefore + 1)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.pendingImporter, SendCreate.NoImport)

        psbtDialog.close()
        compare(psbtDialog.visible, false)
        compare(importPopup.visible, false)
        compare(aboutToShowCount, 1)
        compare(page.paymentRequestReady, true)
    }

    function test_hiding_send_cancels_open_and_pending_importers() {
        const page = makeVisibleSendPage()
        const importPopup = findChild(page, "sendUriImportPopup")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(importPopup !== null)
        verify(psbtDialog !== null)

        page.openPaymentRequestImport()
        tryCompare(importPopup, "opened", true)
        compare(page.paymentRequestReady, false)
        page.visible = false
        tryCompare(importPopup, "visible", false)
        compare(page.pendingImporter, SendCreate.NoImport)
        page.visible = true
        compare(importPopup.visible, false)
        compare(page.paymentRequestReady, true)

        page.openPsbtFileImport()
        compare(psbtDialog.visible, true)
        compare(psbtDialog.targetWallet, testWalletModel)
        compare(page.paymentRequestReady, false)
        page.visible = false
        compare(psbtDialog.visible, false)
        compare(psbtDialog.targetWallet, null)
        compare(page.pendingImporter, SendCreate.NoImport)
        page.visible = true
        compare(psbtDialog.visible, false)
        compare(page.paymentRequestReady, true)
    }

    function test_wallet_change_cancels_pending_and_open_importers() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: false})
        verify(page !== null)
        const importPopup = findChild(page, "sendUriImportPopup")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(importPopup !== null)
        verify(psbtDialog !== null)

        // Switching wallets while Send is hidden drops a pending URI importer.
        page.openPaymentRequestImport()
        compare(page.pendingImporter, SendCreate.UriImport)
        compare(page.paymentRequestReady, false)
        page.wallet = testSecondWalletModel
        compare(page.pendingImporter, SendCreate.NoImport)
        page.visible = true
        compare(importPopup.visible, false)
        compare(page.paymentRequestReady, true)

        // Switching wallets while Send is hidden drops a pending PSBT importer.
        page.visible = false
        page.openPsbtFileImport()
        compare(page.pendingImporter, SendCreate.PsbtImport)
        page.wallet = testWalletModel
        compare(page.pendingImporter, SendCreate.NoImport)
        page.visible = true
        compare(psbtDialog.visible, false)
        compare(psbtDialog.targetWallet, null)

        // Switching wallets while an importer is open closes it and clears its target wallet.
        page.openPsbtFileImport()
        compare(psbtDialog.visible, true)
        compare(psbtDialog.targetWallet, testWalletModel)
        page.wallet = testSecondWalletModel
        compare(psbtDialog.visible, false)
        compare(psbtDialog.targetWallet, null)

        page.openPaymentRequestImport()
        tryCompare(importPopup, "opened", true)
        page.wallet = null
        tryCompare(importPopup, "visible", false)
        compare(page.pendingImporter, SendCreate.NoImport)

        // Requests with no wallet do not queue a pending importer.
        page.openPaymentRequestImport()
        page.openPsbtFileImport()
        compare(page.pendingImporter, SendCreate.NoImport)
    }

    function test_later_pending_importer_replaces_earlier_while_hidden() {
        const page = createTemporaryObject(sendComponent, testCase.Window.window.contentItem,
            {width: testCase.width, height: testCase.height, visible: false})
        verify(page !== null)
        const importPopup = findChild(page, "sendUriImportPopup")
        const psbtDialog = findChild(page, "sendPsbtOpenDialog")
        verify(importPopup !== null)
        verify(psbtDialog !== null)

        page.openPaymentRequestImport()
        compare(page.pendingImporter, SendCreate.UriImport)
        page.openPsbtFileImport()
        compare(page.pendingImporter, SendCreate.PsbtImport)
        compare(page.paymentRequestReady, false)

        page.visible = true
        compare(psbtDialog.visible, true)
        compare(importPopup.visible, false)
        compare(page.pendingImporter, SendCreate.NoImport)

        psbtDialog.close()
        compare(page.paymentRequestReady, true)
    }

    function test_large_recipient_list_bounds_live_delegates_and_reaches_last_row() {
        const recipients = []
        for (let i = 0; i < 150; ++i) {
            recipients.push({
                address: "bcrt1qrecipient" + i,
                formattedAddress: "bcrt1qrecipient" + i,
                label: "Recipient " + i,
                amount: "0.00010000 BTC",
                hasPaymentRequest: false,
                scriptHex: ""
            })
        }
        testWalletTransaction.reviewedRecipients = recipients

        const review = createTemporaryObject(reviewComponent, testCase.Window.window.contentItem,
            {width: 900, height: 800, visible: true})
        verify(review !== null)
        const list = findChild(review, "sendTransactionReviewRecipientList")
        verify(list !== null)
        tryVerify(function() { return list.count === 150 && list.height > 0 && list.height <= list.maxViewportHeight })
        tryVerify(function() {
            const first = findChild(list, "sendTransactionReviewRecipient0")
            return first !== null && first.height > 0
        })

        function countLiveDelegates() {
            let count = 0
            for (let i = 0; i < 150; ++i) {
                if (findChild(list, "sendTransactionReviewRecipient" + i) !== null) {
                    count += 1
                }
            }
            return count
        }

        const initialDelegates = countLiveDelegates()
        verify(initialDelegates > 0 && initialDelegates < 30,
               "Expected bounded delegates (<30), got " + initialDelegates)
        compare(findChild(list, "sendTransactionReviewRecipient149"), null)

        list.positionViewAtIndex(149, ListView.End)
        tryVerify(function() {
            const last = findChild(list, "sendTransactionReviewRecipient149")
            return last !== null && last.height > 0
        })
        const lastRow = findChild(list, "sendTransactionReviewRecipient149")
        compare(findChild(lastRow, "sendTransactionReviewRecipient149Title").text, "Recipient 149")
        compare(findChild(lastRow, "sendTransactionReviewRecipient149Amount").text, "0.00010000 BTC")

        const finalDelegates = countLiveDelegates()
        verify(finalDelegates > 0 && finalDelegates < 30,
               "Expected bounded delegates after scrolling (<30), got " + finalDelegates)
    }

    function test_script_inspection_and_copy_for_non_address_and_mixed_data_outputs() {
        const longScriptA = "6a" + "ab".repeat(160)
        const zeroOpReturn = "6a04deadbeef"
        testWalletTransaction.reviewedRecipients = [{
            address: "",
            formattedAddress: longScriptA.slice(0, 256) + "…",
            label: "Unspendable (OP_RETURN)",
            amount: "0.00000500 BTC",
            hasPaymentRequest: false,
            scriptHex: longScriptA
        }]
        testWalletTransaction.walletOwnedOutputs = [{
            address: "bcrt1quncertainwallet",
            formattedAddress: "bcrt1quncertainwallet",
            label: "",
            amount: "0.05000000 BTC",
            hasPaymentRequest: false,
            scriptHex: ""
        }]
        testWalletTransaction.dataOutputs = [{
            address: "",
            formattedAddress: zeroOpReturn,
            label: "Unspendable (OP_RETURN)",
            amount: "0.00000000 BTC",
            hasPaymentRequest: false,
            scriptHex: zeroOpReturn
        }]

        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const ownedSection = findChild(popup.contentItem, "sendTransactionReviewWalletOwnedOutputs")
        verify(ownedSection !== null)
        compare(ownedSection.visible, true)
        tryVerify(function() {
            const row = findChild(ownedSection, "sendTransactionReviewWalletOwned0")
            return row !== null && row.height > 0
        })
        compare(findChild(ownedSection, "sendTransactionReviewWalletOwned0Title").text, "Your wallet")

        const dataSection = findChild(popup.contentItem, "sendTransactionReviewDataOutputs")
        verify(dataSection !== null)
        compare(dataSection.visible, true)
        tryVerify(function() {
            const row = findChild(dataSection, "sendTransactionReviewDataOutput0")
            return row !== null && row.height > 0
        })

        tryVerify(function() {
            const btn = findChild(popup.contentItem, "sendTransactionReviewRecipient0CopyScriptButton")
            return btn !== null
        })
        const copyBtn = findChild(popup.contentItem, "sendTransactionReviewRecipient0CopyScriptButton")
        copyBtn.clicked()
        compare(Clipboard.currentText, longScriptA)

        const inspectBtn = findChild(popup.contentItem, "sendTransactionReviewRecipient0InspectScriptButton")
        verify(inspectBtn !== null)
        inspectBtn.clicked()
        const scriptPopup = findChild(popup.contentItem, "sendTransactionReviewScriptPopup")
        verify(scriptPopup !== null)
        tryCompare(scriptPopup, "opened", true)
        compare(findChild(scriptPopup.contentItem, "sendTransactionReviewScriptText").text, longScriptA)
        Clipboard.currentText = ""
        findChild(scriptPopup.contentItem, "sendTransactionReviewScriptCopyButton").clicked()
        compare(Clipboard.currentText, longScriptA)
        findChild(scriptPopup.contentItem, "sendTransactionReviewScriptCloseButton").clicked()
        tryCompare(scriptPopup, "opened", false)

        const dataInspectBtn = findChild(dataSection, "sendTransactionReviewDataOutput0InspectScriptButton")
        verify(dataInspectBtn !== null)
        dataInspectBtn.clicked()
        tryCompare(scriptPopup, "opened", true)
        compare(findChild(scriptPopup.contentItem, "sendTransactionReviewScriptText").text, zeroOpReturn)
        findChild(scriptPopup.contentItem, "sendTransactionReviewScriptCloseButton").clicked()
        tryCompare(scriptPopup, "opened", false)
    }

    function test_edit_button_visibility_and_busy_gating() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = false
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const editButton = findChild(popup.contentItem, "sendTransactionReviewEditButton")
        verify(editButton !== null)
        compare(editButton.visible, false)

        testWalletModel.payment.currentTransactionCanEdit = true
        tryCompare(editButton, "visible", true)
        compare(editButton.enabled, true)

        testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Sending)
        tryCompare(editButton, "enabled", false)
        editButton.clicked()
        compare(testWalletModel.editCurrentPsbtCalls, 0)

        testWalletModel.payment.setTransactionOperationForTest(WalletPayment.ApprovingExternalSigner)
        tryCompare(editButton, "enabled", false)
        editButton.clicked()
        compare(testWalletModel.editCurrentPsbtCalls, 0)

        testWalletModel.payment.setTransactionOperationForTest(WalletPayment.EditingPsbt)
        tryCompare(editButton, "enabled", false)
        editButton.clicked()
        compare(testWalletModel.editCurrentPsbtCalls, 0)

        testWalletModel.payment.setTransactionOperationForTest(WalletPayment.Idle)
        tryCompare(editButton, "enabled", true)
    }

    function test_edit_without_existing_draft_commits_immediately() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        testWalletModel.editCurrentPsbtReplacesDraftResult = false
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = true
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const editButton = findChild(popup.contentItem, "sendTransactionReviewEditButton")
        const replaceAlert = findChild(popup.contentItem, "sendEditReplaceAlert")
        verify(editButton !== null)
        tryCompare(editButton, "visible", true)

        editButton.clicked()
        compare(testWalletModel.editCurrentPsbtCalls, 1)
        if (replaceAlert) compare(replaceAlert.opened, false)
        tryCompare(popup, "opened", false)
        compare(page.manualCoinSelection, page.selectedInputsActive)
    }

    function test_edit_with_existing_draft_confirms_and_cancels() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        testWalletModel.editCurrentPsbtReplacesDraftResult = true
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = true
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const editButton = findChild(popup.contentItem, "sendTransactionReviewEditButton")
        verify(editButton !== null)
        tryCompare(editButton, "visible", true)

        editButton.clicked()
        const replaceAlert = findChild(popup.contentItem, "sendEditReplaceAlert")
        verify(replaceAlert !== null)
        tryCompare(replaceAlert, "opened", true)
        compare(replaceAlert.title, "Overwrite existing Send draft?")
        compare(replaceAlert.message, "You already have an unsent draft on the Send screen. Editing this PSBT will overwrite it.")
        compare(testWalletModel.editCurrentPsbtCalls, 0)

        const cancelButton = findChild(replaceAlert.contentItem, "sendEditReplaceCancelButton")
        verify(cancelButton !== null)
        cancelButton.clicked()
        tryCompare(replaceAlert, "opened", false)
        compare(popup.opened, true)
        compare(testWalletModel.editCurrentPsbtCalls, 0)

        testCoinsListModel.toggleCoinSelection(0)
        verify(page.selectedInputsActive)

        editButton.clicked()
        tryCompare(replaceAlert, "opened", true)
        const confirmButton = findChild(replaceAlert.contentItem, "sendEditReplaceConfirmButton")
        verify(confirmButton !== null)
        confirmButton.clicked()
        compare(testWalletModel.editCurrentPsbtCalls, 1)
        tryCompare(replaceAlert, "opened", false)
        tryCompare(popup, "opened", false)
        compare(page.manualCoinSelection, true)
        compare(page.selectedInputsActive, true)
    }

    function test_edit_confirmation_closes_when_transaction_changes() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        testWalletModel.editCurrentPsbtReplacesDraftResult = true
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = true
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const editButton = findChild(popup.contentItem, "sendTransactionReviewEditButton")
        verify(editButton !== null)
        tryCompare(editButton, "visible", true)

        editButton.clicked()
        const replaceAlert = findChild(popup.contentItem, "sendEditReplaceAlert")
        verify(replaceAlert !== null)
        tryCompare(replaceAlert, "opened", true)

        try {
            testWalletModel.payment.replaceCurrentTransactionForTest(null)
            tryCompare(replaceAlert, "opened", false)
            compare(testWalletModel.editCurrentPsbtCalls, 0)
        } finally {
            testWalletModel.payment.replaceCurrentTransactionForTest(testWalletTransaction)
        }
    }

    function test_edit_failure_keeps_review_open_and_shows_error() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        testWalletModel.editCurrentPsbtReplacesDraftResult = false
        testWalletModel.editCurrentPsbtResult = false
        testWalletModel.editCurrentPsbtError = "One or more inputs in this PSBT are no longer available to spend."
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = true
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const editButton = findChild(popup.contentItem, "sendTransactionReviewEditButton")
        verify(editButton !== null)
        tryCompare(editButton, "visible", true)
        editButton.clicked()

        compare(testWalletModel.editCurrentPsbtCalls, 1)
        compare(popup.opened, true)
        const errorBanner = findChild(popup.contentItem, "sendTransactionErrorBanner")
        verify(errorBanner !== null)
        tryCompare(errorBanner, "shown", true)
        compare(errorBanner.text, "One or more inputs in this PSBT are no longer available to spend.")
    }

    function test_send_sections_stack_at_breakpoint_width_with_large_text() {
        const previousScale = Theme.textScale
        try {
            Theme.textScale = 1.0
            const page = createTemporaryObject(sendComponent, this, { width: 1000, height: 700 })
            verify(page !== null)
            const grid = findChild(page, "sendSectionsGrid")
            verify(grid !== null)
            tryCompare(grid, "columns", 2)

            Theme.textScale = 1.3
            tryCompare(grid, "columns", 1)
        } finally {
            Theme.textScale = previousScale
        }
    }

    function test_review_places_save_toast_above_actions_and_frames_script() {
        const page = makeVisibleSendPage()
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        testWalletModel.payment.currentTransactionCanEdit = true
        popup.reviewWallet = testWalletModel
        popup.importedReview = true
        popup.open()
        tryCompare(popup, "opened", true)

        const savedBanner = findChild(popup.contentItem, "sendTransactionSavedBanner")
        const actions = findChild(popup.contentItem, "sendTransactionReviewActionButtons")
        const scriptPopup = findChild(popup.contentItem, "sendTransactionReviewScriptPopup")
        verify(savedBanner !== null && actions !== null && scriptPopup !== null)
        verify(savedBanner.y <= actions.y)
        const review = findChild(popup.contentItem, "sendTransactionReviewPage")
        verify(review !== null)
        review.saveError = true
        review.saveStatus = "Save failed"
        compare(savedBanner.dismissAfter, 0)
        compare(savedBanner.showsCloseButton, true)
        const closeButton = findChild(savedBanner, "sendTransactionSavedBannerCloseButton")
        verify(closeButton !== null)
        tryCompare(closeButton, "visible", true)
        mouseClick(closeButton)
        compare(review.saveStatus, "")
        review.saveError = false
        compare(savedBanner.showsCloseButton, false)
        compare(savedBanner.dismissAfter, 3)

        const scriptFrame = findChild(scriptPopup.contentItem, "sendTransactionReviewScriptFrame")
        const scriptText = findChild(scriptPopup.contentItem, "sendTransactionReviewScriptText")
        verify(scriptFrame !== null && scriptText !== null)
        scriptPopup.scriptTitle = "Unspendable (OP_RETURN)"
        scriptPopup.scriptHex = "6a10426974636f696e20436f726520417070"
        scriptPopup.open()
        tryCompare(scriptPopup, "opened", true)
        tryVerify(function() {
            const textPos = scriptText.mapToItem(scriptFrame, 0, 0)
            return textPos.x >= Theme.space.ml - 1 && textPos.y >= Theme.space.ml - 1
        })
        scriptPopup.close()
    }

    function test_invalidating_reviewed_draft_closes_open_review_popup_with_message() {
        const page = createTemporaryObject(sendComponent, this)
        verify(page !== null)
        const popup = findChild(page, "transactionReviewPopup")
        verify(popup !== null)

        // Unsent Send draft review closes with the invalidation message.
        verify(testWalletModel.prepareTransaction())
        page.openTransactionReview()
        tryCompare(popup, "opened", true)
        testWalletModel.payment.invalidateReviewedDraftForTest("The payment was changed. Review it again.")
        tryCompare(popup, "opened", false)
        compare(page.prepareTransactionErrorText, "The payment was changed. Review it again.")

        // Imported PSBT review is unaffected by Send draft invalidation.
        page.clearPrepareTransactionError()
        testWalletModel.payment.currentTransactionIsImportedPsbt = true
        testWalletModel.payment.currentTransactionCanSend = true
        page.openTransactionReview()
        tryCompare(popup, "opened", true)
        testWalletModel.payment.invalidateReviewedDraftForTest("The payment was changed. Review it again.")
        wait(0)
        compare(popup.opened, true)
        compare(page.prepareTransactionErrorText, "")
        popup.close()
        tryCompare(popup, "opened", false)

        // Already-sent review popup is unaffected.
        testWalletModel.payment.currentTransactionIsImportedPsbt = false
        verify(testWalletModel.prepareTransaction())
        page.openTransactionReview()
        tryCompare(popup, "opened", true)
        popup.sent = true
        testWalletModel.payment.invalidateReviewedDraftForTest("The payment was changed. Review it again.")
        wait(0)
        compare(popup.opened, true)
        compare(page.prepareTransactionErrorText, "")
        popup.close()
        tryCompare(popup, "opened", false)
    }
}
