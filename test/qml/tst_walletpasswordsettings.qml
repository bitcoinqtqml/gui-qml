// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import "../../qml/controls"
import "../../qml/pages/wallet"

TestCase {
    name: "WalletPasswordSettings"
    when: windowShown
    width: 520
    height: 720

    Window {
        id: testWindow
        visible: true
        width: 520
        height: 720

        Item {
            id: testRoot
            anchors.fill: parent
            focus: true

            Loader {
                id: pageLoader
                anchors.fill: parent
            }
        }
    }

    Component {
        id: setPasswordComponent

        WalletPasswordSettings {
            updating: false
            wallet: testWalletModel
            width: 460
            height: 680
        }
    }

    Component {
        id: updatePasswordComponent

        WalletPasswordSettings {
            updating: true
            wallet: testWalletModel
            width: 460
            height: 680
        }
    }

    function createWalletPasswordSettingsPage(component) {
        pageLoader.sourceComponent = component
        const page = pageLoader.item
        verify(page !== null)
        testWindow.requestActivate()
        tryCompare(testWindow, "active", true)
        testRoot.forceActiveFocus()
        page.focusInitialPasswordField()
        wait(0)
        return page
    }

    function typeText(text) {
        for (let i = 0; i < text.length; ++i) {
            keyClick(text.charAt(i))
        }
    }

    function test_set_password_focuses_new_password_field() {
        const page = createWalletPasswordSettingsPage(setPasswordComponent)
        const currentPassword = findChild(page, "walletPasswordCurrentField")
        const newPassword = findChild(page, "walletPasswordNewField")
        const intro = findChild(page, "walletPasswordIntroTextDescription")
        const newEntry = findChild(page, "walletPasswordNewEntry")
        const formSection = findChild(page, "walletPasswordFormSection")
        const formCard = findChild(page, "walletPasswordFormSectionCard")
        const saveButton = findChild(page, "walletPasswordSaveButton")
        verify(currentPassword !== null)
        verify(newPassword !== null)
        verify(intro !== null)
        verify(newEntry !== null)
        verify(formSection !== null)
        verify(formCard !== null)
        verify(saveButton !== null)

        compare(page.updating, false)
        compare(page.maximumContentWidth, 640)
        verify(intro.text.indexOf("password encrypts the wallet") !== -1)
        compare(formCard.radius, 16)
        compare(newPassword.background.color, Theme.color.surface2)
        compare(currentPassword.focus, false)
        compare(newPassword.focus, true)
        compare(newPassword.echoMode, TextInput.Password)

        typeText("newsecret")
        compare(currentPassword.text, "")
        compare(newPassword.text, "newsecret")
    }

    // Reports the sizes behind a check box's height, so a failure on another
    // Qt version shows where the wrapped label's height was lost.
    function sizes(checkBox) {
        const content = checkBox.contentItem
        const label = content.children[0]
        const column = checkBox.parent
        return "box " + checkBox.width + "x" + checkBox.height
            + " implicit " + checkBox.implicitHeight + " content implicit " + checkBox.implicitContentHeight
            + "; contentItem " + content.width + "x" + content.height + " implicit " + content.implicitHeight
            + "; label " + label.width + "x" + label.height + " implicit " + label.implicitHeight
            + " lines " + label.lineCount
            + "; column " + column.width + "x" + column.height + " implicit " + column.implicitHeight
    }

    function test_wrapped_acknowledgement_keeps_clear_of_the_save_button() {
        const originalScale = Theme.textScale
        try {
            for (const scale of [1, 1.3]) {
                Theme.textScale = scale
                const page = createWalletPasswordSettingsPage(setPasswordComponent)
                const acknowledgement = findChild(page, "walletPasswordConfirmToggle")
                const saveButton = findChild(page, "walletPasswordSaveButton")
                const fits = function() { return acknowledgement.height >= acknowledgement.contentItem.implicitHeight }
                for (let i = 0; i < 50 && !fits(); ++i) wait(20)
                verify(fits(), "scale " + scale + ": " + sizes(acknowledgement))
                verify(acknowledgement.contentItem.implicitHeight > Theme.size.controlSmall, "scale " + scale)
                const bottom = acknowledgement.mapToItem(page, 0, acknowledgement.height).y
                tryVerify(function() { return saveButton.mapToItem(page, 0, 0).y >= bottom }, 1000, "scale " + scale)
                pageLoader.sourceComponent = undefined
            }
        } finally {
            Theme.textScale = originalScale
        }
    }

    function test_update_password_focuses_current_password_field() {
        const page = createWalletPasswordSettingsPage(updatePasswordComponent)
        const currentPassword = findChild(page, "walletPasswordCurrentField")
        const newPassword = findChild(page, "walletPasswordNewField")
        const currentEntry = findChild(page, "walletPasswordCurrentEntry")
        const currentLabel = findChild(page, "walletPasswordCurrentLabel")
        const currentToggle = findChild(page, "walletPasswordCurrentVisibilityToggle")
        verify(currentPassword !== null)
        verify(newPassword !== null)
        verify(currentEntry !== null)
        verify(currentLabel !== null)
        verify(currentToggle !== null)

        compare(page.updating, true)
        compare(currentLabel.text, "Current password")
        compare(currentPassword.focus, true)
        compare(newPassword.focus, false)
        compare(currentPassword.echoMode, TextInput.Password)

        currentToggle.clicked()
        compare(currentEntry.passwordVisible, true)
        compare(currentPassword.echoMode, TextInput.Normal)

        typeText("currentsecret")
        compare(currentPassword.text, "currentsecret")
        compare(newPassword.text, "")
    }

    function test_update_password_result_uses_toast_without_leaving_page() {
        const page = createWalletPasswordSettingsPage(updatePasswordComponent)
        const banner = findChild(page, "walletPasswordResultBanner")
        const resultText = findChild(page, "walletPasswordErrorText")
        verify(banner !== null)
        verify(resultText !== null)
        compare(banner.visible, false)

        let savedCount = 0
        page.saved.connect(function() { savedCount += 1 })

        page.errorText = "The current password is incorrect."
        tryCompare(banner, "visible", true)
        compare(resultText.text, "The current password is incorrect.")
        compare(banner.iconSource.toString(), "image://images/alert-filled")
        compare(banner.textColor, Theme.color.dangerText)

        page.clearResult()
        page.handleSaveResult(true)
        compare(savedCount, 0)
        compare(page.successText, "Password updated successfully.")
        tryCompare(banner, "visible", true)
        compare(resultText.text, "Password updated successfully.")
        compare(banner.iconSource.toString(), "image://images/check")
        compare(banner.textColor, Theme.color.successText)
    }

    function test_set_password_explains_older_backup_coverage() {
        const page = createWalletPasswordSettingsPage(setPasswordComponent)
        const intro = findChild(page, "walletPasswordIntroTextDescription")
        verify(intro !== null)
        verify(intro.text.indexOf("Older backups") !== -1)
    }

    function test_update_password_drops_pasted_line_endings_only_from_new_passphrase() {
        const page = createWalletPasswordSettingsPage(updatePasswordComponent)
        const currentField = findChild(page, "walletPasswordCurrentField")
        const newField = findChild(page, "walletPasswordNewField")
        const confirmField = findChild(page, "walletPasswordConfirmField")
        verify(currentField !== null)
        verify(newField !== null)
        verify(confirmField !== null)

        currentField.text = "existing-pass\n"
        newField.text = "new-pass\r\n"
        confirmField.text = "new-pass\n"

        compare(currentField.text, "existing-pass\n")
        compare(newField.text, "new-pass")
        compare(confirmField.text, "new-pass")
        pageLoader.sourceComponent = undefined
    }

    function test_confirm_password_shows_mismatch_error_data() {
        return [{ tag: "set-password", updating: false }, { tag: "update-password", updating: true }]
    }

    function test_confirm_password_shows_mismatch_error(data) {
        const page = createWalletPasswordSettingsPage(data.updating ? updatePasswordComponent : setPasswordComponent)
        const confirmEntry = findChild(page, "walletPasswordConfirmEntry")
        const newField = findChild(page, "walletPasswordNewField")
        const confirmField = findChild(page, "walletPasswordConfirmField")
        verify(confirmEntry !== null)
        verify(newField !== null)
        verify(confirmField !== null)

        newField.text = "correct horse battery staple"
        compare(confirmEntry.errorText, "")

        confirmField.text = "wrong horse battery staple"
        compare(confirmEntry.errorText, "Passwords don't match")

        confirmField.text = "correct horse battery staple"
        compare(confirmEntry.errorText, "")
        pageLoader.sourceComponent = undefined
    }

    function test_destroyDuringPendingInitialFocusDoesNotWarn() {
        if (typeof failOnWarning === "function") failOnWarning(/WalletPasswordSettings\.qml/)
        const page = setPasswordComponent.createObject(testRoot)
        verify(page !== null)
        page.visible = false
        page.visible = true
        page.destroy()
        wait(0)
    }

    function test_save_button_disables_while_security_model_busy() {
        const page = createWalletPasswordSettingsPage(updatePasswordComponent)
        const currentField = findChild(page, "walletPasswordCurrentField")
        const newField = findChild(page, "walletPasswordNewField")
        const confirmField = findChild(page, "walletPasswordConfirmField")
        const saveButton = findChild(page, "walletPasswordSaveButton")
        currentField.text = "old-secret"
        newField.text = "new-secret"
        confirmField.text = "new-secret"
        verify(saveButton.enabled)
        try {
            testWalletModel.security.busy = true
            compare(saveButton.enabled, false)
            testWalletModel.security.busy = false
            compare(saveButton.enabled, true)
        } finally {
            testWalletModel.security.busy = false
        }
        pageLoader.sourceComponent = undefined
    }

    function test_error_clears_and_hides_password_fields_on_update() {
        const page = createWalletPasswordSettingsPage(updatePasswordComponent)
        const currentEntry = findChild(page, "walletPasswordCurrentEntry")
        const newEntry = findChild(page, "walletPasswordNewEntry")
        const confirmEntry = findChild(page, "walletPasswordConfirmEntry")
        verify(currentEntry !== null)
        verify(newEntry !== null)
        verify(confirmEntry !== null)

        currentEntry.text = "old-secret"
        currentEntry.passwordVisible = true
        newEntry.text = "new-secret"
        newEntry.passwordVisible = true
        confirmEntry.text = "new-secret"
        confirmEntry.passwordVisible = true

        page.handleSaveResult(false)

        compare(currentEntry.text, "")
        compare(currentEntry.passwordVisible, false)
        compare(newEntry.text, "")
        compare(newEntry.passwordVisible, false)
        compare(confirmEntry.text, "")
        compare(confirmEntry.passwordVisible, false)
        pageLoader.sourceComponent = undefined
    }

    function test_password_field_clears_on_reuse_and_destruction() {
        const page = setPasswordComponent.createObject(testRoot)
        verify(page !== null)
        const newEntry = findChild(page, "walletPasswordNewEntry")
        verify(newEntry !== null)
        newEntry.text = "first-secret"
        newEntry.passwordVisible = true
        newEntry.clearSecret()
        compare(newEntry.text, "")
        compare(newEntry.passwordVisible, false)

        newEntry.text = "second-secret"
        newEntry.passwordVisible = true
        let lastText = newEntry.text
        let lastVisible = newEntry.passwordVisible
        newEntry.textChanged.connect(function() { lastText = newEntry.text })
        newEntry.passwordVisibleChanged.connect(function() { lastVisible = newEntry.passwordVisible })
        page.destroy()
        wait(0)
        compare(lastText, "")
        compare(lastVisible, false)
    }
}
