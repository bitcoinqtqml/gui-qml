// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2

DesignSystemTestCase {
    name: "DesignSystemFocus"

    function isFocusIndicator(item) {
        // FocusBorder (buttons, rows) or FieldBorderRings (field editing).
        return item.targetRadius !== undefined && item.borderRadius !== undefined
            || item.ringColor !== undefined && item.cornerRadius !== undefined
    }

    function visibleFocusIndicators(item, result) {
        if (!item.visible || item.opacity === 0) return result
        if (isFocusIndicator(item)) result.push(item)
        for (let i = 0; i < item.children.length; ++i) visibleFocusIndicators(item.children[i], result)
        return result
    }

    function sceneRect(item) {
        const topLeft = item.mapToItem(null, 0, 0)
        return Qt.rect(topLeft.x, topLeft.y, item.width, item.height)
    }

    function contains(outer, inner) {
        return inner.x >= outer.x - 0.5 && inner.y >= outer.y - 0.5
            && inner.x + inner.width <= outer.x + outer.width + 0.5
            && inner.y + inner.height <= outer.y + outer.height + 0.5
    }

    function clippedBy(ring) {
        const rect = sceneRect(ring)
        for (let ancestor = ring.parent; ancestor; ancestor = ancestor.parent) {
            if (!ancestor.clip) continue
            const bounds = sceneRect(ancestor)
            // A vertical scroller hides rows that are off screen; only check its sides.
            const scrolls = ancestor.contentY !== undefined
                || (ancestor.contentItem && ancestor.contentItem.contentY !== undefined)
            if (scrolls) {
                bounds.y = rect.y
                bounds.height = rect.height
            }
            if (!contains(bounds, rect)) return ancestor
        }
        return null
    }

    function insideHostedFieldSpecimen(item) {
        // These bare inputs are always hosted in a LabeledField, which draws
        // the field halo; the showcase shows them on their own.
        const hosted = ["designSystemBitcoinAddressInputField", "designSystemBitcoinAmountInputField"]
        for (let ancestor = item; ancestor; ancestor = ancestor.parent) {
            if (ancestor.embedded === true) return false
            if (hosted.indexOf(ancestor.objectName) !== -1) return true
        }
        return false
    }

    function test_tabWalksTheShowcaseWithVisibleFocus() {
        const host = createAllPages()
        const pages = [host.landing].concat(host.sectionPages)
        let total = 0
        for (const page of pages) {
            // Hidden pages leave the focus chain, so Tab walks one page at a time.
            for (const other of pages) other.visible = other === page
            waitForRendering(page)
            const visited = tabWalk(page)
            verify(visited.length > 0, page.objectName)
            total += visited.length
        }
        verify(total > 50, "only " + total + " tab stops")
    }

    function tabWalk(page) {
        const first = page.nextItemInFocusChain(true)
        verify(first !== null)
        first.forceActiveFocus(Qt.TabFocusReason)

        const visited = []
        let current = page.Window.activeFocusItem
        for (let step = 0; step < 500; ++step) {
            verify(current !== null)
            if (visited.indexOf(current) !== -1) break
            visited.push(current)

            // Menu items show focus by highlighting the row, as native menus do.
            const menuHighlight = current.Accessible.role === Accessible.MenuItem && current._highlighted === true
            const hostedField = insideHostedFieldSpecimen(current)
            const focusRect = sceneRect(current)
            const center = Qt.point(focusRect.x + focusRect.width / 2, focusRect.y + focusRect.height / 2)
            const ring = visibleFocusIndicators(page, []).find(function(indicator) {
                for (let ancestor = indicator.parent; ancestor; ancestor = ancestor.parent) {
                    if (ancestor === current) return true
                }
                const rect = sceneRect(indicator)
                return center.x >= rect.x && center.x <= rect.x + rect.width
                    && center.y >= rect.y && center.y <= rect.y + rect.height
            })
            verify(menuHighlight || hostedField || ring !== undefined, "no visible focus indicator on " + describe(current))
            const clip = ring !== undefined ? clippedBy(ring) : null
            verify(clip === null, "focus indicator on " + describe(current) + " clipped by " + describe(clip || page))

            keyClick(Qt.Key_Tab)
            const next = page.Window.activeFocusItem
            // Token pages have nothing to focus but the back button.
            if (next === current && visited.length === 1) return visited
            verify(next !== current, "Tab stays on " + describe(current))
            current = next
        }
        compare(current, visited[0], "Tab cycles back to " + describe(current) + " before reaching the first stop")
        return visited
    }
}
