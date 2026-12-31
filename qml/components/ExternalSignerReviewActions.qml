// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../controls"

Item {
    id: root

    property var wallet
    property string buttonObjectName: ""
    property string statusObjectName: ""
    property bool canSend: true

    readonly property int approvalState: root.wallet && root.wallet.payment
        ? root.wallet.payment.externalSignerApprovalState
        : WalletPayment.ExternalSignerInitial
    readonly property string errorMessage: root.wallet && root.wallet.payment
        ? root.wallet.payment.externalSignerApprovalError
        : ""
    readonly property bool busy: root.wallet && root.wallet.payment
        ? root.wallet.payment.transactionOperationBusy
        : false

    readonly property string statusText: {
        if (approvalState === WalletPayment.ExternalSignerPartiallySigned) {
            return root.wallet && root.wallet.payment.currentTransactionReviewMessage.length > 0
                ? root.wallet.payment.currentTransactionReviewMessage
                : qsTr("Signed on external signer. More signatures are required.")
        }
        if (!canSend) return ""
        if (approvalState === WalletPayment.ExternalSignerSigned) return qsTr("Signed on external signer. Ready to send.")
        if (approvalState === WalletPayment.ExternalSignerWaiting) return qsTr("Waiting for approval on external signer.")
        if (approvalState === WalletPayment.ExternalSignerFailed) return errorMessage
        return qsTr("Approve on external signer to broadcast this transaction.")
    }
    readonly property color statusColor: {
        if (approvalState === WalletPayment.ExternalSignerSigned) return Theme.color.successText
        if (approvalState === WalletPayment.ExternalSignerFailed) return Theme.color.dangerText
        return Theme.color.neutral7
    }
    readonly property string buttonText: {
        if (approvalState === WalletPayment.ExternalSignerSigned) return qsTr("Send")
        if (approvalState === WalletPayment.ExternalSignerPartiallySigned) return qsTr("More signatures required")
        if (approvalState === WalletPayment.ExternalSignerWaiting) return qsTr("Waiting for approval…")
        if (approvalState === WalletPayment.ExternalSignerFailed) return qsTr("Retry external signer")
        return qsTr("Approve on external signer")
    }

    signal sendRequested()

    Layout.fillWidth: true
    implicitHeight: actionsColumn.height

    ColumnLayout {
        id: actionsColumn
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: Theme.space.xl

        CoreText {
            objectName: root.statusObjectName
            Layout.fillWidth: true
            visible: root.statusText.length > 0
            horizontalAlignment: Text.AlignLeft
            wrap: true
            text: root.statusText
            textStyle: Theme.text.body
            color: root.statusColor
        }

        PrimaryButton {
            objectName: root.buttonObjectName
            Layout.fillWidth: true
            text: root.buttonText
            enabled: root.canSend && !root.busy
                && root.approvalState !== WalletPayment.ExternalSignerWaiting
                && root.approvalState !== WalletPayment.ExternalSignerPartiallySigned
            onClicked: {
                if (root.approvalState === WalletPayment.ExternalSignerSigned) {
                    root.sendRequested()
                } else if (root.wallet && root.wallet.payment) {
                    root.wallet.payment.approveExternalSignerTransaction()
                }
            }
        }
    }
}
