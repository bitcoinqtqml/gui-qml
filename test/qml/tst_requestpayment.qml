// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0
import "../../qml/controls/utils.js" as Utils
import "../../qml/controls"
import "../../qml/components"
import "../../qml/pages/wallet"

TestCase {
    name: "RequestPayment"
    when: windowShown
    visible: true
    width: 900
    height: 700

    Component {
        id: requestPaymentComponent

        ReceivePage { wallet: testWalletModel }
    }

    Component {
        id: paymentFieldComponent

        PaymentRequestField {
            property bool optInHide: false
            width: 480
            label: "Requested amount"
            fieldObjectName: "resizingPaymentInput"
            amountHidden: optInHide && optionsModel.hideAmounts
            unitControl: AmountUnitButton {
                unit: BitcoinAmount.BTC
            }
        }
    }

    function test_saved_amount_is_concealed_until_edited_data() {
        return [{ tag: "specified", value: "0.125" }, { tag: "unspecified", value: "" }]
    }

    function test_saved_amount_is_concealed_until_edited(data) {
        optionsModel.hideAmounts = true
        try {
            const field = createTemporaryObject(paymentFieldComponent, this, {
                optInHide: true, value: data.value, placeholderText: "0"
            })
            verify(waitForRendering(field))
            compare(field.field.placeholderText, "")
            compare(field.field.echoMode, TextInput.NoEcho)
            compare(field.field.Accessible.description, "Hidden amount")
            compare(field.value, data.value)
            field.field.forceActiveFocus(Qt.TabFocusReason)
            compare(field.field.echoMode, TextInput.Normal)
            compare(field.field.placeholderText, "0")
            compare(field.field.text, data.value)
            field.field.focus = false
            compare(field.field.placeholderText, "")
            compare(field.field.echoMode, TextInput.NoEcho)
            compare(field.value, data.value)
            optionsModel.hideAmounts = false
            compare(field.field.placeholderText, "0")
            compare(field.value, data.value)
        } finally {
            optionsModel.hideAmounts = false
        }
    }

    function test_paymentFieldImplicitWidthDoesNotDependOnAssignedWidth() {
        const field = createTemporaryObject(paymentFieldComponent, this)
        verify(field !== null)
        const input = findChild(field, "resizingPaymentInput")
        verify(input !== null)
        wait(0)
        const preferredWidth = field.implicitWidth

        for (const width of [280, 480, 900]) {
            field.width = width
            tryVerify(function() {
                return input.mapToItem(field, 0, 0).x >= field.leftPadding
                    && input.mapToItem(field, input.width, 0).x <= field.width - field.rightPadding + 1
            })
            compare(field.implicitWidth, preferredWidth)
            verify(input.width >= 80 && input.width <= 260)
        }
    }

    function init() {
        optionsModel.displayUnit = BitcoinAmount.BTC
        testPaymentRequest.clear()
        testWalletModel.resetReceivingAddressTestState()
        testSecondWalletModel.resetReceivingAddressTestState()
        testWalletModel.lastCommitAddressType = ""
        testWalletModel.lastTemplateRequestId = ""
        testWalletModel.usePaymentRequestAsTemplateResult = true
        testWalletModel.usePaymentRequestAsTemplateCalls = 0
        testWalletModel.templateApplicationCalls = 0
        testWalletModel.available = true
        testWalletModel.lastRemovedRequestId = ""
        testWalletModel.removeReceiveRequestResult = true
        testWalletModel.deferPaymentRequestUpdate = false
        testWalletModel.updatePaymentRequestResult = true
        testWalletModel.ensureReceivingAddressResult = true
        testWalletModel.receiveRequestReconciliationPending = false
        testWalletModel.historyRecovery = ""
        testWalletModel.historyRecoveryProgress = -1
        testSecondWalletModel.historyRecovery = ""
        testSecondWalletModel.historyRecoveryProgress = -1
        testSecondWalletModel.lastTemplateRequestId = ""
        testSecondWalletModel.usePaymentRequestAsTemplateCalls = 0
        testSecondWalletModel.templateApplicationCalls = 0
        testSecondWalletModel.usePaymentRequestAsTemplateResult = true
        testSecondWalletModel.available = true
        testSecondWalletModel.currentPaymentRequest.clear()
        walletManager.setSelectedWalletObject(testWalletModel)
    }

    function test_new_addresses_pause_while_import_recovers() {
        try {
            const page = createTemporaryObject(requestPaymentComponent, this, { width: 900, height: 700 })
            verify(page !== null)
            const banner = findChild(page, "receiveHistoryRecoveryBanner")
            verify(banner !== null)
            tryVerify(function() { return testWalletModel.ensureReceivingAddressCalls > 0 })
            verify(!banner.visible)

            testWalletModel.historyRecoveryProgress = 40
            testWalletModel.historyRecovery = "running"
            const calls = testWalletModel.ensureReceivingAddressCalls
            verify(banner.visible)
            verify(findChild(page, "receiveHistoryRecoveryMessage").text.indexOf("40% done") > 0)
            verify(!page.draftCard.enabled)
            page.ensureReceivingAddress(true, "")
            compare(testWalletModel.ensureReceivingAddressCalls, calls)
            compare(page.addressErrorText, "")

            testWalletModel.historyRecovery = "failed"
            const retry = findChild(page, "receiveHistoryRecoveryBannerPrimaryButton")
            tryVerify(function() { return retry.visible && retry.width > 0 })
            const retries = walletManager.retryHistoryRecoveryCalls
            mouseClick(retry)
            compare(walletManager.retryHistoryRecoveryCalls, retries + 1)

            // An import that can't finish has no rescan to wait for.
            testWalletModel.historyRecovery = "incomplete"
            verify(!banner.visible)
            verify(page.draftCard.enabled)
            tryVerify(function() { return testWalletModel.ensureReceivingAddressCalls > calls })
        } finally {
            testWalletModel.historyRecovery = ""
            testWalletModel.historyRecoveryProgress = -1
        }
    }

    function test_formatRelativeTime_empty() {
        compare(Utils.formatRelativeTime(""), "")
        compare(Utils.formatRelativeTime(null), "")
        compare(Utils.formatRelativeTime(undefined), "")
    }

    function test_formatRelativeTime_just_now() {
        var now = new Date()
        compare(Utils.formatRelativeTime(now.toISOString()), "just now")
    }

    function test_formatRelativeTime_minutes() {
        var d = new Date()
        d.setMinutes(d.getMinutes() - 5)
        compare(Utils.formatRelativeTime(d.toISOString()), "5 minutes ago")

        var d1 = new Date()
        d1.setMinutes(d1.getMinutes() - 1)
        compare(Utils.formatRelativeTime(d1.toISOString()), "1 minute ago")
    }

    function test_formatRelativeTime_hours() {
        var d = new Date()
        d.setHours(d.getHours() - 3)
        compare(Utils.formatRelativeTime(d.toISOString()), "3 hours ago")

        var d1 = new Date()
        d1.setHours(d1.getHours() - 1)
        compare(Utils.formatRelativeTime(d1.toISOString()), "1 hour ago")
    }

    function test_formatRelativeTime_days() {
        var d = new Date()
        d.setDate(d.getDate() - 2)
        compare(Utils.formatRelativeTime(d.toISOString()), "2 days ago")

        var d1 = new Date()
        d1.setDate(d1.getDate() - 1)
        compare(Utils.formatRelativeTime(d1.toISOString()), "1 day ago")
    }

    Component {
        id: btcValidatorComponent
        TextField {
            validator: RegularExpressionValidator {
                regularExpression: /^0*\d{0,8}(\.\d{0,8})?$/
            }
            maximumLength: 32
        }
    }

    Component {
        id: satValidatorComponent
        TextField {
            validator: RegularExpressionValidator {
                regularExpression: /^0*\d{0,16}$/
            }
            maximumLength: 32
        }
    }

    function test_btcValidator_accepts_valid_amounts() {
        var field = createTemporaryObject(btcValidatorComponent, this)
        verify(field !== null)

        field.text = "0"
        compare(field.acceptableInput, true)

        field.text = "1.00000000"
        compare(field.acceptableInput, true)

        field.text = "21000000.00000000"
        compare(field.acceptableInput, true)

        field.text = "0.00000001"
        compare(field.acceptableInput, true)

        field.text = "01.00000000"
        compare(field.acceptableInput, true)

        field.text = "00000001.00000000"
        compare(field.acceptableInput, true)
    }

    function test_btcValidator_rejects_invalid_amounts() {
        var field = createTemporaryObject(btcValidatorComponent, this)
        verify(field !== null)

        field.text = "-1"
        compare(field.acceptableInput, false)

        field.text = "1.2.3"
        compare(field.acceptableInput, false)

        field.text = "0.000000001"
        compare(field.acceptableInput, false)

        field.text = "100000000.00000000"
        compare(field.acceptableInput, false)

        field.text = "abc"
        compare(field.acceptableInput, false)
    }

    function test_satValidator_accepts_valid_amounts() {
        var field = createTemporaryObject(satValidatorComponent, this)
        verify(field !== null)

        field.text = "0"
        compare(field.acceptableInput, true)

        field.text = "100000000"
        compare(field.acceptableInput, true)

        field.text = "2100000000000000"
        compare(field.acceptableInput, true)

        field.text = "00"
        compare(field.acceptableInput, true)

        field.text = "0002100000000000000"
        compare(field.acceptableInput, true)
    }

    function test_satValidator_rejects_invalid_amounts() {
        var field = createTemporaryObject(satValidatorComponent, this)
        verify(field !== null)

        field.text = "1.5"
        compare(field.acceptableInput, false)

        field.text = "-100"
        compare(field.acceptableInput, false)

        field.text = "10000000000000000"
        compare(field.acceptableInput, false)
    }


    function createPage() {
        const page = createTemporaryObject(requestPaymentComponent, this, { width: 900, height: 900, wallet: testWalletModel })
        verify(page !== null)
        tryVerify(function() { return testWalletModel.receivingAddress.address !== "" })
        return page
    }
    function createRequest(page) {
        const card = page.draftCard
        if (!card.hasFields) editField(card, "requestPaymentYourNameInput", "Request")
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        // Without an enter transition the window drops the next press until it renders a frame.
        waitForRendering(page.requestModal.contentItem, 1000)
        return page.requestModal.card
    }

    function test_customize_fields_matches_visible_rows() {
        const page = createPage()
        const card = page.draftCard
        const amount = findChild(card, "requestPaymentAmountField")
        const recipient = findChild(card, "requestPaymentLabelRow")
        const message = findChild(card, "requestPaymentMessageRow")
        verify(amount.visible)
        verify(message.visible)
        verify(!recipient.visible)
        compare(message.label, "Message")
        const footer = findChild(card, "requestPaymentDetailsFooter")
        verify(footer.visible)

        waitForRendering(page)
        mouseClick(findChild(card, "requestPaymentCustomizeButton"))
        const menu = findChild(card, "requestPaymentFieldsMenu")
        tryCompare(menu, "opened", true)
        const picker = findChild(card, "requestPaymentFieldsPicker")
        tryVerify(function() { return picker.itemAtIndex(2) !== null })
        const amountOption = picker.itemAtIndex(0)
        const messageOption = picker.itemAtIndex(1)
        const recipientOption = picker.itemAtIndex(2)
        verify(amountOption.selected)
        verify(messageOption.selected)
        verify(!recipientOption.selected)
        compare(recipientOption.text, "Recipient name")

        mouseClick(recipientOption)
        verify(recipient.visible)
        verify(recipientOption.selected)
        verify(menu.opened)
        mouseClick(messageOption)
        verify(!message.visible)
        verify(!messageOption.selected)
        verify(!recipient.showDivider)
        verify(amount.showDivider)
        mouseClick(amountOption)
        verify(!amount.visible)
        verify(!amountOption.selected)
        mouseClick(recipientOption)
        verify(!recipient.visible)
        verify(!footer.visible)
        verify(findChild(card, "requestPaymentGenerateButton").enabled)

        keyClick(Qt.Key_Escape)
        tryCompare(menu, "visible", false)
        mouseClick(findChild(card, "requestPaymentCustomizeButton"))
        tryCompare(menu, "opened", true)
        verify(!amountOption.selected)
        verify(!messageOption.selected)
        verify(!recipientOption.selected)
        menu.close()
        tryCompare(menu, "visible", false)
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        verify(findChild(page.requestModal.card, "requestPaymentAmountField").visible)
        verify(findChild(page.requestModal.card, "requestPaymentLabelRow").visible)
        verify(findChild(page.requestModal.card, "requestPaymentMessageRow").visible)
        compare(findChild(page.requestModal.card, "requestPaymentCustomizeButton"), null)
    }

    function test_customize_clears_fields_and_omits_them_from_request() {
        const page = createPage()
        const card = page.draftCard
        editField(card, "requestPaymentAmountInput", "0.001").editingFinished()
        editField(card, "requestPaymentMessageInput", "Lunch split").editingFinished()
        editField(card, "requestPaymentYourNameInput", "Hal").editingFinished()
        waitForRendering(page)
        mouseClick(findChild(card, "requestPaymentCustomizeButton"))
        const menu = findChild(card, "requestPaymentFieldsMenu")
        tryCompare(menu, "opened", true)
        const picker = findChild(card, "requestPaymentFieldsPicker")
        tryVerify(function() { return picker.itemAtIndex(2) !== null })
        for (let i = 0; i < 3; ++i) mouseClick(picker.itemAtIndex(i))
        menu.close()
        tryCompare(menu, "visible", false)
        compare(card.request.amount.satoshi, 0)
        compare(card.request.message, "")
        compare(card.request.label, "")
        compare(findChild(card, "requestPaymentAmountInput").text, "")
        compare(findChild(card, "requestPaymentMessageInput").text, "")
        compare(findChild(card, "requestPaymentYourNameInput").text, "")
        verify(findChild(card, "requestPaymentEmptyRow").visible)
        verify(!findChild(card, "requestPaymentDetailsFooter").visible)
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const saved = page.requestModal.card.request
        compare(saved.amount.satoshi, 0)
        compare(saved.label, "")
        compare(saved.message, "")
        compare(saved.qrPayload, "bitcoin:" + saved.address)
    }

    function test_empty_payment_details_restore_default_fields() {
        const page = createPage()
        const card = page.draftCard
        card.showAmount = false
        card.showMessage = false
        const add = findChild(card, "requestPaymentAddDetailsButton")
        verify(add.visible)
        compare(add.text, "Add details to your payment request")
        waitForRendering(page)
        mouseClick(add)
        verify(findChild(card, "requestPaymentAmountField").visible)
        verify(findChild(card, "requestPaymentMessageRow").visible)
        verify(!findChild(card, "requestPaymentLabelRow").visible)
        verify(!findChild(card, "requestPaymentEmptyRow").visible)
        verify(findChild(card, "requestPaymentDetailsFooter").visible)
        compare(card.request.amount.satoshi, 0)
        compare(card.request.message, "")
    }

    function test_unchecking_invalid_amount_clears_validation() {
        const page = createPage()
        const card = page.draftCard
        editField(card, "requestPaymentAmountInput", "0.001").editingFinished()
        editField(card, "requestPaymentAmountInput", ".").editingFinished()
        verify(card.errorText.length > 0)
        compare(card.request.amount.satoshi, 100000)
        waitForRendering(page)
        mouseClick(findChild(card, "requestPaymentCustomizeButton"))
        const menu = findChild(card, "requestPaymentFieldsMenu")
        tryCompare(menu, "opened", true)
        const picker = findChild(card, "requestPaymentFieldsPicker")
        mouseClick(picker.itemAtIndex(0))
        menu.close()
        tryCompare(menu, "visible", false)
        compare(card.request.amount.satoshi, 0)
        compare(findChild(card, "requestPaymentAmountInput").text, "")
        compare(card.errorText, "")
        verify(!card.modified)
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        compare(page.requestModal.card.request.amount.satoshi, 0)
    }

    function test_empty_request_can_be_created_without_showing_address() {
        const page = createPage()
        const address = testWalletModel.receivingAddress.address
        compare(testPaymentRequest.id, "")
        compare(findChild(page, "receivingAddressCard"), null)
        compare(findChild(page, "receivingAddressQRImage"), null)
        compare(findChild(page.draftCard, "requestPaymentAddressTypeSection"), null)
        const button = findChild(page.draftCard, "requestPaymentGenerateButton")
        verify(button.enabled)
        page.draftCard.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        compare(card.saved, true)
        compare(card.request.address, address)
        compare(card.request.amount.satoshi, 0)
        compare(card.request.label, "")
        compare(card.request.message, "")
        compare(card.request.noteSelf, "")
        compare(findChild(card, "paymentRequestStatus").text, "Awaiting payment")
        compare(findChild(card, "requestPaymentAddressTypeSection"), null)
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)
        verify(testWalletModel.receivingAddress.address !== "")
        verify(testWalletModel.receivingAddress.address !== address)
        compare(testPaymentRequest.id, "")
    }

    function test_next_address_and_type_selection_rotate_without_request() {
        const page = createPage()
        const first = testWalletModel.receivingAddress.address
        page.ensureReceivingAddress(true, "")
        verify(testWalletModel.receivingAddress.address !== first)
        const settingsButton = findChild(page, "receiveAddressSettingsButton")
        const moreButton = findChild(page, "receiveMoreButton")
        compare(settingsButton.width, moreButton.width)
        compare(settingsButton.height, moreButton.height)
        verify(settingsButton.x + settingsButton.width <= moreButton.x)
        compare(settingsButton.iconSource.toString(), "qrc:/icons/address-settings.svg")
        compare(findChild(findChild(page, "receiveMoreMenu"), "receiveAddressTypePicker"), null)
        mouseClick(settingsButton)
        const menu = findChild(page, "receiveAddressTypeMenu")
        tryCompare(menu, "opened", true)
        const picker = findChild(page, "receiveAddressTypePicker")
        compare(picker.title, "Address type")
        compare(picker.model.length, 4)
        tryVerify(function() { return picker.itemAtIndex(3) !== null })
        for (let i = 0; i < 4; ++i) {
            compare(picker.itemAtIndex(i).selected, picker.itemAtIndex(i).rowValue === picker.currentValue)
            compare(picker.itemAtIndex(i).subtitle, picker.model[i].description)
            verify(picker.itemAtIndex(i).subtitle.length > 0)
        }
        mouseClick(picker.itemAtIndex(2))
        tryCompare(menu, "visible", false)
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        compare(picker.currentValue, "p2sh-segwit")
        verify(picker.itemAtIndex(2).selected)
        compare(testPaymentRequest.id, "")
        const card = createRequest(page)
        compare(testWalletModel.lastCommitAddressType, "p2sh-segwit")
    }

    function test_clear_form_removes_hidden_and_invalid_drafts_without_changing_address() {
        const page = createPage()
        const card = page.draftCard
        const address = testWalletModel.receivingAddress.address
        const type = testWalletModel.receivingAddress.addressType
        editField(card, "requestPaymentAmountInput", "0.0001").editingFinished()
        editField(card, "requestPaymentYourNameInput", "Alice").editingFinished()
        editField(card, "requestPaymentMessageInput", "Lunch split").editingFinished()
        editField(card, "requestPaymentNoteSelfInput", "Lunch with Hal").editingFinished()
        compare(card.request.amount.satoshi, 10000)
        compare(card.request.label, "Alice")
        editField(card, "requestPaymentAmountInput", ".").editingFinished()
        verify(card.errorText.length > 0)
        card.showRecipientName = false
        card.showAmount = false
        card.showMessage = false

        mouseClick(findChild(page, "receiveMoreButton"))
        const menu = findChild(page, "receiveMoreMenu")
        tryCompare(menu, "opened", true)
        const clear = findChild(page, "receiveClearFormButton")
        compare(clear.text, "Clear form")
        mouseClick(clear)
        tryCompare(menu, "visible", false)
        compare(card.request.amount.satoshi, 0)
        compare(card.request.label, "")
        compare(card.request.message, "")
        compare(card.request.noteSelf, "")
        compare(card.errorText, "")
        verify(!card.hasFields)
        verify(!card.modified)
        verify(!card.showRecipientName)
        verify(!card.showAmount)
        verify(!card.showMessage)
        compare(testWalletModel.receivingAddress.address, address)
        compare(testWalletModel.receivingAddress.addressType, type)
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        compare(page.requestModal.card.request.address, address)
    }

    function test_qr_context_menus_close_when_address_is_no_longer_shareable() {
        const page = createPage()
        const card = createRequest(page)
        const requestMenu = findChild(card, "requestPaymentQRContextMenu")
        mouseClick(findChild(card, "requestPaymentQRContextArea"), 20, 20, Qt.RightButton)
        tryCompare(requestMenu, "opened", true)
        compare(findChild(card, "requestPaymentQRContextCopy").text, "Copy QR code")
        compare(findChild(card, "requestPaymentQRContextSave").text, "Save QR code…")
        card.request.paymentReceived = true
        tryCompare(requestMenu, "visible", false)
        verify(!findChild(card, "requestPaymentQRContextArea").enabled)
    }

    // A QR save dialog exports only the request it was opened for.
    function test_qr_save_dialog_belongs_to_the_request_it_was_opened_for() {
        const page = createPage()
        const card = createRequest(page)
        const dialog = findChild(card, "requestPaymentSaveQRDialog")
        const address = card.request.address
        try {
            card.openSaveQRDialog()
            compare(dialog.visible, true)
            card.request.address = "bcrt1qreplacedaddress"
            compare(dialog.visible, false)

            card.openSaveQRDialog()
            compare(dialog.visible, true)
            card.request.paymentReceived = true
            compare(dialog.visible, false)
            card.request.paymentReceived = false

            // A late accept for a request that changed reports it instead of
            // silently saving nothing.
            card.openSaveQRDialog()
            dialog.target = "a request that is no longer shown"
            dialog.selectAndAccept("file:///tmp/request-qr.png")
            compare(card.actionErrorText, "The payment request changed before the QR code was saved.")
        } finally {
            card.request.address = address
        }
    }

    function test_failed_qr_menu_action_shows_an_alert() {
        const page = createPage()
        const card = createRequest(page)
        card.clipboard = { setText: function(text) {}, setImage: function(image) { return false } }
        const popup = findChild(card, "requestPaymentActionFailurePopup")
        tryVerify(function() { return card.copyQR(null) })
        tryCompare(popup, "opened", true)
        compare(popup.title, "QR code not copied")
        compare(card.errorText, "")
        verify(!findChild(card, "requestPaymentError").visible)
    }

    function test_primary_action_returns_to_copy_after_update() {
        const page = createPage()
        const card = createRequest(page)
        const copy = findChild(card, "requestPaymentCopyButton")
        const update = findChild(card, "requestPaymentUpdateButton")
        verify(copy.visible)
        verify(!update.visible)
        editField(card, "requestPaymentYourNameInput", "Hal")
        verify(!copy.visible)
        verify(update.visible)
        update.clicked()
        compare(card.request.label, "Hal")
        verify(page.requestModal.opened)
        verify(copy.visible)
        verify(!update.visible)
        card.request.paymentReceived = true
        verify(!copy.visible)
        editField(card, "requestPaymentNoteSelfInput", "Received")
        verify(update.visible)
        update.clicked()
        verify(!copy.visible)
        verify(!update.visible)
    }

    // Every way of sharing the QR code or the request it encodes follows the
    // same rule. The address itself stays copyable.
    function verifySharing(card, expected) {
        compare(card.sharing, expected)
        const qr = findChild(card, "requestPaymentQRImage")
        compare(qr.visible, expected)
        compare(qr.code, expected ? card.request.qrPayload : "")
        compare(findChild(card, "requestPaymentQRUnappliedEdits").visible, !expected)
        compare(findChild(card, "requestPaymentQRContextArea").enabled, expected)
        compare(findChild(card, "requestPaymentQRContextCopy").enabled, expected)
        compare(findChild(card, "requestPaymentQRContextSave").enabled, expected)
        compare(findChild(card, "requestPaymentCopyQRMenuButton").enabled, expected)
        compare(findChild(card, "requestPaymentSaveQRMenuButton").enabled, expected)
        verify(findChild(card, "requestPaymentAddressText").interactive)
        const dialog = findChild(card, "requestPaymentSaveQRDialog")
        card.openSaveQRDialog()
        compare(dialog.visible, expected)
        dialog.close()
        const clipboard = { text: "", setText: function(text) { this.text = text } }
        card.clipboard = clipboard
        card.copyRequest()
        compare(clipboard.text, expected ? card.request.qrPayload : "")
        if (!expected) verify(!card.copyQR())
    }

    function test_qr_sharing_waits_for_unapplied_public_edits_data() {
        return [
            {tag: "add amount", field: "requestPaymentAmountInput", saved: "", edited: "0.02", property: "amount", value: 2000000},
            {tag: "change amount", field: "requestPaymentAmountInput", saved: "0.01", edited: "0.02", property: "amount", value: 2000000},
            {tag: "clear amount", field: "requestPaymentAmountInput", saved: "0.01", edited: "", property: "amount", value: 0},
            {tag: "add pay to", field: "requestPaymentYourNameInput", saved: "", edited: "Shop A", property: "label", value: "Shop A"},
            {tag: "change pay to", field: "requestPaymentYourNameInput", saved: "Shop A", edited: "Shop B", property: "label", value: "Shop B"},
            {tag: "clear pay to", field: "requestPaymentYourNameInput", saved: "Shop A", edited: "", property: "label", value: ""},
            {tag: "add message", field: "requestPaymentMessageInput", saved: "", edited: "Invoice 15", property: "message", value: "Invoice 15"},
            {tag: "change message", field: "requestPaymentMessageInput", saved: "initial-15", edited: "edited-15", property: "message", value: "edited-15"},
            {tag: "clear message", field: "requestPaymentMessageInput", saved: "Invoice 15", edited: "", property: "message", value: ""},
        ]
    }
    function test_qr_sharing_waits_for_unapplied_public_edits(data) {
        const page = createPage()
        // A private note keeps the helper from adding a recipient name.
        editField(page.draftCard, "requestPaymentNoteSelfInput", "Private").editingFinished()
        if (data.saved) editField(page.draftCard, data.field, data.saved).editingFinished()
        const card = createRequest(page)
        const savedValue = function() {
            return data.property === "amount" ? card.request.amount.satoshi : card.request[data.property]
        }
        const original = savedValue()
        const dialog = findChild(card, "requestPaymentSaveQRDialog")
        verifySharing(card, true)

        // An open save dialog cannot export the request once it differs from the form.
        card.openSaveQRDialog()
        compare(dialog.visible, true)
        editField(card, data.field, data.edited)
        compare(dialog.visible, false)
        verify(card.publicDetailsEdited)
        compare(savedValue(), original)
        verifySharing(card, false)

        // Typing the saved value back makes the form match the QR code again.
        editField(card, data.field, data.saved)
        verify(!card.publicDetailsEdited)
        verifySharing(card, true)

        editField(card, data.field, data.edited)
        verifySharing(card, false)
        findChild(card, "requestPaymentUpdateButton").clicked()
        compare(savedValue(), data.value)
        verify(!card.publicDetailsEdited)
        verifySharing(card, true)
    }

    function test_failed_update_keeps_qr_sharing_unavailable() {
        const card = createRequest(createPage())
        const update = findChild(card, "requestPaymentUpdateButton")
        editField(card, "requestPaymentMessageInput", "Invoice 15")
        testWalletModel.updatePaymentRequestResult = false
        update.clicked()
        compare(card.actionErrorText, "The changes could not be saved. Please try again.")
        compare(card.request.message, "")
        verifySharing(card, false)
        testWalletModel.updatePaymentRequestResult = true
        update.clicked()
        compare(card.actionErrorText, "")
        compare(card.request.message, "Invoice 15")
        verifySharing(card, true)

        // An invalid amount is rejected before reaching the wallet.
        editField(card, "requestPaymentAmountInput", ".")
        update.clicked()
        verify(card.amountErrorText !== "")
        compare(card.request.amount.satoshi, 0)
        verifySharing(card, false)
    }

    function test_private_note_edit_keeps_qr_sharing() {
        const card = createRequest(createPage())
        editField(card, "requestPaymentNoteSelfInput", "Lunch with Hal")
        verify(card.modified)
        verify(!card.publicDetailsEdited)
        verifySharing(card, true)
    }

    function test_typed_decimal_comma_keeps_the_amount() {
        optionsModel.displayUnit = 0
        const page = createPage()
        const card = page.draftCard
        findChild(card, "requestPaymentAmountField").decimalPoint = ","
        const input = findChild(card, "requestPaymentAmountInput")
        input.forceActiveFocus()
        for (const key of ["0", ",", "0", "2"]) keyClick(key)
        compare(input.text, "0,02")
        input.editingFinished()
        compare(card.request.amount.satoshi, 2000000)
    }

    function test_request_amount_survives_note_only_update_data() {
        return [
            {tag: "BTC", unit: 0, amount: "0.00000001", label: "BTC"},
            {tag: "mBTC", unit: 1, amount: "0.00001", label: "mBTC"},
            {tag: "bits", unit: 2, amount: "0.01", label: "bits"},
            {tag: "sats", unit: 3, amount: "1", label: "sats"},
        ]
    }
    function test_request_amount_survives_note_only_update(data) {
        optionsModel.displayUnit = data.unit
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", data.amount).editingFinished()
        compare(page.draftCard.request.amount.satoshi, 1)
        compare(findChild(page.draftCard, "requestPaymentAmountUnitToggle").text, data.label)
        page.draftCard.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        compare(card.request.amount.satoshi, 1)
        compare(findChild(card, "requestPaymentAmountInput").text, data.amount)
        compare(findChild(card, "requestPaymentAmountUnitToggle").text, data.label)
        editField(card, "requestPaymentNoteSelfInput", "Private reminder")
        findChild(card, "requestPaymentUpdateButton").clicked()
        compare(card.request.noteSelf, "Private reminder")
        compare(card.request.amount.satoshi, 1)
        compare(findChild(card, "requestPaymentAmountInput").text, data.amount)
        verify(!card.modified)
    }

    function test_saved_request_note_only_update_preserves_amount_data() {
        return test_request_amount_survives_note_only_update_data()
    }
    function test_saved_request_note_only_update_preserves_amount(data) {
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", "0.00000001").editingFinished()
        const card = createRequest(page)
        optionsModel.displayUnit = data.unit
        compare(findChild(card, "requestPaymentAmountInput").text, data.amount)
        verify(!card.modified)
        editField(card, "requestPaymentNoteSelfInput", "Private reminder")
        findChild(card, "requestPaymentUpdateButton").clicked()
        compare(card.request.noteSelf, "Private reminder")
        compare(card.request.amount.satoshi, 1)
        verify(!card.modified)
    }

    function test_saved_request_unit_toggle_does_not_enable_update() {
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", "0.001")
        const card = createRequest(page)
        const amount = card.request.amount.satoshi
        const button = findChild(card, "requestPaymentUpdateButton")
        const icon = findChild(card, "requestPaymentAmountUnitIcon")
        tryCompare(icon, "width", 12)
        tryCompare(icon, "height", 12)
        verify(!button.enabled)
        card.toggleAmountUnit()
        compare(optionsModel.displayUnit, BitcoinAmount.SAT)
        compare(card.request.amount.satoshi, amount)
        verify(!button.enabled)
        tryCompare(icon, "width", 12)
        tryCompare(icon, "height", 12)
        card.toggleAmountUnit()
        compare(optionsModel.displayUnit, BitcoinAmount.BTC)
        compare(card.request.amount.satoshi, amount)
        verify(!button.enabled)
    }

    function test_update_can_remove_all_optional_details() {
        const card = createRequest(createPage())
        editField(card, "requestPaymentAmountInput", "")
        editField(card, "requestPaymentMessageInput", "")
        editField(card, "requestPaymentNoteSelfInput", "")
        editField(card, "requestPaymentYourNameInput", "")
        verify(findChild(card, "requestPaymentUpdateButton").enabled)
        verify(card.saveFields())
        compare(card.request.label, "")
        compare(card.request.noteSelf, "")
        compare(card.request.qrPayload, "bitcoin:" + card.request.address)
    }

    function test_empty_request_can_remove_saved_private_note_data() {
        return [{tag: "unpaid", paid: false}, {tag: "paid", paid: true}]
    }
    function test_empty_request_can_remove_saved_private_note(data) {
        const page = createPage()
        page.draftCard.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        card.request.paymentReceived = data.paid
        editField(card, "requestPaymentNoteSelfInput", "Private note")
        verify(card.saveFields())
        compare(card.request.noteSelf, "Private note")
        editField(card, "requestPaymentNoteSelfInput", "")
        verify(findChild(card, "requestPaymentUpdateButton").enabled)
        verify(card.saveFields())
        compare(card.request.noteSelf, "")
        verify(!findChild(card, "requestPaymentError").visible)
    }

    function test_request_again_prefills_without_saving_data() {
        return [{tag: "unpaid", paid: false}, {tag: "paid", paid: true}]
    }
    Component {
        id: receiveSignalSpyComponent
        SignalSpy {}
    }

    function test_request_again_prefills_without_saving(data) {
        const page = createPage()
        const repeatSpy = createTemporaryObject(receiveSignalSpyComponent, this, {
            target: page,
            signalName: "repeatPaymentRequestRequested"
        })
        verify(repeatSpy !== null)
        editField(page.draftCard, "requestPaymentNoteSelfInput", "Lunch with Hal")
        const card = createRequest(page)
        const id = card.request.id
        const originalAddress = card.request.address
        card.request.paymentReceived = data.paid
        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence
        const outcomes = []
        const repeatIntents = []
        page.requestModal.closedWithOutcome.connect(function(outcome, completedWallet, requestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: requestId })
        })
        page.repeatPaymentRequestRequested.connect(function(requestWallet, requestId) {
            repeatIntents.push({ wallet: requestWallet, requestId: requestId })
            requestWallet.usePaymentRequestAsTemplate(requestId)
        })
        findChild(card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
        findChild(card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(page.requestModal, "visible", false)
        tryCompare(repeatSpy, "count", 1)
        compare(repeatSpy.signalArguments[0][0], testWalletModel)
        compare(repeatSpy.signalArguments[0][1], id)
        compare(outcomes.length, 1)
        compare(outcomes[0].outcome, PaymentRequestModal.Outcome.Repeat)
        compare(outcomes[0].wallet, testWalletModel)
        compare(outcomes[0].requestId, id)
        compare(repeatIntents.length, 1)
        compare(repeatIntents[0].wallet, testWalletModel)
        compare(repeatIntents[0].requestId, id)
        compare(testWalletModel.templateApplicationCalls, 1)
        compare(testWalletModel.lastTemplateRequestId, id)
        compare(testPaymentRequest.id, "")
        compare(testPaymentRequest.noteSelf, "Lunch with Hal")
        compare(findChild(page.draftCard, "requestPaymentNoteSelfInput").text, "Lunch with Hal")
        tryCompare(findChild(page.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore + 1)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore + 1)
        verify(testWalletModel.receivingAddress.address !== "" && testWalletModel.receivingAddress.address !== originalAddress)
    }

    function test_request_again_waits_for_unsaved_edits() {
        const page = createPage()
        const card = createRequest(page)
        const again = findChild(card, "requestPaymentAgainMenuButton")
        verify(again.enabled)
        editField(card, "requestPaymentNoteSelfInput", "Unsaved note")
        verify(!again.enabled)
        again.clicked()
        verify(page.requestModal.opened)
        compare(testWalletModel.lastTemplateRequestId, "")
        findChild(card, "requestPaymentUpdateButton").clicked()
        verify(again.enabled)
        editField(card, "requestPaymentMessageInput", "Unsaved message")
        verify(!again.enabled)
    }

    function test_request_again_reveals_populated_hidden_fields() {
        const page = createPage()
        page.ensureReceivingAddress(false, "p2sh-segwit")
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        editField(page.draftCard, "requestPaymentAmountInput", "0.001").editingFinished()
        editField(page.draftCard, "requestPaymentMessageInput", "Lunch split").editingFinished()
        editField(page.draftCard, "requestPaymentYourNameInput", "Hal").editingFinished()
        editField(page.draftCard, "requestPaymentNoteSelfInput", "Counter note").editingFinished()
        page.draftCard.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const requestId = page.requestModal.card.request.id
        const originalAddress = page.requestModal.card.request.address
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)

        // Switch default receive type away so repeating proves the template's type is preserved.
        page.ensureReceivingAddress(false, "bech32")
        compare(testWalletModel.receivingAddress.addressType, "bech32")
        page.draftCard.showAmount = false
        page.draftCard.showMessage = false
        page.draftCard.showRecipientName = false
        page.repeatPaymentRequestRequested.connect(function(requestWallet, closedRequestId) {
            requestWallet.usePaymentRequestAsTemplate(closedRequestId)
        })
        verify(page.requestModal.openRequest(requestId))
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence
        findChild(card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
        findChild(card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(page.requestModal, "visible", false)
        compare(testWalletModel.templateApplicationCalls, 1)
        compare(testWalletModel.lastTemplateRequestId, requestId)
        compare(testPaymentRequest.id, "")
        compare(findChild(page.draftCard, "requestPaymentMessageInput").text, "Lunch split")
        compare(findChild(page.draftCard, "requestPaymentAmountInput").text, "0.00100000")
        compare(findChild(page.draftCard, "requestPaymentYourNameInput").text, "Hal")
        compare(findChild(page.draftCard, "requestPaymentNoteSelfInput").text, "Counter note")
        verify(findChild(page.draftCard, "requestPaymentAmountField").visible)
        verify(findChild(page.draftCard, "requestPaymentMessageRow").visible)
        verify(findChild(page.draftCard, "requestPaymentLabelRow").visible)
        tryCompare(findChild(page.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore + 1)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore + 1)
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        verify(testWalletModel.receivingAddress.address !== originalAddress)
    }

    function test_request_again_subsequent_close_preserves_draft() {
        const page = createPage()
        page.ensureReceivingAddress(false, "p2sh-segwit")
        editField(page.draftCard, "requestPaymentAmountInput", "0.002").editingFinished()
        editField(page.draftCard, "requestPaymentMessageInput", "Team dinner").editingFinished()
        editField(page.draftCard, "requestPaymentYourNameInput", "Satoshi").editingFinished()
        editField(page.draftCard, "requestPaymentNoteSelfInput", "Split").editingFinished()
        const card = createRequest(page)
        const requestId = card.request.id

        page.repeatPaymentRequestRequested.connect(function(requestWallet, closedRequestId) {
            requestWallet.usePaymentRequestAsTemplate(closedRequestId)
        })
        findChild(card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
        findChild(card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(page.requestModal, "visible", false)
        tryCompare(findChild(page.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        const repeatedAddress = testWalletModel.receivingAddress.address
        const ensureCallsAfterRepeat = testWalletModel.ensureReceivingAddressCalls
        const sequenceAfterRepeat = testWalletModel.receivingAddressSequence

        // Opening and dismissing the modal later must not clobber the repeated draft or rotate its address.
        const outcomes = []
        page.requestModal.closedWithOutcome.connect(function(outcome, completedWallet, closedRequestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: closedRequestId })
        })
        verify(page.requestModal.openRequest(requestId))
        tryCompare(page.requestModal, "opened", true)
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)
        compare(outcomes.length, 1)
        compare(outcomes[0].outcome, PaymentRequestModal.Outcome.Dismissed)
        compare(testPaymentRequest.id, "")
        compare(testPaymentRequest.label, "Satoshi")
        compare(testPaymentRequest.message, "Team dinner")
        compare(testPaymentRequest.noteSelf, "Split")
        compare(testPaymentRequest.amount.satoshi, 200000)
        compare(findChild(page.draftCard, "requestPaymentYourNameInput").text, "Satoshi")
        compare(findChild(page.draftCard, "requestPaymentMessageInput").text, "Team dinner")
        compare(findChild(page.draftCard, "requestPaymentNoteSelfInput").text, "Split")
        compare(testWalletModel.receivingAddress.address, repeatedAddress)
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsAfterRepeat)
        compare(testWalletModel.receivingAddressSequence, sequenceAfterRepeat)
    }

    function test_request_again_failed_template_lookup_preserves_draft() {
        const page = createPage()
        const card = createRequest(page)
        const requestId = card.request.id
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)
        tryVerify(function() { return testWalletModel.receivingAddress.address !== "" })

        testPaymentRequest.label = "Keep active draft"
        testPaymentRequest.message = "Keep message"
        const reservedAddress = testWalletModel.receivingAddress.address
        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence
        testWalletModel.usePaymentRequestAsTemplateResult = false

        const repeatIntents = []
        page.repeatPaymentRequestRequested.connect(function(requestWallet, closedRequestId) {
            repeatIntents.push({ wallet: requestWallet, requestId: closedRequestId })
            verify(!requestWallet.usePaymentRequestAsTemplate(closedRequestId))
        })

        verify(page.requestModal.openRequest(requestId))
        tryCompare(page.requestModal, "opened", true)
        findChild(page.requestModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(page.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(page.requestModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(page.requestModal, "visible", false)

        compare(repeatIntents.length, 1)
        compare(repeatIntents[0].wallet, testWalletModel)
        compare(repeatIntents[0].requestId, requestId)
        compare(testWalletModel.templateApplicationCalls, 0)
        compare(testPaymentRequest.label, "Keep active draft")
        compare(testPaymentRequest.message, "Keep message")
        compare(testWalletModel.receivingAddress.address, reservedAddress)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore)
    }

    function test_request_again_cancelled_on_wallet_switch_or_unload() {
        const page = createPage()
        editField(page.draftCard, "requestPaymentMessageInput", "Original").editingFinished()
        const card = createRequest(page)
        const requestId = card.request.id

        testSecondWalletModel.currentPaymentRequest.label = "Wallet B draft"
        const outcomes = []
        const repeatIntents = []
        page.requestModal.closedWithOutcome.connect(function(outcome, completedWallet, closedRequestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: closedRequestId })
        })
        page.repeatPaymentRequestRequested.connect(function(requestWallet, closedRequestId) {
            repeatIntents.push({ wallet: requestWallet, requestId: closedRequestId })
            requestWallet.usePaymentRequestAsTemplate(closedRequestId)
        })

        Theme.motion.mode = "full"
        try {
            findChild(card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
            findChild(card, "requestPaymentAgainMenuButton").clicked()
            // Switch the page's wallet mid-close (during the exit transition).
            page.wallet = testSecondWalletModel
            tryCompare(page.requestModal, "visible", false)
            compare(outcomes.length, 1)
            compare(outcomes[0].outcome, PaymentRequestModal.Outcome.WalletChanged)
            compare(outcomes[0].wallet, null)
            compare(outcomes[0].requestId, "")
            compare(repeatIntents.length, 0)
            compare(testWalletModel.templateApplicationCalls, 0)
            compare(testSecondWalletModel.templateApplicationCalls, 0)
            // Switching wallets must not clear the newly bound wallet's draft.
            compare(testSecondWalletModel.currentPaymentRequest.label, "Wallet B draft")

            // Repeat cancelled when the opened wallet unloads (available becomes false) mid-close.
            page.wallet = testWalletModel
            verify(page.requestModal.openRequest(requestId))
            tryCompare(page.requestModal, "opened", true)
            findChild(page.requestModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(page.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(page.requestModal.card, "requestPaymentAgainMenuButton").clicked()
            testWalletModel.available = false
            tryCompare(page.requestModal, "visible", false)
            compare(outcomes.length, 2)
            compare(outcomes[1].outcome, PaymentRequestModal.Outcome.WalletChanged)
            compare(outcomes[1].wallet, null)
            compare(outcomes[1].requestId, "")
            compare(repeatIntents.length, 0)
            compare(testWalletModel.templateApplicationCalls, 0)

            // A -> B -> A during dismissal keeps WalletChanged and never clears A's draft or repeats.
            testWalletModel.available = true
            verify(page.requestModal.openRequest(requestId))
            tryCompare(page.requestModal, "opened", true)
            page.presentedWallet = testWalletModel
            page.presentedRequestId = requestId
            testWalletModel.currentPaymentRequest.id = requestId
            testWalletModel.currentPaymentRequest.label = "Keep A draft"
            page.requestModal.close()
            verify(page.requestModal.visible)
            page.wallet = testSecondWalletModel
            page.wallet = testWalletModel
            tryCompare(page.requestModal, "visible", false)
            compare(outcomes.length, 3)
            compare(outcomes[2].outcome, PaymentRequestModal.Outcome.WalletChanged)
            compare(outcomes[2].wallet, null)
            compare(outcomes[2].requestId, "")
            compare(repeatIntents.length, 0)
            compare(testWalletModel.templateApplicationCalls, 0)
            compare(testWalletModel.currentPaymentRequest.id, requestId)
            compare(testWalletModel.currentPaymentRequest.label, "Keep A draft")

            // A -> B -> A during Repeat close also cancels cleanly with WalletChanged.
            verify(page.requestModal.openRequest(requestId))
            tryCompare(page.requestModal, "opened", true)
            findChild(page.requestModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(page.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(page.requestModal.card, "requestPaymentAgainMenuButton").clicked()
            verify(page.requestModal.visible)
            page.wallet = testSecondWalletModel
            page.wallet = testWalletModel
            tryCompare(page.requestModal, "visible", false)
            compare(outcomes.length, 4)
            compare(outcomes[3].outcome, PaymentRequestModal.Outcome.WalletChanged)
            compare(outcomes[3].wallet, null)
            compare(outcomes[3].requestId, "")
            compare(repeatIntents.length, 0)
            compare(testWalletModel.templateApplicationCalls, 0)
            compare(testWalletModel.currentPaymentRequest.id, requestId)
            compare(testWalletModel.currentPaymentRequest.label, "Keep A draft")
        } finally {
            testWalletModel.available = true
            Theme.motion.resetMode()
        }
    }

    function test_empty_request_reverted_edit_restores_copy_data() {
        return [
            {tag: "private-note", field: "requestPaymentNoteSelfInput"},
            {tag: "message", field: "requestPaymentMessageInput"},
            {tag: "recipient", field: "requestPaymentYourNameInput"},
        ]
    }
    function test_empty_request_reverted_edit_restores_copy(data) {
        const page = createPage()
        page.draftCard.createRequest()
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        const copy = findChild(card, "requestPaymentCopyButton")
        const update = findChild(card, "requestPaymentUpdateButton")
        verify(copy.visible)

        editField(card, data.field, "Temporary detail")
        verify(card.modified)
        verify(update.enabled)
        verify(!copy.visible)
        editField(card, data.field, "")
        verify(!card.modified)
        verify(!update.visible)
        verify(copy.visible)
        verify(copy.enabled)
        verify(!findChild(card, "requestPaymentError").visible)
        compare(card.request.noteSelf, "")
        compare(card.request.message, "")
        compare(card.request.label, "")
    }

    function editField(card, objectName, text) {
        if (!card.modalView && objectName === "requestPaymentYourNameInput") card.showRecipientName = true
        const input = findChild(card, objectName)
        input.forceActiveFocus()
        input.text = text
        input.textEdited()
        return input
    }

    function test_fields_save_explicitly_without_changing_address() {
        const card = createRequest(createPage())
        const address = card.request.address
        const input = editField(card, "requestPaymentYourNameInput", "Friday coffee")
        findChild(card, "requestPaymentMessageInput").forceActiveFocus()
        compare(card.request.label, "Request")
        verify(card.saveFields())
        compare(card.request.label, "Friday coffee")
        compare(card.request.address, address)
        verify(card.sharing)
        verify(findChild(card, "requestPaymentQRImage").visible)
        editField(card, "requestPaymentYourNameInput", "")
        findChild(card, "requestPaymentMessageInput").forceActiveFocus()
        verify(card.saveFields())
        compare(card.request.label, "")
        compare(card.request.address, address)
    }

    function openClosePrompt(modal) {
        findChild(modal.card, "paymentRequestModalClose").clicked()
        tryCompare(modal.closePrompt, "opened", true)
        return modal.closePrompt
    }

    function test_clean_and_reverted_requests_close_without_prompt() {
        const page = createPage()
        const card = createRequest(page)
        editField(card, "requestPaymentMessageInput", "Draft")
        editField(card, "requestPaymentMessageInput", "")
        findChild(card, "paymentRequestModalClose").clicked()
        tryCompare(page.requestModal, "visible", false)
        verify(!page.requestModal.closePrompt.visible)
    }

    function test_escape_and_keep_editing_preserve_changes_until_discard() {
        const page = createPage()
        const card = createRequest(page)
        const modal = page.requestModal
        const input = editField(card, "requestPaymentMessageInput", "Draft")
        compare(modal.closePolicy, Popup.NoAutoClose)
        keyClick(Qt.Key_Escape)
        tryCompare(modal.closePrompt, "opened", true)
        keyClick(Qt.Key_Escape)
        tryCompare(modal.closePrompt, "visible", false)
        verify(modal.opened)
        compare(input.text, "Draft")
        const prompt = openClosePrompt(modal)
        findChild(prompt.contentItem, "paymentRequestKeepEditingButton").clicked()
        tryCompare(prompt, "visible", false)
        compare(input.text, "Draft")
        verify(!modal.openRequest(card.request.id))
        openClosePrompt(modal)
        findChild(prompt.contentItem, "paymentRequestDiscardButton").clicked()
        tryCompare(modal, "visible", false)
        compare(card.request.message, "")
        verify(!card.modified)
    }

    function test_save_on_close_keeps_invalid_amount_for_correction() {
        const page = createPage()
        const card = createRequest(page)
        const amount = editField(card, "requestPaymentAmountInput", ".")
        const prompt = openClosePrompt(page.requestModal)
        findChild(prompt.contentItem, "paymentRequestSaveCloseButton").clicked()
        tryCompare(prompt, "visible", false)
        verify(page.requestModal.opened)
        verify(!page.requestModal.busy)
        verify(card.amountErrorText !== "")
        compare(amount.text, ".")
        compare(card.request.amount.satoshi, 0)
    }

    function test_save_on_close_retries_after_failure() {
        const page = createPage()
        const card = createRequest(page)
        const input = editField(card, "requestPaymentMessageInput", "Invoice 15")
        const prompt = openClosePrompt(page.requestModal)
        const save = findChild(prompt.contentItem, "paymentRequestSaveCloseButton")
        testWalletModel.receiveRequestReconciliationPending = true
        verify(!save.enabled)
        testWalletModel.receiveRequestReconciliationPending = false
        verify(save.enabled)
        testWalletModel.updatePaymentRequestResult = false
        save.clicked()
        tryCompare(prompt, "visible", false)
        verify(page.requestModal.opened)
        verify(card.errorText !== "")
        compare(input.text, "Invoice 15")
        compare(card.request.message, "")
        testWalletModel.updatePaymentRequestResult = true
        openClosePrompt(page.requestModal)
        save.clicked()
        tryCompare(page.requestModal, "visible", false)
        compare(card.request.message, "Invoice 15")
    }

    function test_save_on_close_waits_for_matching_update() {
        const page = createPage()
        const card = createRequest(page)
        const modal = page.requestModal
        card.request.paymentReceived = true
        const note = editField(card, "requestPaymentNoteSelfInput", "Private")
        testWalletModel.deferPaymentRequestUpdate = true
        const prompt = openClosePrompt(modal)
        findChild(prompt.contentItem, "paymentRequestSaveCloseButton").clicked()
        tryCompare(prompt, "visible", false)
        testWalletModel.paymentRequestUpdated("other", true)
        verify(modal.opened && modal.busy)
        verify(!note.enabled)
        verify(!card.saveFields())
        testWalletModel.paymentRequestUpdated(card.request.id, false)
        verify(modal.opened && !modal.busy)
        compare(note.text, "Private")
        verify(note.enabled)
        verify(card.errorText !== "")
        // A normal Update after a failed Save must not close the editor.
        testWalletModel.deferPaymentRequestUpdate = false
        verify(card.saveFields())
        compare(card.request.noteSelf, "Private")
        verify(modal.opened)
    }

    function test_received_payment_freezes_fields_and_hides_sharing() {
        const card = createRequest(createPage())
        const message = editField(card, "requestPaymentMessageInput", "Uncommitted message")
        card.request.receivedAmountSatoshi = 141
        card.request.paymentReceived = true
        compare(card.request.message, "")
        compare(message.text, "")
        verify(!card.sharing)
        verify(!findChild(card, "requestPaymentQRPlaceholder").visible)
        const summary = findChild(card, "requestPaymentReceivedSummary")
        verify(summary.visible)
        compare(summary.amountValue, "0.00000141")
        verify(!findChild(card, "requestPaymentReceivedIcon").dashed)
        findChild(card, "paymentRequestMoreButton").clicked()
        const menu = findChild(card, "paymentRequestMoreMenu")
        tryCompare(menu, "opened", true)
        verify(!findChild(card, "requestPaymentCopyQRMenuButton").visible)
        verify(!findChild(card, "requestPaymentSaveQRMenuButton").visible)
        verify(findChild(card, "requestPaymentDeleteMenuButton").visible)
        menu.close()
        verify(!findChild(card, "requestPaymentAddressText").interactive)
        verify(!findChild(card, "requestPaymentAmountInput").enabled)
        verify(!findChild(card, "requestPaymentYourNameInput").enabled)
        verify(!message.enabled)
        const note = editField(card, "requestPaymentNoteSelfInput", "Received, thank you")
        note.editingFinished()
        verify(card.saveFields())
        compare(card.request.noteSelf, "Received, thank you")
    }

    function test_saved_request_cannot_be_shared_while_payment_scan_is_pending() {
        const page = createPage()
        const saved = createRequest(page)
        const requestId = saved.request.id
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)
        testWalletModel.receiveRequestReconciliationPending = true
        verify(page.requestModal.openRequest(requestId))
        tryCompare(page.requestModal, "opened", true)
        const card = page.requestModal.card
        verify(!card.sharing)
        verify(!findChild(card, "requestPaymentQRImage").visible)
        verify(!findChild(card, "requestPaymentCopyButton").enabled)
        verify(!findChild(card, "requestPaymentAddressText").interactive)
        card.copyRequest()

        // The saved unpaid flag can be stale until the scan marks a payment.
        card.request.paymentReceived = true
        testWalletModel.receiveRequestReconciliationPending = false
        verify(!card.sharing)
        verify(!findChild(card, "requestPaymentQRImage").visible)
        verify(!findChild(card, "requestPaymentCopyButton").visible)
    }

    function test_payment_arrival_preserves_private_note_draft() {
        const card = createRequest(createPage())
        const note = editField(card, "requestPaymentNoteSelfInput", "Keep this draft")
        card.request.paymentReceived = true
        compare(note.text, "Keep this draft")
        verify(note.enabled)
        note.editingFinished()
        verify(card.saveFields())
        compare(card.request.noteSelf, "Keep this draft")
    }

    function markPickedAddressPaid(page) {
        const card = page.draftCard
        const picked = testWalletModel.receivingAddress.address
        // Addresses starts the draft with the address picked there.
        testPaymentRequest.address = picked
        editField(card, "requestPaymentMessageInput", "Lunch")
        verify(!card.pickedAddressPaid)
        testWalletModel.receivingAddress.paymentReceived = true
        // Let the page react to the payment before checking it kept the address.
        wait(50)
        compare(testWalletModel.receivingAddress.address, picked)
        compare(testPaymentRequest.address, picked)
        verify(card.pickedAddressPaid)
        return picked
    }

    function test_paid_picked_address_waits_for_a_new_address() {
        const page = createPage()
        const card = page.draftCard
        const picked = markPickedAddressPaid(page)
        const banner = findChild(card, "requestPaymentPickedAddressPaid")
        verify(banner.message.length > 0)
        compare(banner.primaryButtonText, "New address")
        compare(banner.dismissButtonText, "Cancel")
        verify(!findChild(card, "requestPaymentGenerateButton").enabled)
        card.createRequest()
        compare(testPaymentRequest.id, "")
        compare(testPaymentRequest.address, picked)

        banner.primaryClicked()
        const fresh = testWalletModel.receivingAddress.address
        verify(fresh !== "" && fresh !== picked)
        compare(testPaymentRequest.address, "")
        verify(!card.pickedAddressPaid)
        compare(findChild(card, "requestPaymentMessageInput").text, "Lunch")
        verify(findChild(card, "requestPaymentGenerateButton").enabled)
        card.createRequest()
        tryCompare(page.requestModal, "opened", true)
        compare(testPaymentRequest.address, fresh)
        compare(testPaymentRequest.message, "Lunch")
    }

    function test_paid_picked_address_cancel_discards_the_draft() {
        const page = createPage()
        const card = page.draftCard
        const picked = markPickedAddressPaid(page)
        const spy = createTemporaryQmlObject("import QtTest 1.2; SignalSpy { signalName: \"addressHistoryRequested\" }", this)
        spy.target = page
        findChild(card, "requestPaymentPickedAddressPaid").dismissClicked()
        compare(spy.count, 1)
        compare(testPaymentRequest.id, "")
        compare(testPaymentRequest.address, "")
        compare(testPaymentRequest.message, "")
        compare(findChild(card, "requestPaymentMessageInput").text, "")
        verify(testWalletModel.receivingAddress.address !== picked)
        verify(!testWalletModel.receivingAddress.paymentReceived)
        verify(!card.pickedAddressPaid)
    }

    function test_amount_input_rejects_invalid_characters_and_preserves_precision() {
        const card = createRequest(createPage())
        optionsModel.displayUnit = BitcoinAmount.BTC
        const input = editField(card, "requestPaymentAmountInput", "0.12345678")
        input.cursorPosition = input.text.length
        keyClick("9")
        compare(input.text, "0.12345678")
        keyClick(".")
        keyClick("x")
        compare(input.text, "0.12345678")
        input.editingFinished()
        verify(card.saveFields())
        compare(card.request.amount.satoshi, 12345678)
        compare(input.text, "0.12345678")
    }

    function test_unit_toggle_updates_app_without_converting_edited_text() {
        const page = createPage()
        const card = createRequest(page)
        optionsModel.displayUnit = BitcoinAmount.BTC
        const input = editField(card, "requestPaymentAmountInput", "12")
        findChild(card, "requestPaymentAmountUnitToggle").clicked()
        compare(card.amountUnit, BitcoinAmount.SAT)
        compare(optionsModel.displayUnit, BitcoinAmount.SAT)
        compare(page.draftCard.amountUnit, BitcoinAmount.SAT)
        compare(input.text, "12")
        verify(card.saveFields())
        compare(card.request.amount.satoshi, 12)
        findChild(card, "requestPaymentAmountUnitToggle").clicked()
        compare(input.text, "0.00000012")
        verify(!findChild(card, "requestPaymentUpdateButton").enabled)
        compare(card.request.amount.satoshi, 12)
        compare(optionsModel.displayUnit, BitcoinAmount.BTC)
        compare(page.draftCard.amountUnit, BitcoinAmount.BTC)
        optionsModel.displayUnit = BitcoinAmount.SAT
        compare(card.amountUnit, BitcoinAmount.SAT)
        optionsModel.displayUnit = BitcoinAmount.BTC
    }

    function test_reverting_invalid_amount_clears_error_data() {
        return [{tag: "draft", saved: false}, {tag: "saved", saved: true}]
    }
    function test_reverting_invalid_amount_clears_error(data) {
        optionsModel.displayUnit = BitcoinAmount.SAT
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", "1").editingFinished()
        const card = data.saved ? createRequest(page) : page.draftCard
        compare(card.request.amount.satoshi, 1)
        editField(card, "requestPaymentAmountInput", "1.5").editingFinished()
        if (data.saved) findChild(card, "requestPaymentUpdateButton").clicked()
        verify(card.errorText.length > 0)

        editField(card, "requestPaymentAmountInput", "1").editingFinished()
        compare(card.errorText, "")
        verify(!findChild(card, "requestPaymentError").visible)
        verify(!card.modified)
        compare(card.request.amount.satoshi, 1)
        if (data.saved) {
            verify(!findChild(card, "requestPaymentUpdateButton").visible)
            verify(findChild(card, "requestPaymentCopyButton").visible)
        }
    }

    function test_returning_to_receive_preserves_invalid_amount_error() {
        optionsModel.displayUnit = BitcoinAmount.SAT
        const page = createPage()
        const card = page.draftCard
        editField(card, "requestPaymentAmountInput", "1.5").editingFinished()
        const error = card.errorText
        verify(error.length > 0)
        page.visible = false
        page.visible = true
        waitForRendering(page)
        compare(findChild(card, "requestPaymentAmountInput").text, "1.5")
        compare(card.errorText, error)
        verify(findChild(card, "requestPaymentError").visible)

        editField(card, "requestPaymentNoteSelfInput", "Private note").editingFinished()
        compare(card.errorText, error)
        card.createRequest()
        compare(card.request.id, "")
        verify(!page.requestModal.visible)
    }

    function test_address_errors_are_independent_of_amount_validation() {
        optionsModel.displayUnit = BitcoinAmount.SAT
        const page = createPage()
        const card = page.draftCard
        testWalletModel.ensureReceivingAddressResult = false
        page.prepareReceivingAddress()
        const addressError = card.errorText
        verify(addressError.length > 0)
        editField(card, "requestPaymentNoteSelfInput", "Private note").editingFinished()
        compare(card.errorText, addressError)
        card.clearForm()
        compare(card.errorText, addressError)

        editField(card, "requestPaymentAmountInput", "1.5").editingFinished()
        const amountError = card.errorText
        verify(amountError.length > 0 && amountError !== addressError)
        testWalletModel.ensureReceivingAddressResult = true
        page.prepareReceivingAddress()
        compare(page.addressErrorText, "")
        compare(card.errorText, amountError)
        editField(card, "requestPaymentAmountInput", "1").editingFinished()
        compare(card.errorText, "")
    }

    function test_reverting_amount_preserves_unrelated_action_error() {
        optionsModel.displayUnit = BitcoinAmount.SAT
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", "1").editingFinished()
        const card = createRequest(page)
        card.actionErrorText = "The changes could not be saved. Please try again."
        const error = card.errorText
        verify(error.length > 0)
        editField(card, "requestPaymentAmountInput", "1.5").editingFinished()
        verify(!card.saveFields())
        editField(card, "requestPaymentAmountInput", "1").editingFinished()
        compare(card.errorText, error)
        verify(!card.modified)
    }

    function test_fractional_sats_and_out_of_range_amounts_never_save() {
        const page = createPage()
        const card = page.draftCard
        optionsModel.displayUnit = BitcoinAmount.SAT
        editField(card, "requestPaymentAmountInput", "1.5")
        card.createRequest()
        compare(card.request.id, "")
        verify(card.errorText.length > 0)
        optionsModel.displayUnit = BitcoinAmount.BTC
        editField(card, "requestPaymentAmountInput", "21000000.00000001")
        card.createRequest()
        compare(card.request.id, "")
        editField(card, "requestPaymentAmountInput", "21000000.00000000")
        verify(card.saveFields())
        compare(card.request.amount.satoshi, 2100000000000000)
    }

    function test_delete_menu_closes_modal_and_clears_matching_request() {
        const page = createPage()
        const card = createRequest(page)
        const requestId = card.request.id
        // Stale draft-card state must be cleared when deleting the presented request.
        page.draftCard.amountErrorText = "Stale amount error"
        const draftMessage = findChild(page.draftCard, "requestPaymentMessageInput")
        draftMessage.text = "Stale edit"
        draftMessage.textEdited()
        verify(page.draftCard.modified)
        findChild(card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
        verify(findChild(card, "requestPaymentCopyQRMenuButton").visible)
        verify(findChild(card, "requestPaymentSaveQRMenuButton").visible)
        findChild(card, "requestPaymentDeleteMenuButton").clicked()
        const confirmation = findChild(card, "requestPaymentDeleteConfirmation")
        tryCompare(confirmation, "opened", true)
        verify(page.requestModal.opened)
        findChild(confirmation.contentItem, "deletePaymentRequestConfirmButton").clicked()
        tryCompare(page.requestModal, "visible", false)
        compare(testWalletModel.lastRemovedRequestId, requestId)
        compare(card.request.id, "")
        compare(testPaymentRequest.id, "")
        verify(page.draftCard.visible)
        compare(page.draftCard.amountErrorText, "")
        verify(!page.draftCard.modified)
        compare(draftMessage.text, "")
    }

    function test_delete_failure_preserves_request_and_modal() {
        const page = createPage()
        const card = createRequest(page)
        const requestId = card.request.id
        testWalletModel.removeReceiveRequestResult = false
        findChild(card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
        findChild(card, "requestPaymentDeleteMenuButton").clicked()
        const confirmation = findChild(card, "requestPaymentDeleteConfirmation")
        tryCompare(confirmation, "opened", true)
        findChild(confirmation.contentItem, "deletePaymentRequestConfirmButton").clicked()
        tryCompare(findChild(card, "requestPaymentDeleteConfirmationError"), "opened", true)
        verify(page.requestModal.opened)
        compare(card.request.id, requestId)
        compare(testWalletModel.lastRemovedRequestId, "")
    }

    function test_delete_then_wallet_switch_during_exit_clears_request_and_prepares_fresh_address() {
        const page = createPage()
        testSecondWalletModel.currentPaymentRequest.label = "Wallet B draft"
        testSecondWalletModel.currentPaymentRequest.message = "Keep B"

        Theme.motion.mode = "full"
        try {
            const card = createRequest(page)
            const requestId = card.request.id
            const deletedAddress = card.request.address
            compare(testWalletModel.currentPaymentRequest.id, requestId)
            compare(testWalletModel.detailPaymentRequest.id, requestId)
            verify(!testWalletModel.receiveAddress.hasUsableAddress)

            findChild(card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(card, "paymentRequestMoreMenu"), "opened", true)
            findChild(card, "requestPaymentDeleteMenuButton").clicked()
            const confirmation = findChild(card, "requestPaymentDeleteConfirmation")
            tryCompare(confirmation, "opened", true)
            verify(page.requestModal.opened)
            findChild(confirmation.contentItem, "deletePaymentRequestConfirmButton").clicked()

            // Deletion succeeded while the modal is still exiting under full motion.
            // currentPaymentRequest clears right away; detailPaymentRequest stays populated
            // until the exit finishes so the modal does not blank out mid-fade.
            tryCompare(testWalletModel, "lastRemovedRequestId", requestId)
            verify(page.requestModal.visible)
            compare(testWalletModel.currentPaymentRequest.id, "")
            compare(testWalletModel.detailPaymentRequest.id, requestId)

            page.wallet = testSecondWalletModel
            tryCompare(page.requestModal, "visible", false)
            compare(testWalletModel.currentPaymentRequest.id, "")
            compare(testWalletModel.detailPaymentRequest.id, "")
            compare(testSecondWalletModel.currentPaymentRequest.label, "Wallet B draft")
            compare(testSecondWalletModel.currentPaymentRequest.message, "Keep B")

            page.wallet = testWalletModel
            compare(testWalletModel.currentPaymentRequest.id, "")
            compare(testWalletModel.detailPaymentRequest.id, "")
            verify(!page.requestModal.visible)
            tryCompare(testWalletModel.receiveAddress, "hasUsableAddress", true)
            verify(testWalletModel.receiveAddress.address !== "" && testWalletModel.receiveAddress.address !== deletedAddress)
            compare(testSecondWalletModel.currentPaymentRequest.label, "Wallet B draft")
            compare(testSecondWalletModel.currentPaymentRequest.message, "Keep B")
        } finally {
            Theme.motion.resetMode()
        }
    }

    function test_clearing_unsaved_draft_drops_invalid_amount_and_error() {
        const page = createPage()
        compare(testPaymentRequest.id, "")
        const input = editField(page.draftCard, "requestPaymentAmountInput", "99999999999")
        input.editingFinished()
        verify(page.draftCard.amountErrorText.length > 0)
        compare(input.text, "99999999999")

        testPaymentRequest.clear()
        compare(page.draftCard.amountErrorText, "")
        compare(input.text, "")
    }

    function test_request_again_over_invalid_draft_resets_fields_and_errors() {
        const page = createPage()
        editField(page.draftCard, "requestPaymentAmountInput", "0.002").editingFinished()
        editField(page.draftCard, "requestPaymentMessageInput", "Lunch").editingFinished()
        const savedCard = createRequest(page)
        const requestId = savedCard.request.id
        page.requestModal.close()
        tryCompare(page.requestModal, "visible", false)
        compare(testPaymentRequest.id, "")

        const amountInput = editField(page.draftCard, "requestPaymentAmountInput", "99999999999")
        amountInput.editingFinished()
        verify(page.draftCard.amountErrorText.length > 0)
        compare(amountInput.text, "99999999999")

        page.repeatPaymentRequestRequested.connect(function(requestWallet, closedRequestId) {
            requestWallet.usePaymentRequestAsTemplate(closedRequestId)
        })
        verify(page.requestModal.openRequest(requestId))
        tryCompare(page.requestModal, "opened", true)
        findChild(page.requestModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(page.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(page.requestModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(page.requestModal, "visible", false)

        compare(page.draftCard.amountErrorText, "")
        compare(page.draftCard.actionErrorText, "")
        verify(!page.draftCard.modified)
        compare(amountInput.text, "0.00200000")
        compare(findChild(page.draftCard, "requestPaymentMessageInput").text, "Lunch")
    }

    function test_wallet_unload_closes_open_modal_with_wallet_changed() {
        const page = createPage()
        createRequest(page)
        verify(page.requestModal.opened)

        const outcomes = []
        page.requestModal.closedWithOutcome.connect(function(outcome, completedWallet, closedRequestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: closedRequestId })
        })

        try {
            testWalletModel.available = false
            tryCompare(page.requestModal, "visible", false)
            compare(outcomes.length, 1)
            compare(outcomes[0].outcome, PaymentRequestModal.Outcome.WalletChanged)
            compare(outcomes[0].wallet, null)
            compare(outcomes[0].requestId, "")
        } finally {
            testWalletModel.available = true
        }
    }

    function test_history_button_requests_navigation() {
        const page = createPage()
        let requests = 0
        page.addressHistoryRequested.connect(function() { ++requests })
        findChild(page, "receiveMoreButton").clicked()
        tryCompare(findChild(page, "receiveMoreMenu"), "opened", true)
        findChild(page, "requestPaymentHistoryButton").clicked()
        tryCompare(findChild(page, "receiveMoreMenu"), "opened", false)
        compare(requests, 1)
    }

    function test_saved_paid_request_conceals_amount_even_on_focus() {
        const page = createPage()
        try {
            optionsModel.hideAmounts = true
            const draftAmount = findChild(page, "requestPaymentAmountInput")
            const draftMask = findChild(page, "requestPaymentAmountInputMask")
            verify(draftAmount !== null)
            verify(draftMask !== null)
            // Draft requests remain unmasked so the user can enter an amount.
            compare(draftAmount.echoMode, TextInput.Normal)
            compare(draftMask.visible, false)

            // A saved, paid request in the modal stays concealed even if focused.
            const saved = createRequest(page)
            saved.request.paymentReceived = true
            const savedAmount = findChild(saved, "requestPaymentAmountInput")
            const savedMask = findChild(saved, "requestPaymentAmountInputMask")
            verify(savedAmount !== null)
            verify(savedMask !== null)
            compare(savedAmount.echoMode, TextInput.NoEcho)
            compare(savedMask.visible, true)

            savedAmount.forceActiveFocus()
            compare(savedAmount.echoMode, TextInput.NoEcho)
            compare(savedMask.visible, true)

            optionsModel.hideAmounts = false
            compare(savedAmount.echoMode, TextInput.Normal)
            compare(savedMask.visible, false)
            page.requestModal.close()
        } finally {
            optionsModel.hideAmounts = false
        }
    }

    function test_hide_amounts_conceals_saved_amount_but_keeps_unpaid_qr_scannable() {
        const page = createPage()
        try {
            optionsModel.hideAmounts = true
            const saved = createRequest(page)
            const savedAmount = findChild(saved, "requestPaymentAmountInput")
            const savedMask = findChild(saved, "requestPaymentAmountInputMask")
            const qrImage = findChild(saved, "requestPaymentQRImage")
            verify(savedAmount !== null)
            verify(savedMask !== null)
            verify(qrImage !== null)
            compare(savedAmount.echoMode, TextInput.NoEcho)
            compare(savedMask.visible, true)
            // Unpaid request QR stays scannable while Hide amounts conceals displayed text.
            compare(qrImage.visible, true)
            verify(qrImage.code.length > 0)
            compare(qrImage.code, saved.request.qrPayload)
            page.requestModal.close()
        } finally {
            optionsModel.hideAmounts = false
        }
    }

    function test_address_type_picker_binds_directly_with_object_names() {
        const page = createPage()
        mouseClick(findChild(page, "receiveAddressSettingsButton"))
        const menu = findChild(page, "receiveAddressTypeMenu")
        tryCompare(menu, "opened", true)
        const picker = findChild(page, "receiveAddressTypePicker")
        compare(picker.model.length, testWalletModel.availableReceiveAddressTypes.length)
        tryVerify(function() { return picker.itemAtIndex(3) !== null })
        for (let i = 0; i < picker.model.length; ++i) {
            const typeId = testWalletModel.availableReceiveAddressTypes[i].id
            compare(picker.itemAtIndex(i).objectName, "receiveAddressType_" + typeId)
            compare(picker.itemAtIndex(i).subtitleObjectName, "receiveAddressTypeDescription_" + typeId)
        }
        menu.close()
        tryCompare(menu, "visible", false)
    }

    function test_visibility_binding_keeps_generation_lazy_and_blocks_hidden_prompt() {
        testWalletModel.ensureReceivingAddressResult = false
        testWalletModel.ensureReceivingAddressNeedsUnlock = true
        const page = createTemporaryObject(requestPaymentComponent, this, {
            width: 900, height: 700, wallet: testWalletModel, visible: false
        })
        verify(page !== null)
        const popup = findChild(page, "receivePassphrasePopup")
        verify(popup !== null)
        compare(testWalletModel.receiveAddress.active, false)
        compare(testWalletModel.ensureReceivingAddressCalls, 0)
        verify(!popup.visible)

        // Making the page visible activates the wallet's ReceiveAddressModel and opens the prompt.
        page.visible = true
        compare(testWalletModel.receiveAddress.active, true)
        compare(testWalletModel.ensureReceivingAddressCalls, 1)
        tryCompare(popup, "opened", true)

        // Hiding the page deactivates the model and closes the prompt without looping.
        page.visible = false
        compare(testWalletModel.receiveAddress.active, false)
        tryCompare(popup, "visible", false)
        compare(testWalletModel.receiveAddress.needsUnlock, false)
    }

    function test_wallet_switching_updates_active_binding_and_prompt_per_wallet() {
        testWalletModel.ensureReceivingAddressResult = false
        testWalletModel.ensureReceivingAddressNeedsUnlock = true
        testSecondWalletModel.ensureReceivingAddressResult = true
        testSecondWalletModel.ensureReceivingAddressNeedsUnlock = false

        const page = createTemporaryObject(requestPaymentComponent, this, {
            width: 900, height: 700, wallet: testWalletModel
        })
        verify(page !== null)
        const popup = findChild(page, "receivePassphrasePopup")
        verify(popup !== null)
        compare(testWalletModel.receiveAddress.active, true)
        compare(testSecondWalletModel.receiveAddress.active, false)
        tryCompare(popup, "opened", true)

        // Switching to a second wallet deactivates the first, closes its unlock prompt,
        // and activates the second wallet's ReceiveAddressModel.
        page.wallet = testSecondWalletModel
        compare(testWalletModel.receiveAddress.active, false)
        compare(testSecondWalletModel.receiveAddress.active, true)
        tryCompare(popup, "visible", false)
        verify(testSecondWalletModel.receiveAddress.hasUsableAddress)
        compare(testSecondWalletModel.receiveAddress.status, ReceiveAddressModel.Ready)

        // Switching back to a locked wallet opens the prompt for that wallet without cancelling it.
        const cancelsBefore = testWalletModel.cancelReceivingAddressUnlockCalls
        page.wallet = testWalletModel
        compare(testSecondWalletModel.receiveAddress.active, false)
        compare(testWalletModel.receiveAddress.active, true)
        tryCompare(popup, "opened", true)
        compare(testWalletModel.cancelReceivingAddressUnlockCalls, cancelsBefore)
    }

    function test_passphrase_unlock_retry_and_cancel_do_not_reopen_loop() {
        testWalletModel.ensureReceivingAddressResult = false
        testWalletModel.ensureReceivingAddressNeedsUnlock = true
        testWalletModel.expectedReceivingPassphrase = "secret"
        const page = createTemporaryObject(requestPaymentComponent, this, { width: 900, height: 700, wallet: testWalletModel })
        verify(page !== null)
        const popup = findChild(page, "receivePassphrasePopup")
        verify(popup !== null)
        tryCompare(popup, "opened", true)

        // Wrong password keeps the popup open with an inline error.
        const field = findChild(popup.contentItem, "receivePassphraseField")
        verify(field !== null)
        field.text = "wrong"
        findChild(popup.contentItem, "receivePassphraseConfirmButton").clicked()
        tryVerify(function() { return popup.errorText.indexOf("incorrect") >= 0 })
        verify(popup.opened)

        // Cancelling clears NeedsUnlock and must not immediately reopen the popup.
        const cancelsBefore = testWalletModel.cancelReceivingAddressUnlockCalls
        findChild(popup.contentItem, "receivePassphraseCancelButton").clicked()
        tryCompare(popup, "visible", false)
        verify(testWalletModel.cancelReceivingAddressUnlockCalls > cancelsBefore)
        verify(!testWalletModel.receiveAddress.needsUnlock)
        wait(20)
        verify(!popup.visible)

        // Returning to Receive retries and opens the unlock prompt again; correct password closes it.
        page.visible = false
        page.visible = true
        tryCompare(popup, "opened", true)
        compare(popup.errorText, "")
        field.text = "secret"
        findChild(popup.contentItem, "receivePassphraseConfirmButton").clicked()
        tryCompare(popup, "visible", false)
        compare(testWalletModel.receiveAddress.status, ReceiveAddressModel.Ready)
        verify(testWalletModel.receiveAddress.address !== "")
    }

    function test_retry_preserves_explicit_next_and_address_type() {
        const page = createPage()
        const first = testWalletModel.receiveAddress.address
        testWalletModel.ensureReceivingAddressResult = false
        page.ensureReceivingAddress(true, "legacy")
        verify(page.addressErrorText.length > 0)
        compare(testWalletModel.receiveAddress.status, ReceiveAddressModel.Error)

        testWalletModel.ensureReceivingAddressResult = true
        page.draftCard.retryAddressRequested()
        compare(testWalletModel.lastEnsureNext, true)
        compare(testWalletModel.lastEnsureAddressType, "legacy")
        compare(page.addressErrorText, "")
        compare(testWalletModel.receiveAddress.addressType, "legacy")
        verify(testWalletModel.receiveAddress.address !== first)
    }

    function test_paid_receiving_address_rotates_once_for_matching_address() {
        const page = createPage()
        const original = testWalletModel.receiveAddress.address
        const callsBefore = testWalletModel.ensureReceivingAddressCalls
        testWalletModel.receivingAddress.paymentReceived = true
        tryVerify(function() { return testWalletModel.receiveAddress.address !== original })
        compare(testWalletModel.ensureReceivingAddressCalls, callsBefore + 1)
        verify(!testWalletModel.receiveAddress.paymentReceived)
    }

    function test_wallet_switch_preserves_both_wallets_drafts() {
        const draftA = testWalletModel.currentPaymentRequest
        const draftB = testSecondWalletModel.currentPaymentRequest
        const page = createTemporaryObject(requestPaymentComponent, this, {
            width: 900, height: 700, wallet: testWalletModel
        })
        verify(page !== null)
        try {
            draftA.clear()
            draftB.clear()
            draftA.amount.satoshi = 120000
            draftA.label = "Alice"
            draftA.message = "Invoice A"
            draftA.noteSelf = "Note A"
            draftB.amount.satoshi = 340000
            draftB.label = "Bob"
            draftB.message = "Invoice B"
            draftB.noteSelf = "Note B"

            page.wallet = testSecondWalletModel
            compare(draftA.label, "Alice")
            compare(draftA.message, "Invoice A")
            compare(draftA.noteSelf, "Note A")
            compare(draftA.amount.satoshi, 120000)
            compare(draftB.label, "Bob")
            compare(draftB.message, "Invoice B")
            compare(draftB.noteSelf, "Note B")
            compare(draftB.amount.satoshi, 340000)
            compare(findChild(page.draftCard, "requestPaymentMessageInput").text, "Invoice B")
            compare(findChild(page.draftCard, "requestPaymentNoteSelfInput").text, "Note B")

            page.wallet = testWalletModel
            compare(draftA.label, "Alice")
            compare(draftA.message, "Invoice A")
            compare(draftA.noteSelf, "Note A")
            compare(draftA.amount.satoshi, 120000)
            compare(draftB.label, "Bob")
            compare(draftB.message, "Invoice B")
            compare(draftB.noteSelf, "Note B")
            compare(draftB.amount.satoshi, 340000)
            compare(findChild(page.draftCard, "requestPaymentMessageInput").text, "Invoice A")
            compare(findChild(page.draftCard, "requestPaymentNoteSelfInput").text, "Note A")
        } finally {
            draftA.clear()
            draftB.clear()
        }
    }

    function test_direct_switch_between_locked_wallets_with_full_motion() {
        Theme.motion.mode = "full"
        try {
            testWalletModel.ensureReceivingAddressResult = false
            testWalletModel.ensureReceivingAddressNeedsUnlock = true
            testWalletModel.expectedReceivingPassphrase = "pass-a"
            testSecondWalletModel.ensureReceivingAddressResult = false
            testSecondWalletModel.ensureReceivingAddressNeedsUnlock = true
            testSecondWalletModel.expectedReceivingPassphrase = "pass-b"

            const page = createTemporaryObject(requestPaymentComponent, this, {
                width: 900, height: 700, wallet: testWalletModel
            })
            verify(page !== null)
            const popup = findChild(page, "receivePassphrasePopup")
            verify(popup !== null)
            tryCompare(popup, "opened", true)

            page.wallet = testSecondWalletModel
            tryCompare(popup, "opened", true)
            compare(testWalletModel.cancelReceivingAddressUnlockCalls, 0)
            compare(testSecondWalletModel.cancelReceivingAddressUnlockCalls, 0)

            const field = findChild(popup.contentItem, "receivePassphraseField")
            verify(field !== null)
            field.text = "pass-b"
            findChild(popup.contentItem, "receivePassphraseConfirmButton").clicked()
            tryCompare(popup, "visible", false)
            compare(testSecondWalletModel.receiveAddress.status, ReceiveAddressModel.Ready)
            compare(testWalletModel.cancelReceivingAddressUnlockCalls, 0)
            compare(testSecondWalletModel.cancelReceivingAddressUnlockCalls, 0)
        } finally {
            Theme.motion.resetMode()
        }
    }

    function test_hide_and_show_during_fade_reopens_passphrase_prompt() {
        Theme.motion.mode = "full"
        try {
            testWalletModel.ensureReceivingAddressResult = false
            testWalletModel.ensureReceivingAddressNeedsUnlock = true
            testWalletModel.expectedReceivingPassphrase = "secret"

            const page = createTemporaryObject(requestPaymentComponent, this, {
                width: 900, height: 700, wallet: testWalletModel
            })
            verify(page !== null)
            const popup = findChild(page, "receivePassphrasePopup")
            verify(popup !== null)
            tryCompare(popup, "opened", true)

            page.visible = false
            wait(30)
            verify(popup.visible)
            verify(popup.exiting)
            page.visible = true

            tryCompare(popup, "opened", true)
            compare(testWalletModel.cancelReceivingAddressUnlockCalls, 0)
            compare(testWalletModel.receiveAddress.status, ReceiveAddressModel.NeedsUnlock)
        } finally {
            Theme.motion.resetMode()
        }
    }

    function test_create_button_disabled_while_receive_address_busy() {
        const page = createPage()
        const button = findChild(page.draftCard, "requestPaymentGenerateButton")
        verify(button !== null)
        verify(button.enabled)

        testWalletModel.receiveAddress.setBusyForTest(true)
        compare(button.enabled, false)
        page.draftCard.createRequest()
        compare(testPaymentRequest.id, "")

        testWalletModel.receiveAddress.setBusyForTest(false)
        compare(button.enabled, true)
    }

    function test_stale_error_clears_when_returning_to_receive() {
        const page = createPage()
        verify(testWalletModel.receiveAddress.hasUsableAddress)
        const usable = testWalletModel.receiveAddress.address
        testWalletModel.ensureReceivingAddressResult = false
        page.draftCard.newAddressRequested()
        verify(page.addressErrorText.length > 0)
        compare(testWalletModel.receiveAddress.status, ReceiveAddressModel.Error)

        const callsAfterError = testWalletModel.ensureReceivingAddressCalls
        testWalletModel.ensureReceivingAddressResult = true
        page.visible = false
        page.visible = true
        compare(testWalletModel.receiveAddress.status, ReceiveAddressModel.Ready)
        compare(page.addressErrorText, "")
        compare(testWalletModel.receiveAddress.address, usable)
        compare(testWalletModel.ensureReceivingAddressCalls, callsAfterError)
    }

    function test_paymentRequestCard_verifyOnDevice_external_signer_only() {
        const origExt = testWalletModel.hasExternalSigner
        try {
            testWalletModel.hasExternalSigner = false
            testPaymentRequest.id = "req-verify-1"
            testPaymentRequest.address = "bcrt1qm90ugl4d48jv8n6e5t9ln6t9zlpm5th68x4f8g"
            testPaymentRequest.paymentReceived = false

            const card = createTemporaryObject(Qt.createComponent("../../qml/components/PaymentRequestCard.qml"), this, {
                width: 560,
                modalView: true,
                wallet: testWalletModel,
                request: testPaymentRequest
            })
            verify(card !== null)
            const container = findChild(card, "requestPaymentVerifyDeviceContainer")
            const button = findChild(card, "requestPaymentVerifyDeviceButton")
            const status = findChild(card, "requestPaymentVerifyDeviceStatus")
            const hint = findChild(card, "requestPaymentVerifyDeviceHint")
            verify(container !== null && button !== null && status !== null && hint !== null)
            compare(container.visible, false)

            testWalletModel.hasExternalSigner = true
            compare(container.visible, true)
            compare(button.enabled, true)
            compare(status.visible, false)
            compare(hint.visible, true)
            verify(hint.text.indexOf("wallet") >= 0)
            verify(hint.text.indexOf("sync") >= 0)
            verify(hint.text.indexOf("quitting") >= 0)

            testWalletModel.receiveAddress.verifyAddressDeferred = true
            button.clicked()
            compare(testWalletModel.receiveAddress.verifyAddressCalls, 1)
            compare(testWalletModel.receiveAddress.lastVerifiedAddress, testPaymentRequest.address)
            compare(button.enabled, false)
            compare(status.visible, true)
            compare(hint.visible, false)
            verify(status.text.indexOf("Confirm this address") >= 0)
            verify(status.text.indexOf("wallet") >= 0)
            verify(status.text.indexOf("sync") >= 0)
            verify(status.text.indexOf("quitting") >= 0)

            testWalletModel.receiveAddress.finishDeferredDeviceVerification(true)
            compare(button.enabled, true)
            compare(status.visible, true)
            compare(hint.visible, false)
            verify(status.text.indexOf("verified") >= 0)

            // Hiding the card clears stale verification results so reopening starts fresh.
            card.visible = false
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)
            card.visible = true
            compare(status.visible, false)
            compare(hint.visible, true)

            testWalletModel.receiveAddress.verifyAddressDeferred = false
            testWalletModel.receiveAddress.verifyAddressSucceeds = false
            testWalletModel.receiveAddress.verifyAddressFailureError = "Signer returned error: mismatch"
            button.clicked()
            compare(status.visible, true)
            compare(status.text, "Signer returned error: mismatch")

            // Changing the displayed request address clears the previous error.
            testPaymentRequest.address = "bcrt1qotherreceiveaddress00000000000000000000"
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)
            compare(status.visible, false)
            compare(hint.visible, true)

            // Paid requests hide the verify-on-device button and clear stale verification state.
            button.clicked()
            compare(status.visible, true)
            testPaymentRequest.paymentReceived = true
            compare(container.visible, false)
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)
        } finally {
            testWalletModel.hasExternalSigner = origExt
            testPaymentRequest.clear()
        }
    }

    function test_paymentRequestModal_verifyOnDevice_clears_on_close_and_inflight_dismiss() {
        const origExt = testWalletModel.hasExternalSigner
        try {
            testWalletModel.hasExternalSigner = true
            const page = createPage()
            const card = createRequest(page)
            const requestId = card.request.id
            verify(requestId !== "")

            const button = findChild(card, "requestPaymentVerifyDeviceButton")
            const status = findChild(card, "requestPaymentVerifyDeviceStatus")
            const hint = findChild(card, "requestPaymentVerifyDeviceHint")
            verify(button !== null && status !== null && hint !== null)
            compare(button.enabled, true)
            compare(status.visible, false)
            compare(hint.visible, true)

            // Completed result clears when the payment request modal closes.
            button.clicked()
            compare(status.visible, true)
            compare(status.text, "Address verified on signing device.")

            page.requestModal.close()
            tryCompare(page.requestModal, "visible", false)
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)

            verify(page.requestModal.openRequest(requestId))
            tryCompare(page.requestModal, "opened", true)
            compare(status.visible, false)
            compare(hint.visible, true)

            // Closing the modal during an in-flight verification suppresses late errors
            // while keeping the button disabled until the device responds.
            testWalletModel.receiveAddress.verifyAddressDeferred = true
            button.clicked()
            compare(testWalletModel.receiveAddress.verifyingOnDevice, true)
            compare(button.enabled, false)
            compare(status.visible, true)

            page.requestModal.close()
            tryCompare(page.requestModal, "visible", false)
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)
            compare(testWalletModel.receiveAddress.verifyingOnDevice, true)

            verify(page.requestModal.openRequest(requestId))
            tryCompare(page.requestModal, "opened", true)
            compare(button.enabled, false)
            compare(status.visible, true)
            verify(status.text.indexOf("Waiting for your signing device") >= 0)

            const callsBeforeLateFinish = testWalletModel.receiveAddress.verifyAddressCalls
            button.clicked()
            compare(testWalletModel.receiveAddress.verifyAddressCalls, callsBeforeLateFinish)

            testWalletModel.receiveAddress.finishDeferredDeviceVerification(false, "Device cancelled")
            compare(testWalletModel.receiveAddress.verifyingOnDevice, false)
            compare(testWalletModel.receiveAddress.deviceVerificationStatus, ReceiveAddressModel.DeviceVerificationIdle)
            compare(testWalletModel.receiveAddress.deviceVerificationError, "")
            compare(button.enabled, true)
            compare(status.visible, false)
            compare(hint.visible, true)

            // A fresh verification works cleanly afterwards.
            testWalletModel.receiveAddress.verifyAddressDeferred = false
            button.clicked()
            compare(status.visible, true)
            compare(status.text, "Address verified on signing device.")
        } finally {
            testWalletModel.hasExternalSigner = origExt
        }
    }
}
