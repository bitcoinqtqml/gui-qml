// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

// MonospaceOutputView — a scrollable monospace text display backed by a
// list model.
//
// Architecture: ListView, one model row per line of output. Callers must feed
// it one line per row: a row holding a whole multi-line document defeats
// virtualization, since the view still has to lay that document out in full to
// know how tall the row is.
//
// The public model property is named "listModel" (not "model") to avoid
// shadowing the delegate's implicit "model" context property.
//
// Selection belongs to the view, not to the per-row TextEdits, so it can span
// rows: a mouse layer over the list tracks it as {row, pos} endpoints and each
// delegate's TextEdit only paints its own slice. On touch devices the TextEdits
// keep their own per-row selection and the list flicks as usual.
//
// Supports an optional timestamp column on the left of the main content column.

Item {
    id: root

    Accessible.role: Accessible.List
    Accessible.name: accessibleName

    // ── Model ────────────────────────────────────────────────────────────
    //
    // Expected row roles:
    //   content      (string, required) — rendered line text
    //   plainContent (string, optional) — plain text matching content for search/copy
    //   timestamp    (string, optional) — shown when showTimestamp is true
    //   category     (int, optional)    — 0 = request, 2 = error, other = default
    //   entry        (var, optional)    — groups multi-line entries for selection/hover
    // Models may also expose plainTextAt(row) to avoid allocating a role map per row.

    property var listModel: null
    property bool showTimestamp: false

    // ── Style ────────────────────────────────────────────────────────────

    property int   fontPixelSize:    12
    property string fontFamily:      Theme.text.monoFamily
    property int   fontWeight:       Theme.text.monoWeight
    property int   textLineHeight:   0
    property int   contentTextFormat: Text.PlainText
    property color contentColor:     Theme.color.neutral9
    property color timestampColor:   Theme.color.neutral5
    property color requestColor:     contentColor
    property color errorColor:       contentColor
    property color requestTimestampColor: timestampColor
    property color syntaxKeyColor:   "transparent"
    property color selectionColor:    Theme.color.selection
    property color selectedTextColor: Theme.color.selectedText
    property color hoverColor:        Theme.color.neutral2
    property string searchText: ""
    readonly property int searchResultCount: _searchMatches.length
    property int currentSearchResultIndex: -1
    property var _searchMatches: []
    // The match to highlight, as {row, start, end}, or null. Always assigned a
    // fresh object so delegates see a change even when two matches share a row.
    property var _currentMatch: null
    property bool _resetSearchOnRefresh: false

    // ── Selection and hover ──────────────────────────────────────────────

    // Shown at the top-right of the hovered entry; it can read hoveredRow.
    property Component hoverActions: null
    readonly property int hoveredRow: _hoveredRow
    readonly property var hoveredEntry: _hoverBounds ? _hoverBounds.entry : undefined
    readonly property bool hasSelection: _selection !== null
    // Endpoints as {row, pos}; the anchor stays put while the focus follows
    // the pointer, so the selection can run in either direction.
    property var _selAnchor: null
    property var _selFocus: null
    readonly property var _selection: root._normalizedSelection(_selAnchor, _selFocus)
    // Row last clicked, which Select All expands to its whole entry.
    property int _activeRow: -1
    property int _hoveredRow: -1
    // Rows of the hovered entry as {entry, first, last}, found once per entry
    // rather than on every scroll step under a resting pointer.
    property var _hoverBounds: null
    readonly property var _hoverSpan: root._spanOf(_hoverBounds, listView.contentY, listView.contentHeight)
    readonly property bool _pointerSelection: AppMode.isDesktop

    // ── Layout metrics ───────────────────────────────────────────────────

    property int horizontalPadding: Theme.space.l
    property int topPadding: Theme.space.l
    property int bottomPadding: Theme.space.l
    property int rowSpacing: Theme.space.xxs
    property int columnSpacing: Theme.space.m
    property int timestampWidth: 0
    property string timestampSample: "[00:00:00]"

    // ── Accessibility ────────────────────────────────────────────────────

    property string accessibleName: ""

    // ── Scroll behaviour ─────────────────────────────────────────────────

    property bool autoScrollToBottom: true
    // Cleared when the user scrolls away from the bottom, so a relayout (font
    // or width change) only re-pins the view if it was pinned before.
    property bool _followingTail: true
    property bool _scrollingToBottom: false

    // ── Read-only scroll state ────────────────────────────────────────────

    readonly property bool atBottom: listView.atYEnd
    readonly property bool atTop:    listView.atYBeginning
    readonly property real contentY: listView.contentY
    readonly property int  count:    listView.count

    // ── Methods ──────────────────────────────────────────────────────────

    // positionViewAt{End,Beginning}() stop at the last/first row and leave the
    // margins out of view, so finish the job by hand. The position call still
    // has to happen first: it creates the end delegates that make contentHeight
    // exact.
    function scrollToBottom() {
        root._scrollingToBottom = true
        listView.positionViewAtEnd()
        listView.contentY = Math.max(root._minContentY(), root._maxContentY())
        root._scrollingToBottom = false
    }
    function scrollToTop() {
        tailTimer.stop()
        tailSettleTimer.stop()
        root._followingTail = false
        listView.positionViewAtBeginning()
        listView.contentY = root._minContentY()
    }

    function _minContentY() {
        return listView.originY - listView.topMargin
    }
    function _maxContentY() {
        return listView.originY + listView.contentHeight + listView.bottomMargin - listView.height
    }

    function roleValueAt(row, role) {
        if (!root.listModel || row < 0 || row >= listView.count) return undefined
        const data = root.listModel.get(row)
        return data ? data[role] : undefined
    }

    function _entryAt(row) {
        const entry = root.roleValueAt(row, "entry")
        return entry !== undefined ? entry : row
    }

    // An entry's rows are contiguous, so gallop out from `row` and bisect the
    // boundary: O(log n) lookups even for a reply tens of thousands of lines long.
    function _entryBounds(row) {
        const entry = root.roleValueAt(row, "entry")
        if (entry === undefined) return { first: row, last: row }
        const inEntry = function(r) { return root.roleValueAt(r, "entry") === entry }
        const edge = function(direction, limit) {
            let inside = row
            let step = 1
            while ((inside + direction * step - limit) * direction <= 0
                   && inEntry(inside + direction * step)) {
                inside += direction * step
                step *= 2
            }
            let outside = inside + direction * step
            if ((outside - limit) * direction > 0) outside = limit + direction
            while (Math.abs(outside - inside) > 1) {
                const middle = Math.floor((inside + outside) / 2)
                if (inEntry(middle)) inside = middle
                else outside = middle
            }
            return inside
        }
        return { first: edge(-1, 0), last: edge(1, listView.count - 1) }
    }

    function entryTextAt(row) {
        if (row < 0 || row >= listView.count) return ""
        const bounds = root._entryBounds(row)
        const lines = []
        for (let r = bounds.first; r <= bounds.last; ++r) lines.push(root._plainTextOf(r))
        return lines.join("\n")
    }

    function _normalizedSelection(anchor, focus) {
        if (!anchor || !focus || (anchor.row === focus.row && anchor.pos === focus.pos)) return null
        const forward = anchor.row < focus.row || (anchor.row === focus.row && anchor.pos < focus.pos)
        const start = forward ? anchor : focus
        const end = forward ? focus : anchor
        return { startRow: start.row, startPos: start.pos, endRow: end.row, endPos: end.pos }
    }

    // The slice of `row` inside `selection`, as {start, end}; end -1 means to
    // the end of the row.
    function _rangeInRow(row, selection) {
        if (!selection || row < selection.startRow || row > selection.endRow) return null
        return {
            start: row === selection.startRow ? selection.startPos : 0,
            end: row === selection.endRow ? selection.endPos : -1
        }
    }

    function _selectionContains(point) {
        const selection = root._selection
        if (!selection || point.row < selection.startRow || point.row > selection.endRow) return false
        if (point.row === selection.startRow && point.pos < selection.startPos) return false
        if (point.row === selection.endRow && point.pos > selection.endPos) return false
        return true
    }

    function selectRange(startRow, startPos, endRow, endPos) {
        root._selAnchor = { row: startRow, pos: startPos }
        root._selFocus = { row: endRow, pos: endPos }
    }

    function selectEntryAt(row) {
        if (row < 0 || row >= listView.count) return
        const bounds = root._entryBounds(row)
        root.selectRange(bounds.first, 0, bounds.last, root._plainTextOf(bounds.last).length)
    }

    function selectAll() {
        if (listView.count === 0) return
        const last = listView.count - 1
        root.selectRange(0, 0, last, root._plainTextOf(last).length)
    }

    function clearSelection() {
        root._selAnchor = null
        root._selFocus = null
    }

    function selectedText() {
        const selection = root._selection
        if (!selection) return ""
        const lines = []
        for (let row = selection.startRow; row <= selection.endRow; ++row) {
            const text = root._plainTextOf(row)
            const range = root._rangeInRow(row, selection)
            lines.push(text.slice(range.start, range.end < 0 ? text.length : range.end))
        }
        return lines.join("\n")
    }

    function copySelection() {
        if (root.hasSelection) Clipboard.setText(root.selectedText())
    }

    // The {row, pos} under a point in the view, clamped into the view so a
    // drag past an edge still lands on the edge row.
    function _hitTest(x, y) {
        if (listView.count === 0) return null
        const viewY = Math.max(0, Math.min(listView.height - 1, y))
        const contentX = listView.width / 2
        const contentY = viewY + listView.contentY
        let row = listView.indexAt(contentX, contentY)
        if (row < 0) {
            const lastRow = listView.count - 1
            const last = listView.itemAtIndex(lastRow)
            if (last && contentY >= last.y)
                return { row: lastRow, pos: root._plainTextOf(lastRow).length }
            const first = listView.itemAtIndex(0)
            if (first && contentY < first.y) return { row: 0, pos: 0 }
            row = listView.indexAt(contentX, contentY + root.rowSpacing)
            if (row < 0) return null
            return { row: row, pos: 0 }
        }
        const item = listView.itemAtIndex(row)
        if (!item) return null
        const local = item.contentEditor.mapFromItem(pointerArea, x, viewY)
        return { row: row, pos: item.contentEditor.positionAt(local.x, local.y) }
    }

    // Words are runs of anything but whitespace and JSON punctuation, so a
    // double-click on a quoted hash or address takes it without the quotes.
    function _selectWordAt(point) {
        const text = root._plainTextOf(point.row)
        const isWordChar = function(c) { return !/[\s"',:{}\[\]()]/.test(c) }
        let start = Math.min(point.pos, text.length)
        let end = start
        if (start < text.length && isWordChar(text[start])) {
            while (start > 0 && isWordChar(text[start - 1])) --start
            while (end < text.length && isWordChar(text[end])) ++end
        } else if (start > 0 && isWordChar(text[start - 1])) {
            while (start > 0 && isWordChar(text[start - 1])) --start
        } else {
            end = Math.min(start + 1, text.length)
        }
        root.selectRange(point.row, start, point.row, end)
    }

    function _extendSelectionTo(x, y) {
        const hit = root._hitTest(x, y)
        if (hit && root._selAnchor) root._selFocus = hit
    }

    function _rowAtY(y) {
        return listView.indexAt(listView.width / 2, y + listView.contentY)
    }

    function _updateHover() {
        if (!root || !actionsHover || !pointerArea || !listView) return
        if (actionsHover.hovered) return
        const row = pointerArea.containsMouse && !pointerArea.pressed
            ? root._rowAtY(pointerArea.mouseY) : -1
        root._hoveredRow = row
        const bounds = root._hoverBounds
        if (row < 0) {
            root._hoverBounds = null
        } else if (!bounds || row < bounds.first || row > bounds.last) {
            const found = root._entryBounds(row)
            root._hoverBounds = { entry: root._entryAt(row), first: found.first, last: found.last }
        }
    }

    // Content-y extent of the hovered entry. An end row without a delegate is
    // beyond the cache buffer, so the extent just runs past that edge of the view.
    function _spanOf(bounds, contentY, contentHeight) {
        if (!bounds) return null
        const first = listView.itemAtIndex(bounds.first)
        const last = listView.itemAtIndex(bounds.last)
        return {
            top: first ? first.y : contentY - 1,
            bottom: last ? last.y + last.height : contentY + listView.height + 1
        }
    }

    function scheduleSearchRefresh(resetCurrent) {
        root._resetSearchOnRefresh = root._resetSearchOnRefresh || resetCurrent
        searchRefreshTimer.restart()
    }

    // Plain text of row `index`, in the coordinates the delegate's TextEdit reports.
    function _plainTextOf(index) {
        if (!root.listModel) return ""
        if (typeof root.listModel.plainTextAt === "function")
            return root.listModel.plainTextAt(index)
        if (typeof root.listModel.get !== "function") return ""
        const data = root.listModel.get(index)
        if (!data) return ""
        if (data.plainContent !== undefined) return String(data.plainContent)
        return String(data.content ?? "")
    }

    function rebuildSearchMatches(resetCurrent) {
        const matches = []
        if (root.searchText.length > 0) {
            const pattern = root.searchText.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")
            const expression = new RegExp(pattern, "gi")
            // Scan model data, not delegates: off-screen rows have none.
            for (let row = 0; row < listView.count; ++row) {
                const plainText = root._plainTextOf(row)
                if (plainText.length === 0) continue
                expression.lastIndex = 0
                let match
                while ((match = expression.exec(plainText)) !== null) {
                    matches.push({
                        row: row,
                        start: match.index,
                        end: match.index + match[0].length
                    })
                }
            }
        }

        root._searchMatches = matches
        if (matches.length === 0) {
            root.currentSearchResultIndex = -1
        } else if (resetCurrent || root.currentSearchResultIndex < 0) {
            root.currentSearchResultIndex = 0
        } else {
            root.currentSearchResultIndex = Math.min(root.currentSearchResultIndex,
                                                     matches.length - 1)
        }
        root.applyCurrentSearchMatch()
    }

    function applyCurrentSearchMatch() {
        if (root.currentSearchResultIndex < 0
                || root.currentSearchResultIndex >= root._searchMatches.length) {
            root._currentMatch = null
            return
        }

        const match = root._searchMatches[root.currentSearchResultIndex]
        root._currentMatch = { row: match.row, start: match.start, end: match.end }
        // Bring the row into existence before asking it where the match sits.
        listView.positionViewAtIndex(match.row, ListView.Contain)
        root._scrollToCurrentMatchRect()
    }

    // Scroll to the occurrence itself, not merely its containing row: a row
    // wrapped over several visual lines can hold the match well below its top.
    function _scrollToCurrentMatchRect() {
        if (!root._currentMatch) return
        const item = listView.itemAtIndex(root._currentMatch.row)
        if (!item || !item.contentEditor) return
        const editor = item.contentEditor
        const startRect = editor.positionToRectangle(root._currentMatch.start)
        const endRect = editor.positionToRectangle(Math.max(root._currentMatch.start,
                                                            root._currentMatch.end - 1))
        const matchTop = item.y + editor.y + startRect.y
        const matchBottom = item.y + editor.y + endRect.y + endRect.height
        if (matchTop < listView.contentY) {
            listView.contentY = matchTop
        } else if (matchBottom > listView.contentY + listView.height) {
            listView.contentY = matchBottom - listView.height
        }
        listView.returnToBounds()
    }

    function showNextSearchResult() {
        if (root.searchResultCount === 0) return
        root.clearSelection()
        root.currentSearchResultIndex = (root.currentSearchResultIndex + 1)
            % root.searchResultCount
        root.applyCurrentSearchMatch()
    }

    function showPreviousSearchResult() {
        if (root.searchResultCount === 0) return
        root.clearSelection()
        root.currentSearchResultIndex = (root.currentSearchResultIndex
                                         + root.searchResultCount - 1)
            % root.searchResultCount
        root.applyCurrentSearchMatch()
    }

    onSearchTextChanged: {
        root.clearSelection()
        scheduleSearchRefresh(true)
    }
    onListModelChanged: scheduleSearchRefresh(true)

    Timer {
        id: searchRefreshTimer
        interval: 0
        repeat: false
        onTriggered: {
            const resetCurrent = root._resetSearchOnRefresh
            root._resetSearchOnRefresh = false
            root.rebuildSearchMatches(resetCurrent)
        }
    }

    // Wait for ListView layout to settle before calling indexAt() and coalesce
    // bursts of row changes; a child Timer dies with the view on Qt 6.2.
    Timer {
        id: hoverUpdateTimer
        interval: 0
        repeat: false
        onTriggered: root._updateHover()
    }

    Connections {
        id: modelConnections
        target: root.listModel
        ignoreUnknownSignals: true
        function onRowsInserted() { root._onRowsChanged() }
        function onRowsRemoved()  { root._onRowsShifted() }
        function onModelReset()   { root._onRowsShifted() }
        function onDataChanged()  { root.scheduleSearchRefresh(false) }
    }

    Component.onDestruction: modelConnections.target = null

    function _onRowsChanged() {
        root._hoverBounds = null
        root.scheduleSearchRefresh(false)
        if (root.autoScrollToBottom && root.searchText.length === 0 && tailTimer) tailTimer.restart()
        if (hoverUpdateTimer) hoverUpdateTimer.restart()
    }

    // Row indices held by the selection and the hover no longer point at the
    // same lines. The hover is dropped even under a resting pointer, so its
    // actions cannot act on whatever entry moved into its row.
    function _onRowsShifted() {
        root.clearSelection()
        root._activeRow = -1
        root._hoveredRow = -1
        root._onRowsChanged()
    }

    function _onLayoutChanged() {
        if (root._followingTail && root.autoScrollToBottom && root.searchText.length === 0)
            tailTimer.restart()
    }

    // Following the tail waits for the new rows to be laid out, and ListView
    // refines its content height as it goes, so settle over two passes.
    Timer {
        id: tailTimer
        interval: 0
        repeat: false
        onTriggered: {
            root.scrollToBottom()
            tailSettleTimer.restart()
        }
    }
    // A Timer rather than Qt.callLater, so it dies with the view.
    Timer {
        id: tailSettleTimer
        interval: 0
        repeat: false
        onTriggered: {
            if (root.autoScrollToBottom && root.searchText.length === 0)
                root.scrollToBottom()
        }
    }

    onVisibleChanged: if (!visible && autoScrollTimer) autoScrollTimer.stop()

    // ── Signal ───────────────────────────────────────────────────────────

    signal scrolled(real y)
    // Right-click at (x, y) in the view's coordinates; row is -1 off the rows.
    signal contextMenuRequested(int row, real x, real y)

    Keys.onPressed: (event) => {
        if (event.matches(StandardKey.Copy)) {
            if (!root.hasSelection) return
            root.copySelection()
        } else if (event.matches(StandardKey.SelectAll)) {
            if (root._activeRow >= 0 && root._activeRow < listView.count) root.selectEntryAt(root._activeRow)
            else root.selectAll()
        } else if (event.key === Qt.Key_Escape && root.hasSelection) {
            root.clearSelection()
        } else {
            return
        }
        event.accepted = true
    }

    // ── Font metrics (shared across all delegates) ───────────────────────

    TextMetrics {
        id: timestampMetrics
        font.family: root.fontFamily
        font.weight: root.fontWeight
        font.pixelSize: root.fontPixelSize
        text: root.timestampSample
    }

    // ── Layout ───────────────────────────────────────────────────────────

    ListView {
        id: listView
        objectName: root.objectName.length > 0 ? root.objectName + "_list" : ""
        anchors.fill: parent
        clip: true
        model: root.listModel
        spacing: root.rowSpacing
        topMargin: root.topPadding
        bottomMargin: root.bottomPadding
        boundsBehavior: Flickable.StopAtBounds

        reuseItems: true
        cacheBuffer: Math.max(400, height)

        ScrollBar.vertical: ScrollBar {
            id: verticalScrollBar
            policy: ScrollBar.AsNeeded
            minimumSize: 0.05
        }

        onContentYChanged: {
            if (atYEnd) {
                root._followingTail = true
            } else if (dragging || flicking || verticalScrollBar.pressed
                       || (!root._scrollingToBottom && !tailTimer.running && !tailSettleTimer.running)) {
                root._followingTail = false
            }
            root._updateHover()
            root.scrolled(contentY)
        }
        onContentHeightChanged: root._onLayoutChanged()
        onHeightChanged: root._onLayoutChanged()
        onWidthChanged: root._onLayoutChanged()

        delegate: RowLayout {
            id: rowRoot

            // `model` is the delegate's implicit context property; marking it
            // required pins the reference so optional role lookups resolve safely.
            required property var model
            required property int index
            readonly property string rawRowContent: rowRoot.model["content"] ?? ""
            readonly property string rowContent: root.contentTextFormat === Text.RichText && root.syntaxKeyColor.a > 0
                ? "<style>.rpc-key{color:" + root.syntaxKeyColor + ";}</style>" + rawRowContent
                : rawRowContent
            readonly property int rowCategory: Number(rowRoot.model["category"] ?? -1)
            readonly property color effectiveContentColor: rowCategory === 0
                                                          ? root.requestColor
                                                          : rowCategory === 2
                                                            ? root.errorColor
                                                            : root.contentColor
            readonly property color effectiveTimestampColor: rowCategory === 0
                                                            ? root.requestTimestampColor
                                                            : root.timestampColor
            property alias contentEditor: contentTextEditor
            property bool pooled: false

            objectName: !rowRoot.pooled && root.objectName.length > 0 ? root.objectName + "_row_" + rowRoot.index : ""
            x: root.horizontalPadding
            width: listView.width - (root.horizontalPadding * 2)
            spacing: root.columnSpacing

            Accessible.role: Accessible.ListItem
            Accessible.name: rowRoot.model["plainContent"] ?? rowRoot.rowContent

            // Driven from the view rather than applied to a captured editor:
            // the row may not exist when the selection or match is made, and
            // may be recycled away and back while it stands.
            readonly property var selectionRange: root._rangeInRow(rowRoot.index, root._selection)
            readonly property var currentMatch: root._currentMatch
            onSelectionRangeChanged: rowRoot.syncSelection()
            onCurrentMatchChanged: rowRoot.syncSelection()
            Component.onCompleted: rowRoot.syncSelection()
            ListView.onPooled: rowRoot.pooled = true
            ListView.onReused: {
                rowRoot.pooled = false
                rowRoot.syncSelection()
            }

            // On Qt 6.4, select() on rich text emits textChanged, which calls
            // back in here.
            property bool _syncingSelection: false
            function syncSelection() {
                if (rowRoot._syncingSelection) return
                rowRoot._syncingSelection = true
                const range = rowRoot.selectionRange
                const match = root._currentMatch
                if (range) {
                    contentTextEditor.select(range.start,
                                             range.end < 0 ? contentTextEditor.length : range.end)
                } else if (match && match.row === rowRoot.index) {
                    contentTextEditor.select(match.start, match.end)
                } else if (contentTextEditor.selectionStart !== contentTextEditor.selectionEnd) {
                    contentTextEditor.deselect()
                }
                rowRoot._syncingSelection = false
            }

            // Timestamp column (optional)
            Text {
                objectName: root.objectName.length > 0 ? root.objectName + "_left_" + rowRoot.index : ""
                visible: root.showTimestamp
                text: root.showTimestamp ? (rowRoot.model["timestamp"] ?? "") : ""
                font.family: root.fontFamily
                font.weight: root.fontWeight
                font.pixelSize: root.fontPixelSize
                lineHeight: root.textLineHeight > 0 ? root.textLineHeight : 1.0
                lineHeightMode: root.textLineHeight > 0 ? Text.FixedHeight : Text.ProportionalHeight
                color: rowRoot.effectiveTimestampColor
                Layout.minimumWidth: Math.ceil(Math.max(timestampMetrics.width, implicitWidth))
                Layout.preferredWidth: Math.max(root.timestampWidth, Layout.minimumWidth)
                Layout.alignment: Qt.AlignTop
                wrapMode: Text.NoWrap
            }

            // Main content column. The TextEdit paints the selection; on
            // desktop the view's pointer layer decides what is selected.
            SelectableText {
                id: contentTextEditor
                objectName: !rowRoot.pooled && root.objectName.length > 0 ? root.objectName + "_content_" + rowRoot.index : ""
                text: rowRoot.rowContent
                textStyle: null
                selectByMouse: !root._pointerSelection
                activeFocusOnPress: !root._pointerSelection
                persistentSelection: true
                textFormat: root.contentTextFormat
                wrapMode: Text.WrapAnywhere
                font.family: root.fontFamily
                font.weight: root.fontWeight
                font.pixelSize: root.fontPixelSize
                color: rowRoot.effectiveContentColor
                selectionColor: root.selectionColor
                selectedTextColor: root.selectedTextColor
                // Recycling swaps the text, which resets the selection.
                onTextChanged: rowRoot.syncSelection()

                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
            }
        }

        // One highlight behind the hovered entry's rows, rather than one per
        // delegate: delegates are created and recycled on every scroll step.
        Rectangle {
            objectName: root.objectName.length > 0 ? root.objectName + "_hover" : ""
            // ListView keeps declared children itself; the span is in content
            // coordinates, so the highlight has to scroll with the rows.
            parent: listView.contentItem
            z: -1
            visible: root._hoverSpan !== null
            x: root.horizontalPadding / 2
            y: root._hoverSpan ? root._hoverSpan.top : 0
            width: listView.width - root.horizontalPadding
            height: root._hoverSpan ? root._hoverSpan.bottom - root._hoverSpan.top : 0
            color: root.hoverColor
        }
    }

    MouseArea {
        id: pointerArea
        objectName: root.objectName.length > 0 ? root.objectName + "_pointer" : ""
        anchors.fill: listView
        anchors.rightMargin: verticalScrollBar.size < 1 ? verticalScrollBar.width : 0
        enabled: root._pointerSelection
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.IBeamCursor

        property int tripleClickRow: -1

        onWheel: (wheel) => { wheel.accepted = false }
        onContainsMouseChanged: root._updateHover()
        onPressedChanged: root._updateHover()

        onPressed: (mouse) => {
            root.forceActiveFocus()
            const hit = root._hitTest(mouse.x, mouse.y)
            root._activeRow = hit ? hit.row : -1
            if (mouse.button === Qt.RightButton) {
                if (!hit || !root._selectionContains(hit)) root.clearSelection()
                root.contextMenuRequested(hit ? hit.row : -1, mouse.x, mouse.y)
                return
            }
            if (!hit) {
                root.clearSelection()
            } else if ((mouse.modifiers & Qt.ShiftModifier) && root._selAnchor) {
                root._selFocus = hit
            } else if (tripleClickTimer.running && hit.row === tripleClickRow) {
                root.selectRange(hit.row, 0, hit.row, root._plainTextOf(hit.row).length)
            } else {
                root._selAnchor = hit
                root._selFocus = hit
            }
        }
        onDoubleClicked: (mouse) => {
            if (mouse.button !== Qt.LeftButton) return
            const hit = root._hitTest(mouse.x, mouse.y)
            if (!hit) return
            root._selectWordAt(hit)
            tripleClickRow = hit.row
            tripleClickTimer.restart()
        }
        onPositionChanged: (mouse) => {
            if (!(pressedButtons & Qt.LeftButton)) {
                root._updateHover()
                return
            }
            root._extendSelectionTo(mouse.x, mouse.y)
            autoScrollTimer.running = root.visible && (mouse.y < 0 || mouse.y > height)
        }
        onReleased: autoScrollTimer.stop()
        onCanceled: autoScrollTimer.stop()

        Timer {
            id: tripleClickTimer
            interval: Qt.styleHints.mouseDoubleClickInterval
        }

        // Scroll while a drag selection is held past the top or bottom edge,
        // faster the further out the pointer is.
        Timer {
            id: autoScrollTimer
            interval: 16
            repeat: true
            onTriggered: {
                const y = pointerArea.mouseY
                const overshoot = y < 0 ? y : y - pointerArea.height
                const step = Math.max(-60, Math.min(60, overshoot / 2))
                listView.contentY = Math.max(root._minContentY(),
                                             Math.min(Math.max(root._minContentY(), root._maxContentY()),
                                                      listView.contentY + step))
                root._extendSelectionTo(pointerArea.mouseX, y)
            }
        }

        Loader {
            id: hoverActionsLoader
            objectName: root.objectName.length > 0 ? root.objectName + "_hoverActions" : ""
            active: root.hoverActions !== null && root.hoveredRow >= 0
            sourceComponent: root.hoverActions
            x: pointerArea.width - width - 4
            y: root._hoverSpan ? Math.max(4, root._hoverSpan.top - listView.contentY) : 0

            HoverHandler {
                id: actionsHover
                cursorShape: Qt.ArrowCursor
                onHoveredChanged: if (!hovered) root._updateHover()
            }
        }
    }
}
