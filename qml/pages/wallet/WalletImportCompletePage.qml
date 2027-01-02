// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0
import "../../controls"
import "../../components"

OnboardingView {
    id: root
    objectName: "importWalletSuccessPage"
    showNavigationBar: false
    usesSharedNavigation: true
    signal done()

    title: ""
    heading: qsTr("Import complete")
    subheading: qsTr("Your wallet was added successfully. We recommend running a health check to make sure that everything works as expected.")
    maximumContentWidth: 800
    showBackButton: false
    showCloseButton: false
    primaryButtonText: ""
    secondaryButtonText: qsTr("Go to wallet")
    secondaryButtonObjectName: "importWalletSuccessOverviewButton"
    onSecondaryClicked: root.done()

    imageView: WalletSuccessBadge {
        objectName: "importWalletSuccessBadge"
    }

    childView: FormSection {
        objectName: "importWalletInfoSection"
        surfaceLevel: 1
        rowSpacing: 0
        footerText: ApplicationModels.walletManager.lastImportedWalletBackupPath.length > 0
            //: Footer note shown on the import completion page when legacy migration saved a legacy backup copy on disk.
            ? qsTr("Migration saved a legacy backup copy at the path above. Keep it safe or delete it once you have verified your migrated wallet.")
            : ""

        ValueRow {
            Layout.fillWidth: true
            title: qsTr("Wallet name")
            valueObjectName: "importWalletSuccessWalletName"
            value: ApplicationModels.walletManager.lastImportedWalletName.length > 0
                ? ApplicationModels.walletManager.lastImportedWalletName : qsTr("Unknown")
            valueWrap: true
        }
        ValueRow {
            Layout.fillWidth: true
            title: qsTr("Key scheme")
            valueObjectName: "importWalletSuccessKeyScheme"
            value: ApplicationModels.walletManager.lastImportedWalletKeyScheme.length > 0
                ? ApplicationModels.walletManager.lastImportedWalletKeyScheme : qsTr("Unknown")
            valueWrap: true
            showDivider: ApplicationModels.walletManager.lastImportedWalletBackupPath.length > 0
        }
        ValueRow {
            Layout.fillWidth: true
            visible: ApplicationModels.walletManager.lastImportedWalletBackupPath.length > 0
            //: Label for the legacy backup copy left on disk after migrating an imported legacy wallet backup.
            title: qsTr("Legacy backup copy")
            valueObjectName: "importWalletSuccessBackupPath"
            value: ApplicationModels.walletManager.lastImportedWalletBackupPath
            valueWrap: true
            showDivider: false
        }
    }
}
