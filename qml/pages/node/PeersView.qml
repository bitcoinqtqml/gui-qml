// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0
import "../../controls"

Page {
    id: root
    objectName: "peers"

    signal back

    property bool showHeader: true
    property bool showBackButton: true
    readonly property int selectedNodeId: selectionController.selectedNodeId
    readonly property PeerDetailsModel selectedDetails: selectionController.selectedNodeId >= 0
        && selectionController.selectedRow >= 0
        ? ApplicationModels.peerListModelProxy.peerDetailsAt(selectionController.selectedRow)
        : null

    background: Rectangle { color: Theme.color.background }

    header: NavigationBar2 {
        visible: root.showHeader
        showBackButton: root.showBackButton
        backButtonObjectName: "peersBackButton"
        onBackClicked: root.back()
        title: qsTr("Peers")
    }

    NavigationSplitView {
        id: splitView
        objectName: "peersNavigationSplitView"
        anchors.fill: parent
        primaryMinimumWidth: 320
        primaryPreferredWidth: 430
        primaryMaximumWidth: 498
        primaryWidthRatio: 0.38
        detailMinimumWidth: 280
        separatorColor: Theme.color.surfaceDivider

        primaryComponent: Component {
            Peers {
                compact: splitView.isCompact
                showHeader: false
                popupParent: root
                selectedNodeId: root.selectedNodeId
                onPeerSelected: (nodeId) => {
                    if (selectionController.selectNodeId(nodeId)) {
                        splitView.showDetail()
                    }
                }
            }
        }

        detailComponent: Component {
            Item {
                PeerDetails {
                    anchors.fill: parent
                    visible: root.selectedDetails !== null
                    compact: splitView.isCompact
                    popupParent: root
                    details: root.selectedDetails
                    onBack: splitView.showPrimary()
                    onPeerDisconnected: (nodeId) => selectionController.handlePeerDisconnected(nodeId)
                }
                CoreText {
                    objectName: "noPeerDetailsLabel"
                    anchors.centerIn: parent
                    visible: root.selectedDetails === null
                    text: ApplicationModels.nodeModel.numPeers === 0
                        ? qsTr("No peers connected")
                        : ApplicationModels.peerListModelProxy.count === 0
                            ? qsTr("No peers match your search or filters")
                            : qsTr("Select a peer to view its details")
                    textStyle: Theme.text.description
                    color: Theme.color.neutral6
                }
            }
        }
    }

    PeerSelectionController {
        id: selectionController
        objectName: "peerSelectionController"
        model: ApplicationModels.peerListModelProxy
        autoSelectFirst: !splitView.isCompact
        onSelectionCleared: splitView.showPrimary()
    }
}
