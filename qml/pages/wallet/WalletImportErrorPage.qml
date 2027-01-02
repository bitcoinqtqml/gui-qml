// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0
import QtQuick.Layouts 1.15
import "../../controls"
import "../../components"

OnboardingView {
    id: root
    objectName: "walletImportErrorPage"
    showNavigationBar: false
    usesSharedNavigation: true
    property bool modalView: false
    property bool canMigrate: ApplicationModels.walletManager.walletImportCanMigrate
    property bool migrating: ApplicationModels.walletManager.walletMigrationInProgress
    property string migrationError: ""
    signal cancel()
    signal retryRequested()
    signal migrateRequested()

    title: ""
    heading: ApplicationModels.walletManager.walletImportErrorTitle
    subheading: ApplicationModels.walletManager.walletImportErrorDescription
    headingObjectName: "importWalletErrorTitle"
    subheadingObjectName: "importWalletErrorDescription"
    maximumContentWidth: 800
    showBackButton: !root.migrating
    showCloseButton: modalView && !root.migrating
    primaryButtonText: root.canMigrate
        //: Primary button text shown while restoring and migrating a legacy wallet backup.
        ? (root.migrating ? qsTr("Migrating…")
            //: Primary button text offering to restore and migrate a legacy wallet backup.
            : qsTr("Restore and migrate"))
        : ""
    primaryButtonObjectName: "importWalletMigrateButton"
    primaryButtonEnabled: root.canMigrate && !root.migrating && !ApplicationModels.walletManager.walletOperationInProgress
    secondaryButtonText: qsTr("Choose another file")
    secondaryButtonObjectName: "importWalletChooseAnotherFileButton"
    onCloseClicked: root.cancel()
    onPrimaryClicked: root.migrateRequested()
    onSecondaryClicked: root.retryRequested()

    imageView: Item {
        implicitWidth: 72
        implicitHeight: 72
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: Theme.color.danger
        }
        Icon {
            anchors.centerIn: parent
            source: "qrc:/icons/cross.svg"
            color: Theme.color.accentForeground
            size: 26
        }
    }

    childView: ColumnLayout {
        objectName: "importWalletErrorView"
        spacing: 12
        CoreText {
            objectName: "importWalletErrorHelpText"
            Layout.fillWidth: true
            visible: text.length > 0
            text: ApplicationModels.walletManager.walletImportErrorHelpText
            color: Theme.color.neutral6
            textStyle: Theme.text.caption
            wrap: true
            horizontalAlignment: Text.AlignHCenter
        }
        CoreText {
            objectName: "importWalletMigrationErrorText"
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.migrationError
            color: Theme.color.dangerText
            textStyle: Theme.text.body
            wrap: true
            horizontalAlignment: Text.AlignHCenter
        }
    }
}
