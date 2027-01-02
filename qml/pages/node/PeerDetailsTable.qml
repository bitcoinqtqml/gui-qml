// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import "../../controls"

// A titled or untitled card of peer detail rows. A named type keeps the
// delegate outside inline components (Qt 6.2 compiler crash) without a Loader.
FormSection {
    id: table
    required property var rows
    property bool compact: false
    readonly property bool stacked: table.compact || table.width < 460 || Theme.textScale > 1.0

    // A positioner keeps Repeater delegates out of the Qt 6.4 layout engine.
    Column {
        id: tableColumn
        Layout.fillWidth: true
        Layout.preferredHeight: implicitHeight
        spacing: 0
        Repeater {
            // Updating values must not recreate selectable text fields.
            model: table.rows.length
            delegate: Component {
                Item {
                    id: rowDelegate
                    required property int index
                    readonly property var rowData: table.rows[index]
                    readonly property real sidePadding: Theme.space.cardInset
                    readonly property real verticalPadding: 10
                    readonly property real innerWidth: Math.max(0, width - sidePadding * 2)
                    readonly property real keyColumnWidth: Math.min(150, innerWidth * 0.4)
                    readonly property real contentTop: verticalPadding
                    readonly property real contentHeightTotal: table.stacked
                        ? keyText.height + Theme.space.xxs + valueText.height
                        : Math.max(keyText.height, valueText.height)
                    width: tableColumn.width > 0 ? tableColumn.width : table.width
                    height: Math.max(48, Math.ceil(contentHeightTotal + verticalPadding * 2))

                    SelectableText {
                        id: keyText
                        objectName: "peerDetailKey_" + rowDelegate.index
                        x: rowDelegate.LayoutMirroring.enabled
                            ? rowDelegate.width - rowDelegate.sidePadding - width
                            : rowDelegate.sidePadding
                        y: table.stacked
                            ? rowDelegate.contentTop
                            : rowDelegate.contentTop + (rowDelegate.contentHeightTotal - height) / 2
                        width: table.stacked ? rowDelegate.innerWidth : rowDelegate.keyColumnWidth
                        height: Math.ceil(contentHeight)
                        activeFocusOnTab: true
                        text: rowDelegate.rowData.label
                        textStyle: Theme.text.description
                        color: Theme.color.neutral7
                    }

                    SelectableText {
                        id: valueText
                        objectName: "peerDetailValue_" + rowDelegate.index
                        readonly property real sideOffset: rowDelegate.sidePadding + rowDelegate.keyColumnWidth + Theme.space.l
                        x: table.stacked
                            ? (rowDelegate.LayoutMirroring.enabled
                                ? rowDelegate.width - rowDelegate.sidePadding - width
                                : rowDelegate.sidePadding)
                            : (rowDelegate.LayoutMirroring.enabled
                                ? rowDelegate.sidePadding
                                : sideOffset)
                        y: table.stacked
                            ? keyText.y + keyText.height + Theme.space.xxs
                            : rowDelegate.contentTop + (rowDelegate.contentHeightTotal - height) / 2
                        width: table.stacked
                            ? rowDelegate.innerWidth
                            : Math.max(0, rowDelegate.innerWidth - rowDelegate.keyColumnWidth - Theme.space.l)
                        height: Math.ceil(contentHeight)
                        activeFocusOnTab: true
                        text: rowDelegate.rowData.value
                        textStyle: rowDelegate.rowData.mono ? Theme.text.monoDescription : Theme.text.description
                        wrapMode: rowDelegate.rowData.mono ? TextEdit.WrapAnywhere : TextEdit.Wrap
                    }

                    Separator {
                        visible: rowDelegate.index < table.rows.length - 1
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: rowDelegate.sidePadding
                        anchors.rightMargin: rowDelegate.sidePadding
                    }
                }
            }
        }
    }
}
