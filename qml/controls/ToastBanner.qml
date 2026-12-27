// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15

Rectangle {
    id: root

    // The tone picks the icon and colors; set iconSource or tintColor only
    // to depart from it.
    enum Tone { Info, Success, Warning, Error }

    property int tone: ToastBanner.Info
    property url iconSource: tone === ToastBanner.Success ? "image://images/check"
        : tone === ToastBanner.Info ? "image://images/info-filled"
        : "image://images/alert-filled"
    property color tintColor: tone === ToastBanner.Success ? Theme.color.success
        : tone === ToastBanner.Warning ? Theme.color.warning
        : tone === ToastBanner.Error ? Theme.color.danger
        : Theme.color.info
    property color iconColor: tintColor
    property string text: ""
    property string textObjectName: ""
    property color textColor: Theme.color.textFor(tintColor)
    property var messageTextStyle: Theme.text.description
    property color backgroundColor: Theme.color.tint(tintColor)
    property bool showsCloseButton: false
    property string actionText: ""
    property bool actionEnabled: true
    // When > 0, auto-emits dismissed() after this many seconds while shown.
    property int dismissAfter: 0
    // Bind shown rather than visible, so the banner fades out instead of snapping.
    property bool shown: true
    // The last message, shown while the banner fades out after its text is cleared.
    property string _displayedText: text
    // Set when dismissAfter expires; cleared when shown becomes true or reset via restartDismissTimer().
    property bool _expired: false
    readonly property bool _active: shown && !_expired

    signal actionTriggered()
    signal dismissed()

    function restartDismissTimer() {
        _expired = false
        if (dismissTimer.running) dismissTimer.restart()
    }

    color: backgroundColor
    radius: Theme.radius.card
    implicitHeight: contentRow.height + 16
    // Initial binding draws immediately when created already shown; Behavior
    // fades subsequent transitions cleanly in both directions.
    opacity: _active ? 1 : 0
    visible: _active || opacity > 0

    onTextChanged: if (text.length > 0) _displayedText = text
    onShownChanged: if (shown) _expired = false

    Behavior on opacity {
        NumberAnimation {
            duration: root._active ? Theme.motion.normal : Theme.motion.fast
            easing.type: root._active ? Theme.motion.easing.enter : Theme.motion.easing.exit
        }
    }

    Timer {
        id: dismissTimer
        running: root._active && root.visible && root.opacity === 1 && root.dismissAfter > 0
        interval: root.dismissAfter * 1000
        onTriggered: {
            root._expired = true
            root.dismissed()
        }
    }

    Item {
        id: contentFrame
        anchors.left: root.left
        anchors.right: root.right
        anchors.verticalCenter: root.verticalCenter
        anchors.leftMargin: Theme.space.l
        anchors.rightMargin: Theme.space.l
        height: contentRow.height
    }

    RowLayout {
        id: contentRow
        parent: contentFrame
        width: contentFrame.width
        spacing: Theme.space.m

        Icon {
            objectName: root.objectName !== "" ? root.objectName + "Icon" : ""
            visible: root.iconSource.toString() !== ""
            source: root.iconSource
            color: root.iconColor
            size: Theme.size.icon.xl
            Layout.preferredWidth: 24
            Layout.preferredHeight: 24
            Layout.alignment: Qt.AlignVCenter
        }

        CoreText {
            objectName: root.textObjectName
            Layout.fillWidth: true
            Layout.rightMargin: root.iconSource.toString() !== ""
                && root.actionText === ""
                && !root.showsCloseButton
                ? 24
                : 0
            text: !root._active && root.opacity > 0 ? root._displayedText : root.text
            // Banner text is a message, never markup. Without this the Text
            // default of AutoText would silently upgrade markup-looking
            // strings (an error can interpolate a filesystem path) to rich
            // text.
            textFormat: Text.PlainText
            color: root.textColor
            textStyle: root.messageTextStyle
            horizontalAlignment: root.iconSource.toString() !== "" ? Text.AlignLeft : Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            // Breaks inside a word only when it is too long for a line, such as a path.
            wrapMode: Text.Wrap
        }

        LinkButton {
            id: actionButton
            objectName: root.objectName !== "" ? root.objectName + "ActionButton" : ""
            visible: root.actionText !== ""
            enabled: root.actionEnabled
            text: root.actionText
            textStyle: Theme.text.menuItemStrong
            textColor: Qt.rgba(root.textColor.r, root.textColor.g, root.textColor.b,
                !actionButton.enabled ? 0.4 : actionButton.down ? 0.6 : actionButton.hovered ? 0.75 : 1)
            onClicked: root.actionTriggered()
        }

        Rectangle {
            visible: root.actionText !== "" && root.showsCloseButton
            Layout.preferredWidth: 1
            Layout.preferredHeight: 20
            color: Qt.rgba(root.textColor.r, root.textColor.g, root.textColor.b, 0.4)
        }

        IconButton {
            id: closeButton
            objectName: root.objectName !== "" ? root.objectName + "CloseButton" : ""
            visible: root.showsCloseButton
            size: 24
            iconSize: Theme.size.icon.s
            iconSource: "image://images/cross"
            iconColor: root.textColor
            hoverColor: root.textColor
            activeColor: root.textColor
            accessibleName: qsTr("Dismiss")
            background: Rectangle {
                radius: closeButton.backgroundRadius
                color: Qt.rgba(root.textColor.r, root.textColor.g, root.textColor.b,
                    closeButton.down ? 0.2 : closeButton.hovered ? 0.12 : 0)
            }
            onClicked: root.dismissed()
        }
    }
}
