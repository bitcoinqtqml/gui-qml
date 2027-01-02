// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0
import "../controls"
import "../pages/wallet"
import "../controls/utils.js" as Utils

Pane {
    id: root
    objectName: "paymentRequestCard"
    property var wallet
    property var request
    property bool modalView: false
    property bool showAmount: true
    property bool showMessage: true
    property bool showRecipientName: false
    property var clipboard: Clipboard
    readonly property int amountUnit: ApplicationModels.optionsModel.displayUnit
    readonly property bool hideAmounts: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.amountsHidden : true
    property string amountErrorText: ""
    property string actionErrorText: ""
    property string addressErrorText: ""
    property bool pendingCreate: false
    property string pendingUpdateId: ""
    onWalletChanged: {
        pendingCreate = false
        pendingUpdateId = ""
    }
    readonly property string errorText: amountErrorText || actionErrorText || addressErrorText
    onAmountUnitChanged: {
        if (amountInput && displayAmount.parseDisplayToSatoshi(amountInput.text) >= 0) amountErrorText = ""
    }
    readonly property bool saved: !!request && request.id !== ""
    readonly property bool paymentReceived: !!request && request.paymentReceived
    readonly property bool hasReceivedCredit: !!request && request.receivedAmountSatoshi > 0
    readonly property bool addressShareable: visible && saved && !paymentReceived && !!wallet
        && !wallet.receiveRequestReconciliationPending
    readonly property var receiveAddressModel: wallet ? wallet.receiveAddress : null
    readonly property string requestAddress: request ? request.address : ""
    readonly property bool canVerifyOnDevice: modalView && !!wallet && wallet.hasExternalSigner
        && !paymentReceived && requestAddress !== "" && !!receiveAddressModel
    readonly property bool verifyingOnDevice: !!receiveAddressModel && receiveAddressModel.verifyingOnDevice
    readonly property bool verifyMatchesAddress: !!receiveAddressModel
        && receiveAddressModel.deviceVerificationAddress === requestAddress
    readonly property bool verifyingThisAddress: verifyMatchesAddress
        && receiveAddressModel.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationVerifying
    readonly property bool verifiedThisAddress: verifyMatchesAddress
        && receiveAddressModel.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationVerified
    readonly property bool verifyFailedThisAddress: verifyMatchesAddress
        && receiveAddressModel.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationFailed
    readonly property bool verifyingOtherOrDismissed: verifyingOnDevice && !verifyingThisAddress
    readonly property bool hasDeviceVerificationStatus: verifyingOnDevice
        || verifiedThisAddress || verifyFailedThisAddress
    function clearDeviceVerification() {
        if (modalView && receiveAddressModel) {
            receiveAddressModel.clearDeviceVerification()
        }
    }
    onVisibleChanged: if (!visible) clearDeviceVerification()
    onRequestAddressChanged: if (visible) clearDeviceVerification()
    onPaymentReceivedChanged: if (visible && paymentReceived) clearDeviceVerification()
    Component.onDestruction: if (visible) clearDeviceVerification()
    // The QR code and copied request encode the saved request, so they are
    // offered only while the public fields in the form still match it,
    // including after a failed update. The private note is never shared.
    readonly property bool publicDetailsEdited: saved
        && (amountInput.modified && displayAmount.parseDisplayToSatoshi(amountInput.text) !== request.amount.satoshi
            || labelInput.modified && labelInput.text !== request.label
            || messageInput.modified && messageInput.text !== request.message)
    readonly property bool sharing: addressShareable && !publicDetailsEdited
    readonly property bool hasFields: amountInput.text.trim() !== "" || labelInput.text.trim() !== ""
        || messageInput.text.trim() !== "" || noteInput.text.trim() !== ""
    readonly property bool modified: amountInput.modified || labelInput.modified || messageInput.modified || noteInput.modified
    readonly property bool canUpdate: saved && modified && !!wallet && pendingUpdateId === ""
        && !wallet.receiveRequestReconciliationPending
    readonly property bool hasPublicFields: showAmount || showMessage || showRecipientName
    // A draft started from Addresses keeps the address picked there. If that
    // address is paid before the request is created, the user chooses what
    // happens next instead of the draft moving to another address.
    readonly property bool pickedAddressPaid: !modalView && !!request && !saved && request.address !== ""
        && !!wallet && !!wallet.receiveAddress && wallet.receiveAddress.paymentReceived
        && request.address === wallet.receiveAddress.address
    onShowAmountChanged: if (!showAmount) clearPublicField("amount", amountInput)
    onShowMessageChanged: if (!showMessage) clearPublicField("message", messageInput)
    onShowRecipientNameChanged: if (!showRecipientName) clearPublicField("label", labelInput)
    signal retryAddressRequested()
    signal newAddressRequested()
    signal pickedAddressCancelled()
    signal requestAgain(string requestId)
    signal created(string requestId)
    signal closeRequested()
    signal updateFinished(bool success)
    signal deleted(string requestId)

    padding: modalView ? (width < 480 ? 16 : 24) : 0
    implicitWidth: 560
    implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
    background: Rectangle {
        visible: root.modalView
        radius: Theme.radius.sheet
        color: Theme.color.surface1
        border.width: 1
        border.color: Theme.color.surfaceDivider
        SurfaceGradientBorder {
            anchors.fill: parent
            surfaceColor: parent.color
            cornerRadius: parent.radius
        }
    }

    function resetFields() {
        amountErrorText = ""
        actionErrorText = ""
        amountInput.reset()
        labelInput.reset()
        messageInput.reset()
        noteInput.reset()
    }
    function clearForm() {
        if (!request || saved) return
        request.amount.satoshi = 0
        request.label = ""
        request.message = ""
        request.noteSelf = ""
        resetFields()
    }
    function clearPublicField(name, field) {
        if (!request || saved || modalView || !field) return
        if (name === "amount") {
            request.amount.satoshi = 0
            amountErrorText = ""
        } else request[name] = ""
        field.reset()
    }
    function revealDraftFields() {
        if (modalView || !request || saved) return
        if (request.amount.satoshi > 0) showAmount = true
        if (request.message.trim() !== "") showMessage = true
        if (request.label.trim() !== "") showRecipientName = true
    }
    onRequestChanged: {
        resetFields()
        revealDraftFields()
    }
    Component.onCompleted: resetFields()

    function saveField(name, field) {
        if (!request || saved || !field.modified) return true
        const value = name === "amount"
            ? displayAmount.parseDisplayToSatoshi(Utils.normalizeDecimalInput(field.text, amountInput.decimalPoint))
            : field.text
        if (name === "amount" && value < 0) {
            amountErrorText = amountUnit === BitcoinAmount.SAT
                ? qsTr("Enter a whole number of sats, up to 2,100,000,000,000,000.")
                : qsTr("Enter a valid amount, up to 21,000,000 BTC.")
            return false
        }
        if (name === "amount") request.amount.satoshi = value
        else request[name] = value
        field.modified = false
        actionErrorText = ""
        return true
    }
    function saveFields() {
        if (saved) {
            if (!canUpdate) return false
            const amount = paymentReceived
                ? request.amount.satoshi
                : displayAmount.parseDisplayToSatoshi(Utils.normalizeDecimalInput(amountInput.text, amountInput.decimalPoint))
            if (amount < 0) { amountErrorText = qsTr("Enter a valid amount."); return false }
            amountErrorText = ""
            actionErrorText = ""
            pendingUpdateId = request.id
            if (!wallet.updatePaymentRequest(request.id, amount,
                paymentReceived ? request.label : labelInput.text,
                paymentReceived ? request.message : messageInput.text, noteInput.text)) {
                if (pendingUpdateId !== "") {
                    pendingUpdateId = ""
                    actionErrorText = qsTr("The changes could not be saved. Please try again.")
                }
                return false
            }
            return true
        }
        return saveField("amount", amountInput) && saveField("label", labelInput)
            && saveField("message", messageInput) && saveField("noteSelf", noteInput)
    }
    function toggleAmountUnit() {
        if (paymentReceived) return
        // Preserve a typed draft. An untouched saved amount simply follows
        // the app's display unit without becoming an edit to the request.
        if (!saved) amountInput.modified = true
        ApplicationModels.optionsModel.displayUnit = amountUnit === BitcoinAmount.SAT ? BitcoinAmount.BTC : BitcoinAmount.SAT
        if (!saved) saveField("amount", amountInput)
    }
    function createRequest() {
        if (!wallet || !request || saved || (wallet.receiveAddress && wallet.receiveAddress.busy) || !saveFields()) return
        actionErrorText = ""
        pendingCreate = true
        if (!wallet.commitReceivingPaymentRequest()) {
            if (pendingCreate) {
                pendingCreate = false
                actionErrorText = qsTr("The payment request could not be created. Please try again.")
            }
        }
    }
    function copyRequest() {
        if (!sharing || !request.qrPayload) return
        clipboard.setText(request.qrPayload)
    }

    // A menu action that fails reports in an alert; the card's
    // inline error is for its own fields and buttons.
    function showActionFailure(title, message) {
        actionFailurePopup.title = title
        actionFailurePopup.message = message
        actionFailurePopup.open()
    }
    function captureQR(callback) {
        if (!sharing || !request.qrPayload) return false
        if (qrImage.status !== Image.Ready) {
            showActionFailure(qsTr("QR code not ready"), qsTr("The QR code is not ready. Please try again."))
            return false
        }
        const requestId = request.id
        const payload = request.qrPayload
        return qrPanel.grabToImage(function(result) {
            if (root.sharing && root.request.id === requestId && root.request.qrPayload === payload)
                callback(result)
        }, Qt.size(736, 736))
    }
    function copyQR() {
        return captureQR(function(result) {
            if (!root.clipboard.setImage(result.image)) {
                root.showActionFailure(qsTr("QR code not copied"), qsTr("The QR code could not be copied. Please try again."))
            }
        })
    }
    // What the QR save dialog would export right now. The dialog is tied to
    // the target it was opened for: it closes as soon as that changes, for
    // example when the payment arrives or another request is shown.
    readonly property string saveQRTarget: sharing && request.qrPayload
        ? request.id + "\n" + request.qrPayload : ""
    onSaveQRTargetChanged: {
        if (saveDialog.visible && saveQRTarget !== saveDialog.target) saveDialog.close()
    }

    function openSaveQRDialog() {
        if (!root.saveQRTarget) return
        saveDialog.target = root.saveQRTarget
        saveDialog.open()
    }

    function saveQRToFile(fileUrl) {
        return captureQR(function(result) {
            // Pass the url itself: the url overload turns it into a local path
            // for the platform, such as C:/... on Windows.
            if (!result.saveToFile(fileUrl))
                root.showActionFailure(qsTr("QR code not saved"), qsTr("The QR code could not be saved. Please try again."))
        })
    }
    // Asks first; the request is deleted once the user confirms.
    function deleteRequest() {
        if (!wallet || !saved) return false
        deleteConfirmation.confirmDelete(wallet, request.id)
        return true
    }

    AlertPopup {
        id: actionFailurePopup
        objectName: "requestPaymentActionFailurePopup"
        messageObjectName: "requestPaymentActionFailureMessage"

        AlertAction {
            text: qsTr("OK")
            buttonObjectName: "requestPaymentActionFailureCloseButton"
        }
    }

    PaymentRequestDeleteConfirmation {
        id: deleteConfirmation
        objectName: "requestPaymentDeleteConfirmation"
        onDeleted: function(requestId) {
            // Discard local edits so closing the modal cannot try to save a deleted request.
            root.resetFields()
            root.deleted(requestId)
        }
    }

    BitcoinAmount {
        id: displayAmount
        satoshi: root.request ? root.request.amount.satoshi : 0
        unit: root.amountUnit
    }
    BitcoinAmount {
        id: receivedAmount
        satoshi: root.request ? root.request.receivedAmountSatoshi : 0
        unit: ApplicationModels.optionsModel.displayUnit
    }
    Connections {
        target: root.wallet
        function onPaymentRequestCommitted(success, requestId, needsUnlock, error) {
            if (!root.pendingCreate) return
            root.pendingCreate = false
            if (success) root.created(requestId)
            else root.actionErrorText = error || qsTr("The payment request could not be created. Please try again.")
        }
        function onPaymentRequestUpdated(requestId, success) {
            if (root.pendingUpdateId === "" || root.pendingUpdateId !== requestId) return
            root.pendingUpdateId = ""
            if (!root.request || root.request.id !== requestId) {
                root.updateFinished(false)
                return
            }
            if (success) root.resetFields()
            else root.actionErrorText = qsTr("The changes could not be saved. Please try again.")
            root.updateFinished(success)
        }
    }
    Connections {
        target: root.request
        function onTemplateApplied() {
            if (root.modalView) return
            root.revealDraftFields()
            root.resetFields()
        }
        function onLabelChanged() {
            if (!root.modalView && !root.saved && root.request.label.trim() !== "") root.showRecipientName = true
        }
        function onPaymentReceivedChanged() {
            if (!root.paymentReceived) return
            amountInput.reset()
            labelInput.reset()
            messageInput.reset()
            root.amountErrorText = ""
            root.actionErrorText = ""
            saveDialog.close()
            moreMenu.close()
            qrMenu.close()
        }
        function onIdChanged() { if (!root.saved) root.resetFields() }
    }

    Component {
        id: customizationControl

        LinkButton {
            id: customizeButton
            objectName: "requestPaymentCustomizeButton"
            text: qsTr("Customize…")
            iconSource: "qrc:/icons/slider.horizontal.svg"
            onClicked: fieldsMenu.opened ? fieldsMenu.close() : fieldsMenu.open()

            ContextMenu {
                id: fieldsMenu
                objectName: "requestPaymentFieldsMenu"
                x: customizeButton.mirrored ? 0 : customizeButton.width - width
                y: customizeButton.height + 6
                modal: true
                dim: false

                ContextMenuPicker {
                    objectName: "requestPaymentFieldsPicker"
                    objectNameRole: "objectName"
                    multiSelect: true
                    selectedValues: {
                        const fields = []
                        if (root.showAmount) fields.push("amount")
                        if (root.showMessage) fields.push("message")
                        if (root.showRecipientName) fields.push("recipient")
                        return fields
                    }
                    model: [
                        { text: qsTr("Amount"), value: "amount", objectName: "requestPaymentShowAmount" },
                        { text: qsTr("Message"), value: "message", objectName: "requestPaymentShowMessage" },
                        { text: qsTr("Recipient name"), value: "recipient", objectName: "requestPaymentShowRecipientName" }
                    ]
                    onActivated: function(value) {
                        if (value === "amount") root.showAmount = !root.showAmount
                        else if (value === "message") root.showMessage = !root.showMessage
                        else if (value === "recipient") root.showRecipientName = !root.showRecipientName
                    }
                }
            }
        }
    }

    Component {
        id: noteRecommendation

        CoreText {
            objectName: "requestPaymentNoteRecommendation"
            text: qsTr("Recommended")
            textStyle: Theme.text.caption
            color: Theme.color.neutral6
            wrap: false
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.space.l
        RowLayout {
            visible: root.modalView
            Layout.fillWidth: true
            Layout.bottomMargin: Theme.space.m
            spacing: 10
            CoreText {
                objectName: "requestPaymentTitle"
                Layout.fillWidth: true
                text: qsTr("Payment request")
                textStyle: Theme.text.subtitle
                horizontalAlignment: Text.AlignLeft
                wrap: true
            }
            OverflowMenuButton {
                id: moreButton
                objectName: "paymentRequestMoreButton"
                circular: true
                size: 30
                iconColor: Theme.color.neutral7
                activeIconColor: Theme.color.neutral8
                surfaceLevel: 1
                checked: moreMenu.opened
                onClicked: moreMenu.opened ? moreMenu.close() : moreMenu.open()
                PaymentRequestActionsMenu {
                    id: moreMenu
                    objectName: "paymentRequestMoreMenu"
                    x: moreButton.mirrored ? 0 : moreButton.width - width
                    y: moreButton.height + 8
                    showsQrActions: !root.paymentReceived
                    qrActionsEnabled: root.sharing
                    showsRequestAgain: true
                    // A new request starts from the saved one, so it would
                    // silently drop edits that are not saved yet.
                    requestAgainEnabled: !root.modified
                    onCopyQrRequested: root.copyQR()
                    onSaveQrRequested: root.openSaveQRDialog()
                    onRequestAgainRequested: if (!root.modified) root.requestAgain(root.request.id)
                    onDeleteRequested: root.deleteRequest()
                }
            }
            CloseButton {
                objectName: "paymentRequestModalClose"
                Accessible.name: qsTr("Close payment request")
                onClicked: root.closeRequested()
            }
        }

        ColumnLayout {
            visible: root.modalView
            Layout.fillWidth: true
            Layout.maximumWidth: Infinity
            spacing: Theme.space.m
            TransactionSummary {
                objectName: "requestPaymentReceivedSummary"
                visible: root.hasReceivedCredit
                Layout.fillWidth: true
                Layout.maximumWidth: Infinity
                Layout.bottomMargin: Theme.space.xs
                amount: receivedAmount.displayWithUnit
                amountHidden: root.hideAmounts
                iconComponent: ActivityIcon {
                    objectName: "requestPaymentReceivedIcon"
                    paymentRequest: true
                    solid: true
                    iconSize: 36
                }
            }
            Rectangle {
                id: qrPanel
                objectName: "requestPaymentQRPlaceholder"
                visible: !root.paymentReceived
                Layout.preferredWidth: 184
                Layout.preferredHeight: 184
                Layout.alignment: Qt.AlignHCenter
                radius: 10
                color: root.publicDetailsEdited ? "transparent" : Theme.color.qrBackground
                InfoBanner {
                    objectName: "requestPaymentQRUnappliedEdits"
                    visible: root.publicDetailsEdited
                    anchors.fill: parent
                    bannerLayout: InfoBanner.Layout.Vertical
                    contentMargin: 16
                    contentSpacing: 10
                    iconSource: "image://images/qr-code"
                    iconSize: 32
                    //: Shown in place of the payment request QR code while an edited amount, Pay to or message is not yet saved.
                    message: qsTr("Update the payment request to show its QR code.")
                    messageObjectName: "requestPaymentQRUnappliedEditsText"
                    backgroundColor: Theme.color.infoTint
                    iconColor: Theme.color.info
                    messageColor: Theme.color.infoText
                }
                // Hide amounts conceals displayed amounts on screen, while keeping an
                // unpaid request's QR code scannable so Receive remains usable.
                QRImage {
                    id: qrImage
                    objectName: "requestPaymentQRImage"
                    anchors.fill: parent
                    anchors.margins: Theme.space.l
                    visible: root.sharing
                    opacity: root.sharing ? 1 : 0
                    code: root.sharing && root.request ? root.request.qrPayload : ""
                    backgroundColor: Theme.color.qrBackground
                    foregroundColor: Theme.color.qrForeground
                    Behavior on opacity { enabled: Theme.motion.animated; NumberAnimation { duration: Theme.motion.fade(Theme.motion.moderate) } }
                }
                MouseArea {
                    objectName: "requestPaymentQRContextArea"
                    anchors.fill: parent
                    acceptedButtons: Qt.RightButton
                    enabled: root.sharing
                    onClicked: function(mouse) {
                        qrMenu.x = LayoutMirroring.enabled ? mouse.x - qrMenu.width : mouse.x
                        qrMenu.y = mouse.y
                        qrMenu.open()
                    }
                }
                ContextMenu {
                    id: qrMenu
                    objectName: "requestPaymentQRContextMenu"
                    ContextMenuButton {
                        objectName: "requestPaymentQRContextCopy"
                        text: qsTr("Copy QR code")
                        enabled: root.sharing
                        onTriggered: root.copyQR()
                    }
                    ContextMenuButton {
                        objectName: "requestPaymentQRContextSave"
                        text: qsTr("Save QR code…")
                        enabled: root.sharing
                        onTriggered: root.openSaveQRDialog()
                    }
                }
            }
            CoreText {
                objectName: "paymentRequestCreatedDate"
                visible: root.saved && !!root.request && !!root.request.createdIso
                Layout.fillWidth: true
                Layout.topMargin: root.sharing || root.publicDetailsEdited ? 4 : 0
                text: visible && root.request ? qsTr("Created %1").arg(LocaleFormat.formatShortDateTime(new Date(root.request.createdIso))) : ""
                textStyle: Theme.text.caption
                color: Theme.color.neutral7
                horizontalAlignment: Text.AlignHCenter
                wrap: true
            }
            StatusPill {
                objectName: "paymentRequestStatus"
                visible: root.saved
                Layout.alignment: Qt.AlignHCenter
                showDot: false
                text: root.hasReceivedCredit ? qsTr("Payment received") : qsTr("Awaiting payment")
                accentColor: root.hasReceivedCredit ? Theme.color.success : Theme.color.paymentRequest
            }
            AddressLabel {
                objectName: "requestPaymentAddressText"
                Layout.fillWidth: true
                Layout.topMargin: Theme.space.m
                LayoutMirroring.enabled: false
                LayoutMirroring.childrenInherit: true
                address: root.request ? root.request.address : ""
                textStyle: Theme.text.monoDescription
                interactive: !root.saved || root.addressShareable
                clipboard: root.clipboard
                surfaceLevel: 2
            }
            ColumnLayout {
                objectName: "requestPaymentVerifyDeviceContainer"
                visible: root.canVerifyOnDevice
                Layout.fillWidth: true
                Layout.topMargin: Theme.space.s
                spacing: Theme.space.s

                NeutralButton {
                    objectName: "requestPaymentVerifyDeviceButton"
                    Layout.alignment: Qt.AlignHCenter
                    enabled: !!root.receiveAddressModel && !root.verifyingOnDevice
                    text: root.verifyingOnDevice
                        //: Shown on the button while waiting for an external signing device to display an address.
                        ? qsTr("Checking device…")
                        : (root.verifiedThisAddress
                            //: Allows re-verifying a receiving address on an external signing device.
                            ? qsTr("Verify again on device")
                            //: Prompts an external signing device to display the receiving address on its screen.
                            : qsTr("Verify on device"))
                    onClicked: {
                        if (root.receiveAddressModel) {
                            root.receiveAddressModel.verifyAddressOnDevice(root.requestAddress)
                        }
                    }
                }

                CoreText {
                    objectName: "requestPaymentVerifyDeviceStatus"
                    visible: root.hasDeviceVerificationStatus
                    Layout.fillWidth: true
                    text: root.verifyingThisAddress
                        //: Instruction shown while the external signing device is displaying the receiving address.
                        ? qsTr("Confirm this address on your signing device. The wallet, sync, and quitting wait until the device responds.")
                        : (root.verifyingOtherOrDismissed
                            //: Status shown when an earlier signing device check is still waiting for a response.
                            ? qsTr("Waiting for your signing device to respond. The wallet, sync, and quitting wait until the device responds.")
                            : (root.verifiedThisAddress
                                //: Confirmation shown after the external signing device echoed the matching receiving address.
                                ? qsTr("Address verified on signing device.")
                                : (root.receiveAddressModel ? root.receiveAddressModel.deviceVerificationError : "")))
                    textStyle: Theme.text.caption
                    color: root.verifyingOnDevice ? Theme.color.neutral7
                        : (root.verifiedThisAddress ? Theme.color.successText
                            : (root.verifyFailedThisAddress ? Theme.color.dangerText : Theme.color.neutral7))
                    horizontalAlignment: Text.AlignHCenter
                    wrap: true
                }

                CoreText {
                    objectName: "requestPaymentVerifyDeviceHint"
                    visible: !root.hasDeviceVerificationStatus
                    Layout.fillWidth: true
                    //: Helper note below the verify-on-device button warning that wallet operations, sync, and quitting wait until the device responds.
                    text: qsTr("The wallet, sync, and quitting wait until your signing device responds.")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral6
                    horizontalAlignment: Text.AlignHCenter
                    wrap: true
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.space.m
            FormSection {
                objectName: "requestPaymentFieldsSection"
                Layout.fillWidth: true
                //: Heading for the amount, recipient name, and message included in a payment request.
                title: root.modalView ? "" : qsTr("Payment details")
                headerTrailingItem: root.modalView ? null : customizationControl
                surfaceLevel: root.modalView ? 1 : 0
                cornerRadius: root.modalView ? 12 : 16
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    ValueRow {
                        visible: root.modalView
                        Layout.fillWidth: true
                        title: qsTr("Address type")
                        titleTextStyle: Theme.text.description
                        titleColor: root.paymentReceived ? Theme.color.disabledContent : Theme.color.neutral7
                        valueColor: root.paymentReceived ? Theme.color.disabledContent : Theme.color.neutral9
                        minimumRowHeight: 56
                        value: root.request && root.wallet ? root.wallet.receiveAddressTypeLabel(root.request.addressType.toLowerCase()) : ""
                        showDivider: true
                        dividerColor: Theme.color.surfaceDivider
                    }
                    PaymentRequestField {
                        id: amountInput
                        objectName: "requestPaymentAmountField"
                        amountHidden: root.saved && root.hideAmounts
                        visible: root.modalView || root.showAmount
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        label: root.modalView ? qsTr("Requested amount") : qsTr("Amount")
                        value: root.request && root.request.amount.satoshi > 0 ? displayAmount.display : ""
                        placeholderText: "0"
                        fieldObjectName: "requestPaymentAmountInput"
                        editable: !root.paymentReceived
                        showDivider: labelInput.visible || messageInput.visible
                        dividerColor: Theme.color.surfaceDivider
                        fieldTextStyle: Theme.text.monoDescription
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        maximumLength: 32
                        validator: RegularExpressionValidator {
                            regularExpression: new RegExp("^0*\\d{0,16}(" + Utils.decimalSeparatorPattern(amountInput.decimalPoint) + "\\d{0,8})?$")
                        }
                        onTextChanged: if (displayAmount.parseDisplayToSatoshi(Utils.normalizeDecimalInput(text, amountInput.decimalPoint)) >= 0) root.amountErrorText = ""
                        onEditingFinished: if (!root.saved) root.saveField("amount", this)
                        unitControl: AmountUnitButton {
                            id: unitButton
                            objectName: "requestPaymentAmountUnitToggle"
                            iconObjectName: "requestPaymentAmountUnitIcon"
                            unit: root.amountUnit
                            onClicked: root.toggleAmountUnit()
                        }
                    }
                    PaymentRequestField {
                        id: labelInput
                        objectName: "requestPaymentLabelRow"
                        visible: root.modalView || root.showRecipientName
                        Layout.fillWidth: true
                        label: qsTr("Pay to")
                        showDivider: messageInput.visible
                        dividerColor: Theme.color.surfaceDivider
                        value: root.request ? root.request.label : ""
                        placeholderText: qsTr("Your name or business")
                        fieldObjectName: "requestPaymentYourNameInput"
                        editable: !root.paymentReceived
                        onEditingFinished: if (!root.saved) root.saveField("label", this)
                    }
                    PaymentRequestField {
                        id: messageInput
                        objectName: "requestPaymentMessageRow"
                        visible: root.modalView || root.showMessage
                        Layout.fillWidth: true
                        label: qsTr("Message")
                        value: root.request ? root.request.message : ""
                        placeholderText: qsTr("Lunch split")
                        fieldObjectName: "requestPaymentMessageInput"
                        editable: !root.paymentReceived
                        onEditingFinished: if (!root.saved) root.saveField("message", this)
                    }
                    Item {
                        objectName: "requestPaymentEmptyRow"
                        visible: !root.modalView && !root.hasPublicFields
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(56, addDetailsButton.implicitHeight + Theme.space.l)
                        LinkButton {
                            id: addDetailsButton
                            objectName: "requestPaymentAddDetailsButton"
                            anchors.centerIn: parent
                            text: qsTr("Add details to your payment request")
                            onClicked: {
                                root.showAmount = true
                                root.showMessage = true
                            }
                        }
                    }
                }
            }
            RowLayout {
                objectName: "requestPaymentDetailsFooter"
                visible: !root.modalView && root.hasPublicFields
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space.xs
                Layout.rightMargin: Theme.space.xs
                spacing: Theme.space.s
                Icon {
                    Layout.preferredWidth: 13
                    Layout.preferredHeight: 13
                    source: "qrc:/icons/globe.svg"
                    size: 13
                    color: Theme.color.neutral7
                }
                CoreText {
                    Layout.fillWidth: true
                    //: Footer explaining that the payment details above are shared with the person paying.
                    text: qsTr("These details appear in the payment link and QR code.")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                    wrap: true
                }
            }
        }
        Separator {
            objectName: "requestPaymentDetailsSeparator"
            visible: !root.modalView
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            Layout.topMargin: Theme.space.m
            Layout.bottomMargin: Theme.space.m
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.space.m

            FormSection {
                objectName: "requestPaymentNoteSection"
                Layout.fillWidth: true
                title: root.modalView ? "" : qsTr("Private details")
                headerTrailingItem: root.modalView ? null : noteRecommendation
                surfaceLevel: root.modalView ? 1 : 0
                cornerRadius: root.modalView ? 12 : 16

                PaymentRequestField {
                    id: noteInput
                    objectName: "requestPaymentNoteRow"
                    Layout.fillWidth: true
                    label: qsTr("Note to self")
                    value: root.request ? root.request.noteSelf : ""
                    placeholderText: qsTr("Lunch with Hal")
                    fieldObjectName: "requestPaymentNoteSelfInput"
                    onEditingFinished: if (!root.saved) root.saveField("noteSelf", this)
                }
            }

            RowLayout {
                objectName: "requestPaymentNoteFooter"
                visible: !root.modalView
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space.xs
                Layout.rightMargin: Theme.space.xs
                spacing: Theme.space.s

                Icon {
                    Layout.preferredWidth: 13
                    Layout.preferredHeight: 13
                    source: "qrc:/icons/lock.fill.svg"
                    size: 13
                    color: Theme.color.neutral6
                }
                CoreText {
                    Layout.fillWidth: true
                    text: qsTr("Your note stays in this wallet. Only you can see it.")
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral6
                    horizontalAlignment: Text.AlignLeft
                    wrap: true
                }
            }
        }
        CoreText {
            objectName: "requestPaymentError"
            visible: root.errorText.length > 0
            Layout.fillWidth: true
            text: root.errorText
            color: Theme.color.dangerText
            textStyle: Theme.text.caption
            horizontalAlignment: Text.AlignLeft
            wrap: true
        }
        InfoBanner {
            objectName: "requestPaymentPickedAddressPaid"
            visible: root.pickedAddressPaid
            Layout.fillWidth: true
            bannerLayout: InfoBanner.Layout.Vertical
            //: Shown in Receive when the address picked in Addresses received a payment before the payment request was created.
            message: qsTr("This address received a payment, so it can't be used for a new payment request. You can create this request with a new address instead.")
            messageObjectName: "requestPaymentPickedAddressPaidText"
            //: Button that keeps the payment request details and moves them to a new receiving address.
            primaryButtonText: qsTr("New address")
            //: Button that discards the payment request draft and returns to the address list.
            dismissButtonText: qsTr("Cancel")
            onPrimaryClicked: root.newAddressRequested()
            onDismissClicked: root.pickedAddressCancelled()
        }
        LinkButton {
            objectName: "requestPaymentRetryAddressButton"
            visible: !root.modalView && !root.pickedAddressPaid && !!root.wallet && !!root.wallet.receiveAddress
                && !root.wallet.receiveAddress.hasUsableAddress
            enabled: !root.wallet || !root.wallet.receiveAddress || !root.wallet.receiveAddress.busy
            Layout.alignment: Qt.AlignHCenter
            //: Retry generating the receiving address after a failure.
            text: qsTr("Try again")
            onClicked: root.retryAddressRequested()
        }
        PrimaryButton {
            objectName: "requestPaymentGenerateButton"
            // The paid-address notice carries the next step instead.
            visible: !root.saved && !root.pickedAddressPaid
            Layout.topMargin: root.modalView ? 0 : 16
            enabled: !!root.wallet && !!root.wallet.receiveAddress
                && root.wallet.receiveAddress.hasUsableAddress
                && !root.wallet.receiveAddress.busy
                && !root.pendingCreate
            Layout.fillWidth: true
            text: qsTr("Create payment request")
            onClicked: root.createRequest()
        }
        PrimaryButton {
            objectName: "requestPaymentUpdateButton"
            visible: root.saved && root.modified
            Layout.fillWidth: true
            enabled: root.canUpdate
            text: root.wallet && root.wallet.receiveRequestReconciliationPending
                ? qsTr("Checking payments…") : qsTr("Update payment request")
            onClicked: root.saveFields()
        }
        NeutralButton {
            objectName: "requestPaymentCopyButton"
            buttonSize: NeutralButton.Large
            visible: root.saved && !root.modified && !root.paymentReceived
            enabled: root.sharing
            Layout.fillWidth: true
            text: qsTr("Copy payment request")
            onClicked: root.copyRequest()
        }

    }
    AppFileDialog {
        id: saveDialog
        objectName: "requestPaymentSaveQRDialog"
        fileMode: AppFileDialog.SaveFile
        nameFilters: [qsTr("PNG files (*.png)")]
        defaultSuffix: "png"
        property string target: ""
        onAccepted: {
            const target = saveDialog.target
            saveDialog.target = ""
            if (!target || target !== root.saveQRTarget) {
                //: Shown when a payment request changed, for example was paid, while its QR code save dialog was open.
                root.actionErrorText = qsTr("The payment request changed before the QR code was saved.")
            } else if (!root.saveQRToFile(selectedFile) && !root.actionErrorText) {
                root.actionErrorText = qsTr("The QR code could not be saved. Please try again.")
            }
        }
        onRejected: target = ""
    }
}
