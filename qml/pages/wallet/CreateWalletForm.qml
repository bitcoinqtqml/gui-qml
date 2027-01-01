// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0

import "../../components"

OnboardingView {
    id: root
    readonly property CreateWalletFields fieldsView: root.loadedChildView as CreateWalletFields
    objectName: "createWalletFormPage"
    showNavigationBar: false
    usesSharedNavigation: true
    property bool watchOnly: false
    property bool modalView: false
    property bool creating: false
    property string nameError: ""
    // Without the chosen type, so the type options stay put while choosing.
    readonly property var keyInfo: watchOnly && root.fieldsView
        ? ApplicationModels.walletManager.describeViewOnlyImport(root.fieldsView.importText) : ({ "status": "empty" })
    readonly property bool needsAddressType: keyInfo.status === "valid" && keyInfo.needsAddressType === true
    readonly property string importId: keyInfo.status === "valid" && keyInfo.importId ? keyInfo.importId : ""
    property string previousImportId: ""
    readonly property var importInfo: needsAddressType && root.fieldsView && root.fieldsView.addressTypeChoice.length > 0
        ? ApplicationModels.walletManager.describeViewOnlyImport(root.fieldsView.importText, root.fieldsView.addressTypeChoice) : keyInfo
    readonly property bool needsBirthDate: importInfo.status === "valid" && importInfo.needsBirthDate === true
    // A pruned node, or one still syncing from a snapshot, can't search before this.
    readonly property real historyStart: ApplicationModels.walletManager.importHistoryStart
    readonly property bool importReady: importInfo.status === "valid"
        && (!needsAddressType || (root.fieldsView !== null && root.fieldsView.addressTypeChoice.length > 0))
        && (!needsBirthDate || (root.fieldsView !== null && birthChoiceAvailable(root.fieldsView.birthChoice)))
    readonly property bool passwordsMatch: root.fieldsView
        && root.fieldsView.passwordText.length > 0
        && root.fieldsView.passwordText === root.fieldsView.confirmText
    readonly property bool canCreate: root.fieldsView && ApplicationModels.walletManager.initialized && !creating
        && !ApplicationModels.walletManager.walletOperationInProgress && root.fieldsView.walletName.trim().length > 0
        && (watchOnly ? importReady : root.fieldsView.encryptWallet
            ? passwordsMatch && root.fieldsView.passwordLossAcknowledged
            : root.fieldsView.unencryptedWalletAcknowledged)
    readonly property bool importRunning: watchOnly && creating && ApplicationModels.walletManager.walletLoadInProgress

    signal cancel()
    // birthTime is in seconds, or -1 when the input has its own dates.
    signal createRequested(string name, string importText, string passphrase, real birthTime, string addressType)

    function birthTimeFor(choice) {
        const now = Math.floor(Date.now() / 1000)
        const day = 24 * 60 * 60
        switch (choice) {
        case "month": return now - 31 * day
        case "year": return now - 366 * day
        case "kept": return historyStart
        default: return 0
        }
    }

    function birthChoiceAvailable(choice) {
        return choice.length > 0 && (historyStart < 0 || birthTimeFor(choice) >= historyStart)
    }

    function birthTime() {
        return needsBirthDate && root.fieldsView ? birthTimeFor(root.fieldsView.birthChoice) : -1
    }

    function birthOptions() {
        const options = [
            { "choice": "month", "text": qsTr("In the last month"),
              "description": qsTr("Fastest. Finds transactions from the last 31 days.") },
            { "choice": "year", "text": qsTr("In the last year"),
              "description": qsTr("Finds transactions from the last 12 months.") },
            { "choice": "unknown", "text": qsTr("Earlier, or not sure"),
              "description": qsTr("Searches the whole blockchain. This can take hours.") }
        ]
        if (historyStart >= 0) {
            options.push({ "choice": "kept",
                //: %1 is the date of the oldest block this node has.
                "text": qsTr("Since %1").arg(new Date(historyStart * 1000).toLocaleDateString(Qt.locale(), "d MMM yyyy")),
                "description": qsTr("Finds transactions since the oldest block this node has. Earlier ones won't show.") })
        }
        options.sort(function(a, b) { return birthTimeFor(b.choice) - birthTimeFor(a.choice) })
        return options.map(function(option) {
            return {
                "choice": option.choice,
                "text": option.text,
                "description": option.description,
                "available": birthChoiceAvailable(option.choice)
            }
        })
    }

    function importSummary() {
        if (importInfo.status !== "valid") return qsTr("Only public information is imported. Private keys stay with your signer.")
        const types = importInfo.addressTypes.join(", ")
        if (importInfo.kind === "extendedKey" && importInfo.addressTypes.length === 0) {
            return qsTr("Extended key. Choose its address type below.")
        }
        if (importInfo.kind === "extendedKey") {
            //: %1 is an address type, such as "Bech32 (SegWit)".
            const summary = qsTr("Extended key. Imported as %1 receive and change addresses.").arg(types)
            return importInfo.warning ? summary + " " + importInfo.warning : summary
        }
        const dateText = importInfo.createdTime >= 0
            ? LocaleFormat.latinDigits(new Date(importInfo.createdTime * 1000).toLocaleDateString(Qt.locale(), Locale.ShortFormat), Qt.locale())
            : ""
        const count = importInfo.descriptorCount
        const summary = dateText.length > 0
            //: %n is a number of descriptors, %1 lists address types, %2 is the date the oldest pasted descriptor was created.
            ? (count === 1
                ? qsTr("%n descriptor: %1. Created %2.", "", count).arg(types).arg(dateText)
                : qsTr("%n descriptors: %1. Created %2.", "", count).arg(types).arg(dateText))
            //: %n is a number of descriptors, %1 lists address types, such as "Bech32 (SegWit), Bech32m (Taproot)".
            : (count === 1
                ? qsTr("%n descriptor: %1.", "", count).arg(types)
                : qsTr("%n descriptors: %1.", "", count).arg(types))
        return importInfo.warning ? summary + " " + importInfo.warning : summary
    }

    function submit() {
        if (!canCreate) return
        const availabilityError = ApplicationModels.walletManager.walletNameAvailabilityError(root.fieldsView.walletName)
        if (availabilityError.length > 0) {
            nameError = availabilityError
            return
        }
        createRequested(root.fieldsView.walletName.trim(), watchOnly ? root.fieldsView.importText.trim() : "",
            watchOnly || !root.fieldsView.encryptWallet ? "" : root.fieldsView.passwordText,
            watchOnly ? birthTime() : -1,
            watchOnly && needsAddressType ? root.fieldsView.addressTypeChoice : "")
    }

    function clearSecrets() {
        if (root.fieldsView) root.fieldsView.clearSecrets()
    }

    title: ""
    heading: watchOnly ? qsTr("Watch-only wallet") : qsTr("Single-key wallet")
    subheading: watchOnly
        ? qsTr("See balances and activity without keeping spending keys in this app. An external signer is needed to spend.")
        : qsTr("You can control it in this application.\nWallet data will be stored locally in your hard drive.")
    maximumContentWidth: 800
    childTopMargin: 24
    showBackButton: !creating && navigationStack
        ? (navigationStack.canGoBack !== undefined
            ? navigationStack.canGoBack : navigationStack.depth > 1) : false
    showCloseButton: modalView && !creating
    primaryButtonText: creating ? (watchOnly ? qsTr("Importing…") : qsTr("Creating…")) : qsTr("Create wallet")
    primaryButtonObjectName: "createWalletFormCreateButton"
    primaryButtonEnabled: canCreate
    secondaryButtonText: importRunning ? qsTr("Cancel import") : ""
    secondaryButtonObjectName: "createWalletFormCancelImportButton"
    onSecondaryClicked: ApplicationModels.walletManager.cancelViewOnlyImport()
    onCloseClicked: root.cancel()
    onPrimaryClicked: {
        if (!root.canCreate) return
        if (root.watchOnly || root.fieldsView.encryptWallet) root.submit()
        else root.fieldsView.openUnencryptedWarning()
    }

    onNeedsBirthDateChanged: if (needsBirthDate) ApplicationModels.walletManager.refreshImportHistoryStart()

    // Choices made for one key or set of descriptors do not carry over to another.
    onImportIdChanged: {
        if (importId.length === 0) return
        if (previousImportId.length > 0 && importId !== previousImportId && root.fieldsView) {
            root.fieldsView.addressTypeChoice = ""
            root.fieldsView.birthChoice = ""
        }
        previousImportId = importId
    }

    Component.onCompleted: {
        ApplicationModels.walletManager.clearWalletCreateStatus()
        ApplicationModels.walletManager.clearWalletLoadStatus()
    }
    Component.onDestruction: clearSecrets()

    childView: CreateWalletFields {
        watchOnly: root.watchOnly
        creating: root.creating
        nameError: root.nameError
        keyInfo: root.keyInfo
        importInfo: root.importInfo
        importSummaryText: root.importSummary()
        needsAddressType: root.needsAddressType
        needsBirthDate: root.needsBirthDate
        importReady: root.importReady
        birthOptionsList: root.watchOnly && root.needsBirthDate ? root.birthOptions() : []
        onNameEdited: root.nameError = ""
        onSubmitRequested: root.submit()
    }
}
