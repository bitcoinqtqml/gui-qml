// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0

import "../../controls"
import "../../components"

SettingsPage {
    id: root
    objectName: "walletDescriptorsPage"

    property var wallet: null
    property var clipboard: Clipboard
    readonly property var descriptorsModel: root.wallet ? root.wallet.descriptors : null
    readonly property WalletDescriptorExportListModel activeExports: descriptorsModel ? descriptorsModel.activeExports : null
    // Descriptors that no longer give out addresses but may still hold funds.
    readonly property WalletDescriptorExportListModel inactiveExports: descriptorsModel ? descriptorsModel.inactiveExports : null
    readonly property int activeCount: activeExports ? activeExports.count : 0
    readonly property int inactiveCount: inactiveExports ? inactiveExports.count : 0
    readonly property int totalCount: activeCount + inactiveCount
    readonly property bool coversChange: !!descriptorsModel && descriptorsModel.coversChange
    readonly property string sharedFingerprint: descriptorsModel ? descriptorsModel.sharedFingerprint : ""

    signal descriptorRequested(string addressType)

    title: qsTr("Descriptors")
    backButtonObjectName: "walletDescriptorsBackButton"
    maximumContentWidth: 706
    contentSpacing: Theme.space.l

    function shortKey(key) {
        return key.length > 17 ? key.substring(0, 8) + "..." + key.substring(key.length - 8) : key
    }

    // "sh(wpkh)" and a key become "sh(wpkh(tpubDDen...WQTz))".
    function shortDescriptor(scriptName: string, xpub: string): string {
        const scripts = scriptName.replace(/\)/g, "").split("(")
        return scripts.join("(") + "(" + shortKey(xpub) + ")".repeat(scripts.length)
    }

    DescriptorPrivacyNote {
        objectName: "descriptorsListNote"
        Layout.fillWidth: true
    }

    FormSection {
        objectName: "descriptorsTypeList"
        Layout.fillWidth: true
        title: qsTr("Address types")
        // Imported descriptors can cover receive addresses only.
        footerText: {
            if (root.sharedFingerprint === "") {
                return root.coversChange ? qsTr("Each descriptor covers receive and change addresses.") : ""
            }
            return root.coversChange
                //: %1 is the wallet's BIP32 master key fingerprint.
                ? qsTr("Fingerprint %1. Each descriptor covers receive and change addresses.").arg(root.sharedFingerprint)
                //: %1 is the wallet's BIP32 master key fingerprint.
                : qsTr("Fingerprint %1.").arg(root.sharedFingerprint)
        }

        Repeater {
            model: root.activeExports

            ListRow {
                id: descriptorRow
                required property string exportId
                required property string label
                required property string scriptName
                required property string xpub
                required property string descriptor
                required property int index
                objectName: "descriptorsType_" + descriptorRow.exportId
                Layout.fillWidth: true
                title: descriptorRow.label
                description: root.shortDescriptor(descriptorRow.scriptName, descriptorRow.xpub)
                showDivider: descriptorRow.index < root.activeCount - 1 || root.inactiveCount > 0
                showsDisclosureIndicator: true
                onClicked: root.descriptorRequested(descriptorRow.exportId)
                trailingItem: CopyButton {
                    objectName: "descriptorsTypeCopy_" + descriptorRow.exportId
                    displayMode: CopyButton.IconOnly
                    Accessible.name: qsTr("Copy %1 descriptor").arg(descriptorRow.label)
                    onCopyRequested: if (root.clipboard) root.clipboard.setText(descriptorRow.descriptor)
                }
            }
        }

        Repeater {
            model: root.inactiveExports

            ListRow {
                id: inactiveRow
                required property string label
                required property string scriptName
                required property string xpub
                required property string descriptor
                required property int index
                readonly property string rowId: "inactive" + inactiveRow.index
                objectName: "descriptorsType_" + inactiveRow.rowId
                Layout.fillWidth: true
                title: inactiveRow.label
                //: Shown under an address type in the descriptors list for keys that no longer give out new addresses, such as keys from before a password was set. %1 is a shortened descriptor.
                description: qsTr("Previous key %1").arg(root.shortDescriptor(inactiveRow.scriptName, inactiveRow.xpub))
                showDivider: inactiveRow.index < root.inactiveCount - 1
                showsDisclosureIndicator: false
                trailingItem: CopyButton {
                    objectName: "descriptorsTypeCopy_" + inactiveRow.rowId
                    displayMode: CopyButton.IconOnly
                    Accessible.name: qsTr("Copy %1 descriptor").arg(inactiveRow.label)
                    onCopyRequested: if (root.clipboard) root.clipboard.setText(inactiveRow.descriptor)
                }
            }
        }
    }

    DescriptorCopyAll {
        visible: root.totalCount > 0
        Layout.fillWidth: true
        wallet: root.wallet
        clipboard: root.clipboard
    }
}
