// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0
import "../../qml/components"
import "../../qml/controls"
import "../../qml/pages/wallet"

TestCase {
    id: testCase
    name: "CoinsList"
    when: windowShown
    width: 900
    height: 700

    Component {
        id: coinsListComponent

        CoinsList {
            wallet: testWalletModel
            width: 820
            height: 620
        }
    }

    Component {
        id: walletCoinsPageComponent

        WalletCoins {
            wallet: testWalletModel
            width: 900
            height: 700
        }
    }

    Component {
        id: rtlHostComponent

        Item {
            width: 820
            height: 620
            LayoutMirroring.enabled: true
            LayoutMirroring.childrenInherit: true

            CoinsList {
                id: mirroredCoinsList
                objectName: "mirroredCoinsList"
                anchors.fill: parent
                wallet: testWalletModel
            }
        }
    }

    Component {
        id: signalSpyComponent

        SignalSpy {}
    }

    function init() {
        testWalletModel.feeEstimatePending = false
        testCoinsListModel.reset()
        optionsModel.displayUnit = BitcoinAmount.BTC
    }

    function createCoinsList(properties) {
        const list = createTemporaryObject(coinsListComponent, testCase.Window.window.contentItem, properties || {})
        verify(list !== null)
        return list
    }

    function waitForRow(rootItem, index) {
        let row = null
        tryVerify(function() {
            row = findChild(rootItem, "coinSelectionItem_" + index)
            return row !== null && row.width > 0 && row.height > 0
        })
        return row
    }

    function waitForCheckbox(row) {
        const checkbox = findChild(row, "coinSelectionCheckbox")
        verify(checkbox !== null)
        tryVerify(function() {
            return checkbox.enabled
                && row.contentItem !== null
                && row.contentItem.width > 0
                && checkbox.parent !== null
                && checkbox.parent.x >= 0
                && checkbox.parent.width >= checkbox.width
                && checkbox.width > 0
                && checkbox.height > 0
                && checkbox.x >= 0
                && checkbox.x + checkbox.width <= checkbox.parent.width
        })
        return checkbox
    }

    function makeSpy(target, signalName) {
        const spy = createTemporaryObject(signalSpyComponent, testCase, {
            target: target,
            signalName: signalName
        })
        verify(spy !== null)
        verify(spy.valid, signalName)
        return spy
    }

    function test_checkbox_and_row_mouse_clicks_are_separate() {
        const coinsList = createCoinsList({ selectionMode: true })
        const row = waitForRow(coinsList, 0)
        const checkbox = waitForCheckbox(row)
        const details = findChild(row, "coinDetailsColumn")
        verify(details !== null)
        tryVerify(function() { return details.width > 0 && details.height > 0 })

        const checkboxSpy = makeSpy(checkbox, "clicked")
        const rowSpy = makeSpy(row, "clicked")

        // Clicking the checkbox toggles once without also firing row.clicked.
        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 0)
        compare(testCoinsListModel.isCoinSelected("coin-1"), true)
        compare(checkbox.checked, true)

        // Clicking the row outside the checkbox toggles once without firing checkbox.clicked.
        mouseClick(details, details.width / 2, details.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 1)
        compare(testCoinsListModel.isCoinSelected("coin-1"), false)
        compare(checkbox.checked, false)

        // An immediate row click right after a checkbox click must not be swallowed.
        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        mouseClick(details, details.width / 2, details.height / 2)
        compare(checkboxSpy.count, 2)
        compare(rowSpy.count, 2)
        compare(testCoinsListModel.isCoinSelected("coin-1"), false)
    }

    function test_keyboard_activation_for_checkbox_and_row() {
        const coinsList = createCoinsList({ selectionMode: true })
        const row = waitForRow(coinsList, 0)
        const checkbox = waitForCheckbox(row)

        const checkboxSpy = makeSpy(checkbox, "clicked")
        const rowSpy = makeSpy(row, "clicked")

        checkbox.forceActiveFocus(Qt.TabFocusReason)
        verify(checkbox.activeFocus)

        // Checkboxes follow Space-only semantics and must not activate the row on Return.
        keyClick(Qt.Key_Return)
        compare(checkboxSpy.count, 0)
        compare(rowSpy.count, 0)
        compare(testCoinsListModel.isCoinSelected("coin-1"), false)

        keyClick(Qt.Key_Space)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 0)
        compare(testCoinsListModel.isCoinSelected("coin-1"), true)

        keyClick(Qt.Key_Space)
        compare(checkboxSpy.count, 2)
        compare(rowSpy.count, 0)
        compare(testCoinsListModel.isCoinSelected("coin-1"), false)

        row.forceActiveFocus(Qt.TabFocusReason)
        verify(row.activeFocus)

        keyClick(Qt.Key_Space)
        compare(rowSpy.count, 1)
        compare(checkboxSpy.count, 2)
        compare(testCoinsListModel.isCoinSelected("coin-1"), true)

        keyClick(Qt.Key_Return)
        compare(rowSpy.count, 2)
        compare(checkboxSpy.count, 2)
        compare(testCoinsListModel.isCoinSelected("coin-1"), false)
    }

    function test_locked_coin_prompt_from_checkbox_row_and_keyboard() {
        const coinsList = createCoinsList({ selectionMode: true })
        const row = waitForRow(coinsList, 2)
        const checkbox = waitForCheckbox(row)
        const details = findChild(row, "coinDetailsColumn")
        const alert = findChild(coinsList, "lockedCoinSelectionAlert")
        verify(details !== null)
        verify(alert !== null)
        tryVerify(function() { return details.width > 0 && details.height > 0 })

        const checkboxSpy = makeSpy(checkbox, "clicked")
        const rowSpy = makeSpy(row, "clicked")

        // Checkbox click opens the locked-coin prompt once without firing row.clicked.
        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 0)
        tryCompare(alert, "opened", true)
        compare(testCoinsListModel.isCoinSelected("coin-3"), false)
        findChild(alert.contentItem, "lockedCoinSelectionCancelButton").clicked()
        tryCompare(alert, "visible", false)
        compare(testCoinsListModel.isCoinSelected("coin-3"), false)

        // Row click opens the locked-coin prompt once without firing checkbox.clicked.
        mouseClick(details, details.width / 2, details.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 1)
        tryCompare(alert, "opened", true)
        findChild(alert.contentItem, "lockedCoinSelectionConfirmButton").clicked()
        tryCompare(alert, "visible", false)
        compare(testCoinsListModel.isCoinSelected("coin-3"), true)

        // Unselecting an already-selected locked coin via checkbox does not reopen the alert.
        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        compare(checkboxSpy.count, 2)
        compare(rowSpy.count, 1)
        compare(alert.visible, false)
        compare(testCoinsListModel.isCoinSelected("coin-3"), false)

        // Space on the locked coin's checkbox opens the prompt once.
        checkbox.forceActiveFocus(Qt.TabFocusReason)
        verify(checkbox.activeFocus)
        keyClick(Qt.Key_Space)
        compare(checkboxSpy.count, 3)
        compare(rowSpy.count, 1)
        tryCompare(alert, "opened", true)
        findChild(alert.contentItem, "lockedCoinSelectionConfirmButton").clicked()
        tryCompare(alert, "visible", false)
        compare(testCoinsListModel.isCoinSelected("coin-3"), true)
    }

    function test_wallet_selection_mode_and_context_menu() {
        const coinsList = createCoinsList({ selectionMode: false })
        const row = waitForRow(coinsList, 0)
        const checkbox = findChild(row, "coinSelectionCheckbox")
        const details = findChild(row, "coinDetailsColumn")
        const selectionButton = findChild(coinsList, "walletCoinsSelectionButton")
        const contextMenu = findChild(coinsList, "walletCoinContextMenu")
        verify(checkbox !== null)
        verify(details !== null)
        verify(selectionButton !== null)
        verify(contextMenu !== null)
        tryVerify(function() { return details.width > 0 && details.height > 0 })

        const checkboxSpy = makeSpy(checkbox, "clicked")
        const rowSpy = makeSpy(row, "clicked")

        compare(checkbox.enabled, false)
        mouseClick(details, details.width / 2, details.height / 2)
        compare(coinsList.markedIds.length, 0)
        compare(rowSpy.count, 1)

        // Right-clicking opens the lock context menu without firing row.clicked.
        mouseClick(row, row.width / 2, row.height / 2, Qt.RightButton)
        tryCompare(contextMenu, "opened", true)
        compare(rowSpy.count, 1)
        compare(coinsList.contextCoinId, "coin-1")
        contextMenu.close()
        tryCompare(contextMenu, "visible", false)

        selectionButton.clicked()
        compare(coinsList.walletSelectionActive, true)
        waitForCheckbox(row)

        // Checkbox click, immediate row click, and Space each toggle markedIds cleanly.
        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 1)
        compare(coinsList.markedIds, ["coin-1"])

        mouseClick(details, details.width / 2, details.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 2)
        compare(coinsList.markedIds.length, 0)

        checkbox.forceActiveFocus(Qt.TabFocusReason)
        verify(checkbox.activeFocus)
        keyClick(Qt.Key_Space)
        compare(checkboxSpy.count, 2)
        compare(rowSpy.count, 2)
        compare(coinsList.markedIds, ["coin-1"])
    }

    function test_mirrored_checkbox_click_does_not_trigger_row_click() {
        const host = createTemporaryObject(rtlHostComponent, testCase.Window.window.contentItem)
        verify(host !== null)
        const coinsList = findChild(host, "mirroredCoinsList")
        verify(coinsList !== null)
        const row = waitForRow(coinsList, 0)
        const checkbox = waitForCheckbox(row)

        const checkboxSpy = makeSpy(checkbox, "clicked")
        const rowSpy = makeSpy(row, "clicked")

        mouseClick(checkbox, checkbox.width / 2, checkbox.height / 2)
        compare(checkboxSpy.count, 1)
        compare(rowSpy.count, 0)
        compare(testCoinsListModel.isCoinSelected("coin-1"), true)
    }

    function test_amount_filter_popup_fits_range_label_at_large_text() {
        const previousScale = Theme.textScale
        try {
            Theme.textScale = 1.3
            const coinsList = createTemporaryObject(coinsListComponent, testCase.Window.window.contentItem, {
                width: 720,
                height: 600
            })
            verify(coinsList !== null)
            const popup = findChild(coinsList, "coinBrowserAmountFilterPopup")
            const label = findChild(coinsList, "coinBrowserAmountRangeLabel")
            verify(popup !== null && label !== null)
            popup.open()
            tryCompare(popup, "opened", true)
            tryVerify(function() {
                return label.naturalWidth > 0
                    && popup.width >= label.naturalWidth + Theme.space.ml * 2 + 2 * popup.menuPadding - 1
            })
            label.text = "20,999,999.99999998 to 20,999,999.99999999 BTC"
            coinsList.width = 280
            tryVerify(function() {
                return label.naturalWidth > popup.width && popup.width > 0
                    && popup.width <= 280 - popup.leftMargin - popup.rightMargin
            })
            popup.close()
        } finally {
            Theme.textScale = previousScale
        }
    }

    function test_wallet_coins_hide_amounts_toggles_visual_and_accessible() {
        const originalHide = optionsModel.hideAmounts
        try {
            optionsModel.hideAmounts = false
            const walletCoins = createCoinsList({ selectionMode: false })
            const row = waitForRow(walletCoins, 0)
            const trailingChildren = findChild(row, "coinTrailingRow").children
            let amountLabel = null
            for (let i = 0; i < trailingChildren.length; ++i) {
                if (trailingChildren[i] && trailingChildren[i].maskText !== undefined) {
                    amountLabel = trailingChildren[i]
                    break
                }
            }
            verify(amountLabel !== null)
            const expectedRowText = amountLabel.text
            const summary = findChild(walletCoins, "coinBrowserSummary")
            verify(summary !== null)
            const summaryLabels = []
            for (let i = 0; i < summary.content.length; ++i) {
                const item = summary.content[i]
                if (item && item.amountValue && item.visible) summaryLabels.push(item)
            }
            verify(summaryLabels.length >= 2)

            compare(amountLabel.shownText, expectedRowText)
            compare(amountLabel.Accessible.name, expectedRowText)
            verify(!row.Accessible.name.includes("Hidden amount"))

            optionsModel.hideAmounts = true
            compare(walletCoins.amountsHidden, true)
            compare(amountLabel.shownText, amountLabel.maskText)
            compare(amountLabel.Accessible.name, "Hidden amount")
            verify(row.Accessible.name.includes("Hidden amount"))
            const slider = findChild(walletCoins, "coinBrowserAmountRangeSlider")
            verify(slider !== null)
            compare(slider.valuesHidden, true)
            compare(slider.first.handle.value, undefined)
            for (const valueRow of summaryLabels) {
                compare(valueRow.amountHidden, true)
            }

            optionsModel.hideAmounts = false
            compare(walletCoins.amountsHidden, false)
            compare(amountLabel.shownText, expectedRowText)
            compare(amountLabel.Accessible.name, expectedRowText)
            verify(!row.Accessible.name.includes("Hidden amount"))
            compare(slider.valuesHidden, false)

            // Selection mode (coin control when sending) keeps amounts visible.
            const picker = createCoinsList({ selectionMode: true })
            const pickerRow = waitForRow(picker, 0)
            const pickerChildren = findChild(pickerRow, "coinTrailingRow").children
            let pickerAmount = null
            for (let i = 0; i < pickerChildren.length; ++i) {
                if (pickerChildren[i] && pickerChildren[i].maskText !== undefined) {
                    pickerAmount = pickerChildren[i]
                    break
                }
            }
            verify(pickerAmount !== null)
            optionsModel.hideAmounts = true
            compare(picker.amountsHidden, false)
            compare(pickerAmount.shownText, pickerAmount.text)
            verify(!pickerRow.Accessible.name.includes("Hidden amount"))
        } finally {
            optionsModel.hideAmounts = originalHide
        }
    }

    function test_wallet_coins_hide_amounts_when_options_model_missing() {
        const originalHide = optionsModel.hideAmounts
        try {
            optionsModel.hideAmounts = false
            ApplicationModels.setPreInitForTest(true)
            const walletCoins = createCoinsList({ selectionMode: false })
            compare(walletCoins.hideAmounts, true)
            compare(walletCoins.amountsHidden, true)
            const row = waitForRow(walletCoins, 0)
            const trailingChildren = findChild(row, "coinTrailingRow").children
            let amountLabel = null
            for (let i = 0; i < trailingChildren.length; ++i) {
                if (trailingChildren[i] && trailingChildren[i].maskText !== undefined) {
                    amountLabel = trailingChildren[i]
                    break
                }
            }
            verify(amountLabel !== null)
            compare(amountLabel.shownText, amountLabel.maskText)
            compare(amountLabel.Accessible.name, "Hidden amount")
            verify(row.Accessible.name.includes("Hidden amount"))
        } finally {
            ApplicationModels.setPreInitForTest(false)
            optionsModel.hideAmounts = originalHide
        }
    }

    function test_wallet_coins_hide_amounts_until_settings_ready() {
        const originalReady = optionsModel.settingsReady
        const originalHide = optionsModel.hideAmounts
        try {
            optionsModel.hideAmounts = false
            optionsModel.settingsReady = false
            const walletCoins = createCoinsList({ selectionMode: false })
            compare(walletCoins.hideAmounts, true)
            compare(walletCoins.amountsHidden, true)
            const row = waitForRow(walletCoins, 0)
            const trailingChildren = findChild(row, "coinTrailingRow").children
            let amountLabel = null
            for (let i = 0; i < trailingChildren.length; ++i) {
                if (trailingChildren[i] && trailingChildren[i].maskText !== undefined) {
                    amountLabel = trailingChildren[i]
                    break
                }
            }
            verify(amountLabel !== null)
            const expectedText = amountLabel.text
            verify(expectedText.length > 0)
            compare(amountLabel.shownText, amountLabel.maskText)
            compare(amountLabel.Accessible.name, "Hidden amount")
            verify(row.Accessible.name.includes("Hidden amount"))

            optionsModel.settingsReady = true
            compare(walletCoins.hideAmounts, false)
            compare(walletCoins.amountsHidden, false)
            compare(amountLabel.shownText, expectedText)
            compare(amountLabel.Accessible.name, expectedText)
            verify(!row.Accessible.name.includes("Hidden amount"))
        } finally {
            optionsModel.settingsReady = originalReady
            optionsModel.hideAmounts = originalHide
        }
    }

    function test_wallet_coins_page_opens_without_error() {
        const page = createTemporaryObject(walletCoinsPageComponent, testCase.Window.window.contentItem)
        verify(page !== null)
        const row = waitForRow(page, 0)
        verify(row !== null)
    }
}
