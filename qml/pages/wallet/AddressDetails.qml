// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"

ColumnLayout {
    id: root
    objectName: "addressDetails"

    property string address
    property string label
    property string amount
    property bool hasAmount
    property bool amountHidden: true
    property string category
    property string scriptType
    property bool used
    property bool hasPaymentRequest: false
    property bool canEditLabel: category !== "change"
    property string noteErrorText: ""
    property bool canVerifyOnDevice: false
    property bool verifyingOnDevice: false
    property int deviceVerificationStatus: ReceiveAddressModel.DeviceVerificationIdle
    property string deviceVerificationAddress: ""
    property string deviceVerificationError: ""

    readonly property bool verifyMatchesAddress: root.address !== "" && root.deviceVerificationAddress === root.address
    readonly property bool verifyingThisAddress: verifyMatchesAddress
        && root.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationVerifying
    readonly property bool verifiedThisAddress: verifyMatchesAddress
        && root.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationVerified
    readonly property bool verifyFailedThisAddress: verifyMatchesAddress
        && root.deviceVerificationStatus === ReceiveAddressModel.DeviceVerificationFailed
    readonly property bool verifyingOtherOrDismissed: root.verifyingOnDevice && !root.verifyingThisAddress
    readonly property bool hasDeviceVerificationStatus: root.verifyingOnDevice
        || root.verifiedThisAddress || root.verifyFailedThisAddress

    signal closeRequested
    signal createPaymentRequestRequested
    signal editLabelRequested(string address, string label)
    signal verifyOnDeviceRequested(string address)

    function resetNoteEditor() {
        noteRow.text = root.label
        if (noteRow.field) noteRow.field.text = root.label
        root.noteErrorText = ""
    }

    onLabelChanged: {
        if (noteRow.field && !noteRow.field.activeFocus) {
            noteRow.text = root.label
            noteRow.field.text = root.label
        }
    }

    spacing: 0

    DialogHeader {
        Layout.fillWidth: true
        Layout.bottomMargin: Theme.space.xl
        title: qsTr("Address details")
        closeButtonObjectName: "addressDetailsCloseButton"
        onCloseRequested: root.closeRequested()
    }

    FormSection {
        objectName: "addressDetailsSection"
        Layout.fillWidth: true
        backgroundColor: Theme.color.surface2

        ValueRow {
            objectName: "addressDetailsAddressRow"
            Layout.fillWidth: true
            title: qsTr("Address")
            minimumRowHeight: 76
            dividerColor: Theme.color.surfaceDivider

            trailingItem: AddressLabel {
                objectName: "addressDetailsAddressLabel"
                Layout.preferredWidth: Math.min(380, Math.max(200, root.width * 0.68))
                address: root.address
                surfaceLevel: 2
                textStyle: Theme.text.monoCaption
                textAlignment: Text.AlignRight
                leftPadding: 0
                rightPadding: 0
                topPadding: 2
                bottomPadding: 2
            }
        }

        ValueRow {
            objectName: "addressDetailsAmountRow"
            amountValue: true
            amountHidden: root.amountHidden
            Layout.fillWidth: true
            title: qsTr("Amount")
            value: root.amount
            valueColor: root.hasAmount ? Theme.color.txIncoming : Theme.color.neutral6
            dividerColor: Theme.color.surfaceDivider
        }

        TextFieldRow {
            id: noteRow
            objectName: "addressDetailsNoteRow"
            visible: root.canEditLabel
            Layout.fillWidth: true
            //: Private address note, also used as the payment request's note to self.
            title: qsTr("Note to self")
            fieldObjectName: "addressDetailsNoteField"
            fieldWidth: Math.min(320, Math.max(180, root.width * 0.55))
            text: root.label
            //: Placeholder shown when an address has no private note yet.
            placeholderText: qsTr("Add note…")
            enabled: root.canEditLabel
            readOnly: !root.canEditLabel
            errorText: root.noteErrorText
            dividerColor: Theme.color.surfaceDivider
            onEditingFinished: {
                if (root.canEditLabel) {
                    root.editLabelRequested(root.address, text)
                }
            }
        }

        ValueRow {
            objectName: "addressDetailsTypeRow"
            Layout.fillWidth: true
            title: qsTr("Type")
            value: root.category === "change" ? qsTr("Change") : qsTr("Receive")
            dividerColor: Theme.color.surfaceDivider
        }

        ValueRow {
            objectName: "addressDetailsAddressTypeRow"
            Layout.fillWidth: true
            title: qsTr("Address type")
            value: root.scriptType === "" ? qsTr("Unknown") : root.scriptType
            showDivider: false
        }
    }

    NeutralButton {
        objectName: "addressDetailsVerifyDeviceButton"
        buttonSize: NeutralButton.Large
        Layout.fillWidth: true
        Layout.topMargin: 24
        visible: root.canVerifyOnDevice && root.address !== ""
        enabled: !root.verifyingOnDevice
        text: root.verifyingOnDevice
            //: Shown on the button while waiting for an external signing device to display an address.
            ? qsTr("Checking device…")
            : (root.verifiedThisAddress
                //: Allows re-verifying the address on an external signing device.
                ? qsTr("Verify again on device")
                //: Prompts an external signing device to display the address on its screen.
                : qsTr("Verify on device"))
        onClicked: root.verifyOnDeviceRequested(root.address)
    }

    CoreText {
        objectName: "addressDetailsVerifyDeviceStatus"
        Layout.fillWidth: true
        Layout.topMargin: Theme.space.s
        visible: root.canVerifyOnDevice && root.address !== "" && root.hasDeviceVerificationStatus
        text: root.verifyingThisAddress
            //: Instruction shown while the external signing device is displaying the address.
            ? qsTr("Confirm this address on your signing device. The wallet, sync, and quitting wait until the device responds.")
            : (root.verifyingOtherOrDismissed
                //: Status shown when an earlier signing device check is still waiting for a response.
                ? qsTr("Waiting for your signing device to respond. The wallet, sync, and quitting wait until the device responds.")
                : (root.verifiedThisAddress
                    //: Confirmation shown after the external signing device echoed the matching address.
                    ? qsTr("Address verified on signing device.")
                    : root.deviceVerificationError))
        textStyle: Theme.text.caption
        color: root.verifyingOnDevice ? Theme.color.neutral7
            : (root.verifiedThisAddress ? Theme.color.successText
                : (root.verifyFailedThisAddress ? Theme.color.dangerText : Theme.color.neutral7))
        horizontalAlignment: Text.AlignHCenter
        wrap: true
    }

    CoreText {
        objectName: "addressDetailsVerifyDeviceHint"
        Layout.fillWidth: true
        Layout.topMargin: Theme.space.s
        visible: root.canVerifyOnDevice && root.address !== "" && !root.hasDeviceVerificationStatus
        //: Helper note below the verify-on-device button warning that wallet operations, sync, and quitting wait until the device responds.
        text: qsTr("The wallet, sync, and quitting wait until your signing device responds.")
        textStyle: Theme.text.caption
        color: Theme.color.neutral6
        horizontalAlignment: Text.AlignHCenter
        wrap: true
    }

    PrimaryButton {
        objectName: "addressDetailsCreatePaymentRequestButton"
        Layout.fillWidth: true
        Layout.topMargin: root.canVerifyOnDevice && root.address !== "" ? Theme.space.m : 24
        text: root.hasPaymentRequest
            //: Opens the payment request already saved for this address
            ? qsTr("View payment request")
            //: Starts a new payment request for this address
            : qsTr("Create payment request")
        visible: root.category === "single-use" && !root.used
        onClicked: root.createPaymentRequestRequested()
    }
}
