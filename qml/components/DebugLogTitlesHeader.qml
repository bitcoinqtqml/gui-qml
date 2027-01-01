// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

import "../controls"

Control {
    id: root

    property int typeColumnWidth: 48
    property int timeColumnWidth: {
        // Read font properties so advanceWidth() re-evaluates when text scale changes.
        const pixelSize = timeMetrics.font.pixelSize
        const family = timeMetrics.font.family
        const weight = timeMetrics.font.weight
        const measured = (pixelSize > 0 && family.length >= 0 && weight >= 0)
            ? Math.ceil(timeMetrics.advanceWidth("00:00:00")) : 0
        return Math.max(80, measured + Theme.space.l)
    }
    property FontMetrics timeMetrics: FontMetrics {
        font.family: Theme.text.monoCaption.family
        font.pixelSize: Theme.text.monoCaption.pixelSize
        font.weight: Theme.text.monoCaption.weight
    }
    property int cornerRadius: Theme.radius.card

    implicitHeight: 44
    padding: 0

    background: Rectangle {
        objectName: "debugLogTitlesHeaderBackground"
        color: Theme.color.surface1
        radius: root.cornerRadius

        Rectangle {
            objectName: "debugLogTitlesHeaderBottomFill"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: parent.radius
            color: parent.color
        }

        Separator {
            objectName: "debugLogTitlesHeaderDivider"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
        }
    }

    contentItem: RowLayout {
        spacing: 0

        Item { Layout.preferredWidth: 12 }

        CoreText {
            text: qsTr("Type")
            color: Theme.color.neutral7
            textStyle: Theme.text.captionStrong
            wrap: false
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignLeft
            Layout.preferredWidth: root.typeColumnWidth
        }

        CoreText {
            text: qsTr("Time")
            color: Theme.color.neutral7
            textStyle: Theme.text.captionStrong
            wrap: false
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignLeft
            Layout.preferredWidth: root.timeColumnWidth
        }

        CoreText {
            text: qsTr("Message")
            color: Theme.color.neutral7
            textStyle: Theme.text.captionStrong
            wrap: false
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignLeft
            Layout.fillWidth: true
            Layout.minimumWidth: 0
        }

        Item { Layout.preferredWidth: 16 }
    }
}
