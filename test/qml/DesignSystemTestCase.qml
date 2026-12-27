// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtTest 1.2
import "../../qml/pages/settings"
import "../../qml/pages/settings/designsystem"

TestCase {
    id: testCase
    when: windowShown
    visible: true
    width: 900
    height: 900

    // The landing page in a StackView, as Settings shows it.
    Component {
        id: stackComponent

        StackView {
            width: testCase.width
            height: testCase.height
            initialItem: SettingsDesignSystem {}
        }
    }

    // Host the landing page alongside the sections required by a test.
    Component {
        id: showcaseComponent

        Item {
            readonly property alias landing: landing
            property var sectionPages: []

            width: testCase.width
            height: testCase.height

            SettingsDesignSystem {
                id: landing
                anchors.fill: parent
            }
        }
    }

    Component {
        id: sectionPageComponent

        DesignSystemSectionPage {
            width: testCase.width
            height: testCase.height
        }
    }

    function failOnQmlWarnings() {
        // failOnWarning() exists from Qt 6.3; older Qt only loads the pages.
        if (typeof failOnWarning === "function") failOnWarning(/qrc:\/qml\//)
    }

    function createStack() {
        failOnQmlWarnings()
        const view = createTemporaryObject(stackComponent, testCase)
        verify(view !== null)
        waitForRendering(view)
        return view
    }

    function openPage(view, id) {
        const landing = view.get(0)
        findChild(landing, "designSystemOpen" + id).clicked()
        tryCompare(view, "busy", false)
        const page = view.currentItem
        compare(page.objectName, "designSystem" + id + "Page")
        verify(page.sectionItem !== null)
        waitForRendering(page)
        return page
    }

    function closePage(view) {
        view.currentItem.back()
        tryCompare(view, "busy", false)
        compare(view.depth, 1)
    }

    function createAllPages() {
        return createSections(null)
    }

    // An empty list creates only the landing page and its controls.
    function createSections(ids) {
        failOnQmlWarnings()
        const host = createTemporaryObject(showcaseComponent, testCase)
        verify(host !== null)
        const pages = []
        for (const page of host.landing.pages) {
            if (ids !== null && ids.indexOf(page.id) === -1) continue
            const section = sectionPageComponent.createObject(host, {
                objectName: "designSystem" + page.id + "Page",
                title: page.name,
                section: page.section
            })
            verify(section !== null, page.id)
            pages.push(section)
        }
        if (ids !== null) compare(pages.length, ids.length, "Missing showcase section: " + ids.join(", "))
        host.sectionPages = pages
        waitForRendering(host)
        return host
    }

    function describe(item) {
        let name = String(item)
        for (let ancestor = item; ancestor; ancestor = ancestor.parent) {
            if (ancestor.objectName && ancestor.objectName.length > 0) return name + " in " + ancestor.objectName
        }
        return name
    }

    function isType(item, typeName) {
        // QML types print as Name_QMLTYPE_n(...), delegates add _QML_n.
        return new RegExp("^" + typeName + "(_QMLTYPE_\\d+)?(_QML_\\d+)?\\(").test(String(item))
    }

    function itemsOfType(item, typeName, result) {
        if (!item.visible) return result
        if (isType(item, typeName)) result.push(item)
        for (let i = 0; i < item.children.length; ++i) itemsOfType(item.children[i], typeName, result)
        return result
    }
}
