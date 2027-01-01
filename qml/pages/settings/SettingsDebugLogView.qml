// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

import "../../controls"
import "../../components"

SettingsPage {
    id: root

    objectName: "debugLogView"
    title: qsTr("Debug log")
    showBackButton: false
    maximumContentWidth: width
    contentSpacing: 20

    property bool ownsDebugLogActivity: false
    property bool followNewMessages: true
    property bool followAppend: false
    property int prependAnchorIndex: -1
    property real prependAnchorOffset: 0

    function emptyMessage() {
        if (ApplicationModels.debugLogModel.filter.length > 0) return qsTr("No log messages match this search")
        if (ApplicationModels.debugLogModel.warningsAndErrorsOnly) return qsTr("No warnings or errors in the loaded messages")
        return qsTr("No log messages")
    }

    function updateDebugLogActivity() {
        if (root.visible) {
            // A stale open failure from a previous visit is about that visit's
            // open attempt; start the page without it.
            ApplicationModels.debugLogModel.clearOpenError()
            ApplicationModels.debugLogModel.active = true
            root.ownsDebugLogActivity = true
        } else {
            if (root.ownsDebugLogActivity) ApplicationModels.debugLogModel.active = false
            root.ownsDebugLogActivity = false
        }
    }

    function scrollToTop() {
        logList.forceLayout()
        logList.positionViewAtBeginning()
        logList.contentY = logList.originY
        logList.returnToBounds()
    }

    function scrollToBottom() {
        if (!root || !logList) return
        logList.forceLayout()
        logList.positionViewAtEnd()
        logList.returnToBounds()
    }

    function restorePrependAnchor() {
        if (!root || !logList || root.prependAnchorIndex < 0) return
        logList.forceLayout()
        logList.positionViewAtIndex(root.prependAnchorIndex, ListView.Beginning)
        logList.forceLayout()
        const anchorItem = logList.itemAtIndex(root.prependAnchorIndex)
        if (anchorItem) {
            logList.contentY = anchorItem.y - root.prependAnchorOffset
            logList.returnToBounds()
        }
        root.prependAnchorIndex = -1
    }

    function firstVisibleIndex() {
        const firstY = logList.contentY
        for (let offset = 0; offset <= 48; ++offset) {
            const candidate = logList.indexAt(1, firstY + offset)
            if (candidate >= 0) return candidate
        }
        return -1
    }

    PageHeading {
        id: pageHeading
        objectName: "debugLogPageHeading"
        Layout.fillWidth: true
        description: qsTr("Live diagnostic messages from Bitcoin Core.")
    }

    RowLayout {
        id: toolsRow
        objectName: "debugLogToolsRow"
        Layout.fillWidth: true
        spacing: 16

        SearchBar {
            id: searchBar
            objectName: "debugLogSearchBar"
            fieldObjectName: "debugLogSearchField"
            searchIconObjectName: "debugLogSearchIcon"
            clearButtonObjectName: "debugLogSearchClearButton"
            Layout.fillWidth: true
            Layout.minimumWidth: 140
            Layout.maximumWidth: implicitWidth
            // Nothing to search or filter while the log cannot be read.
            // Opening the log is disabled too; the page keeps watching the
            // file and reloads it once it exists again.
            enabled: ApplicationModels.debugLogModel.logAvailable
            opacity: enabled ? 1.0 : 0.5
            text: ApplicationModels.debugLogModel.filter
            placeholderText: qsTr("Search messages")
            accessibleName: qsTr("Search debug log messages")
            onTextChanged: searchDebounce.restart()
        }

        FilterButton {
            id: messageFilterButton
            objectName: "debugLogFilterButton"
            enabled: ApplicationModels.debugLogModel.logAvailable
            active: ApplicationModels.debugLogModel.warningsAndErrorsOnly
            Accessible.name: qsTr("Filter debug log messages")
            onClicked: {
                if (messageFilterMenu.opened) {
                    messageFilterMenu.close()
                } else {
                    messageFilterMenu.open()
                }
            }
        }

        QtObject {
            readonly property ContextMenu menu: ContextMenu {
                id: messageFilterMenu
                objectName: "debugLogFilterMenu"
                parent: messageFilterButton
                x: messageFilterButton.mirrored ? 0 : messageFilterButton.width - width
                y: messageFilterButton.height + 2
                modal: true
                dim: false
                minMenuWidth: {
                    const pixelSize = filterMenuFontMetrics.font.pixelSize
                    const family = filterMenuFontMetrics.font.family
                    const weight = filterMenuFontMetrics.font.weight
                    let widest = 0
                    if (pixelSize > 0 && family.length >= 0 && weight >= 0) {
                        const items = messageFilterPicker.model || []
                        for (let i = 0; i < items.length; ++i) {
                            widest = Math.max(widest, Math.ceil(filterMenuFontMetrics.advanceWidth(String(items[i].text))))
                        }
                    }
                    return Math.max(240, widest + 72)
                }

                property FontMetrics filterMenuFontMetrics: FontMetrics {
                    font.family: Theme.text.menuItem.family
                    font.pixelSize: Theme.text.menuItem.pixelSize
                    font.weight: Theme.text.menuItem.weight
                }

                ContextMenuPicker {
                    id: messageFilterPicker
                    objectName: "debugLogMessageFilterPicker"
                    objectNameRole: "objectName"
                    currentValue: ApplicationModels.debugLogModel.warningsAndErrorsOnly
                        ? "warnings-and-errors"
                        : "all"
                    model: [
                        { text: qsTr("All messages"), value: "all", objectName: "debugLogFilterAllMessages" },
                        { text: qsTr("Warnings and errors"), value: "warnings-and-errors", objectName: "debugLogFilterWarningsAndErrors" }
                    ]
                    onActivated: function(value) {
                        ApplicationModels.debugLogModel.warningsAndErrorsOnly = value === "warnings-and-errors"
                        messageFilterMenu.close()
                    }
                }
            }
        }

        Item { Layout.fillWidth: true }

        OverflowMenuButton {
            id: logOptionsButton
            objectName: "debugLogOptionsButton"
            checked: logOptionsMenu.opened
            Accessible.name: qsTr("Debug log options")
            onClicked: {
                if (logOptionsMenu.opened) {
                    logOptionsMenu.close()
                } else {
                    logOptionsMenu.open()
                }
            }
        }

        QtObject {
            readonly property ContextMenu menu: ContextMenu {
                id: logOptionsMenu
                objectName: "debugLogOptionsMenu"
                parent: logOptionsButton
                x: logOptionsButton.mirrored ? 0 : logOptionsButton.width - width
                y: logOptionsButton.height + 2
                modal: true
                dim: false

                ContextMenuButton {
                    objectName: "debugLogOpenFileButton"
                    // Nothing to hand to another application while the log cannot
                    // be read.
                    enabled: ApplicationModels.debugLogModel.logAvailable
                    text: qsTr("Open debug.log")
                    iconSource: "image://images/export"
                    onTriggered: ApplicationModels.debugLogModel.openLogFile()
                }
            }
        }
    }

    // Clears on a later successful open, or when the page is shown again
    // (updateDebugLogActivity above). File logging being off is the user's own
    // setting rather than a failure, so it keeps the informational tint.
    ToastBanner {
        objectName: "debugLogOpenErrorBanner"
        Layout.fillWidth: true
        shown: ApplicationModels.debugLogModel.openError.length > 0
        tone: ApplicationModels.debugLogModel.fileLoggingEnabled ? ToastBanner.Error : ToastBanner.Info
        iconSource: "image://images/info-filled"
        text: ApplicationModels.debugLogModel.openError
        textObjectName: "debugLogOpenErrorText"
    }

    Shortcut {
        objectName: "debugLogFindShortcut"
        enabled: root.visible
        sequences: [StandardKey.Find]
        onActivated: {
            searchBar.focusSearch()
            searchBar.selectAll()
        }
    }

    FormSection {
        id: tableSection
        objectName: "debugLogTableSection"
        Layout.fillWidth: true
        rowSpacing: 0
        backgroundColor: Theme.color.surface1

        DebugLogTitlesHeader {
            id: titlesHeader
            objectName: "debugLogTitlesHeader"
            Layout.fillWidth: true
            // Log lines are in English, so the table reads left to right.
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: true
        }

        ListView {
            id: logList
            objectName: "debugLogListView"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(300, root.height - 298)
            clip: true
            model: ApplicationModels.debugLogModel
            spacing: 0
            cacheBuffer: 48 * 6
            reuseItems: false
            boundsBehavior: Flickable.StopAtBounds
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: true

            header: Item {
                width: logList.width
                height: ApplicationModels.debugLogModel.hasMoreLines ? 44 : 0

                NeutralButton {
                    objectName: "debugLogLoadMoreButton"
                    anchors.centerIn: parent
                    buttonSize: NeutralButton.Medium
                    visible: parent.height > 0
                    text: qsTr("Load older messages")
                    onClicked: ApplicationModels.debugLogModel.loadMore()
                }
            }
            headerPositioning: ListView.InlineHeader

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                minimumSize: 0.05
            }

            onAtYEndChanged: root.followNewMessages = atYEnd

            delegate: DebugLogItemRow {
                required property var model
                required property int index

                objectName: "debugLogItemRow_" + index
                width: logList.width
                alternate: index % 2 === 1
                timestamp: model.timestamp ?? ""
                message: model.message ?? ""
                isError: Boolean(model.isError ?? false)
                isWarning: Boolean(model.isWarning ?? false)
                typeColumnWidth: titlesHeader.typeColumnWidth
                timeColumnWidth: titlesHeader.timeColumnWidth
            }

            CoreText {
                objectName: "debugLogEmptyStateText"
                anchors.centerIn: parent
                width: Math.max(0, parent.width - 48)
                // The banner above reports a read failure, so the empty state
                // does not repeat it.
                visible: logList.count === 0 && ApplicationModels.debugLogModel.logAvailable
                text: root.emptyMessage()
                color: Theme.color.neutral7
                textStyle: Theme.text.caption
                horizontalAlignment: Text.AlignHCenter
                wrap: true
            }
        }

        Rectangle {
            id: tableFooter
            objectName: "debugLogTableFooter"
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: Theme.color.surface1
            radius: Theme.radius.card

            Rectangle {
                objectName: "debugLogTableFooterTopFill"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: parent.radius
                color: parent.color
            }

            Separator {
                objectName: "debugLogTableFooterDivider"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
            }

            NeutralButton {
                id: scrollToBottomButton
                objectName: "debugLogScrollToBottomButton"
                anchors.right: parent.right
                anchors.rightMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                buttonSize: NeutralButton.Medium
                text: qsTr("Scroll to bottom")
                enabled: logList.count > 0 && !logList.atYEnd
                onClicked: root.scrollToBottom()
            }
        }
    }

    Timer {
        id: searchDebounce
        interval: 150
        repeat: false
        onTriggered: ApplicationModels.debugLogModel.filter = searchBar.text
    }

    // Wait for ListView delegate geometry to settle after inserts/resets and
    // coalesce burst updates; child Timers die with the view on Qt 6.2.
    Timer {
        id: scrollToBottomTimer
        interval: 0
        repeat: false
        onTriggered: root.scrollToBottom()
    }

    Timer {
        id: restorePrependAnchorTimer
        interval: 0
        repeat: false
        onTriggered: root.restorePrependAnchor()
    }

    Connections {
        id: debugLogConnections
        target: ApplicationModels.debugLogModel

        function onRowsAboutToBeInserted(parent, first, last) {
            root.followAppend = first === logList.count && logList.atYEnd
            if (first === 0 && logList.count > 0) {
                logList.forceLayout()
                const anchorIndex = root.firstVisibleIndex()
                const anchorItem = anchorIndex >= 0 ? logList.itemAtIndex(anchorIndex) : null
                if (anchorItem) {
                    root.prependAnchorIndex = anchorIndex + last - first + 1
                    root.prependAnchorOffset = anchorItem.y - logList.contentY
                }
            }
        }

        function onRowsInserted(parent, first, last) {
            if (root.prependAnchorIndex >= 0 && first === 0) {
                if (restorePrependAnchorTimer) restorePrependAnchorTimer.restart()
            } else if (root.followAppend) {
                root.followAppend = false
                if (scrollToBottomTimer) scrollToBottomTimer.restart()
            }
        }

        function onModelReset() {
            if (restorePrependAnchorTimer) restorePrependAnchorTimer.stop()
            root.prependAnchorIndex = -1
            if (logList && logList.count > 0 && scrollToBottomTimer) scrollToBottomTimer.restart()
        }
    }

    Component.onCompleted: {
        root.pageHeader.objectName = "debugLogSettingsHeader"
        root.contentLayout.objectName = "debugLogContentLayout"
        root.updateDebugLogActivity()
        if (logList && logList.count > 0 && scrollToBottomTimer) scrollToBottomTimer.restart()
    }
    onVisibleChanged: root.updateDebugLogActivity()
    Component.onDestruction: {
        debugLogConnections.target = null
        if (root.ownsDebugLogActivity) ApplicationModels.debugLogModel.active = false
    }
}
