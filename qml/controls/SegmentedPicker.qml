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

    implicitHeight: Theme.size.control
    implicitWidth: 360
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
            width: Math.max(0, (root.availableWidth - root.spacing * (root.model.length - 1)) / Math.max(1, root.model.length))
            height: root.availableHeight
            enabled: typeof optionData !== "object" || optionData === null || optionData.enabled !== false
            activeFocusOnTab: checked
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

        checkable: true
        hoverEnabled: AppMode.isDesktop
        focusPolicy: Qt.StrongFocus
        leftPadding: Theme.space.ml
        rightPadding: Theme.space.ml
        topPadding: 5
        bottomPadding: 5

        contentItem: CoreText {
            text: segment.text
            textStyle: segment.checked ? Theme.text.captionStrong : Theme.text.caption
            color: !segment.enabled ? Theme.color.disabledContent
                : segment.checked ? Theme.color.accentForeground : Theme.color.neutral9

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
