// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import org.bitcoincore.qt 1.0
import QtQuick.Layouts 1.15
import "../controls"

ColumnLayout {
    id: root
    property string txid: ""
    property bool timestampKnown: false
    property double timestamp: 0
    property bool feeKnown: false
    property double feeSat: 0
    property bool feeRateKnown: false
    property double feeRateSatPerVb: 0
    property bool statusKnown: false
    property bool blockHeightKnown: false
    property int blockHeight: 0
    property int depth: 0
    property double size: 0
    property double virtualSize: 0
    property double weight: 0
    property bool versionKnown: false
    property double version: 0
    property bool lockTimeKnown: false
    property double lockTime: 0
    property bool signalsRbfKnown: false
    property bool signalsRbf: false
    property bool coinbase: false
    property string rawTransaction: ""
    property bool showTransactionId: true
    property bool showBlock: true
    property bool showRawTransaction: true
    property bool hidesAmounts: false
    readonly property bool amountsHidden: hidesAmounts && ApplicationModels.optionsModel.hideAmounts
    readonly property string unavailable: qsTr("Unavailable")
    readonly property var overviewFields: [
        {key: "Timestamp", title: qsTr("Timestamp"), value: root.timestampKnown
            ? Qt.formatDateTime(new Date(root.timestamp * 1000), "yyyy-MM-dd hh:mm:ss") : unavailable},
        {key: "Fee", title: qsTr("Network fee"), value: root.coinbase ? qsTr("Not applicable")
            : root.feeKnown ? qsTr("%1 sats").arg(root.feeSat.toLocaleString(Qt.locale(), 'f', 0)) : unavailable,
            amountValue: !root.coinbase && root.feeKnown, hidesAmount: root.hidesAmounts},
        {key: "FeeRate", mono: true, title: qsTr("Fee rate"), value: root.coinbase ? qsTr("Not applicable")
            : root.feeRateKnown ? qsTr("%1 sat/vB").arg(root.feeRateSatPerVb.toLocaleString(Qt.locale(), 'f', 2)) : unavailable,
            amountValue: !root.coinbase && root.feeRateKnown, hidesAmount: root.hidesAmounts},
        {key: "Block", title: qsTr("Block"), value: !root.statusKnown ? unavailable
            : root.blockHeightKnown && root.depth > 0 ? String(root.blockHeight)
            : root.depth > 0 ? unavailable : qsTr("Not mined"), hidden: !root.showBlock}
    ].filter(function(field) { return !field.hidden })
    readonly property var detailFields: [
        {key: "Size", mono: true, title: qsTr("Size"), value: root.size > 0 ? qsTr("%1 bytes").arg(root.size) : unavailable,
            amountValue: root.size > 0, hidesAmount: root.hidesAmounts},
        {key: "VirtualSize", mono: true, title: qsTr("Virtual size"), value: root.virtualSize > 0 ? qsTr("%1 vB").arg(root.virtualSize) : unavailable,
            amountValue: root.virtualSize > 0, hidesAmount: root.hidesAmounts},
        {key: "Weight", mono: true, title: qsTr("Weight units"), value: root.weight > 0 ? qsTr("%1 WU").arg(root.weight) : unavailable,
            amountValue: root.weight > 0, hidesAmount: root.hidesAmounts},
        {key: "Version", mono: true, title: qsTr("Version"), value: root.versionKnown ? String(root.version) : unavailable},
        {key: "LockTime", mono: true, title: qsTr("Locktime"), value: root.lockTimeKnown ? String(root.lockTime) : unavailable},
        {key: "Rbf", title: qsTr("Replace by fee"), value: root.coinbase ? qsTr("Not applicable")
            : !root.signalsRbfKnown ? unavailable
            : root.signalsRbf ? qsTr("Signaled") : qsTr("Not signaled")}
    ]

    spacing: 28

    FormSection {
        objectName: "transactionOverviewSection"
        Layout.fillWidth: true
        title: qsTr("Overview")
        sectionSpacing: Theme.space.ml

        FormRow {
            id: idRow
            objectName: "transactionIdRow"
            visible: root.showTransactionId && root.txid.length > 0
            Layout.fillWidth: true
            implicitWidth: 0
            minimumRowHeight: 56
            title: qsTr("Transaction ID")
            titleColor: Theme.color.neutral7
            titleTextStyle: Theme.text.caption
            bodyItem: AddressLabel {
                objectName: "transactionIdValue"
                Layout.alignment: Qt.AlignLeft
                Layout.preferredWidth: Math.min(naturalWidth, idRow.availableWidth)
                address: root.txid
                textStyle: Theme.text.monoCaption
                surfaceLevel: 2
                truncateWhenNeeded: true
                leftPadding: 0
                rightPadding: 0
                Accessible.name: showCopiedStatus ? qsTr("Copied") : qsTr("Copy transaction ID")
            }
        }
        TransactionDetailsGrid {
            objectName: "transactionOverviewGrid"
            fields: root.overviewFields
            wideColumns: 4
        }
    }

    FormSection {
        objectName: "transactionTechnicalDetailsSection"
        Layout.fillWidth: true
        title: qsTr("Details")
        sectionSpacing: Theme.space.ml
        TransactionDetailsGrid {
            objectName: "transactionDetailsGrid"
            fields: root.detailFields
            wideColumns: 3
            lastRowDivider: root.showRawTransaction
        }
        FormRow {
            objectName: "transactionRawRow"
            visible: root.showRawTransaction
            Layout.fillWidth: true
            implicitWidth: 0
            title: qsTr("Raw transaction")
            titleColor: Theme.color.neutral7
            titleTextStyle: Theme.text.caption
            showDivider: false
            trailingItem: CopyButton {
                objectName: "transactionRawCopyButton"
                enabled: root.rawTransaction.length > 0
                onCopyRequested: Clipboard.setText(root.rawTransaction)
            }
            bodyItem: ScrollView {
                id: rawScroll
                objectName: "transactionRawScroll"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(180, Math.max(24, rawText.contentHeight))
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                SelectableText {
                    id: rawText
                    objectName: "transactionRawText"
                    width: rawScroll.availableWidth
                    text: root.visible ? root.rawTransaction : ""
                    placeholderText: root.unavailable
                    wrapMode: TextEdit.WrapAnywhere
                    textStyle: Theme.text.monoCaption
                    Accessible.name: qsTr("Raw transaction")
                }
            }
        }
    }

}
