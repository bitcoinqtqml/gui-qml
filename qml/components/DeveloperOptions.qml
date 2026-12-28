// Copyright (c) 2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import org.bitcoincore.qt 1.0
import QtQuick.Layouts 1.15
import "../controls"

ColumnLayout {
    id: root
    property bool showRestartNotice: false
    property int surfaceLevel: 0
    property string dbcacheText: String(ApplicationModels.optionsModel.dbcacheSizeMiB)
    property string scriptThreadsText: String(ApplicationModels.optionsModel.scriptThreads)
    property string dbcacheError: ""
    property string scriptThreadsError: ""
    readonly property var coreStatuses: ApplicationModels.optionsModel.coreSettingStatuses

    spacing: Theme.space.xxl

    ToastBanner {
        shown: root.showRestartNotice
        Layout.fillWidth: true
        text: qsTr("Restart the application for these changes to take effect.")
    }

    FormSection {
        objectName: "developerSettingsSection"
        Layout.fillWidth: true
        surfaceLevel: root.surfaceLevel

        TextFieldRow {
            id: dbcacheRow
            Layout.fillWidth: true
            title: qsTr("Database cache size (MiB)")
            dividerColor: Theme.color.surface(root.surfaceLevel + 2)
            enabled: (root.coreStatuses.dbcache || ({})).canEdit !== false
            supportingText: (root.coreStatuses.dbcache || ({})).infoText || ""
            errorText: root.dbcacheError
            fieldObjectName: "developerDbcacheField"
            fieldWidth: 88
            text: root.dbcacheText
            validator: IntegerInputValidator {
                id: dbcacheValidator
                bottom: ApplicationModels.optionsModel.minDbcacheSizeMiB
                top: ApplicationModels.optionsModel.maxDbcacheSizeMiB
                onInputRejected: dbcacheRow.editingFinished()
            }
            onTextEdited: function(text) {
                root.dbcacheText = text
                root.dbcacheError = ""
            }
            onEditingFinished: {
                root.dbcacheError = ApplicationModels.optionsModel.commitDbcacheSizeMiB(dbcacheRow.text, dbcacheValidator.locale)
                if (root.dbcacheError.length === 0) {
                    root.dbcacheText = String(ApplicationModels.optionsModel.dbcacheSizeMiB)
                }
            }
        }

        TextFieldRow {
            id: scriptThreadsRow
            Layout.fillWidth: true
            title: qsTr("Script verification threads")
            showDivider: false
            enabled: (root.coreStatuses.par || ({})).canEdit !== false
            supportingText: (root.coreStatuses.par || ({})).infoText || ""
            errorText: root.scriptThreadsError
            fieldObjectName: "developerScriptThreadsField"
            fieldWidth: 88
            text: root.scriptThreadsText
            validator: IntegerInputValidator {
                id: scriptThreadsValidator
                bottom: ApplicationModels.optionsModel.minScriptThreads
                top: ApplicationModels.optionsModel.maxScriptThreads
                onInputRejected: scriptThreadsRow.editingFinished()
            }
            onTextEdited: function(text) {
                root.scriptThreadsText = text
                root.scriptThreadsError = ""
            }
            onEditingFinished: {
                root.scriptThreadsError = ApplicationModels.optionsModel.commitScriptThreads(scriptThreadsRow.text, scriptThreadsValidator.locale)
                if (root.scriptThreadsError.length === 0) {
                    root.scriptThreadsText = String(ApplicationModels.optionsModel.scriptThreads)
                }
            }
        }
    }
}
