// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import org.bitcoincore.qt 1.0

import "../../qml/pages/node"

TestCase {
    name: "CommandConsole"
    when: windowShown
    width: 640
    height: 420

    Window {
        id: testWindow
        width: 640
        height: 420
        visible: true
    }

    Component {
        id: consoleComponent

        CommandConsole {
            width: 640
            height: 420
            showHeader: false
            walletName: "w1"
        }
    }

    readonly property int requestCategory: 0
    readonly property int replyCategory: 1

    function init() {
        // failOnWarning() exists from Qt 6.3.
        if (typeof failOnWarning === "function") failOnWarning(/MonospaceOutputView\.qml|CommandConsole\.qml/)
        rpcConsoleModel.resetForTest()
        Clipboard.currentText = ""
    }

    function createPage() {
        rpcConsoleModel.appendForTest(requestCategory, "Executing command using \"w1\" wallet")
        rpcConsoleModel.appendForTest(requestCategory, "getblockcount", "getblockcount", false, "w1")
        rpcConsoleModel.appendForTest(replyCategory, "{\n  \"blocks\": 7\n}")
        rpcConsoleModel.appendForTest(requestCategory, "walletpassphrase (…)", "walletpassphrase (…)", true, "w1")
        const page = createTemporaryObject(consoleComponent, testWindow.contentItem)
        verify(page !== null)
        const output = findChild(page, "consoleOutputArea")
        tryCompare(output, "count", 6)
        tryVerify(function() { return findChild(page, "consoleOutputArea_content_5") !== null })
        testWindow.requestActivate()
        tryCompare(testWindow, "active", true)
        return page
    }

    function rowPoint(page, row) {
        const content = findChild(page, "consoleOutputArea_content_" + row)
        verify(content !== null)
        return content.mapToItem(page, 4, content.height / 2)
    }

    function openMenuAt(page, row) {
        const menu = findChild(page, "consoleOutputMenu")
        tryCompare(menu, "visible", false)
        const point = rowPoint(page, row)
        mouseClick(page, point.x, point.y, Qt.RightButton)
        tryCompare(menu, "opened", true)
        return menu
    }

    function test_menu_on_a_command_runs_it_again_with_the_current_wallet() {
        const page = createPage()
        const menu = openMenuAt(page, 1)
        const runAgain = findChild(menu, "consoleMenuRunAgain")
        verify(runAgain.visible)
        verify(runAgain.enabled)
        compare(findChild(menu, "consoleMenuCopyEntry").text, "Copy command")
        runAgain.clicked()
        compare(rpcConsoleModel.submitCalls, 1)
        compare(rpcConsoleModel.lastSubmittedCommand, "getblockcount")
        compare(rpcConsoleModel.lastSubmittedWallet, "w1")
        tryCompare(menu, "opened", false)
    }

    function test_run_again_warns_before_running_in_different_wallet() {
        const page = createPage()
        page.walletName = "w2"
        rpcConsoleModel.setNextWarningForTest("Recalled command last ran in \"w1\", not \"w2\". Press Enter again to run in \"w2\".")
        const menu = openMenuAt(page, 1)
        findChild(menu, "consoleMenuRunAgain").clicked()
        compare(rpcConsoleModel.lastRerunRow, 1)
        compare(rpcConsoleModel.lastRerunWallet, "w2")
        compare(rpcConsoleModel.submitCalls, 0)
        const warningBar = findChild(page, "consoleRecallWarning")
        verify(warningBar.visible)
        const input = findChild(page, "consoleInput")
        compare(input.text, "getblockcount")
        verify(input.activeFocus)
        compare(findChild(page, "consoleAutocompletePopup").visible, false)

        // Pressing Enter forwards the command with the current wallet and clears the warning.
        keyClick(Qt.Key_Return)
        compare(rpcConsoleModel.submitCalls, 1)
        compare(rpcConsoleModel.lastSubmittedCommand, "getblockcount")
        compare(rpcConsoleModel.lastSubmittedWallet, "w2")
        compare(rpcConsoleModel.recallWarning, "")
    }

    function test_edit_command_warns_before_running_in_different_wallet() {
        const page = createPage()
        page.walletName = "w2"
        const menu = openMenuAt(page, 1)
        findChild(menu, "consoleMenuEdit").clicked()
        compare(rpcConsoleModel.lastRecalledRow, 1)
        const input = findChild(page, "consoleInput")
        compare(input.text, "getblockcount")
        verify(input.activeFocus)

        rpcConsoleModel.setNextWarningForTest("Recalled command last ran in \"w1\", not \"w2\". Press Enter again to run in \"w2\".")
        keyClick(Qt.Key_Return)
        compare(rpcConsoleModel.submitCalls, 0)
        verify(findChild(page, "consoleRecallWarning").visible)

        keyClick(Qt.Key_Return)
        compare(rpcConsoleModel.submitCalls, 1)
        compare(rpcConsoleModel.lastSubmittedWallet, "w2")
    }

    function test_edit_puts_the_command_in_the_input_without_autocomplete() {
        const page = createPage()
        const menu = openMenuAt(page, 1)
        findChild(menu, "consoleMenuEdit").clicked()
        const input = findChild(page, "consoleInput")
        compare(input.text, "getblockcount")
        verify(input.activeFocus)
        compare(input.selectedText, "")
        compare(input.cursorPosition, input.text.length)
        compare(findChild(page, "consoleAutocompletePopup").visible, false)
    }

    function test_trimming_old_rows_closes_the_menu() {
        const page = createPage()
        rpcConsoleModel.appendForTest(requestCategory, "getbestblockhash", "getbestblockhash", false)
        const menu = openMenuAt(page, 1)
        compare(menu.row, 1)
        rpcConsoleModel.trimForTest(5)
        compare(page.commandAt(1), "getbestblockhash")
        tryCompare(menu, "opened", false)
        compare(menu.row, -1)
        findChild(menu, "consoleMenuRunAgain").clicked()
        compare(rpcConsoleModel.submitCalls, 0)
    }

    function test_clearing_the_output_closes_the_menu() {
        const page = createPage()
        const menu = openMenuAt(page, 1)
        rpcConsoleModel.clear()
        tryCompare(menu, "opened", false)
    }

    function test_leaving_the_tab_closes_the_menu() {
        const page = createPage()
        const menu = openMenuAt(page, 1)
        page.tabActive = false
        tryCompare(menu, "opened", false)
        compare(menu.row, -1)
    }

    function test_redacted_commands_cannot_be_run_again() {
        const page = createPage()
        const menu = openMenuAt(page, 5)
        const runAgain = findChild(menu, "consoleMenuRunAgain")
        verify(runAgain.visible)
        verify(!runAgain.enabled)
        verify(findChild(menu, "consoleMenuEdit").visible)
    }

    function test_menu_on_output_copies_the_whole_reply() {
        const page = createPage()
        const menu = openMenuAt(page, 3)
        verify(!findChild(menu, "consoleMenuRunAgain").visible)
        verify(!findChild(menu, "consoleMenuEdit").visible)
        verify(!findChild(menu, "consoleMenuCopy").enabled)
        const copyEntry = findChild(menu, "consoleMenuCopyEntry")
        compare(copyEntry.text, "Copy output")
        copyEntry.clicked()
        compare(Clipboard.currentText, "{\n  \"blocks\": 7\n}")
    }

    function test_wallet_notice_is_not_offered_as_a_command() {
        const page = createPage()
        const menu = openMenuAt(page, 0)
        verify(!findChild(menu, "consoleMenuRunAgain").visible)
    }

    function test_select_entry_select_all_and_copy() {
        const page = createPage()
        const output = findChild(page, "consoleOutputArea")
        let menu = openMenuAt(page, 3)
        findChild(menu, "consoleMenuSelectEntry").clicked()
        compare(output.selectedText(), "{\n  \"blocks\": 7\n}")

        menu = openMenuAt(page, 3)
        const copy = findChild(menu, "consoleMenuCopy")
        verify(copy.enabled)
        copy.clicked()
        compare(Clipboard.currentText, "{\n  \"blocks\": 7\n}")

        menu = openMenuAt(page, 3)
        findChild(menu, "consoleMenuSelectAll").clicked()
        verify(output.selectedText().startsWith("Executing command using"))
        verify(output.selectedText().endsWith("walletpassphrase (…)"))
    }

    // Menus are modal: a press outside only closes the menu, and the next
    // right-click opens it on the new row.
    function test_right_click_while_the_menu_is_open_closes_it() {
        const page = createPage()
        // The menu opens downwards from the click, so the next click goes
        // above it.
        let menu = openMenuAt(page, 3)
        compare(menu.row, 3)
        verify(!findChild(menu, "consoleMenuRunAgain").visible)
        const point = rowPoint(page, 1)
        mouseClick(page, point.x, point.y, Qt.RightButton)
        tryCompare(menu, "opened", false)
        menu = openMenuAt(page, 1)
        compare(menu.row, 1)
        verify(findChild(menu, "consoleMenuRunAgain").visible)
    }

    function test_clear_console() {
        const page = createPage()
        const menu = openMenuAt(page, 3)
        findChild(menu, "consoleMenuClear").clicked()
        compare(rpcConsoleModel.clearCalls, 1)
    }

    function test_run_again_is_disabled_while_a_command_executes() {
        const page = createPage()
        rpcConsoleModel.executing = true
        const menu = openMenuAt(page, 1)
        verify(!findChild(menu, "consoleMenuRunAgain").enabled)
    }

    function test_hover_actions_follow_the_entry_kind() {
        const page = createPage()
        const output = findChild(page, "consoleOutputArea")
        const commandPoint = rowPoint(page, 1)
        mouseMove(page, commandPoint.x, commandPoint.y)
        tryCompare(output, "hoveredRow", 1)
        const commandRow = findChild(page, "consoleOutputArea_row_1")
        const highlight = findChild(page, "consoleOutputArea_hover")
        compare(highlight.mapToItem(page, 0, 0).y, commandRow.mapToItem(page, 0, 0).y)
        compare(highlight.height, commandRow.height)
        let runButton = findChild(page, "consoleHoverRunButton")
        verify(runButton !== null)
        verify(runButton.visible)
        verify(findChild(page, "consoleHoverEditButton").visible)

        runButton.clicked()
        compare(rpcConsoleModel.lastSubmittedCommand, "getblockcount")

        const replyPoint = rowPoint(page, 3)
        mouseMove(page, replyPoint.x, replyPoint.y)
        tryCompare(output, "hoveredRow", 3)
        verify(!findChild(page, "consoleHoverRunButton").visible)
        const copyButton = findChild(page, "consoleHoverCopyButton")
        verify(copyButton.visible)
        copyButton.clicked()
        compare(Clipboard.currentText, "{\n  \"blocks\": 7\n}")
    }

    function typeIntoInput(page, text) {
        const input = findChild(page, "consoleInput")
        verify(input !== null)
        input.forceActiveFocus()
        tryCompare(input, "activeFocus", true)
        input.text = ""
        for (let i = 0; i < text.length; ++i) {
            keyClick(text[i])
        }
        compare(input.text, text)
        return input
    }

    function test_return_runs_the_highlighted_suggestion() {
        const page = createPage()
        const popup = findChild(page, "consoleAutocompletePopup")
        verify(popup !== null)

        const input = typeIntoInput(page, "getbl")
        tryCompare(popup, "visible", true)
        compare(page.filteredCommands.length, 2)
        compare(page.autocompleteIndex, 0)

        keyClick(Qt.Key_Return)

        compare(rpcConsoleModel.submittedCommands.length, 1)
        compare(rpcConsoleModel.submittedCommands[0], "getblockcount")
        compare(input.text, "")
        tryCompare(popup, "visible", false)
    }

    function test_keypad_enter_submits_typed_command() {
        const page = createPage()
        const popup = findChild(page, "consoleAutocompletePopup")
        verify(popup !== null)

        const input = typeIntoInput(page, "foobar")
        compare(popup.visible, false)

        keyClick(Qt.Key_Enter)

        compare(rpcConsoleModel.submittedCommands.length, 1)
        compare(rpcConsoleModel.submittedCommands[0], "foobar")
        compare(input.text, "")
    }

    function test_return_keeps_refused_command_in_the_field() {
        const page = createPage()
        rpcConsoleModel.setAcceptCommands(false)

        const input = typeIntoInput(page, "foobar")
        keyClick(Qt.Key_Return)

        compare(rpcConsoleModel.submittedCommands.length, 0)
        compare(input.text, "foobar")
    }

    function test_tab_fills_in_the_highlighted_suggestion() {
        const page = createPage()
        const popup = findChild(page, "consoleAutocompletePopup")
        verify(popup !== null)

        const input = typeIntoInput(page, "getbl")
        tryCompare(popup, "visible", true)

        keyClick(Qt.Key_Tab)

        compare(input.text, "getblockcount ")
        compare(input.cursorPosition, input.text.length)
        compare(rpcConsoleModel.submittedCommands.length, 0)
        tryCompare(popup, "visible", false)
        compare(input.activeFocus, true)
    }

    function test_tab_without_suggestions_leaves_the_input_alone() {
        const page = createPage()
        const popup = findChild(page, "consoleAutocompletePopup")
        verify(popup !== null)

        const input = typeIntoInput(page, "foobar")
        compare(popup.visible, false)

        keyClick(Qt.Key_Tab)

        compare(input.text, "foobar")
        compare(rpcConsoleModel.submittedCommands.length, 0)
    }
}
