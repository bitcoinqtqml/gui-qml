// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0
import "../../controls"
import "../../components"

Item {
    id: root
    objectName: "createWalletWizard"
    clip: true
    property bool modalView: false
    property bool onboardingEntry: false
    property bool importErrorEntry: false
    property bool waitForWalletDiscovery: false
    property bool creatingWallet: false
    property bool importingWallet: false
    // View-scoped routing flag so only migrations initiated from this flow navigate on completion.
    property bool awaitingImportMigration: false
    readonly property bool migratingWallet: awaitingImportMigration
        || ApplicationModels.walletManager.walletMigrationInProgress
    property string pendingImportMigrationPath: ""
    property string pendingImportResult: ""
    property bool completedWatchOnly: false
    property bool completedEncrypted: false
    property bool readyPending: false
    // The wallet just created or imported. The completion pages act on it,
    // even if another wallet is selected meanwhile.
    property WalletQmlModel completedWallet: null
    readonly property alias currentItem: pages.currentItem
    readonly property OnboardingView currentOnboardingPage: pages.currentItem as OnboardingView
    readonly property alias depth: pages.depth
    readonly property alias busy: pages.busy
    readonly property alias pageStack: pages
    readonly property alias navigationBar: navigationBar
    readonly property bool walletDiscoveryReady: ApplicationModels.walletManager.initialized
        && (!waitForWalletDiscovery || ApplicationModels.walletListModel.walletDirLoaded)
    signal finished(bool openActivity, var wallet)

    function showingCompletion() {
        const page = root.currentItem ? root.currentItem.objectName : ""
        return page === "walletCreationReadyPage" || page === "importWalletSuccessPage"
            || page === "externalWalletCreatedPage"
    }

    function completedWalletIsOpen() {
        return root.completedWallet !== null && root.completedWallet.available !== false
            && ApplicationModels.walletManager.openWallets.indexOf(root.completedWallet) >= 0
    }

    // A completion page for a wallet that has since closed has nothing
    // left to go to, so it closes too.
    function closeIfCompletedWalletClosed() {
        if (root.showingCompletion() && !root.completedWalletIsOpen()) root.finished(false, null)
    }

    function push(item, properties, operation) {
        if (operation !== undefined) return pages.push(item, properties, operation)
        if (properties !== undefined) return pages.push(item, properties)
        return pages.push(item)
    }
    function pop() { return pages.pop() }
    function goBack() {
        if (root.migratingWallet) return
        pages.goBack()
    }

    function showReady() {
        if (root.busy) {
            root.readyPending = true
            return
        }
        root.readyPending = false
        root.push(readyPage, { "wallet": root.completedWallet,
                               "watchOnly": root.completedWatchOnly,
                               "encryptedWallet": root.completedEncrypted,
                               "modalView": root.modalView }, StackView.Immediate)
    }

    function chooseImportFile() {
        if (root.importingWallet) return
        if (automationPathField.text.length > 0) {
            const path = automationPathField.text
            automationPathField.text = ""
            root.importFile(path)
            return
        }
        importFileDialog.open()
    }

    readonly property bool walletOperationInProgress: ApplicationModels.walletManager.walletOperationInProgress

    function importFile(path) {
        if (!path || root.importingWallet || root.walletOperationInProgress) return
        ApplicationModels.walletManager.clearWalletMigrationStatus()
        root.importingWallet = true
        if (!ApplicationModels.walletManager.importWallet(ApplicationModels.walletManager.normalizeWalletPath(path))) {
            root.importingWallet = false
            return
        }
        if (root.importingWallet && root.currentItem
                && root.currentItem.objectName === "walletImportErrorPage") {
            pages.pop(StackView.Immediate)
        }
    }

    function startImportedWalletMigration() {
        if (root.importingWallet || root.walletOperationInProgress) return
        root.pendingImportMigrationPath = ApplicationModels.walletManager.walletImportErrorBackupPath
        root.awaitingImportMigration = true
        if (!ApplicationModels.walletManager.restoreAndMigrateWallet(root.pendingImportMigrationPath, "")) {
            root.awaitingImportMigration = false
        }
    }

    // setupSkipped: the form opens straight from the wallet types, so it is
    // the only way back to setup. After setup, Back already goes there.
    function showExternalSignerForm(setupSkipped) {
        ApplicationModels.walletManager.clearWalletLoadStatus()
        root.push(externalWallet, {
            "defaultWalletName": ApplicationModels.externalSignerModel.suggestedWalletName,
            "canChangeSigner": setupSkipped,
            "setupIfNotResponding": setupSkipped && ApplicationModels.externalSignerModel.checking
        })
    }

    // Nothing to check without a path, so that goes straight to setup.
    // Otherwise the saved path is checked; an unsaved edit left on the
    // settings page doesn't decide where this goes. The form opens while the
    // check runs and turns into setup if the command doesn't respond.
    function startExternalSigner() {
        ApplicationModels.externalSignerModel.revertDraft()
        if (ApplicationModels.externalSignerModel.status !== ExternalSignerModel.NotSet) ApplicationModels.externalSignerModel.check()
        if (ApplicationModels.externalSignerModel.checking || ApplicationModels.externalSignerModel.commandResponding)
            root.showExternalSignerForm(true)
        else root.push(externalSetup, { "modalView": root.modalView })
    }

    function showImportResult() {
        if (root.busy || root.pendingImportResult.length === 0) return
        const result = root.pendingImportResult
        root.pendingImportResult = ""
        if (result === "success") root.push(importSuccess, {}, StackView.Immediate)
        else if (!root.currentItem || root.currentItem.objectName !== "walletImportErrorPage")
            root.push(importError, { "modalView": root.modalView }, StackView.Immediate)
    }

    Component.onCompleted: {
        if (!ApplicationModels.walletManager.initialized) ApplicationModels.nodeModel.requestInitialization()
        if (root.importErrorEntry) root.push(importError, { "modalView": root.modalView }, StackView.Immediate)
    }

    AppFileDialog {
        id: importFileDialog
        objectName: "walletImportFileDialog"
        nameFilters: [qsTr("Wallet backup files (*.bak *.dat)"), qsTr("All files (*)")]
        onAccepted: {
            if (selectedFile.toString().length > 0) root.importFile(selectedFile.toString())
        }
    }

    // The native file picker is not available to the QML functional test bridge.
    TextField {
        id: automationPathField
        objectName: "importWalletPathField"
        visible: false
    }

    Connections {
        target: root.completedWallet
        ignoreUnknownSignals: true
        function onAvailableChanged() {
            root.closeIfCompletedWalletClosed()
        }
    }

    Connections {
        target: ApplicationModels.walletManager
        function onWalletCreateSucceeded(wallet) {
            if (!root.creatingWallet) return
            root.creatingWallet = false
            root.completedWallet = wallet
            const form = root.currentItem as CreateWalletForm
            if (form) form.clearSecrets()
            root.showReady()
        }
        function onWalletCreateFailed(error) {
            if (!root.creatingWallet) return
            root.creatingWallet = false
            const form = root.currentItem as CreateWalletForm
            if (form) form.clearSecrets()
        }
        function onOpenWalletsChanged() {
            root.closeIfCompletedWalletClosed()
        }
        function onWalletLoadFailed(error) {
            if (root.creatingWallet) root.creatingWallet = false
        }
        function onWalletImportFailed() {
            if (!root.importingWallet) return
            root.importingWallet = false
            root.pendingImportResult = "error"
            root.showImportResult()
        }
        function onWalletImportSucceeded(wallet) {
            if (!root.importingWallet && !root.awaitingImportMigration) return
            root.importingWallet = false
            root.awaitingImportMigration = false
            if (importMigrationPassphrasePopup.opened) importMigrationPassphrasePopup.close()
            root.completedWallet = wallet
            root.pendingImportResult = "success"
            root.showImportResult()
        }
        function onWalletImportMigrationPassphraseRequired(path) {
            if (!root.awaitingImportMigration) return
            root.awaitingImportMigration = false
            root.pendingImportMigrationPath = path
            importMigrationPassphrasePopup.errorText = ""
            importMigrationPassphrasePopup.open()
        }
        function onWalletImportMigrationFailed() {
            if (!root.awaitingImportMigration) return
            root.awaitingImportMigration = false
            const err = ApplicationModels.walletManager.walletMigrationError
            if (ApplicationModels.walletManager.walletMigrationNeedsPassphrase) {
                importMigrationPassphrasePopup.errorText = err
                if (!importMigrationPassphrasePopup.opened) importMigrationPassphrasePopup.open()
            } else {
                if (importMigrationPassphrasePopup.opened) importMigrationPassphrasePopup.close()
            }
        }
    }

    OnboardingNavigationBar {
        id: navigationBar
        objectName: "walletCreationNavigationBar"
        width: parent.width
        surfaceLevel: root.modalView ? 1 : 0
        buttonSidePadding: SizeClass.isCompact(width) ? 16 : 24
        visible: root.currentOnboardingPage !== null && root.currentOnboardingPage.usesSharedNavigation === true
        height: visible ? implicitHeight : 0
        title: visible && root.currentOnboardingPage ? root.currentOnboardingPage.title : ""
        showBackButton: visible && root.currentOnboardingPage ? root.currentOnboardingPage.showBackButton : false
        showCloseButton: visible && root.currentOnboardingPage ? root.currentOnboardingPage.showCloseButton : false
        onBackClicked: root.goBack()
        onCloseClicked: {
            if (root.currentOnboardingPage) root.currentOnboardingPage.closeClicked()
        }
    }

    PageStack {
        id: pages
        objectName: "walletCreationPageStack"
        anchors.top: navigationBar.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true
        initialItem: root.modalView ? typePage : startPage
        onBusyChanged: {
            if (!busy && root.readyPending) root.showReady()
            if (!busy && root.pendingImportResult.length > 0) root.showImportResult()
        }
    }

    Component {
        id: startPage
        OnboardingView {
            objectName: "walletCreationStartPage"
            showNavigationBar: false
            usesSharedNavigation: true
            title: ""
            maximumContentWidth: 640
            heading: qsTr("Your wallet starts here")
            subheading: qsTr("Create a wallet to manage your keys in this app, or import an existing wallet file.")
            showCloseButton: true
            primaryButtonText: qsTr("Create wallet")
            secondaryButtonText: qsTr("Import wallet")
            primaryButtonObjectName: "createWalletButton"
            secondaryButtonObjectName: "importWalletButton"
            primaryButtonEnabled: root.walletDiscoveryReady && !root.importingWallet
            secondaryButtonEnabled: root.walletDiscoveryReady && !root.importingWallet
            onCloseClicked: root.finished(false, null)
            onPrimaryClicked: root.push(typePage)
            onSecondaryClicked: root.chooseImportFile()

            childView: Item {
                implicitHeight: root.walletDiscoveryReady ? 0 : 48
                SpinningIndicator {
                    objectName: "createWalletDiscoveryBusyIndicator"
                    size: 32
                    color: Theme.color.neutral7
                    anchors.centerIn: parent
                    visible: !root.walletDiscoveryReady
                    running: visible
                }
            }
        }
    }

    Component {
        id: typePage
        WalletCreationTypePage {
            modalView: root.modalView
            onboardingEntry: root.onboardingEntry
            importingWallet: root.importingWallet
            onCancel: root.finished(false, null)
            onRegularSelected: root.push(formPage, { "watchOnly": false,
                                                       "modalView": root.modalView })
            onWatchOnlySelected: root.push(formPage, { "watchOnly": true,
                                                         "modalView": root.modalView })
            onExternalSignerSelected: root.startExternalSigner()
            onImportSelected: root.chooseImportFile()
        }
    }

    Component {
        id: formPage
        CreateWalletForm {
            creating: root.creatingWallet || root.readyPending
            onCancel: root.finished(false, null)
            onCreateRequested: function(name, importText, passphrase, birthTime, addressType) {
                root.completedWatchOnly = watchOnly
                root.completedEncrypted = !watchOnly && passphrase.length > 0
                // Set before the call so a synchronous completion signal is observed;
                // clear immediately if admission rejects the request.
                root.creatingWallet = true
                const accepted = watchOnly
                    ? ApplicationModels.walletManager.createWatchOnlyWallet(name, importText, birthTime, addressType)
                    : ApplicationModels.walletManager.createSingleSigWallet(name, passphrase)
                if (!accepted) root.creatingWallet = false
            }
        }
    }

    Component {
        id: readyPage
        WalletCreationReadyPage {
            onDone: root.finished(true, root.completedWallet)
        }
    }

    Component {
        id: importError
        WalletImportErrorPage {
            migrating: root.migratingWallet
            migrationError: ApplicationModels.walletManager.walletMigrationError
            secondaryButtonEnabled: !root.importingWallet && !root.walletOperationInProgress
            onCancel: if (!root.migratingWallet) root.finished(false, null)
            onRetryRequested: root.chooseImportFile()
            onMigrateRequested: root.startImportedWalletMigration()
        }
    }
    Component {
        id: importSuccess
        WalletImportCompletePage {
            onDone: root.finished(true, root.completedWallet)
        }
    }
    Component {
        id: externalSetup
        ExternalSignerSetupPage {
            // Opened from the naming form to change the executable, the step
            // returns to that form rather than opening a second one.
            property bool returnsToForm: false
            onCancel: root.finished(false, null)
            onReady: {
                if (returnsToForm) root.pop()
                else root.showExternalSignerForm(false)
            }
        }
    }
    Component {
        id: externalWallet
        ExternalSignerWalletForm {
            id: externalWalletForm
            modalView: root.modalView
            // Setup opened from here can leave an unsaved path behind when
            // Back closes it. The form works with the saved signer, so it
            // goes back to that path, and checks it again if the edit
            // dropped its result.
            StackView.onActivating: {
                ApplicationModels.externalSignerModel.revertDraft()
                if (ApplicationModels.externalSignerModel.status === ExternalSignerModel.NotChecked)
                    ApplicationModels.externalSignerModel.check()
            }
            // Only while the form is on top: one that Back is taking away
            // leaves the wizard where it is.
            onSetupNeeded: {
                if (root.currentItem === externalWalletForm)
                    pages.replace(externalWalletForm, externalSetup, { "modalView": root.modalView })
            }
            onCancel: root.finished(false, null)
            onCreated: function(wallet) {
                root.completedWallet = wallet
                root.push(externalConfirm, {}, StackView.Immediate)
            }
            onChangeSignerRequested: root.push(externalSetup, { "modalView": root.modalView,
                                                                "returnsToForm": true })
        }
    }
    Component {
        id: externalConfirm
        WalletCreationExternalReadyPage {
            onDone: root.finished(true, root.completedWallet)
        }
    }

    WalletPassphrasePopup {
        id: importMigrationPassphrasePopup
        parent: Overlay.overlay
        popupObjectName: "importWalletMigrationPassphrasePopup"
        passphraseFieldObjectName: "importWalletMigrationPassphraseField"
        errorTextObjectName: "importWalletMigrationPassphraseErrorText"
        cancelButtonObjectName: "importWalletMigrationPassphraseCancelButton"
        confirmButtonObjectName: "importWalletMigrationPassphraseConfirmButton"
        //: Dialog title prompting for the password of an encrypted legacy wallet backup.
        titleText: qsTr("Enter wallet password")
        //: Dialog description explaining why the wallet password is needed during legacy backup migration.
        descriptionText: qsTr("Enter the wallet password to restore and migrate this legacy backup.")
        //: Confirm button text in the legacy backup migration password prompt.
        confirmText: qsTr("Restore and migrate")
        //: Busy confirm button text while restoring and migrating a legacy wallet backup.
        busyConfirmText: qsTr("Migrating…")
        busy: ApplicationModels.walletManager.walletMigrationInProgress
        onSubmitted: (passphrase) => {
            importMigrationPassphrasePopup.errorText = ""
            root.awaitingImportMigration = true
            if (!ApplicationModels.walletManager.restoreAndMigrateWallet(root.pendingImportMigrationPath, passphrase)) {
                root.awaitingImportMigration = false
                importMigrationPassphrasePopup.errorText = ApplicationModels.walletManager.walletMigrationError.length > 0
                    ? ApplicationModels.walletManager.walletMigrationError
                    //: Fallback error shown when restoring and migrating a legacy wallet backup fails.
                    : qsTr("Wallet update failed.")
            }
        }
    }
}
