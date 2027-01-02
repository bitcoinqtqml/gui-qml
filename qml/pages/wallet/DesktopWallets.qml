// Copyright (c) 2024-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

import org.bitcoincore.qt 1.0

import "../../controls"
import "../../controls/utils.js" as Utils
import "../../components"
import "../node"

Page {
    id: root
    background: null

    property string pendingMigrationPath: ""
    // The wallet shown in the window. Wallet pages never look this up
    // themselves; each WalletView gets its wallet when it is created.
    readonly property WalletQmlModel activeWallet: ApplicationModels.walletManager.isWalletLoaded ? ApplicationModels.walletManager.selectedWallet : null
    readonly property WalletView activeView: {
        walletViews.count
        return root.viewForWallet(root.activeWallet)
    }
    readonly property bool walletTabSelected: navigationTabs.checkedButton !== null
        && (navigationTabs.checkedButton as WalletNavigationTab).index <= 2
    readonly property Item walletSettingsHost: settingsLoader.item ? (settingsLoader.item as SettingsView).walletSettingsHost : null
    readonly property alias walletViews: walletViews
    readonly property alias navigationController: navigationController

    ButtonGroup { id: navigationTabs }

    WalletNavigationController {
        id: navigationController
        activeWallet: root.activeWallet
        settingsTabActive: settingsTabButton.checked
        settingsViewReady: settingsLoader.status === Loader.Ready && settingsLoader.item !== null
        walletSettingsVisible: root.activeView !== null && root.activeView.settingsVisible

        onOpenSettingsTabRequested: settingsTabButton.checked = true
        onSelectSettingsSectionRequested: function(section) {
            if (settingsLoader.item) {
                (settingsLoader.item as SettingsView).selectSection(section)
            }
        }
    }

    signal addWallet()

    function viewForWallet(wallet) {
        if (!wallet) return null
        for (let index = 0; index < walletViews.count; ++index) {
            const view = walletViews.itemAt(index) as WalletView
            if (view && view.wallet === wallet) return view
        }
        return null
    }

    function walletTabButton(tab) {
        if (tab === WalletView.Send) return sendTabButton
        if (tab === WalletView.Receive) return receiveTabButton
        return activityTabButton
    }

    function showWalletTab(tab) {
        root.walletTabButton(tab).checked = true
    }

    function showActiveViewTab() {
        if (!root.walletTabSelected) return
        if (root.activeView) {
            root.showWalletTab(root.activeView.currentTab)
        } else if (walletViews.count === 0) {
            // Leave the wallet tabs only when no wallet is left to show. While
            // the selected wallet unloads, another open wallet is selected next.
            blockClockTabButton.checked = true
        }
    }

    function walletTabChecked(tab, checked) {
        if (checked && root.activeView) root.activeView.currentTab = tab
    }

    onActiveViewChanged: root.showActiveViewTab()

    function navigateToTransaction(txid, outputIndex) {
        if (root.activeView) root.activeView.navigateToTransaction(txid, outputIndex)
    }

    function requestCloseWallet() {
        if (!root.activeWallet) {
            return
        }
        closeConfirmationPopup.walletName = root.activeWallet.name
        closeConfirmationPopup.open()
    }

    function startWalletBackup() {
        root.openSettingsRoute("backup")
    }

    function openWalletPassword(updating) {
        root.openSettingsRoute("password", updating)
    }

    function openSignVerifyMessage(initialTab) {
        root.openSettingsRoute("sign-verify-message", initialTab)
    }

    function openSettings(section) {
        root.openSettingsRoute(section)
    }

    function openUriImporter() {
        if (root.activeView) root.activeView.openUriImporter()
    }

    function openPsbtImporter() {
        if (root.activeView) root.activeView.openPsbtImporter()
    }

    function openConsole() {
        root.openSettings("rpc-console")
    }

    function openPeers() {
        peersTabButton.checked = true
    }

    function openNetworkTraffic() {
        root.openSettings("network-traffic")
    }

    function openNode() {
        blockClockTabButton.checked = true
    }

    // Show a wallet's Activity, as long as that wallet is still open.
    function openWallet(wallet) {
        if (!wallet || wallet.available === false || ApplicationModels.walletManager.openWallets.indexOf(wallet) < 0) return
        if (ApplicationModels.walletManager.selectedWallet !== wallet) ApplicationModels.walletManager.setSelectedWallet(wallet.name)
        if (root.activeWallet === wallet) root.showWalletTab(WalletView.Activity)
    }

    function openActivity() {
        if (root.activeView) root.showWalletTab(WalletView.Activity)
    }

    readonly property bool walletSelectionOpen: walletSelect.visible
        || migrationRequiredPopup.visible
        || migrationPassphrasePopup.visible
        || ApplicationModels.walletManager.walletMigrationInProgress

    function openSend() {
        if (root.activeView) root.showWalletTab(WalletView.Send)
    }

    function openReceive() {
        if (root.activeView) root.showWalletTab(WalletView.Receive)
    }

    function toggleWalletSelection() {
        if (!ApplicationModels.walletManager.initialized) {
            return
        }
        if (walletSelect.visible) {
            walletSelect.close()
            return
        }
        ApplicationModels.walletListModel.listWalletDir()
        if (ApplicationModels.walletManager.noWalletsFound) {
            root.addWallet()
        } else {
            walletSelect.open()
        }
    }

    function openWalletSelection() {
        if (!ApplicationModels.walletManager.initialized) {
            return
        }
        ApplicationModels.walletListModel.listWalletDir()
        if (ApplicationModels.walletManager.noWalletsFound) {
            root.addWallet()
        } else {
            walletSelect.open()
        }
    }

    // Wallet routes go to the active wallet's view, which shows its own
    // settings stack in the wallet section of the shared settings page.
    function openSettingsRoute(route, argument) {
        const walletRoutes = ["wallet", "addresses", "backup", "password", "sign-verify-message"]
        if (walletRoutes.indexOf(route) >= 0 && route !== "wallet" && root.activeView) {
            root.activeView.openSettingsRoute(route, argument)
            return
        }
        root.showSettingsSection(walletRoutes.indexOf(route) >= 0 ? "wallet" : route)
    }

    function showSettingsSection(section) {
        navigationController.requestSettingsSection(section)
    }

    function migrationRejectedError() {
        if (ApplicationModels.walletManager.walletOperationInProgress) {
            return qsTr("Another wallet operation is in progress. Try again when it finishes.")
        }
        if (ApplicationModels.walletManager.walletMigrationError.length > 0) {
            return ApplicationModels.walletManager.walletMigrationError
        }
        return qsTr("Wallet update could not be started. Try again in a moment.")
    }

    Connections {
        target: ApplicationModels.walletManager
        function onWalletLoadStateChanged(name, state, error) {
            if (state === WalletListModel.LoadError) {
                loadErrorPopup.message = error
                loadErrorPopup.open()
            }
        }
        function onWalletMigrationRequired(path) {
            root.pendingMigrationPath = path
            migrationRequiredPopup.errorText = ""
            migrationRequiredPopup.open()
        }
        function onWalletMigrationPassphraseRequired(path) {
            root.pendingMigrationPath = path
            migrationRequiredPopup.close()
            migrationPassphrasePopup.errorText = ""
            migrationPassphrasePopup.open()
        }
        function onWalletMigrationSucceeded() {
            root.pendingMigrationPath = ""
            migrationRequiredPopup.close()
            migrationPassphrasePopup.close()
        }
        function onWalletMigrationFailed() {
            if (root.pendingMigrationPath.length === 0) {
                return
            }
            if (ApplicationModels.walletManager.walletMigrationNeedsPassphrase) {
                const showPassphraseError = migrationPassphrasePopup.opened
                migrationRequiredPopup.close()
                migrationPassphrasePopup.errorText = showPassphraseError ? ApplicationModels.walletManager.walletMigrationError : ""
                migrationPassphrasePopup.open()
            } else {
                migrationPassphrasePopup.close()
                migrationRequiredPopup.errorText = ApplicationModels.walletManager.walletMigrationError
                migrationRequiredPopup.open()
            }
        }
    }

    header: NavigationBar2 {
        id: navBar
        leftItem: WalletBadge {
            objectName: "walletBadge"
            checked: walletSelect.visible
            walletType: ApplicationModels.walletManager.selectedWallet.keyScheme
            text: ApplicationModels.walletManager.selectedWallet.displayName
            balance: ApplicationModels.walletManager.selectedWallet.balance
            balanceSatoshi: ApplicationModels.walletManager.selectedWallet.balanceSatoshi
            loading: !ApplicationModels.walletManager.initialized
            noWalletLoaded: !ApplicationModels.walletManager.isWalletLoaded
                || !ApplicationModels.walletManager.selectedWallet
                || !ApplicationModels.walletManager.selectedWallet.available
            noWalletsFound: ApplicationModels.walletManager.noWalletsFound
            keySchemeKind: ApplicationModels.walletManager.selectedWallet.keySchemeKind
            isEncrypted: ApplicationModels.walletManager.selectedWallet.isEncrypted
            isLocked: ApplicationModels.walletManager.selectedWallet.isLocked

            onClicked: {
                root.toggleWalletSelection()
            }

            WalletSelect {
                id: walletSelect
                model: ApplicationModels.walletListModel
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                width: Math.max(360, parent.width)
                x: parent.LayoutMirroring.enabled ? parent.width - width : 0
                y: parent.height + 2 + verticalOffset

                onAddWallet: {
                    root.addWallet()
                }
                onWalletSettingsRequested: (name, format) => {
                    ApplicationModels.walletManager.setSelectedWallet(name, format)
                    root.openSettingsRoute("wallet")
                }
                onCloseWalletRequested: (name) => {
                    closeConfirmationPopup.walletName = name
                    closeConfirmationPopup.open()
                }
            }
        }
        centerItem: RowLayout {
            visible: ApplicationModels.walletManager.isWalletLoaded
            WalletNavigationTab {
                id: activityTabButton
                objectName: "activityTabButton"
                text: qsTr("Activity")
                index: 0
                ButtonGroup.group: navigationTabs
                onCheckedChanged: root.walletTabChecked(WalletView.Activity, checked)
            }
            WalletNavigationTab {
                id: sendTabButton
                objectName: "sendTabButton"
                text: qsTr("Send")
                index: 1
                ButtonGroup.group: navigationTabs
                onCheckedChanged: root.walletTabChecked(WalletView.Send, checked)
            }
            WalletNavigationTab {
                id: receiveTabButton
                objectName: "receiveTabButton"
                text: qsTr("Receive")
                index: 2
                ButtonGroup.group: navigationTabs
                onCheckedChanged: root.walletTabChecked(WalletView.Receive, checked)
            }
        }
        rightItem: RowLayout {
            spacing: 5
            NetworkIndicator {
                textStyle: Theme.text.caption
                shorten: true
            }
            WalletNavigationTab {
                id: blockClockTabButton
                objectName: "blockClockTabButton"
                checked: true
                Layout.preferredWidth: 30
                index: 3
                ButtonGroup.group: navigationTabs
                Accessible.name: qsTr("Block clock")
                Accessible.description: blockClockTooltip.text
                customContent: MiniBlockClock {
                    pageSelected: blockClockTabButton.checked
                    selectedColor: blockClockTabButton.textActiveColor
                    renderingActive: root.visible
                }

                Tooltip {
                    id: blockClockTooltip
                    objectName: "blockClockTooltip"
                    property var syncState: Utils.formatRemainingSyncTime(ApplicationModels.nodeModel.remainingSyncTime)
                    property bool synced: ApplicationModels.nodeModel.initialSyncComplete
                    property bool paused: ApplicationModels.nodeModel.pause
                    property bool connected: ApplicationModels.nodeModel.numPeers > 0
                    property bool faulted: ApplicationModels.nodeModel.faulted
                    property bool offline: typeof networkStatusModel !== "undefined" && ApplicationModels.networkStatusModel.networkOffline
                    property bool headerSyncActive: ApplicationModels.nodeModel.headerSyncActive

                    anchors.top: blockClockTabButton.bottom
                    anchors.topMargin: 8
                    anchors.horizontalCenter: blockClockTabButton.horizontalCenter

                    shown: blockClockTabButton.hovered
                    text: {
                        if (faulted) {
                            qsTr("Error")
                        } else if (offline) {
                            qsTr("Offline")
                        } else if (paused) {
                            qsTr("Paused")
                        } else if (connected && synced) {
                            qsTr("Blocktime\n%1").arg(Number(ApplicationModels.nodeModel.blockTipHeight).toLocaleString(Qt.locale(), 'f', 0))
                        } else if (connected && headerSyncActive) {
                            ApplicationModels.nodeModel.headerPresync ? qsTr("Pre-syncing headers") : qsTr("Syncing headers")
                        } else if (connected) {
                            qsTr("Downloading blocks\n%1").arg(syncState.text)
                        } else {
                            qsTr("Connecting")
                        }
                    }
                }
            }
            WalletNavigationTab {
                id: peersTabButton
                objectName: "peersTabButton"
                iconSource: Utils.nodeConnectionIcon(ApplicationModels.nodeModel.numPeers)
                iconColor: Theme.color.neutral7
                iconSize: 24
                Layout.preferredWidth: 30
                index: 4
                ButtonGroup.group: navigationTabs
                Accessible.name: qsTr("Peers")
                onCheckedChanged: {
                    if (checked) {
                        ApplicationModels.peerTableModel.startAutoRefresh()
                    } else {
                        ApplicationModels.peerTableModel.stopAutoRefresh()
                    }
                }

                Tooltip {
                    anchors.top: peersTabButton.bottom
                    anchors.topMargin: 8
                    anchors.horizontalCenter: peersTabButton.horizontalCenter
                    shown: peersTabButton.hovered
                    text: qsTr("Peers")
                }
            }
            WalletNavigationTab {
                id: settingsTabButton
                objectName: "desktopWalletSettingsTabButton"
                iconSource: "image://images/gear-outline"
                iconColor: Theme.color.neutral7
                Layout.preferredWidth: 30
                index: 5
                ButtonGroup.group: navigationTabs
                Accessible.name: qsTr("Settings")

                Tooltip {
                    anchors.top: settingsTabButton.bottom
                    anchors.topMargin: 8
                    anchors.horizontalCenter: settingsTabButton.horizontalCenter
                    shown: settingsTabButton.hovered
                    text: qsTr("Settings")
                }
            }
        }
        background: Separator {
            anchors.bottom: navBar.bottom
            anchors.bottomMargin: 4
            width: parent.width
        }
    }

    contentItem: Item {
        clip: true

        Item {
            id: walletViewsHost
            objectName: "walletViewsHost"
            anchors.fill: parent
            visible: root.walletTabSelected

            Repeater {
                id: walletViews
                model: ApplicationModels.walletManager.openWalletsModel
                onCountChanged: root.showActiveViewTab()

                WalletView {
                    id: walletView
                    anchors.fill: parent
                    navigationController: root.navigationController
                    active: wallet === root.activeWallet
                    visible: active
                    settingsHost: root.walletSettingsHost
                    focusFallback: root
                    onTabRequested: function(tab) {
                        if (active) root.showWalletTab(tab)
                    }
                    onSettingsRequested: {
                        if (active) root.showSettingsSection("wallet")
                    }
                    onWalletSelectionRequested: root.openWalletSelection()
                }
            }
        }

        // Node pages are shared by all wallets.
        StackLayout {
            anchors.fill: parent
            visible: !root.walletTabSelected
            currentIndex: navigationTabs.checkedButton ? Math.max(0, (navigationTabs.checkedButton as WalletNavigationTab).index - 3) : 0

            Item {
                id: blockClockTab
                NodeStatusActions {
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.topMargin: 16
                    anchors.rightMargin: 16
                    z: 2
                }
                BlockClock {
                    parentWidth: blockClockTab.width - 40
                    parentHeight: blockClockTab.height
                    anchors.centerIn: blockClockTab
                    showNetworkIndicator: false
                    renderingActive: root.visible && blockClockTabButton.checked
                }
            }
            PeersView {
                showHeader: false
                showBackButton: false
            }
            Item {
                Loader {
                    id: settingsLoader
                    objectName: "settingsLoader"
                    anchors.fill: parent
                    property bool retainItem: false

                    // Create Settings on first use, then retain its navigation
                    // stacks while the parent tab item is hidden.
                    active: settingsTabButton.checked || retainItem
                    onLoaded: retainItem = true
                    sourceComponent: SettingsView {
                        showDoneButton: false
                        walletSettingsProvided: root.activeView !== null
                        activeWalletName: root.activeWallet ? root.activeWallet.name : ""
                        onSelectWalletRequested: root.openWalletSelection()
                        onWalletSettingsResetRequested: {
                            if (root.activeView) root.activeView.settingsStack.resetToRoot()
                        }
                    }
                }
            }
        }
    }

    WalletMigrationPopup {
        id: migrationRequiredPopup
        parent: Overlay.overlay
        popupObjectName: "walletMigrationPopup"
        errorTextObjectName: "walletMigrationErrorText"
        cancelButtonObjectName: "walletMigrationCancelButton"
        confirmButtonObjectName: "walletMigrationConfirmButton"
        descriptionText: qsTr("This wallet uses a legacy format and needs to be updated before it can be opened.")
        busy: ApplicationModels.walletManager.walletMigrationInProgress
        onConfirmed: {
            migrationRequiredPopup.errorText = ""
            if (ApplicationModels.walletManager.migrateWallet(root.pendingMigrationPath, "")) {
                migrationRequiredPopup.close()
            } else {
                migrationRequiredPopup.errorText = root.migrationRejectedError()
            }
        }
    }

    WalletPassphrasePopup {
        id: migrationPassphrasePopup
        parent: Overlay.overlay
        popupObjectName: "walletMigrationPassphrasePopup"
        passphraseFieldObjectName: "walletMigrationPassphraseField"
        errorTextObjectName: "walletMigrationPassphraseErrorText"
        cancelButtonObjectName: "walletMigrationPassphraseCancelButton"
        confirmButtonObjectName: "walletMigrationPassphraseConfirmButton"
        titleText: qsTr("Enter wallet password")
        descriptionText: qsTr("Enter the wallet password to complete the legacy wallet update.")
        confirmText: qsTr("Unlock and update")
        busyConfirmText: qsTr("Updating…")
        busy: ApplicationModels.walletManager.walletMigrationInProgress
        onSubmitted: (passphrase) => {
            migrationPassphrasePopup.errorText = ""
            if (!ApplicationModels.walletManager.migrateWallet(root.pendingMigrationPath, passphrase)) {
                migrationPassphrasePopup.errorText = root.migrationRejectedError()
            }
        }
    }

    AlertPopup {
        id: loadErrorPopup
        objectName: "walletLoadErrorPopup"
        parent: Overlay.overlay
        title: qsTr("Failed to open wallet")
        messageObjectName: "walletLoadErrorPopupText"

        AlertAction {
            text: qsTr("OK")
            buttonObjectName: "walletLoadErrorPopupDismissButton"
        }
    }

    AlertPopup {
        id: closeConfirmationPopup
        objectName: "walletCloseConfirmationPopup"
        parent: Overlay.overlay
        confirmOnReturn: false
        title: qsTr("Close wallet?")

        property string walletName: ""
        message: ApplicationModels.optionsModel && ApplicationModels.optionsModel.prune
            ? qsTr("Do you want to close the wallet \"%1\"?\n\nThis node is pruned. Reopening a wallet later may require rescanning blocks that have been pruned.").arg(walletName)
            : qsTr("Do you want to close the wallet \"%1\"?").arg(walletName)

        AlertAction {
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "walletCloseConfirmationCancelButton"
        }
        AlertAction {
            text: qsTr("Close wallet")
            buttonObjectName: "walletCloseConfirmationConfirmButton"
            onTriggered: ApplicationModels.walletManager.closeWallet(closeConfirmationPopup.walletName)
        }
    }

}
