// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Window 2.15
import QtTest 1.2
import "../../qml/controls"

TestCase {
    name: "ToastBanner"
    when: windowShown

    Window {
        id: testWindow
        width: 400
        height: 200
        visible: true
    }

    Component {
        id: bannerComponent
        ToastBanner {
            width: 360
            shown: false
            text: "Incorrect password"
        }
    }

    Component {
        id: shownBannerComponent
        ToastBanner {
            width: 360
            text: "Only use HWI from its official releases page."
        }
    }

    function cleanup() {
        Theme.motion.resetMode()
    }

    function test_reshown_while_fading_out_fades_back_in() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(bannerComponent, testWindow.contentItem)
        banner.shown = true
        tryCompare(banner, "opacity", 1)

        banner.shown = false
        verify(banner.visible)
        verify(banner.opacity > 0.5)
        banner.shown = true
        verify(banner.opacity > 0.5)
        tryCompare(banner, "opacity", 1)
        wait(Theme.motion.fast * 2)
        compare(banner.opacity, 1)
        compare(banner.visible, true)
    }

    // A banner that is shown from the start, on a page that is already up,
    // draws instead of keeping an empty space, and still auto-dismisses.
    function test_shown_when_created_draws() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(shownBannerComponent, testWindow.contentItem)
        verify(banner.visible)
        compare(banner.opacity, 1)

        const dismissing = createTemporaryObject(shownBannerComponent, testWindow.contentItem, { dismissAfter: 1 })
        tryCompare(dismissing, "opacity", 0, 3000)
    }

    function test_disabled_action_does_not_trigger() {
        const banner = createTemporaryObject(bannerComponent, testWindow.contentItem,
            {objectName: "banner", actionText: "Open", shown: true})
        const button = findChild(banner, "bannerActionButton")
        let triggered = 0
        banner.actionTriggered.connect(function() { ++triggered })

        banner.actionEnabled = false
        compare(button.enabled, false)
        mouseClick(button)
        compare(triggered, 0)

        banner.actionEnabled = true
        mouseClick(button)
        compare(triggered, 1)
    }

    function test_interrupting_fade_out_with_persistent_error_does_not_dismiss() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(shownBannerComponent, testWindow.contentItem, {
            tone: ToastBanner.Success,
            text: "Transaction submitted for rebroadcast.",
            dismissAfter: 1
        })
        let dismissedCount = 0
        banner.dismissed.connect(function() { ++dismissedCount })

        // Wait until the auto-dismiss fade-out starts before interrupting it with a persistent error.
        tryVerify(function() { return banner.opacity < 1.0 && banner.opacity > 0.0 }, 3000)

        banner.tone = ToastBanner.Error
        banner.text = "Could not rebroadcast transaction: Mempool full"
        banner.dismissAfter = 0
        banner.restartDismissTimer()

        compare(dismissedCount, 0)
        compare(banner.opacity, 1)
        compare(banner.visible, true)
        wait(Theme.motion.fast * 2)
        compare(dismissedCount, 0)
        compare(banner.opacity, 1)
        compare(banner.visible, true)
    }
}
