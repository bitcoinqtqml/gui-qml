// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2

DesignSystemTestCase {
    name: "DesignSystem"

    readonly property var sectionNames: [
        "designSystemPageControlsSection",
        "designSystemFoundationsSection",
        "designSystemComponentsSection",
        "designSystemColorsSection",
        "designSystemTypographySection",
        "designSystemMotionSection",
        "designSystemLayoutSection",
        "designSystemButtonsSection",
        "designSystemSelectionSection",
        "designSystemFieldsSection",
        "designSystemRowsSection",
        "designSystemNavigationSection",
        "designSystemFeedbackSection",
        "designSystemMenusSection",
        "designSystemDataDisplaySection"
    ]

    readonly property var specimenNames: [
        "designSystemColorBase", "designSystemColorSurfaces", "designSystemColorStates", "designSystemColorText",
        "designSystemColorStatus", "designSystemColorActivity", "designSystemColorUtility",
        "designSystemTypeSet", "designSystemTextHeadings", "designSystemTextReading", "designSystemTextInterface",
        "designSystemTextMono", "designSystemTextAmounts",
        "designSystemMotionDurations", "designSystemMotionEasing", "designSystemMotionTransitions",
        "designSystemMotionHelpers",
        "designSystemSpaceScale", "designSystemRadii", "designSystemSizes", "designSystemIconSizes",
        "designSystemFocusRing", "designSystemBreakpoints",
        "designSystemPrimaryButton", "designSystemNeutralButton",
        "designSystemLinkButton", "designSystemIconButton", "designSystemCloseButton",
        "designSystemCopyButton", "designSystemOverflowMenuButton", "designSystemFilterButton",
        "designSystemDropdownButton", "designSystemAmountUnitButton", "designSystemNavButton",
        "designSystemCheckBox", "designSystemOptionSwitch", "designSystemSegmentedPicker", "designSystemPopupPicker",
        "designSystemContextMenuPicker", "designSystemSlider", "designSystemRangeSlider", "designSystemOptionButton",
        "designSystemWalletCreationTypeRow",
        "designSystemLabeledTextField", "designSystemPasswordTextField", "designSystemLabeledTextArea",
        "designSystemLabeledTextView", "designSystemSearchBar", "designSystemTextFieldRowSection",
        "designSystemBitcoinAddressInputField", "designSystemBitcoinAmountInputField",
        "designSystemFormSection", "designSystemFormRowSection", "designSystemSwitchRowSection",
        "designSystemListRowSection", "designSystemValueSection",
        "designSystemNavigationBar2", "designSystemSettingsHeader", "designSystemPageHeading",
        "designSystemNavigationTab",
        "designSystemInfoBanner", "designSystemToastBanner",
        "designSystemStatusPill", "designSystemNetworkIndicator", "designSystemTooltip",
        "designSystemSkeleton", "designSystemSpinningIndicator",
        "designSystemContextMenu",
        "designSystemAlertPopup", "designSystemDialogPopup", "designSystemPaymentRequestReviewPopup",
        "designSystemBitcoinAmountDisplayLabel", "designSystemAddressLabel", "designSystemDescriptorText",
        "designSystemSelectableText",
        "designSystemQRImage"
    ]

    // Shared types without a showcase entry, and why. Everything else in
    // qml/controls and qml/components needs an item named "designSystem<Type>"
    // (or "designSystem<Type>Section") on the page, or a specimen whose
    // `shows` list names it.
    readonly property var showcaseExemptions: {
        const reasons = {
            "singleton": ["Theme", "SizeClass"],
            "not drawn by itself": ["AlertAction", "AppSettings", "MenuCommand", "AppFolderDialog",
                "DesktopMenuActions", "DesktopNativeMenuBar"],
            "base type or part of a shown control": ["BitcoinAmountDigit", "BitcoinAmountDigitBase",
                "BitcoinAmountDisplayLabelBase", "LabeledField", "FieldBorderRings", "SurfaceGradientBorder",
                "TransactionFlowRibbon", "BitcoinAmountColumn", "BitcoinAmountUnitGlyph",
                "NodeInformationRow", "NodeWarningRow"],
            "acts for real (opens the browser)": ["ExternalPopup"],
            "feature-specific menu": ["TransactionActionsMenu", "PaymentRequestActionsMenu", "PeerActionsMenu",
                "SendCreateOptionsPopup"],
            "page-level container": ["PageStack", "SettingsPage", "SettingsPageContainer", "SettingsSidebar",
                "SettingsView", "OnboardingView", "OnboardingFooter", "OnboardingNavigationBar", "DeveloperOptions",
                "StorageLocations", "StorageOptions", "TransactionDetailsSection"],
            "needs a live wallet or node model": ["BlockClock", "MiniBlockClock", "CoinsList", "NetworkTrafficGraph",
                "NodeStatusActions", "PaymentRequestCard", "PaymentRequestModal", "PaymentRequestDeleteConfirmation",
                "SendCoinSelection", "SendFeeSelection", "SendRecipientEditor", "ExternalSignerPathSection", "ExternalSignerReviewActions",
                "TransactionFlow", "WalletCreationModal", "WalletMigrationPopup", "WalletPassphrasePopup",
                "BannedPeersPopup", "NodeFatalErrorPopup", "NodeInformationPopup", "NodeRuntimeDialog",
                "NodeWarningsPopup", "OnboardingSettingsPopup", "SendRecipientCard"]
        }
        const exemptions = {}
        for (const reason in reasons) {
            for (const type of reasons[reason]) exemptions[type] = reason
        }
        return exemptions
    }

    function test_everySectionAndSpecimenLoads() {
        const page = createAllPages()
        for (const name of sectionNames) verify(findChild(page, name) !== null, name)
        for (const name of specimenNames) verify(findChild(page, name) !== null, name)
    }

    function test_everyListRowOpensItsPage() {
        const view = createStack()
        const landing = view.get(0)
        compare(landing.pages.length, 12)
        for (const entry of landing.pages) {
            const page = openPage(view, entry.id)
            compare(page.title, entry.name)
            compare(page.pageHeader.title, entry.name)
            closePage(view)
        }
    }

    function test_everySharedTypeHasAShowcaseEntry() {
        const page = createAllPages()
        const types = testResources.qmlTypes("controls").concat(testResources.qmlTypes("components"))
        verify(types.length > 0)
        const shown = {}
        const collectShown = function(item) {
            if (item.shows !== undefined) {
                for (const type of item.shows) shown[type] = true
            }
            for (let i = 0; i < item.children.length; ++i) collectShown(item.children[i])
        }
        collectShown(page)
        const missing = []
        for (const type of types) {
            if (showcaseExemptions[type] !== undefined || shown[type]) continue
            if (findChild(page, "designSystem" + type) === null && findChild(page, "designSystem" + type + "Section") === null) {
                missing.push(type)
            }
        }
        compare(missing.join(", "), "")
        // Keeps the exemptions in step with the files.
        for (const type in showcaseExemptions) verify(types.indexOf(type) >= 0, type)
    }
}
