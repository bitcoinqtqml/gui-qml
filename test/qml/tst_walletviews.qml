// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0
import "../../qml/controls"
import "../../qml/components"
import "../../qml/pages/wallet"

TestCase {
    id: testCase
    name: "WalletViews"
    when: windowShown
    visible: true
    width: 1000
    height: 700

    Component {
        id: desktopWalletsComponent

        DesktopWallets {
            width: testCase.width
            height: testCase.height
        }
    }

    function init() {
        walletManager.reset()
        walletManager.initialized = true
        walletManager.isWalletLoaded = true
        walletManager.noWalletsFound = false
        walletManager.setOpenWallets([testWalletModel, testSecondWalletModel])
        walletManager.setSelectedWalletObject(testWalletModel)
        walletListModel.reset()
        testWalletModel.available = true
        testWalletModel.manualInputs = false
        testWalletModel.lastTemplateRequestId = ""
        testWalletModel.usePaymentRequestAsTemplateResult = true
        testWalletModel.usePaymentRequestAsTemplateCalls = 0
        testWalletModel.templateApplicationCalls = 0
        testSecondWalletModel.available = true
        testSecondWalletModel.lastTemplateRequestId = ""
        testSecondWalletModel.usePaymentRequestAsTemplateResult = true
        testSecondWalletModel.usePaymentRequestAsTemplateCalls = 0
        testSecondWalletModel.templateApplicationCalls = 0
    }

    function cleanup() {
        Theme.motion.resetMode()
        walletManager.setOpenWallets([testWalletModel])
        walletManager.setSelectedWalletObject(testWalletModel)
        testWalletModel.available = true
        testWalletModel.usePaymentRequestAsTemplateResult = true
        testWalletModel.usePaymentRequestAsTemplateCalls = 0
        testWalletModel.templateApplicationCalls = 0
        testWalletModel.lastTemplateRequestId = ""
        testWalletModel.currentPaymentRequest.clear()
        testSecondWalletModel.available = true
        testSecondWalletModel.usePaymentRequestAsTemplateResult = true
        testSecondWalletModel.usePaymentRequestAsTemplateCalls = 0
        testSecondWalletModel.templateApplicationCalls = 0
        testSecondWalletModel.lastTemplateRequestId = ""
        testSecondWalletModel.currentPaymentRequest.clear()
    }

    function createShell() {
        const page = createTemporaryObject(desktopWalletsComponent, testCase)
        verify(page !== null)
        tryCompare(page.walletViews, "count", 2)
        return page
    }

    function countByObjectName(item, objectName) {
        let count = item.objectName === objectName ? 1 : 0
        for (let index = 0; index < item.children.length; ++index) {
            count += countByObjectName(item.children[index], objectName)
        }
        return count
    }

    function test_each_open_wallet_gets_its_own_view() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        verify(first !== null)
        verify(second !== null)
        verify(first !== second)
        compare(first.sendPage.wallet, testWalletModel)
        compare(second.sendPage.wallet, testSecondWalletModel)
        compare(first.receivePage.wallet, testWalletModel)
        compare(second.settingsStack.wallet, testSecondWalletModel)
        compare(page.activeView, first)
        compare(first.active, true)
        compare(second.active, false)
        findChild(page, "activityTabButton").checked = true
        compare(first.visible, true)
        compare(second.visible, false)
    }

    function test_node_pages_exist_once() {
        const page = createShell()
        findChild(page, "desktopWalletSettingsTabButton").checked = true
        tryVerify(function() { return findChild(page, "settingsView") !== null })
        compare(countByObjectName(page, "blockClock"), 1)
        compare(countByObjectName(page, "settingsView"), 1)
        compare(countByObjectName(page, "peers"), 1)
        compare(countByObjectName(page, "walletView"), 2)
    }

    // Popups, menus and native file dialogs of the first wallet, opened
    // while it is shown. Each must close when another wallet is shown.
    function openFirstWalletPopups(page, first) {
        findChild(page, "sendTabButton").checked = true
        const popups = {
            review: findChild(first.sendPage, "transactionReviewPopup"),
            sendPassphrase: findChild(first.sendPage, "sendTransactionPassphrasePopup"),
            receiveMenu: findChild(first.receivePage, "receiveMoreMenu"),
            backupWallet: findChild(first.settingsStack, "backupWalletPopup"),
            backupReplace: findChild(first.settingsStack, "backupReplaceAlert"),
        }
        const dialogs = {
            exportCsv: findChild(first.activityPage, "activityExportDialog"),
            psbtOpen: findChild(first.sendPage, "sendPsbtOpenDialog"),
            psbtSave: findChild(first.sendPage, "sendTransactionReviewSaveDialog"),
            requestQrSave: findChild(first.receivePage, "requestPaymentSaveQRDialog"),
            backup: findChild(first.settingsStack, "walletSettingsBackupDialog"),
        }
        for (const name in popups) {
            verify(popups[name] !== null, name)
            popups[name].open()
            tryCompare(popups[name], "opened", true, 5000, name)
        }
        for (const name in dialogs) {
            verify(dialogs[name] !== null, name)
            dialogs[name].open()
            compare(dialogs[name].visible, true, name)
        }
        return { popups: popups, dialogs: dialogs }
    }

    function test_switching_wallet_drops_keyboard_focus_from_hidden_view() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        findChild(page, "sendTabButton").checked = true
        const note = findChild(first.sendPage, "sendNoteInput")
        verify(note !== null)
        note.text = ""
        note.forceActiveFocus()
        verify(note.activeFocus)

        // Selecting another wallet without touching the window, as an RPC
        // loadwallet does, must not leave typing going to the hidden view.
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        verify(!note.activeFocus)
        keyClick(Qt.Key_X)
        compare(note.text, "")

        // Leaving the wallet pages for the node page drops it too.
        walletManager.setSelectedWalletObject(testWalletModel)
        note.forceActiveFocus()
        verify(note.activeFocus)
        page.openNode()
        verify(!note.activeFocus)
        keyClick(Qt.Key_Y)
        compare(note.text, "")
    }

    function test_closed_popup_does_not_return_focus_to_hidden_view() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        findChild(page, "sendTabButton").checked = true
        testRecipientsModel.allValid = true
        const reviewButton = findChild(first.sendPage, "sendReviewButton")
        const reviewPopup = findChild(first.sendPage, "transactionReviewPopup")
        reviewButton.forceActiveFocus()
        verify(reviewButton.activeFocus)
        reviewPopup.open()
        tryCompare(reviewPopup, "opened", true)
        verify(!reviewButton.activeFocus)

        // The popup closes with the view and would hand focus back to the
        // button it was opened from, which is now hidden.
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        tryCompare(reviewPopup, "visible", false)
        wait(50)
        verify(!reviewButton.activeFocus)
        keyClick(Qt.Key_Space)
        wait(50)
        compare(reviewPopup.visible, false)
    }

    function test_switching_wallet_hides_view_and_closes_its_popups() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        const opened = openFirstWalletPopups(page, first)

        walletManager.setSelectedWalletObject(testSecondWalletModel)
        compare(page.activeView, second)
        compare(first.active, false)
        compare(first.visible, false)
        compare(second.visible, true)
        for (const name in opened.popups) tryCompare(opened.popups[name], "visible", false, 5000, name)
        for (const name in opened.dialogs) compare(opened.dialogs[name].visible, false, name)
    }

    function test_hosted_wallet_settings_dialogs_close_on_switch() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        page.openSettingsRoute("wallet")
        tryVerify(function() { return page.walletSettingsHost !== null })
        tryCompare(first.settingsStack, "parent", page.walletSettingsHost)
        const backup = findChild(first.settingsStack, "walletSettingsBackupDialog")
        verify(backup !== null)
        compare(backup.currentFolder.toString(), "file:///tmp/a%23b%25c")
        verify(backup.currentFile.toString().startsWith("file:///tmp/a%23b%25c/"))
        verify(backup.currentFile.toString().endsWith(".bak"))
        backup.open()
        compare(backup.visible, true)

        walletManager.setSelectedWalletObject(testSecondWalletModel)
        compare(backup.visible, false)
    }

    function test_backup_waits_for_an_unfinished_import() {
        try {
            const page = createShell()
            const first = page.viewForWallet(testWalletModel)
            page.openSettingsRoute("wallet")
            tryVerify(function() { return page.walletSettingsHost !== null })
            tryCompare(first.settingsStack, "parent", page.walletSettingsHost)
            const settings = first.settingsStack.currentItem
            testWalletModel.historyRecovery = "running"
            findChild(settings, "walletBackupRow").clicked()
            verify(settings.errorText.indexOf("hasn't finished") >= 0)
            compare(findChild(first.settingsStack, "backupWalletPopup").visible, false)
            compare(findChild(first.settingsStack, "walletSettingsBackupDialog").visible, false)
        } finally {
            testWalletModel.historyRecovery = ""
        }
    }

    function test_backup_of_an_import_that_cant_finish_warns_first() {
        try {
            const page = createShell()
            const first = page.viewForWallet(testWalletModel)
            page.openSettingsRoute("wallet")
            tryVerify(function() { return page.walletSettingsHost !== null })
            tryCompare(first.settingsStack, "parent", page.walletSettingsHost)
            const settings = first.settingsStack.currentItem
            const warning = findChild(settings, "walletSettingsIncompleteBackupWarning")
            const backup = findChild(first.settingsStack, "backupWalletPopup")
            for (const state of ["failed", "incomplete"]) {
                testWalletModel.historyRecovery = state
                findChild(settings, "walletBackupRow").clicked()
                tryCompare(warning, "visible", true)
                compare(backup.visible, false)
                compare(settings.errorText, "")
                findChild(warning.contentItem, "walletSettingsIncompleteBackupConfirmButton").clicked()
                tryCompare(warning, "visible", false)
                tryCompare(backup, "visible", true)
                backup.close()
            }
        } finally {
            testWalletModel.historyRecovery = ""
        }
    }

    function test_settings_stack_follows_active_wallet() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        page.openSettingsRoute("addresses")
        tryCompare(findChild(page, "desktopWalletSettingsTabButton"), "checked", true)
        tryVerify(function() { return page.walletSettingsHost !== null })
        tryCompare(first.settingsStack, "parent", page.walletSettingsHost)
        compare(first.settingsStack.depth, 2)
        compare(first.settingsStack.currentItem.objectName, "addressListPage")

        walletManager.setSelectedWalletObject(testSecondWalletModel)
        tryCompare(second.settingsStack, "parent", page.walletSettingsHost)
        verify(first.settingsStack.parent !== page.walletSettingsHost)
        compare(second.settingsStack.depth, 1)

        walletManager.setSelectedWalletObject(testWalletModel)
        tryCompare(first.settingsStack, "parent", page.walletSettingsHost)
        compare(first.settingsStack.depth, 2)
    }

    function test_deferred_opens_are_dropped_once_their_wallet_is_hidden() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const psbtOpen = findChild(first.sendPage, "sendPsbtOpenDialog")
        const backup = findChild(first.settingsStack, "backupWalletPopup")

        first.openPsbtImporter()
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        wait(50)
        compare(psbtOpen.visible, false)

        // Showing the first wallet again before the deferred open runs
        // does not revive it.
        walletManager.setSelectedWalletObject(testWalletModel)
        first.openPsbtImporter()
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        walletManager.setSelectedWalletObject(testWalletModel)
        wait(50)
        compare(psbtOpen.visible, false)

        page.openSettingsRoute("backup")
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        wait(50)
        compare(backup.visible, false)

        // Switching away and immediately back before backup runs does not revive it.
        walletManager.setSelectedWalletObject(testWalletModel)
        page.openSettingsRoute("backup")
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        walletManager.setSelectedWalletObject(testWalletModel)
        wait(50)
        compare(backup.visible, false)

        // Leaving settings before backup runs cancels it too.
        page.openSettingsRoute("backup")
        page.openNode()
        wait(50)
        compare(backup.visible, false)

        page.openSettingsRoute("backup")
        tryCompare(backup, "visible", true)
    }

    function test_settings_section_routing_loads_and_switches_sections() {
        const page = createShell()
        const settingsLoader = findChild(page, "settingsLoader")
        verify(settingsLoader !== null)
        compare(settingsLoader.active, false)

        // Cold load routes directly to the requested non-default section.
        page.openSettings("rpc-console")
        tryCompare(findChild(page, "desktopWalletSettingsTabButton"), "checked", true)
        tryVerify(function() { return settingsLoader.item !== null })
        tryCompare(settingsLoader.item, "selectedSectionId", "rpc-console")

        // Warm route while settings is already active switches sections cleanly.
        page.openSettings("display")
        tryCompare(settingsLoader.item, "selectedSectionId", "display")

        // Leaving settings and routing to wallet restores the wallet section.
        page.openNode()
        page.openSettingsRoute("wallet")
        tryCompare(findChild(page, "desktopWalletSettingsTabButton"), "checked", true)
        tryCompare(settingsLoader.item, "selectedSectionId", "wallet")
        compare(page.navigationController.pendingSettingsSection, "")
    }

    function test_leaving_wallet_pages_closes_their_dialogs() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const psbtOpen = findChild(first.sendPage, "sendPsbtOpenDialog")
        first.openPsbtImporter()
        tryCompare(psbtOpen, "visible", true)

        page.openNode()
        compare(first.active, true)
        compare(first.visible, false)
        compare(psbtOpen.visible, false)
    }

    function test_hosted_wallet_settings_keep_dialogs_while_shown() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const backup = findChild(first.settingsStack, "backupWalletPopup")
        page.openSettingsRoute("backup")
        tryCompare(backup, "visible", true)
        // The view's pages are hidden behind the settings page, but its
        // settings stack is what is on screen.
        compare(first.visible, false)
        compare(first.settingsStack.visible, true)
        wait(50)
        compare(backup.visible, true)

        // Leaving the wallet section closes it.
        findChild(page, "settingsSidebar_display").clicked()
        tryCompare(backup, "visible", false)
    }

    function test_reselecting_wallet_section_returns_to_wallet_settings_root() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        page.openSettingsRoute("addresses")
        tryVerify(function() { return page.walletSettingsHost !== null })
        tryCompare(first.settingsStack, "depth", 2)

        const sidebarWallet = findChild(page, "settingsSidebar_wallet")
        verify(sidebarWallet !== null)
        sidebarWallet.clicked()
        compare(first.settingsStack.depth, 1)
        compare(first.settingsStack.currentItem.objectName, "walletSettingsPage")
    }

    function test_drafts_and_tabs_survive_switching_away_and_back() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)

        findChild(page, "sendTabButton").checked = true
        compare(first.currentTab, WalletView.Send)
        const note = findChild(first.sendPage, "sendNoteInput")
        verify(note !== null)
        note.text = "rent"
        testWalletModel.manualInputs = true

        testWalletModel.currentPaymentRequest.label = "Alice"
        const firstName = findChild(first.receivePage, "requestPaymentYourNameInput")
        verify(firstName !== null)
        compare(firstName.text, "Alice")

        walletManager.setSelectedWalletObject(testSecondWalletModel)
        // The second wallet opens on its own last tab.
        compare(second.currentTab, WalletView.Activity)
        compare(findChild(page, "activityTabButton").checked, true)
        findChild(page, "receiveTabButton").checked = true
        compare(second.currentTab, WalletView.Receive)
        compare(first.currentTab, WalletView.Send)

        walletManager.setSelectedWalletObject(testWalletModel)
        compare(page.viewForWallet(testWalletModel), first)
        compare(findChild(page, "sendTabButton").checked, true)
        compare(note.text, "rent")
        compare(first.sendPage.manualCoinSelection, true)
        compare(testWalletModel.currentPaymentRequest.label, "Alice")
        compare(firstName.text, "Alice")
        compare(findChild(second.receivePage, "requestPaymentYourNameInput").text, "")

        // Picking the wallet that is already shown changes nothing.
        walletManager.setSelectedWallet("reselect-same-wallet")
        compare(page.viewForWallet(testWalletModel), first)
        compare(testWalletModel.currentPaymentRequest.label, "Alice")
        compare(firstName.text, "Alice")
        compare(note.text, "rent")
    }

    Component {
        id: walletViewFixtureComponent

        Item {
            id: fixtureRoot
            width: testCase.width
            height: testCase.height
            property WalletQmlModel activeWalletModel: testWalletModel
            property bool tabActive: false
            property bool viewReady: false
            readonly property alias controller: navController
            readonly property alias view: walletViewItem
            readonly property alias settingsHostItem: settingsHostItem
            property var selectedSections: []

            WalletNavigationController {
                id: navController
                activeWallet: fixtureRoot.activeWalletModel
                settingsTabActive: fixtureRoot.tabActive
                settingsViewReady: fixtureRoot.viewReady
                walletSettingsVisible: walletViewItem.settingsVisible
                onOpenSettingsTabRequested: fixtureRoot.tabActive = true
                onSelectSettingsSectionRequested: function(section) {
                    fixtureRoot.selectedSections.push(section)
                }
            }

            Item {
                id: settingsHostItem
                anchors.fill: parent
                visible: fixtureRoot.tabActive && fixtureRoot.viewReady
            }

            WalletView {
                id: walletViewItem
                anchors.fill: parent
                wallet: testWalletModel
                navigationController: navController
                active: fixtureRoot.activeWalletModel === wallet
                visible: active && !fixtureRoot.tabActive
                settingsHost: fixtureRoot.viewReady ? settingsHostItem : null
                focusFallback: fixtureRoot
            }
        }
    }

    Component {
        id: signalSpyComponent
        SignalSpy {}
    }

    function test_repeat_payment_request_routes_locally_and_validates_wallet() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        findChild(page, "activityTabButton").checked = true
        compare(first.currentTab, WalletView.Activity)
        compare(second.currentTab, WalletView.Activity)

        // 1. Mismatched originating wallet is ignored by WalletView.
        first.activityPage.repeatPaymentRequestRequested(testSecondWalletModel, "req-mismatch")
        compare(testWalletModel.usePaymentRequestAsTemplateCalls, 0)
        compare(testSecondWalletModel.usePaymentRequestAsTemplateCalls, 0)
        compare(first.currentTab, WalletView.Activity)
        compare(second.currentTab, WalletView.Activity)

        // 2. Failed template application keeps current tab and does not prepare Receive.
        const ensureBeforeFailure = testWalletModel.ensureReceivingAddressCalls
        testWalletModel.usePaymentRequestAsTemplateResult = false
        first.activityPage.repeatPaymentRequestRequested(testWalletModel, "req-missing")
        compare(testWalletModel.usePaymentRequestAsTemplateCalls, 1)
        compare(first.currentTab, WalletView.Activity)
        compare(findChild(page, "activityTabButton").checked, true)
        wait(0)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureBeforeFailure)
        testWalletModel.usePaymentRequestAsTemplateResult = true

        // 3. Repeat from Activity modal applies template once, prepares Receive once,
        //    and selects Receive only on the targeted wallet.
        const activityModal = findChild(first.activityPage, "paymentRequestModal")
        verify(activityModal !== null)
        verify(activityModal.openRequest("req-activity"))
        tryCompare(activityModal, "opened", true)
        const templateCallsBeforeActivity = testWalletModel.usePaymentRequestAsTemplateCalls
        const ensureBeforeActivity = testWalletModel.ensureReceivingAddressCalls
        findChild(activityModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(activityModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(activityModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(activityModal, "visible", false)
        compare(testWalletModel.usePaymentRequestAsTemplateCalls, templateCallsBeforeActivity + 1)
        compare(testWalletModel.lastTemplateRequestId, "req-activity")
        compare(first.currentTab, WalletView.Receive)
        compare(second.currentTab, WalletView.Activity)
        compare(findChild(page, "receiveTabButton").checked, true)
        tryCompare(testWalletModel, "ensureReceivingAddressCalls", ensureBeforeActivity + 1)

        // 4a. Failed template lookup through the Receive modal resets presentation
        //     bookkeeping without clearing the presented draft.
        first.receivePage.draftCard.createRequest()
        tryCompare(first.receivePage.requestModal, "opened", true)
        compare(first.currentTab, WalletView.Activity)
        const failedReceiveId = first.receivePage.requestModal.card.request.id
        const failedReceiveLabel = testWalletModel.currentPaymentRequest.label
        const templateCallsBeforeReceiveFail = testWalletModel.usePaymentRequestAsTemplateCalls
        const ensureBeforeReceiveFail = testWalletModel.ensureReceivingAddressCalls
        try {
            testWalletModel.usePaymentRequestAsTemplateResult = false
            findChild(first.receivePage.requestModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(first.receivePage.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(first.receivePage.requestModal.card, "requestPaymentAgainMenuButton").clicked()
            tryCompare(first.receivePage.requestModal, "visible", false)
            compare(testWalletModel.usePaymentRequestAsTemplateCalls, templateCallsBeforeReceiveFail + 1)
            compare(first.receivePage.presentedWallet, null)
            compare(first.receivePage.presentedRequestId, "")
            compare(testWalletModel.currentPaymentRequest.id, failedReceiveId)
            compare(testWalletModel.currentPaymentRequest.label, failedReceiveLabel)
            compare(first.currentTab, WalletView.Activity)
            compare(findChild(page, "activityTabButton").checked, true)
            wait(0)
            compare(testWalletModel.ensureReceivingAddressCalls, ensureBeforeReceiveFail)
        } finally {
            testWalletModel.usePaymentRequestAsTemplateResult = true
        }

        // 4b. Repeat from ReceivePage's own modal (which lands on Activity after creation)
        //     also applies the template once and prepares Receive once without a controller round trip.
        testWalletModel.currentPaymentRequest.clear()
        first.receivePage.draftCard.resetFields()
        first.requestTab(WalletView.Receive)
        tryVerify(function() { return testWalletModel.receivingAddress.address.length > 0 })
        first.receivePage.draftCard.createRequest()
        tryCompare(first.receivePage.requestModal, "opened", true)
        compare(first.currentTab, WalletView.Activity)
        const createdId = first.receivePage.requestModal.card.request.id
        const templateCallsBeforeReceive = testWalletModel.usePaymentRequestAsTemplateCalls
        const ensureBeforeReceive = testWalletModel.ensureReceivingAddressCalls
        findChild(first.receivePage.requestModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(first.receivePage.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(first.receivePage.requestModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(first.receivePage.requestModal, "visible", false)
        compare(testWalletModel.usePaymentRequestAsTemplateCalls, templateCallsBeforeReceive + 1)
        compare(testWalletModel.lastTemplateRequestId, createdId)
        compare(first.currentTab, WalletView.Receive)
        compare(findChild(page, "receiveTabButton").checked, true)
        tryCompare(testWalletModel, "ensureReceivingAddressCalls", ensureBeforeReceive + 1)

        // 5. Repeat from a replaced TransactionDetail modal stays wired via ActivityList's
        //    Connections on currentDetail and propagates to WalletView.
        const detailTx = {
            txid: "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            activityId: "tx:detail",
            address: "bcrt1qreceiver",
            requestId: "",
            isPending: false,
            isPendingRequest: false,
            hasPaymentRequest: true,
            paymentRequests: [{ requestId: "req-detail", noteSelf: "Rent" }],
            type: Transaction.RecvWithAddress,
            amount: "+0.50000000 BTC",
            netAmountSat: 50000000,
            label: "Rent",
            timestamp: new Date(2026, 8, 16, 10, 3).getTime() / 1000,
            activityType: TransactionActivityModel.Receive,
            status: Transaction.Confirmed,
            statusKnown: true,
            depth: 2,
            isInactive: false,
            canBump: false,
            canRebroadcast: false,
            replacedByTxid: "",
            feeKnown: true,
            feeSat: 10000,
            feeRateSatPerVb: 50,
            virtualSize: 200,
            signalsRbf: false,
            size: 200,
            weight: 800,
            version: 2,
            lockTime: 0,
            blocksToMaturity: 0,
            blockHeight: 100,
            actions: [],
            flow: {
                inputs: [{
                    id: "input:0", index: 0, kind: "input", amountSat: 50010000, amountKnown: true,
                    address: "bcrt1qsender", amount: "0.50010000 BTC", ownership: "external",
                    label: "", paymentRequests: []
                }],
                outputs: [{
                    id: "output:0", index: 0, kind: "output", amountSat: 50000000, amountKnown: true,
                    address: "bcrt1qreceiver", amount: "0.50000000 BTC", ownership: "wallet",
                    label: "Rent", paymentRequests: [{ requestId: "req-detail", noteSelf: "Rent" }]
                }],
                complete: true, feeKnown: true, feeSat: 10000, feeAmount: "0.00010000 BTC",
                inputCount: 1, outputCount: 1
            }
        }
        const replacementTx = Object.assign({}, detailTx, {
            txid: "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
            activityId: "tx:detail-replacement",
            paymentRequests: [{ requestId: "req-detail-replaced", noteSelf: "Utilities" }],
            label: "Utilities"
        })
        try {
            testTransactionActivityModel.setRows([detailTx, replacementTx])
            first.navigateToTransaction(detailTx.txid, 0)
            tryCompare(first.activityPage, "depth", 2)
            first.activityPage.replaceTransaction(replacementTx.txid, 0)
            tryCompare(first.activityPage.currentDetail, "txid", replacementTx.txid)
            const detailPage = first.activityPage.currentDetail
            detailPage.openPaymentRequestDetail("req-detail-replaced")
            const detailModal = findChild(detailPage, "transactionPaymentRequestModal")
            verify(detailModal !== null)
            tryCompare(detailModal, "opened", true)
            const templateCallsBeforeDetail = testWalletModel.usePaymentRequestAsTemplateCalls
            findChild(detailModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(detailModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(detailModal.card, "requestPaymentAgainMenuButton").clicked()
            tryCompare(detailModal, "visible", false)
            compare(testWalletModel.usePaymentRequestAsTemplateCalls, templateCallsBeforeDetail + 1)
            compare(testWalletModel.lastTemplateRequestId, "req-detail-replaced")
            compare(first.currentTab, WalletView.Receive)
            compare(findChild(page, "receiveTabButton").checked, true)
        } finally {
            testTransactionActivityModel.setRows([])
        }

        // 6. Late Repeat on an inactive retained WalletView (or unavailable wallet) leaves
        //    both wallets' drafts and tabs unchanged.
        first.requestTab(WalletView.Activity)
        testWalletModel.currentPaymentRequest.label = "Wallet A draft"
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        findChild(page, "sendTabButton").checked = true
        testSecondWalletModel.currentPaymentRequest.label = "Wallet B draft"
        compare(first.active, false)
        compare(second.active, true)
        const firstTemplatesBeforeLate = testWalletModel.usePaymentRequestAsTemplateCalls
        const secondTemplatesBeforeLate = testSecondWalletModel.usePaymentRequestAsTemplateCalls
        first.activityPage.repeatPaymentRequestRequested(testWalletModel, "req-late")
        compare(testWalletModel.usePaymentRequestAsTemplateCalls, firstTemplatesBeforeLate)
        compare(testSecondWalletModel.usePaymentRequestAsTemplateCalls, secondTemplatesBeforeLate)
        compare(testWalletModel.currentPaymentRequest.label, "Wallet A draft")
        compare(testSecondWalletModel.currentPaymentRequest.label, "Wallet B draft")
        compare(first.currentTab, WalletView.Activity)
        compare(second.currentTab, WalletView.Send)
        compare(findChild(page, "sendTabButton").checked, true)

        const unavailableFixture = createTemporaryObject(walletViewFixtureComponent, testCase)
        verify(unavailableFixture !== null)
        testWalletModel.currentPaymentRequest.label = "Unavailable wallet draft"
        try {
            testWalletModel.available = false
            unavailableFixture.view.repeatPaymentRequest(testWalletModel, "req-unavailable")
            compare(testWalletModel.usePaymentRequestAsTemplateCalls, firstTemplatesBeforeLate)
            compare(testWalletModel.currentPaymentRequest.label, "Unavailable wallet draft")
            compare(unavailableFixture.view.currentTab, WalletView.Activity)
        } finally {
            testWalletModel.available = true
        }
    }

    function test_wallet_view_fixture_cancels_backup_section_on_switch_before_readiness() {
        const fixture = createTemporaryObject(walletViewFixtureComponent, testCase)
        verify(fixture !== null)
        const backupSpy = createTemporaryObject(signalSpyComponent, testCase, {
            target: fixture.controller,
            signalName: "startBackupRequested"
        })
        verify(backupSpy !== null)

        // Wallet A requests backup before the Settings loader is ready.
        fixture.view.openSettingsRoute("backup")
        compare(fixture.tabActive, true)
        compare(fixture.controller.backupPending, true)
        compare(fixture.controller.pendingSettingsSection, "wallet")
        compare(fixture.selectedSections.length, 0)

        // Switching to wallet B before readiness cancels both backup and its "wallet" section.
        fixture.activeWalletModel = testSecondWalletModel
        compare(fixture.controller.backupPending, false)
        compare(fixture.controller.pendingSettingsSection, "")

        fixture.viewReady = true
        wait(50)
        compare(fixture.selectedSections.length, 0)
        compare(backupSpy.count, 0)
        compare(findChild(fixture.view.settingsStack, "backupWalletPopup").visible, false)

        // Independent settings navigation still survives a wallet switch before readiness.
        fixture.tabActive = false
        fixture.viewReady = false
        fixture.activeWalletModel = testWalletModel
        fixture.controller.requestSettingsSection("display")
        compare(fixture.tabActive, true)
        compare(fixture.controller.pendingSettingsSection, "display")
        fixture.activeWalletModel = testSecondWalletModel
        compare(fixture.controller.pendingSettingsSection, "display")
        fixture.viewReady = true
        wait(50)
        compare(fixture.selectedSections.length, 1)
        compare(fixture.selectedSections[0], "display")
        compare(backupSpy.count, 0)
    }

    function test_external_unload_preserves_unaffected_wallet_view_identity_and_drafts() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        let firstDestroyed = false
        let secondDestroyed = false
        first.Component.destruction.connect(function() { firstDestroyed = true })
        second.Component.destruction.connect(function() { secondDestroyed = true })

        // Give the second wallet its own tab, Send draft, and pushed settings sub-page.
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        findChild(page, "sendTabButton").checked = true
        const secondNote = findChild(second.sendPage, "sendNoteInput")
        verify(secondNote !== null)
        secondNote.text = "preserve across unload"
        page.openSettingsRoute("addresses")
        tryCompare(second.settingsStack, "depth", 2)

        // Switch back to the first wallet, then externally unload it.
        walletManager.setSelectedWalletObject(testWalletModel)
        findChild(page, "activityTabButton").checked = true
        try {
            testWalletModel.available = false
            tryCompare(page.walletViews, "count", 1)
            verify(firstDestroyed)
            compare(secondDestroyed, false)
            compare(page.viewForWallet(testSecondWalletModel), second)

            walletManager.setSelectedWalletObject(testSecondWalletModel)
            walletManager.setOpenWallets([testSecondWalletModel])
            compare(page.activeView, second)
            compare(second.currentTab, WalletView.Send)
            compare(findChild(page, "sendTabButton").checked, true)
            compare(secondNote.text, "preserve across unload")
            compare(second.settingsStack.depth, 2)
        } finally {
            testWalletModel.available = true
        }
    }

    function test_unloading_a_wallet_destroys_its_view() {
        const page = createShell()
        const second = page.viewForWallet(testSecondWalletModel)
        let destroyed = false
        second.Component.destruction.connect(function() { destroyed = true })
        // Popups and dialogs of the unloaded wallet go with its view.
        const reviewPopup = findChild(second.sendPage, "transactionReviewPopup")
        let reviewDestroyed = false
        reviewPopup.Component.destruction.connect(function() { reviewDestroyed = true })
        const psbtOpen = findChild(second.sendPage, "sendPsbtOpenDialog")
        psbtOpen.open()
        compare(psbtOpen.visible, true)

        walletManager.setOpenWallets([testWalletModel])
        tryCompare(page.walletViews, "count", 1)
        verify(destroyed)
        verify(reviewDestroyed)
        compare(page.viewForWallet(testSecondWalletModel), null)
        compare(page.activeView.wallet, testWalletModel)

        walletManager.setOpenWallets([testWalletModel, testSecondWalletModel])
        tryCompare(page.walletViews, "count", 2)
        verify(page.viewForWallet(testSecondWalletModel) !== null)
    }

    function test_open_wallet_shows_that_wallet_only_while_it_is_open() {
        const page = createShell()
        findChild(page, "peersTabButton").checked = true

        page.openWallet(testSecondWalletModel)
        compare(walletManager.lastSelectedWalletName, "second")

        walletManager.setSelectedWalletObject(testSecondWalletModel)
        page.openWallet(testSecondWalletModel)
        compare(findChild(page, "activityTabButton").checked, true)
        compare(page.activeView.wallet, testSecondWalletModel)

        walletManager.setSelectedWalletObject(testWalletModel)
        walletManager.setOpenWallets([testWalletModel])
        walletManager.reset()
        page.openWallet(testSecondWalletModel)
        compare(walletManager.lastSelectedWalletName, "")
    }

    function test_unloading_wallet_loses_its_view_before_it_leaves_the_list() {
        const page = createShell()
        try {
            testSecondWalletModel.available = false
            tryCompare(page.walletViews, "count", 1)
            compare(page.viewForWallet(testSecondWalletModel), null)
            compare(walletManager.openWallets.length, 2)
        } finally {
            testSecondWalletModel.available = true
        }
    }

    // The real wallet manager order: the unloading wallet turns unavailable,
    // and on a later event loop pass the next wallet is selected and the
    // unloaded one leaves the open wallet list.
    function test_unloading_the_selected_wallet_shows_the_next_wallet() {
        const page = createShell()
        const second = page.viewForWallet(testSecondWalletModel)
        findChild(page, "sendTabButton").checked = true
        try {
            testWalletModel.available = false
            wait(0)
            compare(page.walletTabSelected, true)
            walletManager.setSelectedWalletObject(testSecondWalletModel)
            walletManager.setOpenWallets([testSecondWalletModel])
            wait(50)
            compare(page.activeView, second)
            compare(page.walletTabSelected, true)
            compare(findChild(page, "blockClockTabButton").checked, false)
            compare(findChild(page, "activityTabButton").checked, true)
            compare(second.visible, true)
        } finally {
            testWalletModel.available = true
        }
    }

    function test_closing_the_last_wallet_leaves_the_wallet_tabs() {
        const page = createShell()
        findChild(page, "sendTabButton").checked = true
        walletManager.setWalletLoaded(false)
        walletManager.setOpenWallets([])
        tryCompare(page.walletViews, "count", 0)
        tryCompare(findChild(page, "blockClockTabButton"), "checked", true)
        walletManager.setWalletLoaded(true)
    }

    Component {
        id: sendCreateComponent
        SendCreate {
            width: testCase.width
            height: testCase.height
            wallet: testWalletModel
        }
    }

    function test_known_psbt_popup_uses_wallet_history_copy() {
        const send = createTemporaryObject(sendCreateComponent, testCase)
        verify(send !== null)
        const popup = findChild(send, "knownPsbtTxPopup")
        verify(popup !== null)
        compare(popup.message, "This transaction is already in your wallet history. View it in Activity.")
    }

    function openWalletSettings(page, view) {
        page.openSettingsRoute("wallet")
        tryVerify(function() { return page.walletSettingsHost !== null })
        tryCompare(view.settingsStack, "parent", page.walletSettingsHost)
    }

    function descriptorExport(id, label) {
        return {
            id: id,
            label: label,
            description: "",
            scriptName: "wpkh",
            xpub: "tpubDD7VgqKs35ZQein21QPXtb5o8tUngVN1FK5L",
            descriptor: "wpkh(tpubDD7VgqKs35ZQein21QPXtb5o8tUngVN1FK5L/<0;1>/*)#hv6zap77",
            descriptorParts: {},
            extendedKey: "",
            fingerprint: "621f5481",
            derivationPath: "m/84h/1h/0h",
            receiveChain: "0",
            changeChain: "1",
            coversChange: true
        }
    }

    function test_descriptors_row_opens_list_and_detail() {
        testWalletModel.resetWalletSettingsTestState()
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        openWalletSettings(page, first)
        const stack = first.settingsStack
        const row = findChild(stack, "walletDescriptorsRow")
        verify(row !== null)
        compare(row.visible, false)

        try {
            testWalletModel.setDescriptorExportsForTest([descriptorExport("bech32m", "Taproot"), descriptorExport("bech32", "SegWit")], [])
            tryCompare(row, "visible", true)
            row.clicked()
            tryCompare(stack, "depth", 2)
            compare(stack.currentItem.objectName, "walletDescriptorsPage")
            findChild(stack.currentItem, "descriptorsType_bech32").clicked()
            tryCompare(stack, "depth", 3)
            compare(stack.currentItem.objectName, "walletDescriptorDetailPage")
            compare(stack.currentItem.addressType, "bech32")
            stack.resetToRoot()
        } finally {
            testWalletModel.resetWalletSettingsTestState()
        }
    }

    function test_descriptors_row_opens_single_descriptor_directly() {
        testWalletModel.resetWalletSettingsTestState()
        try {
            testWalletModel.setDescriptorExportsForTest([descriptorExport("bech32", "SegWit")], [])
            const page = createShell()
            const first = page.viewForWallet(testWalletModel)
            openWalletSettings(page, first)
            const stack = first.settingsStack
            findChild(stack, "walletDescriptorsRow").clicked()
            tryCompare(stack, "depth", 2)
            compare(stack.currentItem.objectName, "walletDescriptorDetailPage")
            compare(stack.currentItem.payload, descriptorExport("bech32", "SegWit").descriptor)
            verify(stack.currentItem.standalone)
            verify(findChild(stack.currentItem, "descriptorsCopyAll").visible)

            // Previous keys are only shown in the list.
            stack.resetToRoot()
            testWalletModel.setDescriptorExportsForTest([descriptorExport("bech32", "SegWit")], [descriptorExport("bech32", "SegWit")])
            findChild(stack, "walletDescriptorsRow").clicked()
            tryCompare(stack, "depth", 2)
            compare(stack.currentItem.objectName, "walletDescriptorsPage")
            stack.resetToRoot()
        } finally {
            testWalletModel.resetWalletSettingsTestState()
        }
    }

    function test_descriptors_row_lists_previous_keys_without_an_active_descriptor() {
        testWalletModel.resetWalletSettingsTestState()
        try {
            testWalletModel.setDescriptorExportsForTest([], [descriptorExport("bech32", "SegWit")])
            const page = createShell()
            const first = page.viewForWallet(testWalletModel)
            openWalletSettings(page, first)
            const stack = first.settingsStack
            const row = findChild(stack, "walletDescriptorsRow")
            tryCompare(row, "visible", true)
            row.clicked()
            tryCompare(stack, "depth", 2)
            compare(stack.currentItem.objectName, "walletDescriptorsPage")
            verify(findChild(stack.currentItem, "descriptorsType_inactive0") !== null)
            stack.resetToRoot()
        } finally {
            testWalletModel.resetWalletSettingsTestState()
        }
    }

    function openBackup(page, first) {
        testWalletModel.resetWalletSettingsTestState()
        openWalletSettings(page, first)
        const popup = findChild(first.settingsStack, "backupWalletPopup")
        findChild(first.settingsStack, "walletBackupRow").clicked()
        tryCompare(popup, "opened", true)
        return popup
    }

    function closeBackup(popup) {
        popup.close()
        tryCompare(popup, "visible", false)
        testWalletModel.resetWalletSettingsTestState()
    }

    function existingDestination(path, status) {
        return {
            status: status,
            path: path,
            folder: "/tmp/a#b%c",
            fileName: path.substring(path.lastIndexOf("/") + 1),
            keepBothPath: "/tmp/a#b%c/wallet-2026-01-02-1432.bak",
            keepBothFileName: "wallet-2026-01-02-1432.bak",
            error: "",
        }
    }

    function test_backup_scrolls_when_taller_than_the_window() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            popup.errorText = new Array(60).fill("The wallet file could not be written.").join("\n")
            const body = findChild(popup, "backupWalletBody")
            tryVerify(function() { return body.contentHeight > body.height })
            verify(popup.height <= popup.parent.height - 40)
            const save = findChild(popup, "backupSaveButton")
            tryVerify(function() { return save.mapToItem(popup.parent, 0, save.height).y <= popup.y + popup.height })
            verify(save.mapToItem(popup.parent, 0, save.height).y <= popup.parent.height)
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_saves_full_backup_to_dated_default() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            compare(findChild(first.settingsStack, "walletBackupRow").title, "Back up or export wallet")
            compare(findChild(popup, "backupTypeFull").checked, true)
            compare(findChild(popup, "backupTypeWatchOnly").checked, false)
            compare(findChild(popup, "backupDestinationPath").text, "/tmp/a#b%c/wallet-2026-01-02.bak")
            compare(findChild(popup, "backupSaveButton").text, "Save backup")

            findChild(popup, "backupSaveButton").clicked()
            compare(testWalletModel.backup.backupCalls, 1)
            compare(testWalletModel.backup.lastBackupPath, "/tmp/a#b%c/wallet-2026-01-02.bak")
            compare(testWalletModel.backup.lastBackupReplace, false)
            tryCompare(popup, "visible", false)
            tryCompare(findChild(first.settingsStack, "walletSettingsResultText"), "text",
                       "Backup saved to /tmp/a#b%c/wallet-2026-01-02.bak")
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_default_name_follows_type_until_location_is_chosen() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            const path = findChild(popup, "backupDestinationPath")
            const dialog = findChild(first.settingsStack, "walletSettingsBackupDialog")

            findChild(popup, "backupTypeWatchOnly").clicked()
            compare(path.text, "/tmp/a#b%c/wallet-watchonly-2026-01-02.dat")
            compare(findChild(popup, "backupSaveButton").text, "Save watch-only copy")
            findChild(popup, "backupTypeFull").clicked()
            compare(path.text, "/tmp/a#b%c/wallet-2026-01-02.bak")

            findChild(popup, "backupChangeLocation").clicked()
            compare(dialog.visible, true)
            compare(dialog.confirmOverwrite, false)
            compare(dialog.currentFile.toString(), "file:///tmp/a%23b%25c/wallet-2026-01-02.bak")
            dialog.selectAndAccept("file:///tmp/mine.bak")
            compare(path.text, "/tmp/mine.bak")
            findChild(popup, "backupTypeWatchOnly").clicked()
            compare(path.text, "/tmp/mine.bak")

            findChild(popup, "backupSaveButton").clicked()
            compare(testWalletModel.backup.watchOnlyExportCalls, 1)
            compare(testWalletModel.backup.lastWatchOnlyExportPath, "/tmp/mine.bak")
            compare(findChild(popup, "backupSaveButton").enabled, false)
            compare(findChild(first.settingsStack, "walletBackupRow").enabled, false)
            compare(findChild(first.settingsStack, "walletDescriptorsRow").enabled, false)
            testWalletModel.backup.finishWatchOnlyExport("")
            tryCompare(findChild(first.settingsStack, "walletDescriptorsRow"), "enabled", true)
            tryCompare(popup, "visible", false)
            tryCompare(findChild(first.settingsStack, "walletSettingsResultText"), "text",
                       "Watch-only copy saved to /tmp/mine.bak")
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_asks_before_replacing_a_wallet_file() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            const alert = findChild(first.settingsStack, "backupReplaceAlert")
            const path = "/tmp/a#b%c/wallet-2026-01-02.bak"
            testWalletModel.backup.setTestDestination(path, existingDestination(path, "walletFile"))

            findChild(popup, "backupSaveButton").clicked()
            tryCompare(alert, "opened", true)
            compare(testWalletModel.backup.backupCalls, 0)
            compare(alert.title, "Replace wallet file?")
            verify(findChild(alert.contentItem, "backupReplaceMessage").text.indexOf("funds they control could be lost") >= 0)
            compare(findChild(alert.contentItem, "backupReplaceFolder").text, "/tmp/a#b%c")
            compare(findChild(alert.contentItem, "backupReplaceExistingName").text, "wallet-2026-01-02.bak")
            compare(findChild(alert.contentItem, "backupReplaceKeepBothName").text, "wallet-2026-01-02-1432.bak")

            findChild(alert.contentItem, "backupReplaceCancel").clicked()
            tryCompare(alert, "visible", false)
            compare(testWalletModel.backup.backupCalls, 0)
            compare(popup.visible, true)

            findChild(popup, "backupSaveButton").clicked()
            tryCompare(alert, "opened", true)
            findChild(alert.contentItem, "backupReplaceKeepBoth").clicked()
            compare(testWalletModel.backup.backupCalls, 1)
            compare(testWalletModel.backup.lastBackupPath, "/tmp/a#b%c/wallet-2026-01-02-1432.bak")
            compare(testWalletModel.backup.lastBackupReplace, false)
            tryCompare(popup, "visible", false)
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_replace_overwrites_only_when_chosen() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            const alert = findChild(first.settingsStack, "backupReplaceAlert")
            const path = "/tmp/a#b%c/wallet-watchonly-2026-01-02.dat"
            testWalletModel.backup.setTestDestination(path, existingDestination(path, "otherFile"))
            findChild(popup, "backupTypeWatchOnly").clicked()

            findChild(popup, "backupSaveButton").clicked()
            tryCompare(alert, "opened", true)
            compare(alert.title, "Replace file?")
            findChild(alert.contentItem, "backupReplaceConfirm").clicked()
            compare(testWalletModel.backup.watchOnlyExportCalls, 1)
            compare(testWalletModel.backup.lastWatchOnlyExportPath, path)
            compare(testWalletModel.backup.lastWatchOnlyExportReplace, true)

            testWalletModel.backup.finishWatchOnlyExport("Error: Wallet has no descriptors to export")
            compare(popup.visible, true)
            compare(findChild(popup, "backupWalletErrorText").text, "Error: Wallet has no descriptors to export")
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_stays_open_while_a_watch_only_copy_saves() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            const close = findChild(popup, "backupWalletClose")
            findChild(popup, "backupTypeWatchOnly").clicked()
            findChild(popup, "backupSaveButton").clicked()
            compare(testWalletModel.backup.watchOnlyExportCalls, 1)
            compare(popup.busy, true)
            compare(popup.closePolicy, Popup.NoAutoClose)
            compare(close.enabled, false)
            keyClick(Qt.Key_Escape)
            compare(popup.visible, true)

            testWalletModel.backup.finishWatchOnlyExport("Error: Wallet has no descriptors to export")
            compare(popup.busy, false)
            compare(close.enabled, true)
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_paths_show_markup_as_typed() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        openWalletSettings(page, first)
        const folder = "/tmp/<b>bold</b>"
        const path = folder + "/wallet-2026-01-02.bak"
        findChild(first.settingsStack, "walletSettingsBackupPathField").text = path
        const popup = openBackup(page, first)
        try {
            const destination = findChild(popup, "backupDestinationPath")
            compare(destination.text, path)
            compare(destination.textFormat, Text.PlainText)
            popup.errorText = "The folder " + folder + " does not exist."
            compare(findChild(popup, "backupWalletErrorText").textFormat, Text.PlainText)

            const existing = existingDestination(path, "walletFile")
            existing.folder = folder
            existing.fileName = "<i>wallet</i>.bak"
            existing.keepBothFileName = "<i>wallet</i>-2026-01-02-1432.bak"
            testWalletModel.backup.setTestDestination(path, existing)
            const alert = findChild(first.settingsStack, "backupReplaceAlert")
            findChild(popup, "backupSaveButton").clicked()
            tryCompare(alert, "opened", true)
            for (const name of ["backupReplaceFolder", "backupReplaceExistingName", "backupReplaceKeepBothName"]) {
                compare(findChild(alert.contentItem, name).textFormat, Text.PlainText, name)
            }
            compare(findChild(alert.contentItem, "backupReplaceFolder").text, folder)
            findChild(alert.contentItem, "backupReplaceCancel").clicked()
            tryCompare(alert, "visible", false)
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_blocked_destination_shows_error() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            testWalletModel.backup.setTestDestination("/tmp/a#b%c/wallet-2026-01-02.bak", {
                status: "blocked",
                error: "Wallet files can't be saved in the wallets folder. Choose another location.",
            })

            findChild(popup, "backupSaveButton").clicked()
            compare(testWalletModel.backup.backupCalls, 0)
            compare(findChild(first.settingsStack, "backupReplaceAlert").visible, false)
            compare(findChild(popup, "backupWalletErrorText").text,
                    "Wallet files can't be saved in the wallets folder. Choose another location.")
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_failure_keeps_sheet_open() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const popup = openBackup(page, first)
        try {
            testWalletModel.backup.backupTestError = "The wallet could not be backed up."

            findChild(popup, "backupSaveButton").clicked()
            compare(popup.visible, true)
            compare(findChild(popup, "backupWalletErrorText").text, "The wallet could not be backed up.")
            compare(findChild(first.settingsStack, "walletSettingsPage").errorText, "")
        } finally {
            closeBackup(popup)
        }
    }

    function test_repeat_from_visible_receive_preserves_default_type() {
        testWalletModel.resetReceivingAddressTestState()
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        try {
            // Save a legacy request while Receive is open, then switch default type back to bech32.
            findChild(page, "receiveTabButton").checked = true
            tryVerify(function() { return first.receivePage.visible && testWalletModel.receiveAddress.hasUsableAddress })
            verify(testWalletModel.receiveAddress.selectAddressType("legacy"))
            compare(testWalletModel.receiveAddress.addressType, "legacy")
            first.receivePage.draftCard.createRequest()
            tryCompare(first.receivePage.requestModal, "opened", true)
            const savedId = first.receivePage.requestModal.card.request.id
            first.receivePage.requestModal.close()
            tryCompare(first.receivePage.requestModal, "visible", false)

            findChild(page, "receiveTabButton").checked = true
            compare(first.currentTab, WalletView.Receive)
            tryVerify(function() { return first.receivePage.visible && testWalletModel.receiveAddress.hasUsableAddress })
            verify(testWalletModel.receiveAddress.selectAddressType("bech32"))
            compare(testWalletModel.defaultReceiveAddressType(), "bech32")

            verify(first.receivePage.requestModal.openRequest(savedId))
            tryCompare(first.receivePage.requestModal, "opened", true)
            const ensureBefore = testWalletModel.ensureReceivingAddressCalls
            const templateBefore = testWalletModel.usePaymentRequestAsTemplateCalls

            findChild(first.receivePage.requestModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(first.receivePage.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(first.receivePage.requestModal.card, "requestPaymentAgainMenuButton").clicked()
            tryCompare(first.receivePage.requestModal, "visible", false)

            compare(first.currentTab, WalletView.Receive)
            compare(testWalletModel.usePaymentRequestAsTemplateCalls, templateBefore + 1)
            tryCompare(testWalletModel, "ensureReceivingAddressCalls", ensureBefore + 1)
            compare(testWalletModel.receiveAddress.addressType, "legacy")
            compare(testWalletModel.defaultReceiveAddressType(), "bech32")
        } finally {
            testWalletModel.receiveAddress.selectAddressType("bech32")
            testWalletModel.resetReceivingAddressTestState()
        }
    }

    function rightEdgeIn(item, container) {
        return item.mapToItem(container, item.width, 0).x
    }

    function fitsInside(text, container) {
        return text.contentWidth <= text.width + 1 && rightEdgeIn(text, container) <= container.width
    }

    function test_backup_long_path_wraps_instead_of_widening() {
        testWalletModel.resetWalletSettingsTestState()
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        openWalletSettings(page, first)
        const folder = "/tmp/" + "averylongfoldernamewithoutanybreaks".repeat(6)
        const longPath = folder + "/wallet-2026-01-02.bak"
        findChild(first.settingsStack, "walletSettingsBackupPathField").text = longPath
        const popup = findChild(first.settingsStack, "backupWalletPopup")
        findChild(first.settingsStack, "walletBackupRow").clicked()
        tryCompare(popup, "opened", true)
        try {
            const path = findChild(popup, "backupDestinationPath")
            const change = findChild(popup, "backupChangeLocation")
            compare(path.text, longPath)
            verify(path.lineCount > 1)
            verify(fitsInside(path, popup.contentItem))
            verify(rightEdgeIn(path, popup.contentItem) <= change.mapToItem(popup.contentItem, 0, 0).x)
            verify(rightEdgeIn(change, popup.contentItem) <= popup.contentItem.width)

            const existing = existingDestination(longPath, "walletFile")
            existing.folder = folder
            existing.keepBothFileName = "wallet-" + "x".repeat(120) + ".bak"
            testWalletModel.backup.setTestDestination(longPath, existing)
            const alert = findChild(first.settingsStack, "backupReplaceAlert")
            findChild(popup, "backupSaveButton").clicked()
            tryCompare(alert, "opened", true)
            const alertFolder = findChild(alert.contentItem, "backupReplaceFolder")
            const keepBothName = findChild(alert.contentItem, "backupReplaceKeepBothName")
            verify(alertFolder.lineCount > 1)
            verify(keepBothName.lineCount > 1)
            verify(fitsInside(alertFolder, alert.contentItem))
            verify(fitsInside(keepBothName, alert.contentItem))
            verify(rightEdgeIn(findChild(alert.contentItem, "backupReplaceConfirm"), alert.contentItem) <= alert.contentItem.width)

            findChild(alert.contentItem, "backupReplaceConfirm").clicked()
            const result = findChild(first.settingsStack, "walletSettingsResultText")
            tryCompare(result, "text", "Backup saved to " + longPath)
            const banner = findChild(first.settingsStack, "walletSettingsResultBanner")
            tryVerify(() => banner.width > 0 && result.lineCount > 1)
            verify(fitsInside(result, banner))
        } finally {
            closeBackup(popup)
        }
    }

    function test_backup_without_private_keys_offers_only_a_backup() {
        testWalletModel.resetWalletSettingsTestState()
        testWalletModel.setExternalSignerWalletSettingsTestState()
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        openWalletSettings(page, first)
        const popup = findChild(first.settingsStack, "backupWalletPopup")
        findChild(first.settingsStack, "walletBackupRow").clicked()
        tryCompare(popup, "opened", true)
        try {
            compare(findChild(popup, "backupTypeWatchOnly").visible, false)
            compare(findChild(popup, "backupSaveButton").text, "Save backup")
            compare(findChild(popup, "backupWalletWarning").text,
                    "Anyone with this file can see your balance and every transaction.")
        } finally {
            closeBackup(popup)
        }
    }

    function test_repeat_from_activity_prefills_receive_and_allocates_one_fresh_address() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)

        // Create a saved p2sh-segwit request on wallet 1 so its metadata and type are stored.
        findChild(page, "receiveTabButton").checked = true
        tryVerify(function() { return testWalletModel.receivingAddress.address !== "" })
        first.receivePage.ensureReceivingAddress(false, "p2sh-segwit")
        const originalAddress = testWalletModel.receivingAddress.address
        testWalletModel.currentPaymentRequest.amount.satoshi = 250000
        testWalletModel.currentPaymentRequest.label = "Alice"
        testWalletModel.currentPaymentRequest.message = "Coffee"
        testWalletModel.currentPaymentRequest.noteSelf = "Counter"
        first.receivePage.draftCard.createRequest()
        tryCompare(first.receivePage.requestModal, "opened", true)
        const requestId = first.receivePage.requestModal.card.request.id
        compare(first.currentTab, WalletView.Activity)
        first.receivePage.requestModal.close()
        tryCompare(first.receivePage.requestModal, "visible", false)

        // Switch receive address type away and hide fields on Receive before repeating from Activity.
        testWalletModel.ensureReceivingAddress(false, "bech32")
        first.receivePage.draftCard.showAmount = false
        first.receivePage.draftCard.showMessage = false
        first.receivePage.draftCard.showRecipientName = false
        testSecondWalletModel.currentPaymentRequest.label = "Second wallet draft"

        first.openPaymentRequest(requestId)
        const activityModal = findChild(first.activityPage, "paymentRequestModal")
        verify(activityModal !== null)
        tryCompare(activityModal, "opened", true)

        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence
        const outcomes = []
        activityModal.closedWithOutcome.connect(function(outcome, completedWallet, closedRequestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: closedRequestId })
        })

        findChild(activityModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(activityModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(activityModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(activityModal, "visible", false)

        compare(outcomes.length, 1)
        compare(outcomes[0].outcome, PaymentRequestModal.Outcome.Repeat)
        compare(outcomes[0].wallet, testWalletModel)
        compare(outcomes[0].requestId, requestId)
        compare(first.currentTab, WalletView.Receive)
        compare(findChild(page, "receiveTabButton").checked, true)
        compare(testWalletModel.templateApplicationCalls, 1)
        compare(testWalletModel.currentPaymentRequest.id, "")
        compare(findChild(first.receivePage.draftCard, "requestPaymentAmountInput").text, "0.00250000")
        compare(findChild(first.receivePage.draftCard, "requestPaymentYourNameInput").text, "Alice")
        compare(findChild(first.receivePage.draftCard, "requestPaymentMessageInput").text, "Coffee")
        compare(findChild(first.receivePage.draftCard, "requestPaymentNoteSelfInput").text, "Counter")
        verify(findChild(first.receivePage.draftCard, "requestPaymentAmountField").visible)
        verify(findChild(first.receivePage.draftCard, "requestPaymentMessageRow").visible)
        verify(findChild(first.receivePage.draftCard, "requestPaymentLabelRow").visible)
        tryCompare(findChild(first.receivePage.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore + 1)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore + 1)
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        compare(testWalletModel.defaultReceiveAddressType(), "bech32")
        verify(testWalletModel.receivingAddress.address !== originalAddress)

        // A later modal close must not clobber the repeated draft or touch the other wallet.
        const repeatedAddress = testWalletModel.receivingAddress.address
        verify(first.receivePage.requestModal.openRequest(requestId))
        tryCompare(first.receivePage.requestModal, "opened", true)
        first.receivePage.requestModal.close()
        tryCompare(first.receivePage.requestModal, "visible", false)
        compare(testWalletModel.currentPaymentRequest.label, "Alice")
        compare(testWalletModel.currentPaymentRequest.message, "Coffee")
        compare(testWalletModel.receivingAddress.address, repeatedAddress)
        compare(testSecondWalletModel.currentPaymentRequest.label, "Second wallet draft")
        compare(second.currentTab, WalletView.Activity)
    }

    function test_repeat_from_already_visible_receive_allocates_one_fresh_address() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)

        findChild(page, "receiveTabButton").checked = true
        tryVerify(function() { return testWalletModel.receivingAddress.address !== "" })
        first.receivePage.ensureReceivingAddress(false, "p2sh-segwit")
        const originalAddress = testWalletModel.receivingAddress.address
        testWalletModel.currentPaymentRequest.amount.satoshi = 150000
        testWalletModel.currentPaymentRequest.label = "Bob"
        testWalletModel.currentPaymentRequest.message = "Tea"
        testWalletModel.currentPaymentRequest.noteSelf = "Table 3"
        first.receivePage.draftCard.createRequest()
        tryCompare(first.receivePage.requestModal, "opened", true)
        const requestId = first.receivePage.requestModal.card.request.id
        first.receivePage.requestModal.close()
        tryCompare(first.receivePage.requestModal, "visible", false)

        // Return to Receive so the page is already visible when repeating.
        findChild(page, "receiveTabButton").checked = true
        compare(first.currentTab, WalletView.Receive)
        tryVerify(function() { return first.receivePage.visible && testWalletModel.receivingAddress.address !== "" })
        first.receivePage.ensureReceivingAddress(false, "bech32")
        compare(testWalletModel.receivingAddress.addressType, "bech32")
        const addressBeforeRepeat = testWalletModel.receivingAddress.address
        first.receivePage.draftCard.showAmount = false
        first.receivePage.draftCard.showMessage = false
        first.receivePage.draftCard.showRecipientName = false

        verify(first.receivePage.requestModal.openRequest(requestId))
        tryCompare(first.receivePage.requestModal, "opened", true)

        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence

        findChild(first.receivePage.requestModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(first.receivePage.requestModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(first.receivePage.requestModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(first.receivePage.requestModal, "visible", false)

        compare(first.currentTab, WalletView.Receive)
        verify(first.receivePage.visible)
        compare(testWalletModel.templateApplicationCalls, 1)
        compare(testWalletModel.currentPaymentRequest.id, "")
        compare(findChild(first.receivePage.draftCard, "requestPaymentAmountInput").text, "0.00150000")
        compare(findChild(first.receivePage.draftCard, "requestPaymentYourNameInput").text, "Bob")
        compare(findChild(first.receivePage.draftCard, "requestPaymentMessageInput").text, "Tea")
        compare(findChild(first.receivePage.draftCard, "requestPaymentNoteSelfInput").text, "Table 3")
        verify(findChild(first.receivePage.draftCard, "requestPaymentAmountField").visible)
        verify(findChild(first.receivePage.draftCard, "requestPaymentMessageRow").visible)
        verify(findChild(first.receivePage.draftCard, "requestPaymentLabelRow").visible)
        tryCompare(findChild(first.receivePage.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore + 1)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore + 1)
        compare(testWalletModel.receivingAddress.addressType, "p2sh-segwit")
        compare(testWalletModel.defaultReceiveAddressType(), "bech32")
        verify(testWalletModel.receivingAddress.address !== originalAddress)
        verify(testWalletModel.receivingAddress.address !== addressBeforeRepeat)
    }

    function test_repeat_from_transaction_detail_switches_to_receive() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const tx = {
            txid: "27c8263f6b9a0000000000000000000000000000000000000000419b4d41c441",
            activityId: "tx:repeat-detail",
            address: "bcrt1qtestaddress",
            requestId: "",
            isPending: false,
            isPendingRequest: false,
            hasPaymentRequest: true,
            paymentRequests: [{ requestId: "2", noteSelf: "Rent" }],
            type: Transaction.RecvWithAddress,
            amount: "+0.00100000 BTC",
            netAmountSat: 100000,
            label: "Rent",
            timestamp: 1700000000,
            activityType: TransactionActivityModel.Receive,
            status: Transaction.Confirmed,
            statusKnown: true,
            depth: 6,
            isInactive: false,
            canBump: false,
            replacedByTxid: "",
            feeKnown: false,
            feeSat: null,
            feeRateSatPerVb: null,
            virtualSize: 141,
            signalsRbf: false,
            size: 222,
            weight: 561,
            version: 2,
            lockTime: 0,
            blocksToMaturity: 0,
            blockHeight: 100,
            actions: [],
            flow: {
                inputs: [{ id: "input:0", index: 0, kind: "input", amountSat: null, amountKnown: false, amount: "", address: "", ownership: "external", label: "", paymentRequests: [] }],
                outputs: [{ id: "output:0", index: 0, kind: "output", amountSat: 100000, amountKnown: true, amount: "0.00100000 BTC", address: "bcrt1qtestaddress", ownership: "wallet", label: "Rent", paymentRequests: [{ requestId: "2", noteSelf: "Rent" }] }],
                complete: false,
                feeKnown: false,
                feeSat: null,
                feeAmount: "",
                inputCount: 1,
                outputCount: 1
            }
        }
        testTransactionActivityModel.setRows([tx])
        first.navigateToTransaction(tx.txid, 0)
        tryCompare(first.activityPage, "depth", 2)

        const detailPage = first.activityPage.currentItem
        verify(detailPage !== null)
        detailPage.openPaymentRequestDetail("2")
        const detailModal = findChild(detailPage, "transactionPaymentRequestModal")
        verify(detailModal !== null)
        tryCompare(detailModal, "opened", true)

        const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls
        const sequenceBefore = testWalletModel.receivingAddressSequence

        findChild(detailModal.card, "paymentRequestMoreButton").clicked()
        tryCompare(findChild(detailModal.card, "paymentRequestMoreMenu"), "opened", true)
        findChild(detailModal.card, "requestPaymentAgainMenuButton").clicked()
        tryCompare(detailModal, "visible", false)

        compare(first.currentTab, WalletView.Receive)
        compare(findChild(page, "receiveTabButton").checked, true)
        compare(testWalletModel.templateApplicationCalls, 1)
        compare(testWalletModel.lastTemplateRequestId, "2")
        tryCompare(findChild(first.receivePage.draftCard, "requestPaymentGenerateButton"), "enabled", true)
        compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore + 1)
        compare(testWalletModel.receivingAddressSequence, sequenceBefore + 1)
    }

    function test_repeat_failed_template_lookup_stays_on_activity_and_preserves_draft() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)

        findChild(page, "receiveTabButton").checked = true
        tryVerify(function() { return testWalletModel.receivingAddress.address !== "" })
        const reservedAddress = testWalletModel.receivingAddress.address
        testWalletModel.currentPaymentRequest.label = "Unrelated draft"
        testWalletModel.currentPaymentRequest.message = "Keep me"

        findChild(page, "activityTabButton").checked = true
        compare(first.currentTab, WalletView.Activity)
        testWalletModel.usePaymentRequestAsTemplateResult = false
        try {
            first.openPaymentRequest("2")
            const activityModal = findChild(first.activityPage, "paymentRequestModal")
            verify(activityModal !== null)
            tryCompare(activityModal, "opened", true)

            const ensureCallsBefore = testWalletModel.ensureReceivingAddressCalls

            findChild(activityModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(activityModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(activityModal.card, "requestPaymentAgainMenuButton").clicked()
            tryCompare(activityModal, "visible", false)

            compare(first.currentTab, WalletView.Activity)
            compare(findChild(page, "activityTabButton").checked, true)
            compare(testWalletModel.templateApplicationCalls, 0)
            compare(testWalletModel.currentPaymentRequest.label, "Unrelated draft")
            compare(testWalletModel.currentPaymentRequest.message, "Keep me")
            compare(testWalletModel.receivingAddress.address, reservedAddress)
            compare(testWalletModel.ensureReceivingAddressCalls, ensureCallsBefore)
        } finally {
            testWalletModel.usePaymentRequestAsTemplateResult = true
        }
    }

    function test_repeat_ignored_on_inactive_wallet_view() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)
        verify(first.active)
        verify(!second.active)
        testSecondWalletModel.currentPaymentRequest.label = "Inactive wallet draft"

        verify(!second.repeatPaymentRequest(testSecondWalletModel, "2"))
        compare(testSecondWalletModel.templateApplicationCalls, 0)
        compare(second.currentTab, WalletView.Activity)
        compare(first.currentTab, WalletView.Activity)
        compare(testSecondWalletModel.currentPaymentRequest.label, "Inactive wallet draft")
    }

    function test_repeat_cancelled_when_selected_wallet_switches_during_close() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        const second = page.viewForWallet(testSecondWalletModel)

        testWalletModel.currentPaymentRequest.label = "Wallet 1 draft"
        testSecondWalletModel.currentPaymentRequest.label = "Wallet 2 draft"

        first.openPaymentRequest("2")
        const activityModal = findChild(first.activityPage, "paymentRequestModal")
        verify(activityModal !== null)
        tryCompare(activityModal, "opened", true)

        const outcomes = []
        activityModal.closedWithOutcome.connect(function(outcome, completedWallet, closedRequestId) {
            outcomes.push({ outcome: outcome, wallet: completedWallet, requestId: closedRequestId })
        })

        Theme.motion.mode = "full"
        try {
            findChild(activityModal.card, "paymentRequestMoreButton").clicked()
            tryCompare(findChild(activityModal.card, "paymentRequestMoreMenu"), "opened", true)
            findChild(activityModal.card, "requestPaymentAgainMenuButton").clicked()
            walletManager.setSelectedWalletObject(testSecondWalletModel)
            tryCompare(activityModal, "visible", false)

            compare(outcomes.length, 1)
            compare(outcomes[0].outcome, PaymentRequestModal.Outcome.Repeat)
            compare(outcomes[0].wallet, testWalletModel)
            compare(outcomes[0].requestId, "2")
            compare(testWalletModel.templateApplicationCalls, 0)
            compare(testSecondWalletModel.templateApplicationCalls, 0)
            compare(first.currentTab, WalletView.Activity)
            compare(second.currentTab, WalletView.Activity)
            compare(testWalletModel.currentPaymentRequest.label, "Wallet 1 draft")
            compare(testSecondWalletModel.currentPaymentRequest.label, "Wallet 2 draft")
        } finally {
            Theme.motion.resetMode()
        }
    }

    function test_new_request_modal_dismissed_on_wallet_switch_clears_request_and_prepares_fresh_address() {
        const page = createShell()
        const first = page.viewForWallet(testWalletModel)
        findChild(page, "receiveTabButton").checked = true
        compare(first.currentTab, WalletView.Receive)
        tryCompare(testWalletModel.receiveAddress, "hasUsableAddress", true)

        first.receivePage.draftCard.createRequest()
        const modal = first.receivePage.requestModal
        tryCompare(modal, "opened", true)
        const savedAddress = testWalletModel.currentPaymentRequest.address
        verify(testWalletModel.currentPaymentRequest.id !== "")
        verify(!testWalletModel.receiveAddress.hasUsableAddress)

        // Switching wallets closes the modal; returning to the first wallet must show
        // a fresh empty draft instead of reopening the old request modal.
        walletManager.setSelectedWalletObject(testSecondWalletModel)
        tryCompare(modal, "visible", false)
        compare(testWalletModel.currentPaymentRequest.id, "")

        walletManager.setSelectedWalletObject(testWalletModel)
        findChild(page, "receiveTabButton").checked = true
        compare(first.currentTab, WalletView.Receive)
        verify(!modal.visible)
        compare(testWalletModel.currentPaymentRequest.id, "")
        tryCompare(testWalletModel.receiveAddress, "hasUsableAddress", true)
        verify(testWalletModel.receiveAddress.address !== "" && testWalletModel.receiveAddress.address !== savedAddress)
    }

    function test_migration_popups_follow_typed_passphrase_and_busy_bindings() {
        const page = createShell()
        const requiredPopup = findChild(page, "walletMigrationPopup")
        const passphrasePopup = findChild(page, "walletMigrationPassphrasePopup")
        verify(requiredPopup !== null)
        verify(passphrasePopup !== null)

        page.pendingMigrationPath = "legacy_wallet"
        walletManager.walletMigrationNeedsPassphrase = true
        walletManager.walletMigrationError = "Localized error without keyword"
        walletManager.walletMigrationFailed()
        tryCompare(passphrasePopup, "opened", true)
        compare(requiredPopup.visible, false)

        // Busy binding must remain intact after failure handling.
        walletManager.walletMigrationInProgress = true
        compare(passphrasePopup.busy, true)
        compare(requiredPopup.busy, true)
        walletManager.walletMigrationInProgress = false
        compare(passphrasePopup.busy, false)
        compare(requiredPopup.busy, false)

        // Non-passphrase failure returns to required popup without breaking binding.
        walletManager.walletMigrationNeedsPassphrase = false
        walletManager.walletMigrationError = "passphrase word in unrelated error"
        walletManager.walletMigrationFailed()
        tryCompare(requiredPopup, "opened", true)
        compare(passphrasePopup.visible, false)
        walletManager.walletMigrationInProgress = true
        compare(requiredPopup.busy, true)
        walletManager.walletMigrationInProgress = false
        compare(requiredPopup.busy, false)
    }
}
