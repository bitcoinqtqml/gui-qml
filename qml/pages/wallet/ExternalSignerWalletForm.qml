// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0
import "../../components"

OnboardingView {
    id: root
    readonly property ExternalSignerWalletFields fieldsView: root.loadedChildView as ExternalSignerWalletFields
    objectName: "externalSignerWalletFormPage"
    showNavigationBar: false
    usesSharedNavigation: true

    property bool modalView: false
    property string defaultWalletName: ""
    property string nameError: ""
    property bool nameEdited: false
    property bool submitted: false
    // Whether the form offers to go back to the setup step, which it does
    // when that step was skipped on the way here.
    property bool canChangeSigner: false
    // Opened while the first check of the signer still runs. If that check
    // finds the command not responding, setup takes this form's place.
    property bool setupIfNotResponding: false
    readonly property bool checking: ApplicationModels.externalSignerModel.checking
    readonly property bool creatingWallet: submitted || ApplicationModels.walletController.walletLoadInProgress
    readonly property bool canCreate: ApplicationModels.walletController.initialized
        && ApplicationModels.externalSignerModel.deviceReady
        && !creatingWallet && !checking && root.fieldsView
        && root.fieldsView.walletName.trim().length > 0

    signal cancel()
    signal created(var wallet)
    signal changeSignerRequested()
    signal setupNeeded()

    function submit() {
        if (!canCreate) return
        nameError = ApplicationModels.walletController.walletNameAvailabilityError(root.fieldsView.walletName)
        if (nameError.length > 0) return
        submitted = true
        if (!ApplicationModels.walletController.createExternalSignerWallet(root.fieldsView.walletName.trim()))
            submitted = false
    }

    title: ""
    heading: qsTr("External signer wallet")
    subheading: checking
        //: Shown on external signer wallet creation while HWI and the hardware wallet are being checked.
        ? qsTr("Checking your signer…")
        : ApplicationModels.externalSignerModel.error.length > 0
        ? ApplicationModels.externalSignerModel.error
        : ApplicationModels.externalSignerModel.deviceName.length > 0
          ? qsTr("Connected signer: %1").arg(ApplicationModels.externalSignerModel.deviceName)
          //: Shown on external signer wallet creation while HWI responds but no device is found.
          : qsTr("Connect and unlock your device, then check again.")
    maximumContentWidth: 800
    showBackButton: !creatingWallet && navigationStack && navigationStack.depth > 1
    showCloseButton: modalView && !creatingWallet
    primaryButtonText: creatingWallet ? qsTr("Creating…") : qsTr("Create wallet")
    primaryButtonObjectName: "createExternalWalletButton"
    primaryButtonEnabled: canCreate
    // Only needed until a usable device is found. While a check runs the
    // subheading says so, and the button has nothing to offer.
    secondaryButtonText: ApplicationModels.externalSignerModel.deviceReady || checking ? ""
        //: Looks for the connected hardware wallet again during external signer wallet creation.
        : qsTr("Check again")
    secondaryButtonObjectName: "externalWalletCheckAgainButton"
    secondaryButtonEnabled: !creatingWallet && !checking
    onCloseClicked: root.cancel()
    onPrimaryClicked: root.submit()
    onSecondaryClicked: ApplicationModels.externalSignerModel.check()

    // The flow checked the signer, or started checking it, just before
    // showing this form.
    Component.onCompleted: ApplicationModels.walletController.clearWalletLoadStatus()

    // A device found by a check names the wallet, unless the name was
    // already typed.
    Connections {
        target: ApplicationModels.externalSignerModel
        function onCheckFinished() {
            if (root.setupIfNotResponding) {
                root.setupIfNotResponding = false
                if (!ApplicationModels.externalSignerModel.commandResponding) {
                    root.setupNeeded()
                    return
                }
            }
            if (root.nameEdited || root.creatingWallet || !root.fieldsView) return
            root.fieldsView.walletName = ApplicationModels.externalSignerModel.suggestedWalletName
        }
    }

    Connections {
        target: ApplicationModels.walletController
        function onWalletLoadSucceeded(wallet) {
            if (!root.submitted) return
            root.submitted = false
            root.created(wallet)
        }
        function onWalletLoadErrorChanged() {
            if (root.submitted && ApplicationModels.walletController.walletLoadError.length > 0)
                root.submitted = false
        }
    }

    childView: ExternalSignerWalletFields {
        defaultWalletName: root.defaultWalletName
        nameError: root.nameError
        creatingWallet: root.creatingWallet
        canChangeSigner: root.canChangeSigner
        checking: root.checking
        onNameEdited: {
            root.nameEdited = true
            root.nameError = ""
        }
        onChangeSignerRequested: root.changeSignerRequested()
    }
}
