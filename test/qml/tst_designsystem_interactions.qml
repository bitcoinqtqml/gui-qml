// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2

DesignSystemTestCase {
    name: "DesignSystemInteractions"

    function test_menuAndAlertsOpen() {
        const page = createSections(["Menus"])

        const menuButton = findChild(page, "designSystemContextMenuButton")
        const menu = findChild(page, "designSystemExampleMenu")
        verify(menuButton !== null)
        verify(menu !== null)
        menuButton.clicked()
        tryCompare(menu, "opened", true)
        menu.close()
        tryCompare(menu, "visible", false)

        const alerts = [
            ["designSystemNeutralAlertButton", "designSystemNeutralAlert"],
            ["designSystemDestructiveAlertButton", "designSystemDestructiveAlert"],
            ["designSystemLongAlertButton", "designSystemLongAlert"],
            ["designSystemSuccessAlertButton", "designSystemSuccessAlert"],
            ["designSystemErrorAlertButton", "designSystemErrorAlert"],
            ["designSystemInputAlertButton", "designSystemInputAlert"],
            ["designSystemFeatureModalButton", "designSystemFeatureModal"],
            ["designSystemSheetButton", "designSystemSheet"],
            ["designSystemPaymentRequestReviewButton", "designSystemPaymentRequestReview"],
            ["designSystemLongPaymentRequestReviewButton", "designSystemLongPaymentRequestReview"]
        ]
        for (const [buttonName, alertName] of alerts) {
            const alert = findChild(page, alertName)
            verify(alert !== null, alertName)
            findChild(page, buttonName).clicked()
            tryCompare(alert, "opened", true)
            alert.close()
            tryCompare(alert, "visible", false)
        }

        const longAlert = findChild(page, "designSystemLongAlert")
        findChild(page, "designSystemLongAlertButton").clicked()
        tryCompare(longAlert, "opened", true)
        verify(longAlert.height <= longAlert.maximumHeight)
        verify(findChild(longAlert.contentItem, "alertMessageArea").interactive)
        longAlert.close()
        tryCompare(longAlert, "visible", false)

        const longReview = findChild(page, "designSystemLongPaymentRequestReview")
        findChild(page, "designSystemLongPaymentRequestReviewButton").clicked()
        tryCompare(longReview, "opened", true)
        compare(findChild(longReview, "paymentRequestReviewLabel").text, "<b>Alice</b>")
        const message = findChild(longReview, "paymentRequestReviewMessage")
        verify(message.lineCount > 1)
        verify(message.contentWidth <= message.width)
        longReview.close()
        tryCompare(longReview, "visible", false)
    }

    function test_segmentedPickerArrowKeysMoveSelection() {
        const page = createSections(["Selection"])
        const picker = itemsOfType(findChild(page, "designSystemSegmentedPicker"), "SegmentedPicker", [])[0]
        const segments = itemsOfType(picker, "Segment", [])
        compare(picker.currentIndex, 0)
        segments[0].forceActiveFocus(Qt.TabFocusReason)
        keyClick(Qt.Key_Right)
        compare(picker.currentIndex, 1)
        verify(segments[1].activeFocus)
        for (let i = 0; i < segments.length; ++i) compare(segments[i].activeFocusOnTab, i === 1)
        keyClick(Qt.Key_Left)
        compare(picker.currentIndex, 0)
        verify(segments[0].activeFocus)
        keyClick(Qt.Key_Left)
        compare(picker.currentIndex, 0)
    }

    function test_existingFormExamplesStayAvailable() {
        const page = createSections(["Fields", "Rows"])
        verify(findChild(page, "settingsPageContentLayout") !== null)
        verify(findChild(page, "designSystemThemeRow") !== null)
        verify(findChild(page, "designSystemLanguagePicker") !== null)
        verify(findChild(page, "designSystemWebsiteRow") !== null)
        verify(findChild(page, "designSystemVersionRow") !== null)
        verify(findChild(page, "designSystemBlockStorageField") !== null)
        verify(findChild(page, "designSystemProxyLocationField") !== null)
        verify(findChild(page, "designSystemDataDirectoryValue") !== null)
    }
}
