// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QtQuick.Window 2.15
import org.bitcoincore.qt 1.0
import "../../controls"
import "../../components"

Page {
    id: root
    objectName: "activityPage"
    property var wallet: null
    property bool exportSucceeded: true
    property bool ready: false
    property real bottomFeedbackInset: 0
    readonly property bool hideAmounts: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.amountsHidden : true
    readonly property int displayUnit: ApplicationModels.optionsModel ? ApplicationModels.optionsModel.displayUnit : 0
    readonly property bool activitySourceEmpty: !wallet || wallet.transactionActivityModel.count === 0
    readonly property bool typeFilterActive: activityFilterProxy.typeFilters.length > 0
    readonly property bool dateFilterActive: activityFilterProxy.dateFilter !== ActivityFilterProxyModel.DateAll
    readonly property bool amountFilterActive: activityFilterProxy.minAmount >= 0 || activityFilterProxy.maxAmount >= 0
    readonly property int activeFilterCount: Number(typeFilterActive) + Number(dateFilterActive) + Number(amountFilterActive)
    readonly property real pageSidePadding: SizeClass.isCompact(width) ? Theme.space.pageCompact : Theme.space.pageRegular
    readonly property real activityContentWidth: Math.max(0, Math.min(1100, width - pageSidePadding * 2))
    readonly property real activitySideInset: (width - activityContentWidth) / 2

    signal transactionRequested(string txid)
    signal paymentRequestRequested(string requestId)

    background: Rectangle { color: Theme.color.background }
    padding: 0
    property string activeGrouping: "month"
    Component.onCompleted: {
        activeGrouping = String(activitySettings.value("activityGrouping", "month"))
        ready = true
    }
    onWalletChanged: if (ready) {
        activityRowMenu.close()
        activityRequestMenu.close()
        exportResultPopup.close()
        activityAbandonConfirmPopup.targetTxid = ""
        activityAbandonConfirmPopup.lastRequestedTxid = ""
        activityAbandonConfirmPopup.close()
        activityAbandonErrorPopup.errorMessage = ""
        activityAbandonErrorPopup.close()
        clearFilters()
        activityFilterProxy.searchText = ""
        searchField.text = ""
        listView.scrollToTop()
    }

    function clearFilters() {
        activityFilterProxy.dateFilter = ActivityFilterProxyModel.DateAll
        activityFilterProxy.typeFilters = []
        activityFilterProxy.setAmountRange(-1, -1)
        datePopup.close()
        typePopup.close()
        amountPopup.close()
        clearFiltersMenu.close()
    }

    function countText() {
        const transactions = activityFilterProxy.transactionCount
        const requests = activityFilterProxy.requestCount
        const parts = []
        if (transactions > 0 || requests === 0)
            parts.push(transactions === 1 ? qsTr("1 transaction") : qsTr("%1 transactions").arg(transactions))
        if (requests > 0)
            parts.push(requests === 1 ? qsTr("1 payment request") : qsTr("%1 payment requests").arg(requests))
        return parts.join(" · ")
    }

    function emptyActivityTitle() {
        if (wallet && wallet.transactionActivityModel.loadError) return qsTr("Activity could not be loaded")
        if (activitySourceEmpty && wallet && wallet.transactionActivityModel.loading) return qsTr("Loading wallet activity…")
        if (activitySourceEmpty)
            return ApplicationModels.nodeModel.blockSyncActive ? qsTr("Syncing wallet activity…") : qsTr("No activity yet")
        return qsTr("No activity matches your filters.")
    }
    function emptyActivityDescription() {
        if (wallet && wallet.transactionActivityModel.loadError) return wallet.transactionActivityModel.loadError
        if (activitySourceEmpty && wallet && wallet.transactionActivityModel.loading) return ""
        if (activitySourceEmpty)
            return ApplicationModels.nodeModel.blockSyncActive ? qsTr("Transactions may appear as your wallet catches up.")
                : qsTr("Your transactions and payment requests will appear here.")
        return qsTr("Try changing your search, date, type, or amount filters.")
    }
    function exportResultTitle() { return exportSucceeded ? qsTr("Export complete") : qsTr("Export failed") }
    function exportResultDescription() {
        return exportSucceeded ? qsTr("Your Activity CSV has been saved.")
            : qsTr("The Activity CSV could not be saved. Check the file path and try again.")
    }

    // Folder of the last accepted export, so the next one starts there.
    property url exportFolder: FilePaths.homeFolderUrl

    function defaultExportFileUrl() {
        const stamp = Qt.formatDateTime(new Date(), "yyyy-MM-dd-HHmm")
        return FilePaths.fileUrlInFolder(root.exportFolder, "activity-" + stamp + ".csv")
    }

    // A filter popup aligns to its button's trailing edge, but a wide popup
    // on a button near the leading edge (the date preset menu, sized for the
    // calendar) would spill past the page. Clamp x so the popup stays
    // within the page horizontally instead of overflowing the list area.
    // Callers assign this from onAboutToShow rather than binding x to
    // it: mapToItem is not dependency-tracked, so a binding would keep
    // a clamp computed from stale geometry.
    function filterPopupX(button, popup) {
        const anchorX = button.mapToItem(root, 0, 0).x
        const trailingAligned = button.mirrored ? 0 : button.width - popup.width
        const minX = -anchorX
        const maxX = root.width - popup.width - anchorX
        return Math.max(minX, Math.min(trailingAligned, maxX))
    }

    // A QDate read back from the model reaches QML as a JS Date at UTC
    // midnight; rebuild it at local midnight on the same calendar day so
    // seeding the calendar does not read it a day early west of UTC (the
    // read-side mirror of the Apply path, which hands the model ISO
    // strings for the same reason).
    function modelDateToLocal(date) {
        return (date && !isNaN(date.getTime()))
            ? new Date(date.getUTCFullYear(), date.getUTCMonth(), date.getUTCDate(), 12, 0, 0)
            : null
    }

    function toggleActivityType(value) {
        const selected = Array.from(activityFilterProxy.typeFilters)
        const index = selected.indexOf(value)
        if (index < 0) selected.push(value)
        else selected.splice(index, 1)
        activityFilterProxy.typeFilters = selected
    }

    function applyAmountRange() {
        const lower = Math.round(amountSlider.lowerValue)
        const upper = Math.round(amountSlider.upperValue)
        if (lower === 0 && upper === activityFilterProxy.availableMaxAmount)
            activityFilterProxy.setAmountRange(-1, -1)
        else activityFilterProxy.setAmountRange(lower, upper)
    }

    ActivityFilterProxyModel {
        id: activityFilterProxy
        objectName: "activityFilterProxyModel"
        onExportFinished: function(success) {
            root.exportSucceeded = success
            exportResultPopup.open()
        }
        sourceModel: root.wallet ? root.wallet.transactionActivityModel : null
        displayUnit: ApplicationModels.optionsModel.displayUnit
        groupBy: root.activeGrouping === "day" ? ActivityFilterProxyModel.Day : ActivityFilterProxyModel.Month
    }
    BitcoinAmount {
        id: lowerAmountFormatter
        unit: ApplicationModels.optionsModel.displayUnit
        satoshi: Math.round(amountSlider.lowerValue)
    }
    BitcoinAmount {
        id: upperAmountFormatter
        unit: ApplicationModels.optionsModel.displayUnit
        satoshi: Math.round(amountSlider.upperValue)
    }
    AppSettings {
        id: activitySettings
        property string activityDisplayDensity: "comfortable"
    }
    AppFileDialog {
        id: exportDialog
        objectName: "activityExportDialog"
        //: Title of the file save dialog opened by the Export CSV entry in the Activity page's overflow menu.
        //: The dialog writes the list of transactions currently shown in Activity to a CSV file.
        title: qsTr("Export activity to CSV")
        defaultSuffix: "csv"
        fileMode: AppFileDialog.SaveFile
        currentFolder: root.exportFolder
        currentFile: root.defaultExportFileUrl()
        nameFilters: [qsTr("Comma separated file (*.csv)")]
        onAccepted: {
            const folder = FilePaths.folderUrlOfFile(exportDialog.selectedFile)
            if (folder.toString().length > 0) root.exportFolder = folder
            activityFilterProxy.exportCsv(exportDialog.selectedFile.toString())
        }
    }
    TextField {
        id: automationExportPathField
        objectName: "activityExportPathField"
        visible: false
    }
    Shortcut {
        sequences: [StandardKey.Find]
        enabled: root.visible
        onActivated: searchField.focusSearch()
    }

    ColumnLayout {
        id: content
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 28
        anchors.bottomMargin: 16
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: root.activitySideInset
            Layout.rightMargin: root.activitySideInset
            Layout.bottomMargin: 28
            spacing: 16
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                CoreText {
                    Layout.fillWidth: true
                    text: qsTr("Activity")
                    textStyle: Theme.text.headline
                    horizontalAlignment: Text.AlignLeft
                }
                CoreText {
                    Layout.fillWidth: true
                    text: qsTr("Your wallet’s payments and transactions")
                    textStyle: Theme.text.description
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                }
                CoreText {
                    visible: SizeClass.isCompact(root.width)
                    Layout.fillWidth: true
                    text: root.countText()
                    textStyle: Theme.text.caption
                    color: Theme.color.neutral7
                    horizontalAlignment: Text.AlignLeft
                }
            }
            CoreText {
                objectName: "activityCount"
                visible: !SizeClass.isCompact(root.width)
                Layout.alignment: Qt.AlignVCenter
                text: root.countText()
                textStyle: Theme.text.caption
                color: Theme.color.neutral7
            }
        }

        HistoryRecoveryBanner {
            objectName: "activityHistoryRecoveryBanner"
            wallet: root.wallet
            Layout.fillWidth: true
            Layout.leftMargin: root.activitySideInset
            Layout.rightMargin: root.activitySideInset
            Layout.bottomMargin: 20
            titleObjectName: "activityHistoryRecoveryTitle"
            messageObjectName: "activityHistoryRecoveryMessage"
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: root.activitySideInset
            Layout.rightMargin: root.activitySideInset
            Layout.bottomMargin: 12
            spacing: 12
            SearchBar {
                id: searchField
                objectName: "activitySearchBar"
                fieldObjectName: "activitySearchField"
                clearButtonObjectName: "activityClearSearchButton"
                searchIconObjectName: "activitySearchIcon"
                Layout.fillWidth: true
                placeholderText: root.width < 560 ? qsTr("Search activity") : qsTr("Search notes, addresses or transaction IDs")
                accessibleName: qsTr("Search activity")
                text: activityFilterProxy.searchText
                onTextChanged: activityFilterProxy.searchText = text
            }
            OverflowMenuButton {
                id: moreButton
                objectName: "activityMoreButton"
                checked: moreMenu.opened
                onClicked: moreMenu.opened ? moreMenu.close() : moreMenu.open()

                HoverToolTip {
                    objectName: "activityMoreButtonTooltip"
                    y: moreButton.height + Theme.space.m
                    visible: moreButton.hovered && !moreMenu.opened
                    text: moreButton.Accessible.name
                }
            }
        }

        Flow {
            id: filters
            objectName: "activityFilters"
            Layout.fillWidth: true
            Layout.leftMargin: root.activitySideInset
            Layout.rightMargin: root.activitySideInset
            Layout.preferredHeight: childrenRect.height
            Layout.bottomMargin: 24
            spacing: 12
            Item {
                id: activeFiltersSlot
                property real reveal: root.activeFilterCount > 0 ? 1 : 0
                property int displayedCount: root.activeFilterCount
                // Retain the last count while the button animates out.
                Connections {
                    target: root
                    function onActiveFilterCountChanged() {
                        if (root.activeFilterCount > 0) activeFiltersSlot.displayedCount = root.activeFilterCount
                    }
                }
                visible: reveal > 0
                width: Math.max(0, (activeFiltersButton.implicitWidth + filters.spacing) * reveal - filters.spacing)
                height: activeFiltersButton.height
                Behavior on reveal {
                    enabled: !Theme.motion.reduced
                    NumberAnimation { duration: Theme.motion.moderate; easing.type: Theme.motion.easing.move }
                }
                FilterButton {
                    id: activeFiltersButton
                    objectName: "activityActiveFiltersButton"
                    enabled: root.activeFilterCount > 0
                    opacity: activeFiltersSlot.reveal
                    scale: 0.8 + 0.2 * activeFiltersSlot.reveal
                    transformOrigin: mirrored ? Item.Right : Item.Left
                    active: true
                    count: activeFiltersSlot.displayedCount
                    size: typeFilterButton.height
                    iconSize: 20
                    text: count === 1 ? qsTr("1 active filter") : qsTr("%1 active filters").arg(count)
                    onClicked: clearFiltersMenu.opened ? clearFiltersMenu.close() : clearFiltersMenu.open()

                    HoverToolTip {
                        objectName: "activityActiveFiltersButtonTooltip"
                        y: activeFiltersButton.height + Theme.space.m
                        visible: activeFiltersButton.hovered && !clearFiltersMenu.opened
                        text: activeFiltersButton.Accessible.name
                    }
                }
            }
            DropdownButton {
                id: typeFilterButton
                objectName: "activityTypeFilterButton"
                text: qsTr("Activity")
                active: root.typeFilterActive
                opened: typePopup.visible
                onClicked: typePopup.opened ? typePopup.close() : typePopup.open()
            }
            DropdownButton {
                id: dateFilterButton
                objectName: "activityDateFilterButton"
                text: qsTr("Date")
                active: root.dateFilterActive
                opened: datePopup.visible
                onClicked: datePopup.opened ? datePopup.close() : datePopup.open()
            }
            DropdownButton {
                id: amountFilterButton
                objectName: "activityAmountFilterButton"
                text: qsTr("Amount")
                active: root.amountFilterActive
                opened: amountPopup.visible
                onClicked: amountPopup.opened ? amountPopup.close() : amountPopup.open()
            }

        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.bottomMargin: root.bottomFeedbackInset

            ListView {
                id: listView
                objectName: "activityListView"
                function ensureFocusedItemVisible() {
                    const window = root.Window.window
                    const item = window ? window.activeFocusItem : null
                    let ancestor = item
                    while (ancestor && ancestor !== listView.contentItem) ancestor = ancestor.parent
                    if (!ancestor) return
                    const position = item.mapToItem(listView, 0, 0)
                    const margin = Theme.space.m
                    let y = listView.contentY
                    if (position.y < margin) y += position.y - margin
                    else if (position.y + item.height > listView.height - margin)
                        y += position.y + item.height - listView.height + margin
                    listView.contentY = Math.max(listView.originY,
                        Math.min(y, listView.originY + listView.contentHeight - listView.height))
                }
                Timer {
                    id: focusScrollTimer
                    interval: 0
                    onTriggered: listView.ensureFocusedItemVisible()
                }
                Connections {
                    id: windowFocusConnections
                    target: root.visible ? root.Window.window : null
                    function onActiveFocusItemChanged() {
                        if (focusScrollTimer) focusScrollTimer.restart()
                    }
                }
                property bool savedAtTop: true
                property real savedScrollOffset: 0
                property real lastOriginY: 0
                property bool restoringScroll: false
                property bool pendingScrollRestore: false
                // Model resets and layout changes leave ListView contentHeight/originY
                // stale until delegates polish, so deferred restoration runs on the
                // next event-loop tick after layout settles.
                Timer {
                    id: scrollRestoreTimer
                    interval: 0
                    onTriggered: {
                        if (listView.pendingScrollRestore) {
                            listView.restoreScrollPosition(true)
                        }
                    }
                }
                function userScrolling() {
                    return listView.dragging || listView.flicking || listView.moving
                }
                function saveScrollPosition() {
                    listView.savedAtTop = listView.atYBeginning
                    listView.savedScrollOffset = Math.max(0, listView.contentY - listView.originY)
                }
                function beginModelUpdate() {
                    if (listView.userScrolling()) {
                        scrollRestoreTimer.stop()
                        listView.pendingScrollRestore = false
                        return
                    }
                    if (!listView.pendingScrollRestore) {
                        listView.saveScrollPosition()
                    }
                    listView.pendingScrollRestore = true
                }
                function restoreScrollPosition(clearPending) {
                    if (listView.userScrolling()) {
                        scrollRestoreTimer.stop()
                        listView.pendingScrollRestore = false
                        listView.saveScrollPosition()
                        return
                    }
                    listView.restoringScroll = true
                    try {
                        if (!listView.savedAtTop && listView.count > 0 && listView.contentHeight <= 0
                            && listView.width > 0 && listView.height > 0) {
                            listView.forceLayout()
                        }
                        const maxY = Math.max(listView.originY, listView.originY + listView.contentHeight - listView.height)
                        listView.contentY = listView.savedAtTop
                            ? listView.originY
                            : Math.max(listView.originY, Math.min(listView.originY + listView.savedScrollOffset, maxY))
                    } finally {
                        listView.restoringScroll = false
                        if (clearPending) listView.pendingScrollRestore = false
                    }
                }
                function scrollToTop() {
                    scrollRestoreTimer.stop()
                    listView.pendingScrollRestore = false
                    listView.savedAtTop = true
                    listView.savedScrollOffset = 0
                    listView.restoringScroll = true
                    try {
                        listView.positionViewAtBeginning()
                        listView.contentY = listView.originY
                        listView.lastOriginY = listView.originY
                    } finally {
                        listView.restoringScroll = false
                    }
                }
                Connections {
                    target: activityFilterProxy
                    function onLayoutAboutToBeChanged() { listView.beginModelUpdate() }
                    function onLayoutChanged() {
                        if (listView.pendingScrollRestore) scrollRestoreTimer.restart()
                    }
                    // Ordinary insertions while scrolled down are handled by ListView;
                    // only pin back to originY when the user was already at the top.
                    function onRowsAboutToBeInserted() {
                        if (listView.atYBeginning) listView.beginModelUpdate()
                    }
                    function onRowsInserted() {
                        if (listView.pendingScrollRestore) scrollRestoreTimer.restart()
                    }
                    function onModelAboutToBeReset() { listView.beginModelUpdate() }
                    function onModelReset() {
                        if (listView.pendingScrollRestore) scrollRestoreTimer.restart()
                    }
                }
                Component.onCompleted: {
                    lastOriginY = originY
                    if (savedAtTop) restoreScrollPosition(false)
                }
                // Initial population with section headers shifts originY negatively after
                // completion without emitting modelReset/rowsInserted. Track lastOriginY so
                // top pinning follows that shift only when contentY was still at the prior
                // origin (or a model-update restore is pending), not when a scrollbar or
                // contentY jump moves away from top before contentYChanged clears savedAtTop.
                onOriginYChanged: {
                    const wasAtPreviousOrigin = Math.abs(contentY - lastOriginY) < 1
                    lastOriginY = originY
                    if (savedAtTop && (wasAtPreviousOrigin || pendingScrollRestore) && !restoringScroll) {
                        restoreScrollPosition(false)
                    }
                }
                onContentYChanged: {
                    if (!restoringScroll && !pendingScrollRestore) {
                        saveScrollPosition()
                    }
                }
                onMovementStarted: {
                    scrollRestoreTimer.stop()
                    pendingScrollRestore = false
                    saveScrollPosition()
                }
                onMovementEnded: saveScrollPosition()
                anchors.fill: parent
                clip: true
                model: activityFilterProxy
                reuseItems: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                section.property: "sectionLabel"
                section.criteria: ViewSection.FullString
                section.delegate: Item {
                    id: sectionHeader
                    required property string section
                    readonly property bool isPending: section === qsTranslate("ActivityFilterProxyModel", "Pending")
                    width: listView.width
                    height: Math.max(56, sectionHeaderRow.implicitHeight + Theme.space.xxl)
                    RowLayout {
                        id: sectionHeaderRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: root.activitySideInset + Theme.space.xs
                        anchors.rightMargin: root.activitySideInset + Theme.space.xs
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 12
                        spacing: 12
                        CoreText {
                            objectName: "activitySectionTitle"
                            Layout.fillWidth: true
                            text: sectionHeader.section
                            textStyle: Theme.text.subheading
                            horizontalAlignment: Text.AlignLeft
                        }
                        BitcoinAmountDisplayLabel {
                            objectName: sectionHeader.isPending ? "activityPendingBalance" : ""
                            amountHidden: root.hideAmounts
                            displayUnit: root.displayUnit
                            visible: sectionHeader.isPending && activityFilterProxy.pendingBalanceSat !== 0
                            text: visible ? activityFilterProxy.pendingBalance : ""
                            textStyle: Theme.text.amountDescription
                            color: !visible ? Theme.color.neutral7 : activityFilterProxy.pendingBalanceSat > 0 ? Theme.color.txIncoming
                                : activityFilterProxy.pendingBalanceSat < 0 ? Theme.color.neutral9 : Theme.color.neutral7
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                }
                delegate: Item {
                    id: activityDelegate
                    required property var model
                    property bool pooled: false
                    ListView.onPooled: pooled = true
                    ListView.onReused: pooled = false
                    width: listView.width
                    height: activityRow.implicitHeight
                    ActivityRow {
                        id: activityRow
                        visible: !activityDelegate.pooled
                        pooled: activityDelegate.pooled
                        isCompact: activitySettings.activityDisplayDensity === "compact"
                        amountHidden: root.hideAmounts
                        displayUnit: root.displayUnit
                        x: root.activitySideInset
                        width: root.activityContentWidth
                        activityId: activityDelegate.model.activityId
                        txid: activityDelegate.model.txid
                        requestId: activityDelegate.model.requestId
                        label: activityDelegate.model.label
                        address: activityDelegate.model.address
                        amount: activityDelegate.model.amount
                        netAmountSat: activityDelegate.model.netAmountSat
                        dateTimeLabel: activityDelegate.model.dateTimeLabel
                        activityType: activityDelegate.model.activityType
                        status: activityDelegate.model.status
                        depth: activityDelegate.model.depth
                        blocksToMaturity: activityDelegate.model.blocksToMaturity
                        statusKnown: activityDelegate.model.statusKnown
                        isInactive: activityDelegate.model.isInactive
                        isPendingRequest: activityDelegate.model.isPendingRequest
                        replacedByTxid: activityDelegate.model.replacedByTxid
                        hasPaymentRequest: activityDelegate.model.hasPaymentRequest
                        actions: activityDelegate.pooled ? [] : activityDelegate.model.previewActions
                        actionCount: activityDelegate.pooled ? 0 : activityDelegate.model.actionCount
                        firstInSection: activityDelegate.ListView.section !== activityDelegate.ListView.previousSection
                        lastInSection: activityDelegate.ListView.section !== activityDelegate.ListView.nextSection
                        onContextMenuRequested: function(x, y) {
                            const menu = activityRow.isPendingRequest ? activityRequestMenu : activityRowMenu
                            const point = activityRow.mapToItem(menu.parent, x, y)
                            if (activityRow.isPendingRequest) {
                                activityRequestMenu.requestId = activityRow.requestId
                            } else {
                                activityRowMenu.txid = activityRow.txid
                                activityRowMenu.canRebroadcast = root.wallet !== null
                                    && root.wallet.transactionActivityModel.canRebroadcastTransaction(activityRow.txid)
                                activityRowMenu.canAbandon = root.wallet !== null
                                    && root.wallet.transactionActivityModel.canAbandonTransaction(activityRow.txid)
                            }
                            menu.x = activityRow.LayoutMirroring.enabled ? point.x - menu.width : point.x
                            menu.y = point.y
                            menu.open()
                        }
                        onActivated: function(txid, requestId, isRequest) {
                            if (isRequest) root.paymentRequestRequested(requestId)
                            else root.transactionRequested(txid)
                        }
                    }
                }
            }

            ColumnLayout {
                objectName: "activityEmptyState"
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: 64
                width: Math.min(root.activityContentWidth, 440)
                visible: ApplicationModels.walletManager.initialized && activityFilterProxy.count === 0
                spacing: 10
                CoreText {
                    objectName: "activityEmptyStateTitle"
                    Layout.fillWidth: true
                    text: root.emptyActivityTitle()
                    textStyle: Theme.text.heading
                }
                CoreText {
                    objectName: "activityEmptyStateDescription"
                    Layout.fillWidth: true
                    text: root.emptyActivityDescription()
                    textStyle: Theme.text.description
                    color: Theme.color.neutral7
                }
                NeutralButton {
                    objectName: "activityRetryButton"
                    surfaceLevel: 0
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.wallet && !!root.wallet.transactionActivityModel.loadError
                    text: qsTr("Try again")
                    onClicked: root.wallet.transactionActivityModel.reload()
                }
            }

            Column {
                visible: !ApplicationModels.walletManager.initialized
                anchors.top: parent.top
                anchors.topMargin: 28
                x: root.activitySideInset
                width: root.activityContentWidth
                spacing: 12
                Repeater {
                    model: 3
                    Skeleton { width: parent.width; height: 88 }
                }
            }
        }
    }

    function syncOpenRowMenu() {
        if (!activityRowMenu.visible || !root.wallet || activityRowMenu.txid.length === 0) return
        const model = root.wallet.transactionActivityModel
        if (!model.hasTransaction(activityRowMenu.txid)) {
            activityRowMenu.close()
            return
        }
        activityRowMenu.canRebroadcast = model.canRebroadcastTransaction(activityRowMenu.txid)
        activityRowMenu.canAbandon = model.canAbandonTransaction(activityRowMenu.txid)
    }

    Connections {
        // Observe activity updates while the row context menu is opening or open.
        target: activityRowMenu.visible && root.wallet ? root.wallet.transactionActivityModel : null
        function onDataChanged() { root.syncOpenRowMenu() }
        function onModelReset() { root.syncOpenRowMenu() }
        function onRowsRemoved() { root.syncOpenRowMenu() }
    }

    TransactionActionsMenu {
        id: activityRowMenu
        objectName: "activityRowContextMenu"
        backgroundColor: Theme.color.surface2
        parent: Overlay.overlay
        itemObjectNamePrefix: "activity"
        rebroadcastPending: root.wallet !== null
            && txid.length > 0
            && root.wallet.pendingRebroadcastTxids.indexOf(txid) >= 0
        abandonPending: root.wallet !== null
            && txid.length > 0
            && root.wallet.pendingAbandonTxids.indexOf(txid) >= 0
        rawTransaction: function(txid) {
            return root.wallet ? root.wallet.transactionActivityModel.rawTransaction(txid) : ""
        }
        onExplorerLinkRequested: function(url) { explorerLinkPopup.openLink(url) }
        onRebroadcastRequested: function(txid) {
            if (root.wallet && txid.length > 0) root.wallet.rebroadcastTransaction(txid)
        }
        onAbandonRequested: function(txid) {
            if (!root.wallet || txid.length === 0) return
            activityAbandonConfirmPopup.targetTxid = txid
            activityAbandonConfirmPopup.open()
        }
    }

    Connections {
        target: root.wallet
        ignoreUnknownSignals: true
        function onTransactionAbandonFinished(txid, error) {
            if (txid !== activityAbandonConfirmPopup.lastRequestedTxid) return
            activityAbandonConfirmPopup.lastRequestedTxid = ""
            if (error && error.length > 0) {
                activityAbandonErrorPopup.errorMessage = error
                activityAbandonErrorPopup.open()
            }
        }
    }

    AlertPopup {
        id: activityAbandonConfirmPopup
        objectName: "activityAbandonTransactionConfirmPopup"
        parent: Overlay.overlay
        tone: AlertPopup.Warning
        confirmOnReturn: false
        property string targetTxid: ""
        property string lastRequestedTxid: ""
        //: Confirmation dialog title before abandoning an unconfirmed transaction.
        title: qsTr("Abandon transaction?")
        //: Explanation of what abandoning an unconfirmed transaction does in the local wallet.
        message: qsTr("This marks the unconfirmed transaction as abandoned in your wallet so its inputs can be spent again. It does not cancel a transaction that is still on the network.")

        AlertAction {
            //: Dismiss button in the abandon-transaction confirmation dialog.
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "activityAbandonTransactionCancelButton"
        }
        AlertAction {
            //: Destructive confirm button in the abandon-transaction dialog.
            text: qsTr("Abandon transaction")
            role: AlertAction.Destructive
            buttonObjectName: "activityAbandonTransactionConfirmButton"
            onTriggered: {
                if (root.wallet && activityAbandonConfirmPopup.targetTxid.length > 0) {
                    activityAbandonConfirmPopup.lastRequestedTxid = activityAbandonConfirmPopup.targetTxid
                    root.wallet.abandonTransaction(activityAbandonConfirmPopup.targetTxid)
                }
            }
        }
    }

    AlertPopup {
        id: activityAbandonErrorPopup
        objectName: "activityAbandonTransactionErrorPopup"
        parent: Overlay.overlay
        tone: AlertPopup.Error
        property string errorMessage: ""
        //: Error dialog title shown when abandoning a transaction from Activity fails.
        title: qsTr("Could not abandon transaction")
        message: errorMessage
        AlertAction {
            //: Dismiss button for the abandon-transaction error dialog.
            text: qsTr("OK")
            role: AlertAction.Cancel
        }
    }

    PaymentRequestActionsMenu {
        id: activityRequestMenu
        objectName: "activityRequestContextMenu"
        property string requestId: ""
        backgroundColor: Theme.color.surface2
        parent: Overlay.overlay
        showsCopyRequest: true
        copyRequestEnabled: !!root.wallet && !root.wallet.receiveRequestReconciliationPending
        copyRequestObjectName: "activityCopyPaymentRequest"
        deleteObjectName: "activityDeletePaymentRequest"
        onCopyRequestRequested: {
            const uri = root.wallet ? root.wallet.transactionActivityModel.paymentRequestUri(activityRequestMenu.requestId) : ""
            if (uri.length === 0) return
            Clipboard.setText(uri)
        }
        onDeleteRequested: deleteRequestConfirmation.confirmDelete(root.wallet, activityRequestMenu.requestId)
    }

    // The explorer receives the transaction ID, so opening it is confirmed.
    ExternalPopup {
        id: explorerLinkPopup
        objectName: "activityExplorerLinkPopup"
    }

    PaymentRequestDeleteConfirmation {
        id: deleteRequestConfirmation
        objectName: "activityDeletePaymentRequestConfirmation"
    }

    ContextMenu {
        id: moreMenu
        objectName: "activityMoreMenu"
        parent: moreButton
        y: moreButton.height + 2
        minMenuWidth: 232
        title: qsTr("Group by")
        modal: true
        dim: false
        onAboutToShow: x = root.filterPopupX(moreButton, moreMenu)
        ContextMenuPicker {
            objectNameRole: "objectName"
            currentValue: root.activeGrouping
            model: [
                { text: qsTr("Month"), value: "month", objectName: "activityGroupMonth" },
                { text: qsTr("Day"), value: "day", objectName: "activityGroupDay" }
            ]
            onActivated: function(value) {
                root.activeGrouping = value
                activitySettings.setValue("activityGrouping", value)
                activitySettings.sync()
                moreMenu.close()
                listView.scrollToTop()
            }
        }
        ContextMenuDivider {}
        ContextMenuPicker {
            title: qsTr("Display")
            objectName: "activityDisplayPicker"
            objectNameRole: "objectName"
            currentValue: activitySettings.activityDisplayDensity
            model: [
                { text: qsTr("Comfortable"), value: "comfortable", objectName: "activityDisplayComfortable" },
                { text: qsTr("Compact"), value: "compact", objectName: "activityDisplayCompact" }
            ]
            onActivated: function(value) {
                activitySettings.activityDisplayDensity = value
                moreMenu.close()
            }
        }
        ContextMenuDivider {}
        ContextMenuButton {
            objectName: "activityExportButton"
            enabled: !activityFilterProxy.exportPending
            text: qsTr("Export CSV…")
            iconSource: "qrc:/icons/export"
            onTriggered: {
                if (automationExportPathField.text.length > 0) {
                    const path = automationExportPathField.text
                    automationExportPathField.text = ""
                    activityFilterProxy.exportCsv(path)
                } else {
                    exportDialog.currentFile = root.defaultExportFileUrl()
                    exportDialog.open()
                }
            }
        }
    }

    AlertPopup {
        id: exportResultPopup
        objectName: "activityExportResultPopup"
        parent: Overlay.overlay
        tone: root.exportSucceeded ? AlertPopup.Success : AlertPopup.Error
        iconSource: root.exportSucceeded ? "qrc:/icons/check" : "qrc:/icons/cross"
        title: root.exportResultTitle()
        titleObjectName: "activityExportResultTitle"
        message: root.exportResultDescription()
        messageObjectName: "activityExportResultDescription"

        AlertAction {
            text: qsTr("Close")
            buttonObjectName: "activityExportResultCloseButton"
        }
    }

    ContextMenu {
        id: datePopup
        objectName: "activityDateFilterPopup"
        parent: dateFilterButton
        y: datePopup.parent.height + 2
        minMenuWidth: 280
        modal: true
        dim: false

        property bool dateCustomExpanded: false

        // Seed before the popup becomes visible, not from onOpened:
        // onOpened only fires once the enter transition finishes, so a
        // click landing during the animation (a fast user, or the test
        // bridge) would be undone by the late re-seed.
        onAboutToShow: {
            x = root.filterPopupX(dateFilterButton, datePopup)
            calendar.refreshToday()
            var applied = activityFilterProxy.dateFilter === ActivityFilterProxyModel.CustomRange
            datePopup.dateCustomExpanded = applied
            // Only seed the draft from an applied range; otherwise start
            // clean, so a reset or a discarded selection does not reappear.
            if (applied) {
                calendar.seed(root.modelDateToLocal(activityFilterProxy.rangeStart),
                              root.modelDateToLocal(activityFilterProxy.rangeEnd))
            } else {
                calendar.seed(null, null)
            }
        }

        onClosed: {
            // Restore the pane to match the applied filter on close, so a
            // reopen shows the right pane from the first frame instead of
            // flashing the calendar before it collapses back to presets.
            datePopup.dateCustomExpanded =
                activityFilterProxy.dateFilter === ActivityFilterProxyModel.CustomRange
        }

        ContextMenuPicker {
            // Hidden while picking a custom range so the popup shows the
            // calendar instead of presets plus calendar (which overflows).
            visible: !datePopup.dateCustomExpanded
            objectNameRole: "objectName"
            currentValue: activityFilterProxy.dateFilter
            model: [
                { text: qsTr("Today"),        value: ActivityFilterProxyModel.Today,       objectName: "activityDateToday" },
                { text: qsTr("This week"),    value: ActivityFilterProxyModel.ThisWeek,    objectName: "activityDateThisWeek" },
                { text: qsTr("This month"),   value: ActivityFilterProxyModel.ThisMonth,   objectName: "activityDateThisMonth" },
                { text: qsTr("This year"),    value: ActivityFilterProxyModel.ThisYear,    objectName: "activityDateThisYear" }
            ]
            onActivated: function(value) {
                activityFilterProxy.dateFilter = value
                datePopup.dateCustomExpanded = false
                datePopup.close()
            }
        }

        ContextMenuDivider { visible: !datePopup.dateCustomExpanded }
        ContextMenuPicker {
            visible: !datePopup.dateCustomExpanded
            objectNameRole: "objectName"
            currentValue: activityFilterProxy.dateFilter
            model: [{ text: qsTr("Custom range"), value: ActivityFilterProxyModel.CustomRange, objectName: "activityDateCustomRange" }]
            onActivated: datePopup.dateCustomExpanded = true
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.bottomMargin: 6
            spacing: 8
            visible: datePopup.dateCustomExpanded

            // Return to the preset list.
            ItemDelegate {
                id: presetsBackButton
                objectName: "activityDatePresetsBack"
                Layout.fillWidth: true
                implicitHeight: 30
                padding: 0
                focusPolicy: Qt.StrongFocus
                background: Item {
                    FocusBorder {
                        visible: presetsBackButton.visualFocus
                        topMargin: 0
                        bottomMargin: 0
                        leftMargin: -4
                        rightMargin: -4
                        borderRadius: 5
                    }
                }
                //: Accessibility label for the control that leaves the custom date range calendar and returns to the date presets.
                Accessible.name: qsTr("Back to date presets")
                Accessible.role: Accessible.Button
                contentItem: RowLayout {
                    spacing: 4
                    Icon {
                        source: "image://images/caret-left"
                        color: Theme.color.accentText
                        size: 14
                    }
                    CoreText {
                        Layout.fillWidth: true
                        //: Activity custom date range: link back to the list of date presets.
                        text: qsTr("Presets")
                        color: Theme.color.accentText
                        textStyle: Theme.text.captionStrong
                        horizontalAlignment: Text.AlignLeft
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                onClicked: datePopup.dateCustomExpanded = false
            }

            Separator { Layout.fillWidth: true }

            ActivityCalendar {
                id: calendar
                objectName: "activityCalendar"
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2

                LinkButton {
                    objectName: "activityDateRangeReset"
                    //: Button that clears the Activity custom date range.
                    text: qsTr("Reset")
                    textStyle: Theme.text.menuItemStrong
                    // Nothing to reset until a date has been picked.
                    enabled: calendar.hasSelection
                    textColor: !enabled ? Theme.color.disabledContent
                        : down || hovered ? Theme.color.neutral9 : Theme.color.neutral7
                    // Clear the picked dates and drop the applied filter,
                    // but stay in the calendar so a new range can be picked.
                    onClicked: {
                        calendar.reset()
                        activityFilterProxy.dateFilter = ActivityFilterProxyModel.DateAll
                    }
                }

                Item { Layout.fillWidth: true }

                LinkButton {
                    objectName: "activityDateRangeApply"
                    //: Button that applies the picked Activity custom date range.
                    text: qsTr("Apply")
                    textStyle: Theme.text.menuItemStrong
                    enabled: calendar.valid
                    // Pass ISO strings rather than the Dates: a JS Date
                    // converted straight to QDate can shift a day across
                    // time zones. applyCustomRange selects the custom
                    // date filter along with the range.
                    onClicked: {
                        activityFilterProxy.applyCustomRange(calendar.startIso, calendar.endIso)
                        datePopup.close()
                    }
                }
            }
        }
    }

    ContextMenu {
        id: typePopup
        objectName: "activityTypeFilterPopup"
        parent: typeFilterButton
        y: typePopup.parent.height + 2
        modal: true
        dim: false

        onAboutToShow: x = root.filterPopupX(typeFilterButton, typePopup)

        ContextMenuPicker {
            objectNameRole: "objectName"
            currentValue: root.typeFilterActive ? -1 : ActivityFilterProxyModel.TypeAll
            model: [{ text: qsTr("All activity"), value: ActivityFilterProxyModel.TypeAll, objectName: "activityTypeAll" }]
            onActivated: activityFilterProxy.typeFilters = []
        }
        ContextMenuDivider {}
        ContextMenuPicker {
            objectNameRole: "objectName"
            multiSelect: true
            selectedValues: activityFilterProxy.typeFilters
            model: [
                { text: qsTr("Received"),         value: ActivityFilterProxyModel.Received,       objectName: "activityTypeReceived" },
                { text: qsTr("Sent"),             value: ActivityFilterProxyModel.Sent,           objectName: "activityTypeSent" },
                { text: qsTr("Sent to yourself"), value: ActivityFilterProxyModel.SentToSelf,     objectName: "activityTypeSentToSelf" },
                { text: qsTr("Multiple actions"), value: ActivityFilterProxyModel.Multiple, objectName: "activityTypeMultiple" },
                { text: qsTr("Payment request"),  value: ActivityFilterProxyModel.PaymentRequest, objectName: "activityTypePaymentRequest" },
                { text: qsTr("Mined"),            value: ActivityFilterProxyModel.Mined,          objectName: "activityTypeMined" }
            ]
            onActivated: function(value) { root.toggleActivityType(value) }
        }
    }

    ContextMenu {
        id: amountPopup
        objectName: "activityAmountFilterPopup"
        parent: amountFilterButton
        y: amountFilterButton.height + 2
        implicitWidth: fittedWidth(root.width, activityAmountRangeLabel.naturalWidth + 2 * Theme.space.ml, 320)
        modal: true
        dim: false

        function seedRange() {
            const maximum = activityFilterProxy.availableMaxAmount
            amountSlider.setValues(Math.min(Math.max(0, activityFilterProxy.minAmount), maximum),
                activityFilterProxy.maxAmount < 0 ? maximum : Math.min(activityFilterProxy.maxAmount, maximum))
        }
        onAboutToShow: {
            x = root.filterPopupX(amountFilterButton, amountPopup)
            seedRange()
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.space.ml
            spacing: 8

            BitcoinAmountDisplayLabel {
                id: activityAmountRangeLabel
                amountHidden: root.hideAmounts
                animateUnitChanges: false
                objectName: "activityAmountRangeLabel"
                Layout.fillWidth: true
                text: qsTr("%1 to %2").arg(lowerAmountFormatter.display).arg(upperAmountFormatter.displayWithUnit)
                textStyle: Theme.text.description
                horizontalAlignment: Text.AlignLeft
            }
            RangeSlider {
                id: amountSlider
                objectName: "activityAmountRangeSlider"
                Layout.fillWidth: true
                valuesHidden: root.hideAmounts
                minValue: 0
                maxValue: activityFilterProxy.availableMaxAmount
                Accessible.name: qsTr("Activity amount range")
                first.onMoved: root.applyAmountRange()
                second.onMoved: root.applyAmountRange()
            }

        }
    }

    ContextMenu {
        id: clearFiltersMenu
        objectName: "activityClearFiltersMenu"
        parent: activeFiltersButton
        y: activeFiltersButton.height + 2
        minMenuWidth: 180
        modal: true
        dim: false
        onAboutToShow: x = root.filterPopupX(activeFiltersButton, clearFiltersMenu)
        ContextMenuButton {
            objectName: "activityClearFiltersAction"
            text: qsTr("Clear filters")
            onTriggered: root.clearFilters()
        }
    }
}
