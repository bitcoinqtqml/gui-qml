// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0

TabBar {
    id: root

    property var model: []
    // Set by a hosting FormRow, whose label names the picker.
    property string rowTitle: ""
    property string rowDescription: ""
    // No selection (currentIndex -1) has no text.
    readonly property string currentText: currentIndex >= 0 && currentIndex < model.length ? optionText(model[currentIndex]) : ""

    // Arrow keys follow the segments on screen, which mirror in RTL.
    readonly property int visualStep: segmentView.effectiveLayoutDirection === Qt.RightToLeft ? -1 : 1

    signal selected(int index, var option)

    function moveSelection(index) {
        if (index < 0 || index >= root.model.length) return
        const segment = segments.itemAt(index)
        if (!segment || !segment.enabled) return
        segment.forceActiveFocus(Qt.TabFocusReason)
        root.selected(index, root.model[index])
    }

    function optionText(option) {
        if (typeof option === "object" && option !== null && option.text !== undefined) {
            return option.text
        }
        return option
    }

    readonly property int segmentCount: root.model ? root.model.length : 0
    readonly property var segmentMetricsData: {
        // Read font properties so QML re-evaluates advanceWidth() when text scale changes.
        const pixelSize = segmentMetrics.font.pixelSize
        const weight = segmentMetrics.font.weight
        const family = segmentMetrics.font.family
        const items = root.model || []
        let widest = 0
        const minWidths = []
        if (pixelSize > 0 && weight >= 0 && family.length >= 0) {
            for (let i = 0; i < items.length; ++i) {
                const label = String(root.optionText(items[i]))
                widest = Math.max(widest, Math.ceil(segmentMetrics.advanceWidth(label)))
                const words = label.split(/\s+/)
                let widestWord = 0
                for (let w = 0; w < words.length; ++w) {
                    widestWord = Math.max(widestWord, Math.ceil(segmentMetrics.advanceWidth(words[w])))
                }
                minWidths.push(widestWord + Theme.space.xs * 2)
            }
        }
        return { maxTextWidth: widest, minWidths: minWidths }
    }
    readonly property real maxTextWidth: segmentMetricsData.maxTextWidth
    readonly property real requiredWidth: segmentCount > 0
        ? (maxTextWidth + Theme.space.ml * 2) * segmentCount
            + spacing * (segmentCount - 1) + leftPadding + rightPadding
        : 0
    readonly property bool isSqueezed: segmentCount > 0
        && root.availableWidth > 0
        && root.availableWidth < (maxTextWidth + Theme.space.ml * 2) * segmentCount + spacing * (segmentCount - 1)
    readonly property real segmentPadding: isSqueezed ? Theme.space.xs : Theme.space.ml
    readonly property var segmentWidths: {
        const count = segmentCount
        if (count <= 0) return []
        const usable = Math.max(0, root.availableWidth - root.spacing * (count - 1))
        const equal = usable / count
        if (!isSqueezed) {
            const out = []
            for (let i = 0; i < count; ++i) out.push(equal)
            return out
        }
        const mins = segmentMetricsData.minWidths
        let totalMin = 0
        for (let i = 0; i < mins.length; ++i) totalMin += mins[i]
        if (mins.length !== count || totalMin <= 0) {
            const out = []
            for (let i = 0; i < count; ++i) out.push(equal)
            return out
        }
        const out = []
        if (totalMin <= usable) {
            const extra = (usable - totalMin) / count
            for (let i = 0; i < count; ++i) out.push(mins[i] + extra)
        } else {
            const ratio = usable / totalMin
            for (let i = 0; i < count; ++i) out.push(mins[i] * ratio)
        }
        return out
    }
    readonly property real tallestSegmentHeight: {
        const count = segments.count
        let tallest = 0
        for (let i = 0; i < count; ++i) {
            const item = segments.itemAt(i) as Segment
            if (item) tallest = Math.max(tallest, Math.ceil(item.requiredHeight))
        }
        return tallest
    }

    FontMetrics {
        id: segmentMetrics
        font.family: Theme.text.captionStrong.family
        font.weight: Theme.text.captionStrong.weight
        font.pixelSize: Theme.text.captionStrong.pixelSize
    }

    implicitHeight: Math.max(Theme.size.control, tallestSegmentHeight + topPadding + bottomPadding)
    implicitWidth: Math.max(120, requiredWidth)
    padding: 5
    spacing: 5
    Accessible.role: Accessible.PageTabList
    Accessible.name: rowTitle
    Accessible.description: rowDescription

    background: Rectangle {
        color: Theme.color.surface2
        radius: Theme.radius.m

        Behavior on color {
            enabled: Theme.motion.animated
            ColorAnimation { duration: Theme.motion.normal }
        }
    }

    // A view keeps changing options out of the Qt 6.4 layout engine.
    contentItem: ListView {
        id: segmentView
        model: root.contentModel
        currentIndex: root.currentIndex
        spacing: root.spacing
        orientation: ListView.Horizontal
        interactive: false
    }

    // Keying the Repeater by option count keeps delegates alive when model
    // labels re-evaluate (e.g. runtime language switches), preventing TabBar
    // from clearing and resetting currentIndex to 0.
    Repeater {
        id: segments
        model: root.model ? root.model.length : 0

        Segment {
            required property int index
            readonly property var optionData: root.model && index >= 0 && index < root.model.length
                ? root.model[index] : null

            objectName: typeof optionData === "object" && optionData !== null && optionData.objectName !== undefined
                ? optionData.objectName
                : (root.objectName.length > 0 ? root.objectName + "Option_" + index : "")
            width: index >= 0 && index < root.segmentWidths.length ? root.segmentWidths[index] : 0
            height: root.availableHeight
            enabled: typeof optionData !== "object" || optionData === null || optionData.enabled !== false
            autoExclusive: true
            checked: index === root.currentIndex
            text: root.optionText(optionData)
            Accessible.role: Accessible.PageTab
            Keys.onLeftPressed: root.moveSelection(index - root.visualStep)
            Keys.onRightPressed: root.moveSelection(index + root.visualStep)

            onClicked: {
                root.selected(index, optionData)
            }
        }
    }

    // The selected segment is the one orange control in the app.
    component Segment: TabButton {
        id: segment

        readonly property real requiredHeight: Math.max(0, Math.ceil(segmentLabel.contentHeight) + topPadding + bottomPadding)

        checkable: true
        hoverEnabled: AppMode.isDesktop
        focusPolicy: segment.checked ? Qt.StrongFocus : Qt.ClickFocus
        leftPadding: root.segmentPadding
        rightPadding: root.segmentPadding
        topPadding: 5
        bottomPadding: 5

        contentItem: CoreText {
            id: segmentLabel
            text: segment.text
            textStyle: segment.checked ? Theme.text.captionStrong : Theme.text.caption
            color: !segment.enabled ? Theme.color.disabledContent
                : segment.checked ? Theme.color.accentForeground : Theme.color.neutral9
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere

            Behavior on color {
                enabled: Theme.motion.animated
                ColorAnimation { duration: Theme.motion.normal }
            }
        }

        background: Rectangle {
            color: segment.checked ? Theme.color.accent
                : segment.hovered ? Theme.color.surface3
                : Theme.color.surface2
            radius: Theme.radius.s

            Behavior on color {
                enabled: Theme.motion.animated
                ColorAnimation { duration: Theme.motion.normal }
            }
        }

        FocusBorder {
            objectName: segment.objectName.length > 0 ? segment.objectName + "FocusBorder" : ""
            visible: segment.visualFocus
            targetRadius: Theme.radius.s
            z: 1
        }
    }
}
