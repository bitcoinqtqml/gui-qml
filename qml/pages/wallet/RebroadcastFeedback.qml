// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0
import "../../controls"

Item {
    id: root
    property WalletQmlModel wallet: null
    property bool active: true
    property string currentTxid: ""
    property int successDismissSeconds: 4

    property WalletQmlModel _previousWallet: null
    readonly property bool hasFeedback: wallet !== null && !!wallet.hasRebroadcastFeedback
    readonly property bool isError: hasFeedback && !!wallet.rebroadcastFeedbackIsError
    readonly property string feedbackTxid: hasFeedback ? wallet.rebroadcastFeedbackTxid : ""
    readonly property string feedbackError: hasFeedback ? wallet.rebroadcastFeedbackError : ""

    function shortTxid(txid) {
        return txid.length > 16 ? txid.substring(0, 8) + "…" + txid.slice(-8) : txid
    }

    function messageText() {
        if (!hasFeedback) return ""
        const otherOpenDetail = currentTxid.length > 0 && feedbackTxid.length > 0 && currentTxid !== feedbackTxid
        if (isError) {
            if (otherOpenDetail) {
                return feedbackError.length > 0
                    //: Error toast when rebroadcasting a different transaction than the one currently open. %1 is a shortened txid; %2 is the localized reason.
                    ? qsTr("Could not rebroadcast transaction %1: %2").arg(shortTxid(feedbackTxid)).arg(feedbackError)
                    //: Error toast when rebroadcasting a different transaction than the one currently open. %1 is a shortened txid.
                    : qsTr("Could not rebroadcast transaction %1.").arg(shortTxid(feedbackTxid))
            }
            return feedbackError.length > 0
                //: Error toast when rebroadcasting a wallet transaction fails. %1 is the localized reason.
                ? qsTr("Could not rebroadcast transaction: %1").arg(feedbackError)
                //: Error toast when rebroadcasting a wallet transaction fails without a specific reason.
                : qsTr("Could not rebroadcast transaction.")
        }
        if (otherOpenDetail) {
            //: Confirmation toast when a different transaction than the one currently open is submitted for rebroadcast. %1 is a shortened txid.
            return qsTr("Transaction %1 submitted for rebroadcast.").arg(shortTxid(feedbackTxid))
        }
        //: Confirmation toast when a wallet transaction is submitted for rebroadcast.
        return qsTr("Transaction submitted for rebroadcast.")
    }

    onWalletChanged: {
        if (_previousWallet && _previousWallet !== wallet) {
            _previousWallet.clearRebroadcastFeedback()
        }
        _previousWallet = wallet
    }

    Connections {
        target: root.wallet
        function onRebroadcastFeedbackPresented() {
            if (root.active && root.hasFeedback) toast.restartDismissTimer()
        }
    }

    implicitHeight: toast.implicitHeight

    Rectangle {
        visible: toast.visible
        anchors.fill: toast
        radius: toast.radius
        color: Theme.color.background
    }

    ToastBanner {
        id: toast
        objectName: "activityRebroadcastToast"
        anchors.fill: parent
        shown: root.active && root.hasFeedback
        tone: root.isError ? ToastBanner.Error : ToastBanner.Success
        text: root.messageText()
        textObjectName: "activityRebroadcastToastText"
        showsCloseButton: true
        dismissAfter: root.hasFeedback && !root.isError ? root.successDismissSeconds : 0
        onDismissed: if (root.wallet) root.wallet.dismissRebroadcastFeedback()
    }
}
