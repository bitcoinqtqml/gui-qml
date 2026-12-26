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

    Component {
        id: hiddenBannerContainerComponent
        Item {
            property alias banner: nestedBanner
            visible: false
            width: 400
            height: 200

            ToastBanner {
                id: nestedBanner
                width: 360
                tone: ToastBanner.Success
                text: "Queued notice"
                dismissAfter: 1
            }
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

    function test_auto_dismiss_cancels_when_made_persistent_and_restarts_on_reshow() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(shownBannerComponent, testWindow.contentItem, {
            tone: ToastBanner.Success,
            text: "Saved",
            dismissAfter: 1
        })
        let dismissedCount = 0
        banner.dismissed.connect(function() { ++dismissedCount })

        // Switching to persistent cancels the running auto-dismiss countdown.
        wait(400)
        banner.tone = ToastBanner.Error
        banner.text = "Persistent error"
        banner.dismissAfter = 0
        wait(900)
        compare(dismissedCount, 0)
        compare(banner.opacity, 1)
        compare(banner.visible, true)

        // Enabling auto-dismiss again triggers dismissal and fades out to hidden.
        banner.dismissAfter = 1
        tryCompare(banner, "visible", false, 3000)
        compare(dismissedCount, 1)
        compare(banner.opacity, 0)

        // Hiding and reshowing resets the expired state cleanly.
        banner.shown = false
        banner.shown = true
        tryCompare(banner, "opacity", 1, 1500)
        compare(banner.visible, true)
    }

    function test_restart_dismiss_timer_extends_visible_banner_and_holds_text_during_exit_fade() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(shownBannerComponent, testWindow.contentItem, {
            objectName: "toast",
            textObjectName: "toastText",
            text: "First notice",
            dismissAfter: 1
        })
        let dismissedCount = 0
        banner.dismissed.connect(function() { ++dismissedCount })

        wait(600)
        banner.text = "Second notice"
        banner.restartDismissTimer()
        wait(600)
        // Without restarting, the original 1s timer would have already fired at 1200ms.
        compare(dismissedCount, 0)
        compare(banner.opacity, 1)

        // Clearing text while hiding retains the last non-empty text during the exit fade.
        banner.shown = false
        banner.text = ""
        verify(banner.visible)
        compare(findChild(banner, "toastText").text, "Second notice")
        tryCompare(banner, "visible", false, 1500)
        compare(banner.opacity, 0)
    }

    function test_motion_off_hides_and_shows_immediately() {
        Theme.motion.mode = "off"
        const banner = createTemporaryObject(bannerComponent, testWindow.contentItem)
        compare(banner.visible, false)
        compare(banner.opacity, 0)

        banner.shown = true
        compare(banner.visible, true)
        compare(banner.opacity, 1)

        banner.shown = false
        compare(banner.visible, false)
        compare(banner.opacity, 0)
    }

    function test_persistent_error_interrupting_auto_dismiss_fade_out_is_not_dismissed() {
        Theme.motion.mode = "full"
        const banner = createTemporaryObject(shownBannerComponent, testWindow.contentItem, {
            tone: ToastBanner.Success,
            text: "Rebroadcasted",
            dismissAfter: 1
        })
        let dismissedCount = 0
        let interrupted = false
        banner.dismissed.connect(function() { ++dismissedCount })
        banner.opacityChanged.connect(function() {
            if (dismissedCount === 1 && !interrupted && banner.opacity < 1) {
                interrupted = true
                // A new persistent error arriving mid-fade must cancel the exit fade without emitting dismissed() again.
                banner.tone = ToastBanner.Error
                banner.text = "Rebroadcast failed"
                banner.dismissAfter = 0
                banner.restartDismissTimer()
            }
        })

        tryVerify(function() { return interrupted }, 3000)
        tryCompare(banner, "opacity", 1, 1500)
        wait(Theme.motion.fast * 2)
        compare(dismissedCount, 1)
        compare(banner.visible, true)
        compare(banner.opacity, 1)
    }

    function test_auto_dismiss_waits_until_parent_is_visible() {
        Theme.motion.mode = "full"
        const container = createTemporaryObject(hiddenBannerContainerComponent, testWindow.contentItem)
        const banner = container.banner
        let dismissedCount = 0
        banner.dismissed.connect(function() { ++dismissedCount })

        wait(1200)
        compare(dismissedCount, 0)
        compare(banner.opacity, 1)

        container.visible = true
        tryCompare(banner, "visible", false, 3000)
        compare(dismissedCount, 1)
        compare(banner.opacity, 0)
    }
}
