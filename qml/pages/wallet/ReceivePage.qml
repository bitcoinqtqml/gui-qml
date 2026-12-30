// Copyright (c) 2024-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0
import "../../controls"
import "../../components"

Page {
    id: root
    objectName: "requestPaymentPage"
    property WalletQmlModel wallet: null
    readonly property PaymentRequest request: wallet ? wallet.currentPaymentRequest : null
    readonly property ReceiveAddressModel receiveAddress: wallet ? wallet.receiveAddress : null
    property var clipboard: Clipboard
    property WalletQmlModel presentedWallet: null
    property string presentedRequestId: ""
    readonly property string addressErrorText: receiveAddress ? receiveAddress.error : ""
    readonly property bool newAddressesPaused: wallet !== null && wallet.newAddressesPaused
    readonly property bool showPassphrasePrompt: root.visible && !root.newAddressesPaused
        && root.receiveAddress !== null && root.receiveAddress.needsUnlock
    readonly property real pageSidePadding: SizeClass.isCompact(width) ? Theme.space.pageCompact : Theme.space.pageRegular
    readonly property real headerContentWidth: Math.max(0, Math.min(660, width - pageSidePadding * 2))
    readonly property alias requestModal: requestModal
    readonly property alias draftCard: card
    property WalletQmlModel _boundWallet: null
    property ReceiveAddressModel _passphrasePromptOwner: null
    property bool _completed: false
    property bool _destroying: false
    property bool _closingPassphraseInternally: false
    signal addressHistoryRequested()
    signal paymentRequestCreated()
    signal repeatPaymentRequestRequested(WalletQmlModel requestWallet, string requestId)
    background: Rectangle { color: Theme.color.background }
    padding: 0

    function ensureReceivingAddress(next, type) {
        if (root.receiveAddress) root.receiveAddress.ensureAddress(!!next, type || "")
    }

    function prepareReceivingAddress() {
        if (root.receiveAddress) root.receiveAddress.retry()
    }

    function closePassphrasePrompt() {
        if (!passphrasePopup.visible) return
        root._closingPassphraseInternally = true
        passphrasePopup.close()
        root._closingPassphraseInternally = false
    }

    function syncPassphrasePrompt() {
        if (!root._completed || root._destroying) return
        if (root.showPassphrasePrompt) {
            if (!passphrasePopup.visible) passphrasePopup.open()
        } else {
            root.closePassphrasePrompt()
        }
    }

    // The Addresses page may bring an existing request into Receive.
    // Saved requests always use the same modal, including this entry point.
    function openPendingSavedRequest() {
        if (!root._completed || !root.visible || !root.request || !root.request.id || requestModal.visible) return
        const requestId = root.request.id
        if (requestModal.openRequest(requestId)) {
            root.presentedWallet = root.wallet
            root.presentedRequestId = requestId
        }
    }

    onShowPassphrasePromptChanged: syncPassphrasePrompt()
    onVisibleChanged: if (visible) openPendingSavedRequest()
    Component.onCompleted: {
        root._boundWallet = root.wallet
        root._completed = true
        syncPassphrasePrompt()
        openPendingSavedRequest()
    }
    Component.onDestruction: root._destroying = true
    onWalletChanged: {
        if (root._boundWallet === root.wallet) return
        const hadWallet = root._boundWallet !== null
        root._boundWallet = root.wallet
        if (hadWallet) {
            root.closePassphrasePrompt()
            requestModal.cancelForWalletChange()
            root.presentedWallet = null
            root.presentedRequestId = ""
            card.resetFields()
            syncPassphrasePrompt()
            openPendingSavedRequest()
        }
    }

    Binding {
        target: root.receiveAddress
        property: "active"
        value: root.visible && !requestModal.visible
        when: root.receiveAddress !== null
        restoreMode: Binding.RestoreValue
    }

    Item {
        objectName: "requestHistoryCount"
        visible: false
        property int count: root.wallet ? root.wallet.receiveRequests.count : 0
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        contentHeight: content.implicitHeight + 48
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ColumnLayout {
            id: content
            width: scroll.availableWidth
            spacing: 24
            RowLayout {
                objectName: "receivePageHeader"
                Layout.fillWidth: true
                Layout.preferredWidth: root.headerContentWidth
                Layout.maximumWidth: root.headerContentWidth
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 28
                CoreText {
                    Layout.fillWidth: true
                    text: qsTr("Receive bitcoin")
                    textStyle: Theme.text.headline
                    horizontalAlignment: Text.AlignLeft
                }
                OverflowMenuButton {
                    id: receiveAddressSettingsButton
                    objectName: "receiveAddressSettingsButton"
                    iconSource: "qrc:/icons/address-settings.svg"
                    iconSize: 28
                    Accessible.name: qsTr("Address settings")
                    checked: receiveAddressTypeMenu.opened
                    onClicked: receiveAddressTypeMenu.opened ? receiveAddressTypeMenu.close() : receiveAddressTypeMenu.open()
                    ContextMenu {
                        id: receiveAddressTypeMenu
                        objectName: "receiveAddressTypeMenu"
                        x: receiveAddressSettingsButton.mirrored ? 0 : receiveAddressSettingsButton.width - width
                        y: receiveAddressSettingsButton.height + 8
                        minMenuWidth: 320
                        modal: true
                        dim: false
                        ContextMenuPicker {
                            objectName: "receiveAddressTypePicker"
                            title: qsTr("Address type")
                            textRole: "label"
                            valueRole: "id"
                            subtitleRole: "description"
                            objectNameRole: "id"
                            objectNamePrefix: "receiveAddressType_"
                            subtitleObjectNameRole: "id"
                            subtitleObjectNamePrefix: "receiveAddressTypeDescription_"
                            model: root.wallet ? root.wallet.availableReceiveAddressTypes : []
                            currentValue: root.receiveAddress
                                ? root.receiveAddress.addressType.toLowerCase() : ""
                            enabled: ApplicationModels.walletManager.initialized && !root.newAddressesPaused
                            onActivated: function(value) {
                                receiveAddressTypeMenu.close()
                                if (root.receiveAddress) root.receiveAddress.selectAddressType(value)
                            }
                        }
                    }
                }
                OverflowMenuButton {
                    id: receiveMoreButton
                    objectName: "receiveMoreButton"
                    Layout.leftMargin: 6
                    checked: receiveMoreMenu.opened
                    onClicked: receiveMoreMenu.opened ? receiveMoreMenu.close() : receiveMoreMenu.open()
                    ContextMenu {
                        id: receiveMoreMenu
                        objectName: "receiveMoreMenu"
                        x: receiveMoreButton.mirrored ? 0 : receiveMoreButton.width - width
                        y: receiveMoreButton.height + 8
                        modal: true
                        dim: false
                        ContextMenuButton {
                            objectName: "requestPaymentHistoryButton"
                            text: qsTr("View addresses")
                            onTriggered: root.addressHistoryRequested()
                        }
                        ContextMenuDivider {}
                        ContextMenuButton {
                            objectName: "receiveClearFormButton"
                            text: qsTr("Clear form")
                            iconSource: "qrc:/icons/cross"
                            enabled: !!root.request && !root.request.id
                            onTriggered: card.clearForm()
                        }
                    }
                }
            }
            ColumnLayout {
                objectName: "receiveWorkspace"
                Layout.preferredWidth: root.headerContentWidth
                Layout.maximumWidth: root.headerContentWidth
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignHCenter
                spacing: 24
                HistoryRecoveryBanner {
                    objectName: "receiveHistoryRecoveryBanner"
                    purpose: HistoryRecoveryBanner.Purpose.Receive
                    wallet: root.wallet
                    Layout.fillWidth: true
                    messageObjectName: "receiveHistoryRecoveryMessage"
                }
                PaymentRequestCard {
                    id: card
                    Layout.preferredWidth: 532
                    Layout.minimumWidth: 300
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    wallet: root.wallet
                    request: root.request
                    addressErrorText: root.addressErrorText
                    clipboard: root.clipboard
                    enabled: ApplicationModels.walletManager.initialized && !root.newAddressesPaused
                    onRetryAddressRequested: {
                        if (root.receiveAddress) root.receiveAddress.retry()
                    }
                    onNewAddressRequested: {
                        if (root.receiveAddress) root.receiveAddress.nextAddress()
                    }
                    onPickedAddressCancelled: {
                        if (root.request) root.request.clear()
                        card.resetFields()
                        if (root.receiveAddress) root.receiveAddress.ensureAddress(false, "")
                        root.addressHistoryRequested()
                    }
                    onCreated: function(requestId) {
                        root.paymentRequestCreated()
                        if (requestModal.openRequest(requestId)) {
                            root.presentedWallet = root.wallet
                            root.presentedRequestId = requestId
                        }
                    }
                }
            }
        }
    }
    PaymentRequestModal {
        id: requestModal
        parent: Overlay.overlay
        wallet: root.wallet
        onClosedWithOutcome: function(outcome, completedWallet, requestId) {
            const sameWallet = completedWallet !== null && completedWallet === root.wallet
            const wasPresented = sameWallet
                && root.presentedWallet === completedWallet
                && root.presentedRequestId !== ""
            const presentedId = root.presentedRequestId
            root.presentedWallet = null
            root.presentedRequestId = ""
            if (!sameWallet || outcome === PaymentRequestModal.Outcome.WalletChanged) return
            if (outcome === PaymentRequestModal.Outcome.Repeat) {
                if (requestId !== "") root.repeatPaymentRequestRequested(completedWallet, requestId)
                return
            }
            const matchesPresentedRequest = wasPresented && root.request && root.request.id === presentedId
            const deletedPresentedRequest = wasPresented
                && outcome === PaymentRequestModal.Outcome.Deleted
                && requestId === presentedId
            if (matchesPresentedRequest) root.request.clear()
            if (matchesPresentedRequest || deletedPresentedRequest) card.resetFields()
        }
    }
    WalletPassphrasePopup {
        id: passphrasePopup
        popupObjectName: "receivePassphrasePopup"
        passphraseFieldObjectName: "receivePassphraseField"
        errorTextObjectName: "receivePassphraseError"
        cancelButtonObjectName: "receivePassphraseCancelButton"
        confirmButtonObjectName: "receivePassphraseConfirmButton"
        parent: Overlay.overlay
        //: Title of the password dialog shown when Receive needs to unlock the wallet to generate an address.
        titleText: qsTr("Enter wallet password")
        //: Explains why the wallet password is needed to prepare a payment request.
        descriptionText: qsTr("Enter your wallet password to create a receiving address.")
        //: Button that unlocks the wallet and generates the address for a payment request.
        confirmText: qsTr("Unlock and create address")
        busy: root.receiveAddress ? root.receiveAddress.unlocking : false
        errorText: root.receiveAddress ? root.receiveAddress.unlockError : ""
        onSubmitted: function(passphrase) {
            if (root.receiveAddress) root.receiveAddress.unlock(passphrase)
        }
        onAboutToShow: root._passphrasePromptOwner = root.receiveAddress
        onAboutToHide: {
            const owner = root._passphrasePromptOwner
            root._passphrasePromptOwner = null
            if (root._destroying || root._closingPassphraseInternally) return
            if (owner && owner.status === ReceiveAddressModel.NeedsUnlock) {
                owner.cancelUnlock()
            }
        }
        onClosed: {
            if (!root._destroying) root.syncPassphrasePrompt()
        }
    }
}
