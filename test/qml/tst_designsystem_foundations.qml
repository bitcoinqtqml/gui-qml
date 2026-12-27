// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../qml/controls"

DesignSystemTestCase {
    name: "DesignSystemFoundations"

    function roleNames(object) {
        const names = []
        for (const name in object) {
            if (name !== "objectName" && typeof object[name] !== "function") names.push(name)
        }
        return names
    }

    function test_foundationsListEveryThemeRole() {
        const page = createSections(["Colors", "Typography"])
        for (const name of roleNames(Theme.color)) {
            const type = typeof Theme.color[name]
            if (type === "string" || type === "boolean" || type === "number") continue
            verify(findChild(page, "designSystemColor_" + name) !== null, name)
        }
        let textRoleCount = 0
        for (const name of roleNames(Theme.text)) {
            if (Theme.text[name].pixelSize === undefined) continue
            verify(findChild(page, "designSystemText_" + name) !== null, name)
            ++textRoleCount
        }
        verify(textRoleCount > 0)
        verify(findChild(page, "designSystemColor_accent") !== null)
        verify(findChild(page, "designSystemColor_confirmationColors") !== null)
        verify(findChild(page, "designSystemText_captionStrong") !== null)
        verify(findChild(page, "designSystemText_amountDescription") !== null)
    }

    function test_motionSectionListsTokensAndSwitchesModeForThePage() {
        const startMode = Theme.motion.mode
        const view = createStack()
        const picker = findChild(view.get(0), "designSystemMotionModePicker")
        compare(picker.currentText, startMode)
        picker.selected(1, "reduced")
        compare(Theme.motion.mode, "reduced")
        compare(picker.currentText, "reduced")

        // Opening a subpage and coming back keeps the mode.
        const page = openPage(view, "Motion")
        compare(Theme.motion.mode, "reduced")
        for (const name of ["fast", "normal", "moderate", "exit", "slow", "navigation", "tooltipDelay"]) {
            verify(findChild(page, "designSystemMotion_" + name) !== null, name)
        }
        for (const name of ["enter", "exit", "move", "loop"]) {
            verify(findChild(page, "designSystemMotionEasing_" + name) !== null, name)
        }
        findChild(page, "designSystemMotionReplayButton").clicked()
        closePage(view)
        compare(Theme.motion.mode, "reduced")

        // Settings keeps the stack alive when another section is shown.
        view.visible = false
        compare(Theme.motion.mode, startMode)
        view.visible = true
        picker.selected(1, "reduced")
        openPage(view, "Motion")
        view.visible = false
        compare(Theme.motion.mode, startMode)
        view.visible = true
        closePage(view)

        picker.selected(1, "reduced")
        view.destroy()
        wait(0)
        compare(Theme.motion.mode, startMode)
    }

    function test_layoutSectionListsTokensAndPreviewsWidths() {
        const view = createStack()
        const landing = view.get(0)
        const picker = findChild(landing, "designSystemPageWidthPicker")
        verify(picker !== null)
        compare(picker.currentText, "Window")

        let page = openPage(view, "Layout")
        for (const name of roleNames(Theme.space)) verify(findChild(page, "designSystemSpace_" + name) !== null, name)
        for (const name of roleNames(Theme.radius)) verify(findChild(page, "designSystemRadius_" + name) !== null, name)
        for (const name of roleNames(Theme.size)) {
            if (name === "icon") continue
            verify(findChild(page, "designSystemSize_" + name) !== null, name)
        }
        for (const name of roleNames(Theme.size.icon)) {
            verify(findChild(page, "designSystemIconSize_" + name) !== null, name)
        }
        for (const name of roleNames(Theme.focusRing)) {
            if (name === "width") continue
            verify(findChild(page, "designSystemFocusRing_" + name) !== null, name)
        }

        let split = findChild(page, "designSystemLayoutSplitView")
        verify(split !== null)
        compare(page.contentHorizontalPadding, Theme.space.pagePadding(page.width))
        compare(split.isCompact, false)
        closePage(view)

        // The landing page and the pages it opens lay out at the picked width.
        picker.selected(1, picker.model[1])
        compare(landing.previewWidth, 390)
        compare(picker.currentText, "390")
        compare(landing.contentHorizontalPadding, Theme.space.pageCompact + (landing.width - 390) / 2)
        page = openPage(view, "Layout")
        compare(page.previewWidth, 390)
        compare(page.contentHorizontalPadding, Theme.space.pageCompact + (page.width - 390) / 2)
        split = findChild(page, "designSystemLayoutSplitView")
        tryCompare(split, "isCompact", true)
        compare(page.contentLayout.width, 390 - Theme.space.pageCompact * 2)
        closePage(view)

        picker.selected(0, picker.model[0])
        page = openPage(view, "Layout")
        tryCompare(findChild(page, "designSystemLayoutSplitView"), "isCompact", false)
        closePage(view)

        const devicePicker = findChild(landing, "designSystemDevicePicker")
        verify(devicePicker !== null)
        compare(devicePicker.currentText, "Desktop")
        try {
            devicePicker.selected(1, "Mobile")
            compare(SizeClass.windowMinimumWidth, 360)
            verify(SizeClass.isCompact(SizeClass.windowMinimumWidth))
            compare(devicePicker.currentText, "Mobile")
        } finally {
            devicePicker.selected(0, "Desktop")
        }
        compare(SizeClass.windowMinimumWidth, 800)
    }

    function test_textSizeScalesEveryTextRole() {
        const originalScale = Theme.textScale
        try {
            Theme.textScale = 1
            const page = createSections([])
            const picker = findChild(page, "designSystemTextSizePicker")
            verify(picker !== null)
            compare(Theme.textScales.length, 7)
            compare(Theme.textScales[3], 1)
            compare(picker.currentText, "100%")

            const base = {}
            for (const name of roleNames(Theme.text)) {
                if (Theme.text[name].pixelSize === undefined) continue
                base[name] = { pixelSize: Theme.text[name].pixelSize, lineHeight: Theme.text[name].lineHeight }
            }
            verify(Object.keys(base).length > 0)

            for (let index = 0; index < Theme.textScales.length; ++index) {
                const scale = Theme.textScales[index]
                picker.selected(index, picker.model[index])
                compare(Theme.textScale, scale)
                for (const name in base) {
                    compare(Theme.text[name].pixelSize, Math.round(base[name].pixelSize * scale), name + " at " + scale)
                    compare(Theme.text[name].lineHeight, Math.round(base[name].lineHeight * scale), name + " at " + scale)
                    compare(Theme.text[name].font.pixelSize, Theme.text[name].pixelSize, name + " font at " + scale)
                }
            }

            compare(Theme.nearestTextScale(1.04), 1)
            compare(Theme.nearestTextScale(3), 1.3)
            compare(Theme.nearestTextScale(0.5), 0.85)
        } finally {
            Theme.textScale = originalScale
        }
    }

    function test_palettePickerFollowsEveryPalette() {
        const originalPaletteId = Theme.paletteId
        try {
            const page = createSections(["Colors"])
            const picker = findChild(page, "designSystemPalettePicker")
            verify(picker !== null)
            compare(picker.model.length, Theme.palettes.length)
            const levels = ["background", "surface1", "surface2", "surface3"]
            for (let i = 0; i < Theme.palettes.length; ++i) {
                const palette = Theme.palettes[i]
                picker.activated(picker.model[i].value)
                compare(Theme.paletteId, palette.paletteId)
                compare(picker.currentText, palette.displayName)
                const neutral0 = findChild(page, "designSystemColor_neutral0")
                verify(Qt.colorEqual(neutral0.value, palette.neutral0), palette.paletteId)
                for (let level = 0; level < levels.length; ++level) {
                    const swatch = findChild(page, "designSystemColor_" + levels[level])
                    verify(swatch !== null, levels[level])
                    verify(Qt.colorEqual(swatch.value, palette.surface(level)), palette.paletteId + " " + levels[level])
                }
                for (const role of ["surfaceHover", "surfacePressed", "surfaceSelected", "surfaceDivider",
                                    "accentForeground", "successTint", "confirmationColors"]) {
                    const sample = findChild(page, "designSystemColor_" + role)
                    verify(sample !== null, role)
                    if (role !== "confirmationColors") {
                        verify(Qt.colorEqual(sample.value, palette[role]), palette.paletteId + " " + role)
                    }
                }
            }
        } finally {
            Theme.paletteId = originalPaletteId
        }
    }
}
