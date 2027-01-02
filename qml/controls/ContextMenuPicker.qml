// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.


import QtQuick 2.15
import QtQuick.Layouts 1.15

Item {
    id: root

    property string title: ""
    property var model: []
    property string textRole: "text"
    property string valueRole: "value"
    property string subtitleRole: ""
    property string iconRole: ""
    property string objectNameRole: ""
    property string objectNamePrefix: ""
    property string subtitleObjectNameRole: ""
    property string subtitleObjectNamePrefix: ""
    property bool multiSelect: false
    property var selectedValues: []
    property var currentValue
    property url selectionIconSource: "image://images/check"
    property int iconSize: 18
    readonly property int selectionSize: 18
    readonly property int rowChromeWidth: 10 + Theme.space.m + Theme.space.m + selectionSize
    property int rowHeight: Theme.size.control
    property int subtitleRowHeight: 52
    readonly property alias titleItem: _title

    signal activated(var value)

    Layout.fillWidth: true
    implicitWidth: _column.implicitWidth
    implicitHeight: _column.implicitHeight

    function _rowText(item) {
        return (typeof item === 'object' && item !== null) ? item[root.textRole] : item
    }
    function _rowValue(item) {
        return (typeof item === 'object' && item !== null) ? item[root.valueRole] : item
    }
    function _rowSubtitle(item) {
        if (root.subtitleRole === "" || typeof item !== 'object' || item === null) return ""
        const v = item[root.subtitleRole]
        return v === undefined || v === null ? "" : v
    }
    function _rowIconSource(item) {
        if (root.iconRole === "" || typeof item !== 'object' || item === null) return ""
        const v = item[root.iconRole]
        return v === undefined || v === null ? "" : v
    }
    function _rowHeight(item) {
        const subtitleHeight = _rowSubtitle(item) !== "" ? subtitleRowHeight : rowHeight
        const icon = _rowIconSource(item)
        const iconHeight = icon.toString() !== "" ? iconSize + 12 : 0
        return Math.max(subtitleHeight, iconHeight)
    }
    // Column only computes implicitHeight while visible, so provide a
    // synchronous floor so closed ContextMenu popups size and stack siblings
    // before their first polish pass.
    readonly property int _minimumRowsHeight: {
        let total = 0
        for (let i = 0; i < model.length; ++i) total += _rowHeight(model[i])
        return total
    }

    function _rowObjectName(item) {
        if (root.objectNameRole === "" || typeof item !== 'object' || item === null) return ""
        const v = item[root.objectNameRole]
        return v === undefined || v === null || v === "" ? "" : root.objectNamePrefix + v
    }
    function _rowSubtitleObjectName(item) {
        if (root.subtitleObjectNameRole === "" || typeof item !== 'object' || item === null) return ""
        const v = item[root.subtitleObjectNameRole]
        return v === undefined || v === null || v === "" ? "" : root.subtitleObjectNamePrefix + v
    }

    function itemAtIndex(index) {
        return _repeater.itemAt(index)
    }

    ColumnLayout {
        id: _column
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 0

        CoreText {
            id: _title
            visible: root.title !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: Theme.space.m
            Layout.topMargin: visible ? 8 : 0
            Layout.bottomMargin: visible ? 4 : 0
            text: root.title
            horizontalAlignment: Text.AlignLeft
            textStyle: Theme.text.captionStrong
            wrap: false
            color: Theme.color.neutral6
        }

        // Keep repeated rows out of Quick Layouts; Qt 6.4 can read freed delegates.
        Column {
            id: rowsContainer
            Layout.fillWidth: true
            Layout.preferredWidth: 0
            Layout.preferredHeight: Math.max(implicitHeight, root._minimumRowsHeight)
            onVisibleChanged: if (visible) forceLayout()

            Repeater {
                id: _repeater
                model: root.model

                delegate: ContextMenuButton {
                    id: _row
                    required property int index
                    required property var modelData
                    readonly property var rowData: modelData
                    property string rowText: root._rowText(rowData)
                    property var rowValue: root._rowValue(rowData)
                    property string subtitle: root._rowSubtitle(rowData)
                    property url rowIconSource: root._rowIconSource(rowData)
                    property string subtitleObjectName: root._rowSubtitleObjectName(rowData)
                    objectName: root._rowObjectName(rowData)
                    highlightSelected: false
                    selected: root.multiSelect ? root.selectedValues.indexOf(rowValue) >= 0 : root.currentValue === rowValue
                    readonly property int _minHeight: root._rowHeight(rowData)
                    readonly property int _effectiveHeight: Math.max(_minHeight,
                        Math.ceil(textColumn.implicitHeight) + Theme.space.xs * 2)

                    Accessible.name: rowText
                    Accessible.checkable: true
                    Accessible.checked: selected

                    autoClose: false
                    text: rowText
                    width: rowsContainer.width
                    height: _effectiveHeight
                    implicitHeight: _effectiveHeight

                    onTriggered: root.activated(_row.rowValue)

                    contentItem: Item {
                        id: rowContent
                        readonly property bool hasLeadingIcon: _row.rowIconSource.toString() !== ""
                        implicitWidth: (hasLeadingIcon ? root.iconSize + Theme.space.m : 0)
                            + Math.max(rowTitleText.implicitWidth, rowSubtitleText.visible ? rowSubtitleText.implicitWidth : 0)
                            + Theme.space.m + root.selectionSize
                        implicitHeight: Math.max(
                            hasLeadingIcon ? root.iconSize : 0,
                            Math.ceil(textColumn.implicitHeight),
                            root.selectionSize)

                        Item {
                            id: leadingIconBox
                            visible: rowContent.hasLeadingIcon
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: visible && root ? root.iconSize : 0
                            height: visible && root ? root.iconSize : 0

                            Icon {
                                anchors.centerIn: parent
                                source: _row.rowIconSource
                                color: _row._highlighted ? _row._hoverColor : _row._idleColor
                                size: root.iconSize
                            }
                        }

                        Column {
                            id: textColumn
                            anchors.left: rowContent.hasLeadingIcon ? leadingIconBox.right : parent.left
                            anchors.leftMargin: rowContent.hasLeadingIcon ? Theme.space.m : 0
                            anchors.right: selectionIconBox.left
                            anchors.rightMargin: Theme.space.m
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.space.xxs

                            CoreText {
                                id: rowTitleText
                                width: textColumn.width
                                text: _row.rowText
                                horizontalAlignment: Text.AlignLeft
                                textStyle: Theme.text.menuItem
                                wrap: false
                                elide: Text.ElideRight
                                color: _row._highlighted ? _row._hoverColor : _row._idleColor
                            }

                            CoreText {
                                id: rowSubtitleText
                                objectName: _row.subtitleObjectName
                                visible: _row.subtitle !== ""
                                width: textColumn.width
                                text: _row.subtitle
                                horizontalAlignment: Text.AlignLeft
                                textStyle: Theme.text.caption
                                wrap: true
                                color: Theme.color.neutral6
                            }
                        }

                        Item {
                            id: selectionIconBox
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: root.selectionSize
                            height: root.selectionSize

                            Icon {
                                anchors.centerIn: parent
                                visible: _row.selected
                                source: root.selectionIconSource
                                color: Theme.color.neutral9
                                size: Theme.size.icon.l
                            }
                        }
                    }
                }
            }
        }
    }
}
