// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtTest 1.2
import "../../qml/controls"

TestCase {

    name: "ContextMenuPicker"
    when: windowShown
    visible: true
    width: 400
    height: 400

    Item {
        id: host
        width: parent.width
        height: parent.height
    }

    Component {
        id: objectsPickerComponent

        ColumnLayout {
            id: hostLayout
            width: 280
            height: implicitHeight
            property alias picker: _picker
            property string selectedValue: "date"
            property var activatedValue: null
            property int activatedCount: 0

            ContextMenuPicker {
                id: _picker
                title: "Sorting"
                currentValue: hostLayout.selectedValue
                selectionIconSource: "qrc:/icons/check"
                model: [
                    { text: "Date", value: "date" },
                    { text: "Amount", value: "amount" },
                    { text: "Address", value: "address" }
                ]
                onActivated: function(value) {
                    hostLayout.activatedValue = value
                    hostLayout.activatedCount += 1
                }
            }
        }
    }

    Component {
        id: primitivesPickerComponent

        ColumnLayout {
            width: 280
            height: implicitHeight
            property alias picker: _picker
            property var activatedValue: null

            ContextMenuPicker {
                id: _picker
                selectionIconSource: "qrc:/icons/check"
                model: ["All", "Sent", "Received"]
                onActivated: function(value) {
                    parent.activatedValue = value
                }
            }
        }
    }

    Component {
        id: noTitlePickerComponent

        ColumnLayout {
            width: 280
            height: implicitHeight
            property alias picker: _picker

            ContextMenuPicker {
                id: _picker
                selectionIconSource: "qrc:/icons/check"
                model: [{ text: "A", value: 1 }, { text: "B", value: 2 }]
            }
        }
    }

    Component {
        id: subtitlePickerComponent

        ColumnLayout {
            width: 280
            height: implicitHeight
            property alias picker: _picker

            ContextMenuPicker {
                id: _picker
                selectionIconSource: "qrc:/icons/check"
                subtitleRole: "subtitle"
                model: [
                    { text: "With subtitle", value: 1, subtitle: "Details" },
                    { text: "Without subtitle", value: 2, subtitle: "" }
                ]
            }
        }
    }

    function waitForRows(picker, count) {
        tryVerify(function() {
            return picker.itemAtIndex(count - 1) !== null
        })
    }

    function test_renders_object_model_rows() {
        const host_layout = createTemporaryObject(objectsPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 3)

        compare(picker.itemAtIndex(0).rowText, "Date")
        compare(picker.itemAtIndex(0).rowValue, "date")
    }

    function test_section_title_uses_bold_caption_typography() {
        const host_layout = createTemporaryObject(objectsPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        compare(picker.titleItem.font.pixelSize, Theme.text.captionStrong.pixelSize)
        compare(picker.titleItem.font.weight, Font.DemiBold)
        compare(picker.titleItem.lineHeight, Theme.text.captionStrong.lineHeight)
    }

    function test_activating_row_emits_without_replacing_currentValue_binding() {
        const host_layout = createTemporaryObject(objectsPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 3)

        picker.itemAtIndex(1).forceActiveFocus()
        verify(picker.itemAtIndex(1).activeFocus)
        keyClick(Qt.Key_Space)
        compare(picker.currentValue, "date")
        compare(host_layout.activatedValue, "amount")
        compare(host_layout.activatedCount, 1)

        host_layout.selectedValue = "address"
        compare(picker.currentValue, "address")
        compare(picker.itemAtIndex(2).selected, true)
    }

    function test_programmatic_change_updates_selection_without_activated() {
        const host_layout = createTemporaryObject(objectsPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 3)

        host_layout.selectedValue = "address"
        compare(picker.itemAtIndex(2).selected, true)
        compare(picker.itemAtIndex(0).selected, false)
        compare(host_layout.activatedCount, 0)
    }

    function test_unmatched_currentvalue_renders_zero_selected() {
        const host_layout = createTemporaryObject(objectsPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 3)

        host_layout.selectedValue = "doesnotexist"
        for (let i = 0; i < 3; ++i) {
            compare(picker.itemAtIndex(i).selected, false)
        }
    }

    function test_primitives_model_works() {
        const host_layout = createTemporaryObject(primitivesPickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 3)

        compare(picker.itemAtIndex(0).rowText, "All")
        compare(picker.itemAtIndex(0).rowValue, "All")
        picker.itemAtIndex(2).forceActiveFocus()
        verify(picker.itemAtIndex(2).activeFocus)
        keyClick(Qt.Key_Space)
        compare(host_layout.activatedValue, "Received")
    }

    function test_empty_title_omits_header() {
        const host_layout = createTemporaryObject(noTitlePickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 2)

        tryCompare(picker, "implicitHeight", 2 * picker.rowHeight)
    }

    function test_row_height_depends_on_actual_subtitle_content() {
        const host_layout = createTemporaryObject(subtitlePickerComponent, host)
        verify(host_layout !== null)
        const picker = host_layout.picker
        waitForRows(picker, 2)

        compare(picker.itemAtIndex(0).implicitHeight, picker.subtitleRowHeight)
        compare(picker.itemAtIndex(1).implicitHeight, picker.rowHeight)
    }

    function test_wrapped_subtitle_and_large_text_expand_row_without_overlap() {
        const previousScale = Theme.textScale
        try {
            Theme.textScale = 1.3
            const host_layout = createTemporaryObject(subtitlePickerComponent, host, { width: 240 })
            verify(host_layout !== null)
            const picker = host_layout.picker
            picker.model = [
                {
                    text: "Showcase",
                    value: 1,
                    subtitle: "A larger block clock for public display on a tablet or other large screen."
                },
                {
                    text: "Compact",
                    value: 2,
                    subtitle: "For personal use."
                }
            ]
            tryVerify(function() {
                const first = picker.itemAtIndex(0)
                const second = picker.itemAtIndex(1)
                return first !== null
                    && second !== null
                    && first.rowText === "Showcase"
                    && first.height > picker.subtitleRowHeight
                    && second.y >= first.y + first.height
                    && picker.implicitHeight === first.height + second.height
            })
            const tallHeight = picker.implicitHeight
            host_layout.width = 480
            Theme.textScale = 1.0
            tryVerify(function() {
                return picker.implicitHeight < tallHeight
                    && picker.itemAtIndex(1).y === picker.itemAtIndex(0).height
            })
            picker.model = []
            tryCompare(picker, "implicitHeight", 0)
            picker.model = [{ text: "Replacement", value: 2 }]
            tryCompare(picker, "implicitHeight", picker.rowHeight)
            compare(picker.itemAtIndex(0).y, 0)
        } finally {
            Theme.textScale = previousScale
        }
    }

    Component {
        id: stackedContextMenuComponent

        ContextMenu {
            id: stackedMenu
            x: 20
            y: 20
            property string firstPicked: ""
            property string secondPicked: ""

            ContextMenuPicker {
                objectName: "firstStackedPicker"
                objectNameRole: "objectName"
                model: [
                    { text: "Month", value: "month", objectName: "stackedMonth" },
                    { text: "Day", value: "day", objectName: "stackedDay" }
                ]
                onActivated: function(value) {
                    stackedMenu.firstPicked = value
                    stackedMenu.close()
                }
            }

            ContextMenuDivider {}

            ContextMenuPicker {
                objectName: "secondStackedPicker"
                objectNameRole: "objectName"
                model: [
                    { text: "Comfortable", value: "comfortable", objectName: "stackedComfortable" },
                    { text: "Compact", value: "compact", objectName: "stackedCompact" }
                ]
                onActivated: function(value) {
                    stackedMenu.secondPicked = value
                    stackedMenu.close()
                }
            }
        }
    }

    function test_picker_inside_context_menu_opens_sized_and_clickable() {
        const menu = createTemporaryObject(stackedContextMenuComponent, host)
        verify(menu !== null)
        menu.open()
        tryCompare(menu, "opened", true)
        const day = findChild(menu.contentItem, "stackedDay")
        verify(day !== null)
        mouseClick(day)
        compare(menu.firstPicked, "day")
        tryCompare(menu, "visible", false)

        menu.open()
        tryCompare(menu, "opened", true)
        const compact = findChild(menu.contentItem, "stackedCompact")
        verify(compact !== null)
        mouseClick(compact)
        compare(menu.secondPicked, "compact")
        tryCompare(menu, "visible", false)
    }
}
