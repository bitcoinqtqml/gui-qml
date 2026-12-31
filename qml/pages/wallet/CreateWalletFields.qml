// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import org.bitcoincore.qt 1.0
import "../../controls"

ColumnLayout {
    id: fields
    required property bool watchOnly
    required property bool creating
    required property string nameError
    required property var keyInfo
    required property var importInfo
    required property string importSummaryText
    required property bool needsAddressType
    required property bool needsBirthDate
    required property bool importReady
    required property var birthOptionsList
    signal nameEdited()
    signal submitRequested()
    property alias walletName: nameEntry.text
    property alias importText: xpubEntry.text
    property string addressTypeChoice: ""
    property string birthChoice: ""
    property alias encryptWallet: encryptCheck.checked
    property alias passwordText: passwordEntry.text
    property alias confirmText: confirmEntry.text
    readonly property bool passwordLossAcknowledged: acknowledgement.checked
    readonly property bool unencryptedWalletAcknowledged: unencryptedAcknowledgement.checked

    function clearSecrets() {
        if (passwordEntry) passwordEntry.clearSecret()
        if (confirmEntry) confirmEntry.clearSecret()
    }
    function openUnencryptedWarning() {
        unencryptedWarning.open()
    }

    spacing: 12

    LabeledTextField {
        id: nameEntry
        objectName: "createWalletNameEntry"
        // Editing clears the load status, which would hide Cancel import.
        enabled: !fields.creating
        Layout.fillWidth: true
        label: qsTr("Wallet name")
        fieldObjectName: "createWalletNameInput"
        placeholderText: qsTr("e.g. My bitcoin wallet")
        supportingText: qsTr("You cannot change this later.")
        fieldSurface: true
        labelSpacing: 6
        messageSpacing: 8
        fieldBackgroundColor: Theme.color.surface2
        onTextEdited: {
            fields.nameEdited()
            ApplicationModels.walletManager.clearWalletCreateStatus()
            ApplicationModels.walletManager.clearWalletLoadStatus()
        }
    }

    // Consent in a form is a checkbox; nothing applies until Create.
    FormSection {
        objectName: "createWalletSecuritySection"
        visible: !fields.watchOnly
        Layout.fillWidth: true
        Layout.topMargin: 8
        showBackground: false
        title: qsTr("Security")
        rowSpacing: 16

        CheckBox {
            id: encryptCheck
            objectName: "createWalletEncryptCheckBox"
            Layout.fillWidth: true
            text: qsTr("Encrypt this wallet with a strong password.")
            description: qsTr("Recommended")
            checked: true
            onCheckedChanged: {
                if (!checked) {
                    acknowledgement.checked = false
                    fields.clearSecrets()
                }
                if (checked) unencryptedAcknowledgement.checked = false
            }
        }

        PasswordTextField {
            id: passwordEntry
            objectName: "createWalletPasswordEntry"
            visible: encryptCheck.checked
            stripTrailingLineEndings: true
            Layout.fillWidth: true
            label: qsTr("Password")
            fieldObjectName: "createWalletPasswordInput"
            placeholderText: qsTr("Enter password…")
            fieldSurface: true
            labelSpacing: 6
            messageSpacing: 8
            fieldBackgroundColor: Theme.color.surface2
            onTextEdited: ApplicationModels.walletManager.clearWalletCreateStatus()
        }
        PasswordTextField {
            id: confirmEntry
            objectName: "createWalletConfirmPasswordEntry"
            visible: encryptCheck.checked
            stripTrailingLineEndings: true
            Layout.fillWidth: true
            label: qsTr("Confirm password")
            fieldObjectName: "createWalletPasswordRepeatInput"
            placeholderText: qsTr("Enter password again…")
            fieldSurface: true
            labelSpacing: 6
            messageSpacing: 8
            fieldBackgroundColor: Theme.color.surface2
            errorText: text.length > 0 && passwordEntry.text !== text
                ? qsTr("Passwords don't match") : ""
            onTextEdited: ApplicationModels.walletManager.clearWalletCreateStatus()
        }

        CheckBox {
            id: acknowledgement
            objectName: "createWalletPasswordConfirmToggle"
            visible: encryptCheck.checked
            Layout.fillWidth: true
            text: qsTr("I understand that if I lose or forget this password I might lose access to the bitcoin stored in this wallet.")
        }

        CheckBox {
            id: unencryptedAcknowledgement
            objectName: "createWalletUnencryptedConfirmToggle"
            visible: !encryptCheck.checked
            Layout.fillWidth: true
            text: qsTr("I understand this wallet will be unencrypted. Anyone with access to its file may be able to spend my bitcoin. I cannot set a password later.")
        }
    }

    LabeledTextArea {
        id: xpubEntry
        objectName: "createWalletXpubEntry"
        visible: fields.watchOnly
        enabled: !fields.creating
        Layout.fillWidth: true
        label: qsTr("Descriptors or extended public key")
        inputObjectName: "watchOnlyXpubInput"
        textStyle: Theme.text.monoDescription
        maximumInputHeight: 200
        //: "listdescriptors" is a Bitcoin Core command and is not translated.
        placeholderText: qsTr("Paste descriptors one per line, the output of listdescriptors, or an xpub…")
        supportingText: fields.importSummaryText
        fieldSurface: true
        labelSpacing: 6
        messageSpacing: 8
        fieldBackgroundColor: Theme.color.surface2
        errorText: fields.importInfo && fields.importInfo.status === "invalid" ? fields.importInfo.error : ""
        onTextEdited: ApplicationModels.walletManager.clearWalletLoadStatus()
    }

    DescriptorHighlighter {
        objectName: "watchOnlyImportHighlighter"
        textDocument: fields.watchOnly && xpubEntry ? xpubEntry.textDocument : null
        scriptColor: Theme.color.accentText
        originColor: Theme.color.neutral7
        keyColor: Theme.color.neutral9
        keyAlternateColor: Theme.color.neutral7
        pathColor: Theme.color.infoText
        checksumColor: Theme.color.neutral6
        jsonNameColor: Theme.color.syntaxKey
        jsonValueColor: Theme.color.neutral8
        errorColor: Theme.color.dangerTint
        errorLine: fields.importInfo && fields.importInfo.status === "invalid" && fields.importInfo.errorLine !== undefined
            ? fields.importInfo.errorLine : -1
    }

    Column {
        id: importRows
        objectName: "watchOnlyImportRows"
        // Columns take the widest row's width, so they line up.
        function columnWidth(column) {
            let width = 0
            for (let i = 0; i < rowRepeater.count; ++i) {
                const item = rowRepeater.itemAt(i)
                if (item) width = Math.max(width, item[column])
            }
            return width
        }
        readonly property int columnSpacing: 12
        readonly property real typeWidth: columnWidth("typeWidth")
        readonly property real coverageWidth: columnWidth("coverageWidth")
        readonly property real createdWidth: columnWidth("createdWidth")
        readonly property real inactiveWidth: columnWidth("inactiveWidth")
        readonly property real labelsWidth: typeWidth + coverageWidth
            + (createdWidth > 0 ? createdWidth + columnSpacing : 0)
            + (inactiveWidth > 0 ? inactiveWidth + columnSpacing : 0)
        // Below this a key elides to little more than its ellipsis, so it gets its own line.
        readonly property bool keysOnOwnLine: width - labelsWidth - 2 * columnSpacing < (keyMetrics ? keyMetrics.width : 0)
        visible: fields.watchOnly && fields.importReady && fields.importInfo && fields.importInfo.kind !== "extendedKey"
        Layout.fillWidth: true
        Layout.topMargin: -8
        spacing: 4

        TextMetrics {
            id: keyMetrics
            font.family: Theme.text.monoCaption.family
            font.pixelSize: Theme.text.monoCaption.pixelSize
            text: "[d34db33f/84h/0h/0h]"
        }

        Repeater {
            id: rowRepeater
            model: importRows.visible && fields.importInfo ? fields.importInfo.rows : []
            ColumnLayout {
                id: importRow
                required property var modelData
                required property int index
                readonly property bool inactive: modelData.ranged && !modelData.active
                readonly property real typeWidth: typeText.implicitWidth
                readonly property real coverageWidth: coverageText.implicitWidth
                readonly property real createdWidth: createdText.text.length > 0 ? createdText.implicitWidth : 0
                readonly property real inactiveWidth: inactive ? inactivePill.implicitWidth : 0
                objectName: "watchOnlyImportRow_" + index
                width: importRows.width
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: importRows.columnSpacing

                    CoreText {
                        id: typeText
                        Layout.preferredWidth: importRows.typeWidth
                        text: importRow.modelData.addressType
                        color: Theme.color.neutral8
                        textStyle: Theme.text.caption
                        wrap: false
                        horizontalAlignment: Text.AlignLeft
                    }
                    CoreText {
                        objectName: "watchOnlyImportRowKey"
                        visible: !importRows.keysOnOwnLine
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        text: importRow.modelData.key
                        color: Theme.color.neutral7
                        textStyle: Theme.text.monoCaption
                        wrap: false
                        elide: Text.ElideMiddle
                        horizontalAlignment: Text.AlignLeft
                    }
                    CoreText {
                        id: coverageText
                        objectName: "watchOnlyImportRowCoverage"
                        Layout.preferredWidth: importRows.coverageWidth
                        text: !importRow.modelData.ranged ? qsTr("single address")
                            : importRow.modelData.receive && importRow.modelData.change ? qsTr("receive and change")
                            : importRow.modelData.receive ? qsTr("receive") : qsTr("change")
                        color: Theme.color.neutral7
                        textStyle: Theme.text.caption
                        wrap: false
                        horizontalAlignment: Text.AlignLeft
                    }
                    CoreText {
                        id: createdText
                        objectName: "watchOnlyImportRowCreated"
                        visible: importRows.createdWidth > 0
                        Layout.preferredWidth: importRows.createdWidth
                        text: {
                            const format = "d MMM yyyy"
                            const created = new Date(importRow.modelData.createdTime * 1000).toLocaleDateString(Qt.locale(), format)
                            if (importRow.modelData.createdTime < 0 || !fields.importInfo || fields.importInfo.createdTime < 0
                                    || created === new Date(fields.importInfo.createdTime * 1000).toLocaleDateString(Qt.locale(), format)) {
                                return ""
                            }
                            //: %1 is the date a descriptor was created.
                            return qsTr("created %1").arg(created)
                        }
                        color: Theme.color.neutral7
                        textStyle: Theme.text.caption
                        wrap: false
                        horizontalAlignment: Text.AlignLeft
                    }
                    Item {
                        visible: importRows.inactiveWidth > 0
                        Layout.preferredWidth: importRows.inactiveWidth
                        Layout.preferredHeight: inactivePill.implicitHeight
                        StatusPill {
                            id: inactivePill
                            objectName: "watchOnlyImportRowInactive"
                            visible: importRow.inactive
                            text: qsTr("Not active")
                            showDot: false
                            leftPadding: 6
                            rightPadding: 6
                            topPadding: 1
                            bottomPadding: 1
                            implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
                        }
                    }
                    Item {
                        visible: importRows.keysOnOwnLine
                        Layout.fillWidth: true
                    }
                }
                CoreText {
                    objectName: "watchOnlyImportRowKeyLine"
                    visible: importRows.keysOnOwnLine
                    Layout.fillWidth: true
                    text: importRow.modelData.key
                    color: Theme.color.neutral7
                    textStyle: Theme.text.monoCaption
                    wrap: false
                    elide: Text.ElideMiddle
                    horizontalAlignment: Text.AlignLeft
                }
            }
        }
    }

    FormSection {
        objectName: "watchOnlyAddressType"
        visible: fields.watchOnly && fields.needsAddressType
        enabled: !fields.creating
        Layout.fillWidth: true
        Layout.topMargin: 8
        showBackground: false
        title: qsTr("Which addresses does this key use?")
        description: qsTr("An xpub does not say. Check the wallet it came from.")
        rowSpacing: 10

        ButtonGroup { id: addressTypeGroup }

        Repeater {
            model: fields.needsAddressType && fields.keyInfo ? fields.keyInfo.addressTypeOptions : []
            OptionButton {
                required property var modelData
                readonly property var descriptions: ({
                    "bech32": qsTr("Native SegWit, BIP84. Often exported as a zpub."),
                    "bech32m": qsTr("Taproot, BIP86."),
                    "p2sh-segwit": qsTr("Nested SegWit, BIP49. Often exported as a ypub."),
                    "legacy": qsTr("Legacy, BIP44.")
                })
                objectName: "watchOnlyAddressType_" + modelData.id
                Layout.fillWidth: true
                ButtonGroup.group: addressTypeGroup
                surfaceSelectionStyle: true
                text: modelData.label
                description: descriptions[modelData.id] || ""
                selected: fields.addressTypeChoice === modelData.id
                onClicked: fields.addressTypeChoice = modelData.id
            }
        }
    }

    FormSection {
        objectName: "watchOnlyBirthDate"
        visible: fields.watchOnly && fields.needsBirthDate
        enabled: !fields.creating
        Layout.fillWidth: true
        Layout.topMargin: 8
        showBackground: false
        title: qsTr("When was this wallet created?")
        rowSpacing: 10

        ButtonGroup { id: birthGroup }

        // The options change with the node's oldest block, so they sit outside the layout.
        Column {
            id: birthColumn
            Layout.fillWidth: true
            spacing: 10

            Repeater {
                model: fields.birthOptionsList
                OptionButton {
                    required property var modelData
                    objectName: "watchOnlyBirth_" + modelData.choice
                    width: birthColumn.width
                    enabled: modelData.available === true
                    ButtonGroup.group: birthGroup
                    surfaceSelectionStyle: true
                    text: modelData.text
                    description: enabled ? modelData.description
                        : qsTr("This node doesn't have the blocks from then, so it can't find those transactions.")
                    selected: enabled && fields.birthChoice === modelData.choice
                    onClicked: fields.birthChoice = modelData.choice
                }
            }
        }
    }

    RowLayout {
        id: scanNoteRow
        visible: fields.watchOnly && fields.creating
        Layout.fillWidth: true
        spacing: 8

        SpinningIndicator {
            Layout.alignment: Qt.AlignTop
            running: scanNoteRow.visible
            color: Theme.color.neutral7
        }
        CoreText {
            objectName: "watchOnlyScanNote"
            Layout.fillWidth: true
            text: ApplicationModels.walletManager.importProgress >= 0
                //: %1 is how much of the blockchain has been searched, in percent.
                ? qsTr("Looking for this wallet's transactions, %1% done. Cancelling deletes the new wallet.")
                    .arg(ApplicationModels.walletManager.importProgress)
                : qsTr("Looking for this wallet's transactions. This can take a while.")
            color: Theme.color.neutral7
            textStyle: Theme.text.caption
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }
    }

    CoreText {
        objectName: "createWalletFormErrorText"
        visible: text.length > 0
        Layout.fillWidth: true
        text: fields.nameError.length > 0 ? fields.nameError
            : fields.watchOnly ? ApplicationModels.walletManager.walletLoadError : ApplicationModels.walletManager.walletCreateError
        color: Theme.color.dangerText
        textStyle: Theme.text.caption
        wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignLeft
    }

    AlertPopup {
        id: unencryptedWarning
        objectName: "createWalletUnencryptedWarning"
        parent: Overlay.overlay
        confirmOnReturn: false
        title: qsTr("Create without encryption?")
        message: qsTr("This wallet file will be unencrypted. Anyone with access to it may be able to spend your bitcoin. You won't be able to set a password later.")
        AlertAction {
            text: qsTr("Cancel")
            role: AlertAction.Cancel
            buttonObjectName: "createWalletWarningCancelButton"
        }
        AlertAction {
            text: qsTr("Create wallet")
            role: AlertAction.Normal
            buttonObjectName: "createWalletWarningConfirmButton"
            onTriggered: fields.submitRequested()
        }
    }
}
