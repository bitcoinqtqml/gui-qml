// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"

SettingsPage {
    id: root
    objectName: "addressListPage"
    title: qsTr("Addresses")
    backButtonObjectName: "addressListBackButton"
    maximumContentWidth: 840
    contentSpacing: 16

    property WalletQmlModel wallet: null
    property AddressListModel addressModel: wallet ? wallet.addressListModel : null
    property string errorText: ""
    readonly property bool hideAmounts: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.amountsHidden : true
    readonly property int displayUnit: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.displayUnit : 0

    signal paymentRequestRequested(string requestId)
    signal receiveRequested

    function hasActiveReceiveDraft() {
        if (!wallet || !wallet.currentPaymentRequest) return false;
        const req = wallet.currentPaymentRequest;
        if (req.id !== "") return false;
        return req.amount.satoshi > 0
            || req.label.trim().length > 0
            || req.message.trim().length > 0
            || req.noteSelf.trim().length > 0;
    }

    function applyCreatePaymentRequestFromSelected() {
        const selectedAddress = root.addressModel.selectedAddress;
        if (wallet && wallet.setCurrentPaymentRequestAddress(selectedAddress)) {
            detailsPopup.close();
            root.receiveRequested();
            return;
        }
        detailsPopup.close();
        addressModel.refresh();
        root.errorText = qsTr("This address is no longer available.");
    }

    function createPaymentRequestFromSelected() {
        root.errorText = "";
        const selectedAddress = root.addressModel.selectedAddress;
        if (selectedAddress === "") return;
        const requests = wallet && wallet.receiveRequests
            ? wallet.receiveRequests.matchingEntriesForAddress(selectedAddress) : [];
        if (requests.length > 0) {
            detailsPopup.close();
            root.paymentRequestRequested(requests[0].requestId);
            return;
        }
        if (hasActiveReceiveDraft()) {
            replaceDraftAlert.open();
            return;
        }
        applyCreatePaymentRequestFromSelected();
    }

    function updateAddressLabel(address, label) {
        root.errorText = ""
        if (root.addressModel.setAddressLabel(address, label)) {
            return true
        }
        root.addressModel.refresh()
        return false
    }

    rightItem: OverflowMenuButton {
        objectName: "addressesMenuButton"
        checked: pageMenu.opened
        onClicked: {
            pageMenu.openBelow(this, 0);
        }
    }

    Component.onCompleted: addressModel.refresh()

    Connections {
        target: root.addressModel
        function onLabelSaveFailed(address) {
            root.errorText = qsTr("Could not save the label. Please try again.");
            if (detailsPopup && detailsPopup.visible && address === root.addressModel.selectedAddress) {
                addressDetails.noteErrorText = qsTr("Could not save the label. Please try again.");
            }
        }
        function onSelectionChanged() {
            if (detailsPopup && detailsPopup.opened && !root.addressModel.hasSelection) {
                detailsPopup.close();
            }
        }
    }

    ContextMenu {
        id: pageMenu
        objectName: "addressesPageMenu"
        parent: Overlay.overlay
        modal: true
        dim: false
        focus: true

        ContextMenuToggle {
            objectName: "addressesShowUsedToggle"
            checkable: false
            text: qsTr("Show used addresses")
            checked: root.addressModel.showUsed
            onClicked: root.addressModel.showUsed = !root.addressModel.showUsed
        }
    }

    DialogPopup {
        id: detailsPopup
        objectName: "addressDetailsPopup"
        parent: Overlay.overlay
        title: qsTr("Address details")
        implicitWidth: 640
        onClosed: {
            if (root.wallet && root.wallet.receiveAddress) {
                root.wallet.receiveAddress.clearDeviceVerification()
            }
            root.addressModel.clearSelection()
        }
        Component.onDestruction: {
            if (opened && root.wallet && root.wallet.receiveAddress) {
                root.wallet.receiveAddress.clearDeviceVerification()
            }
        }
        contentItem: ScrollView {
            id: detailsScroll
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            AddressDetails {
                id: addressDetails
                width: detailsScroll.availableWidth
                address: root.addressModel.selectedAddress
                label: root.addressModel.selectedLabel
                amount: root.addressModel.selectedAmount
                hasAmount: root.addressModel.selectedHasAmount
                amountHidden: root.hideAmounts
                category: root.addressModel.selectedCategory
                scriptType: root.addressModel.selectedScriptType
                used: root.addressModel.selectedUsed
                hasPaymentRequest: root.addressModel.selectedHasPaymentRequest
                canVerifyOnDevice: !!root.wallet && root.wallet.hasExternalSigner
                verifyingOnDevice: !!root.wallet && !!root.wallet.receiveAddress && root.wallet.receiveAddress.verifyingOnDevice
                deviceVerificationStatus: root.wallet && root.wallet.receiveAddress
                    ? root.wallet.receiveAddress.deviceVerificationStatus : ReceiveAddressModel.DeviceVerificationIdle
                deviceVerificationAddress: root.wallet && root.wallet.receiveAddress
                    ? root.wallet.receiveAddress.deviceVerificationAddress : ""
                deviceVerificationError: root.wallet && root.wallet.receiveAddress
                    ? root.wallet.receiveAddress.deviceVerificationError : ""
                onCloseRequested: detailsPopup.close()
                onCreatePaymentRequestRequested: root.createPaymentRequestFromSelected()
                onVerifyOnDeviceRequested: (address) => {
                    if (root.wallet && root.wallet.receiveAddress) {
                        root.wallet.receiveAddress.verifyAddressOnDevice(address)
                    }
                }
                onEditLabelRequested: (address, label) => {
                    if (root.updateAddressLabel(address, label)) {
                        noteErrorText = "";
                    }
                }
            }
        }
    }

    AlertPopup {
        id: replaceDraftAlert
        objectName: "addressReplaceDraftAlert"
        title: qsTr("Replace current payment request?")
        message: qsTr("Creating a payment request for this address will discard your unfinished Receive draft.")
        AlertAction {
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "addressReplaceDraftCancelButton"
            onTriggered: replaceDraftAlert.close()
        }
        AlertAction {
            text: qsTr("Replace")
            role: AlertAction.Destructive
            buttonObjectName: "addressReplaceDraftConfirmButton"
            onTriggered: {
                replaceDraftAlert.close();
                root.applyCreatePaymentRequestFromSelected();
            }
        }
    }

    PageHeading {
        objectName: "addressListIntroduction"
        Layout.fillWidth: true
        descriptionTextFormat: Text.StyledText
        description: qsTr("View addresses generated by this wallet.") + "<br><br>"
            + qsTr("<b>Receive</b> addresses are intended for receiving one payment; avoiding address reuse helps protect your privacy.") + "<br>"
            + qsTr("<b>Change</b> addresses are created and managed automatically when you send bitcoin, receiving any remaining amount back into your wallet.")
    }

    SegmentedPicker {
        objectName: "addressCategoryPicker"
        Accessible.name: qsTr("Addresses")
        Layout.fillWidth: true
        Layout.maximumWidth: 360
        Layout.alignment: Qt.AlignHCenter
        model: [qsTr("Receive"), qsTr("Change")]
        currentIndex: root.addressModel.category === AddressListModel.Change ? 1 : 0
        onSelected: (index) => {
            root.errorText = "";
            root.addressModel.category = index === 1 ? AddressListModel.Change : AddressListModel.SingleUse;
        }
    }

    CoreText {
        Layout.fillWidth: true
        visible: root.errorText.length > 0
        text: root.errorText
        color: Theme.color.dangerText
        textStyle: Theme.text.description
        horizontalAlignment: Text.AlignLeft
    }

    CoreText {
        Layout.fillWidth: true
        visible: root.addressModel.count === 0
        text: {
            if (root.addressModel.category === AddressListModel.Change) {
                return qsTr("No current change addresses.");
            }
            return root.addressModel.showUsed ? qsTr("No receive addresses.") : qsTr("No unused receive addresses.");
        }
        color: Theme.color.neutral6
        textStyle: Theme.text.description
        horizontalAlignment: Text.AlignLeft
    }

    FormSection {
        objectName: "addressListSection"
        visible: root.addressModel.count > 0
        Layout.fillWidth: true

        ListView {
            id: addressList
            objectName: "addressListView"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, Math.max(76, root.height - 230))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: root.addressModel.category === AddressListModel.Change
            model: root.addressModel
            spacing: 0

            delegate: AddressRow {
                id: addressRowDelegate
                property bool pooled: false
                ListView.onPooled: addressRowDelegate.pooled = true
                ListView.onReused: addressRowDelegate.pooled = false
                width: ListView.view.width
                showDivider: index < addressList.count - 1
                amountHidden: root.hideAmounts
                displayUnit: root.displayUnit
                onNoteDraftEdited: (address, label) => root.addressModel.setPendingNote(address, label)
                onNoteDraftDiscarded: (address) => root.addressModel.clearPendingNote(address)
                onEditLabelRequested: (address, label) => root.updateAddressLabel(address, label)
                onDetailsRequested: (address) => {
                    if (!root.addressModel.selectAddress(address)) return;
                    addressDetails.noteErrorText = "";
                    addressDetails.resetNoteEditor();
                    detailsPopup.open();
                }
            }
        }
    }
}
