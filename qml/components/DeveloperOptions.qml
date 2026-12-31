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
    property string dbcacheError: ""
    property string scriptThreadsError: ""
    readonly property CoreSettingEntryModel dbcacheSetting: ApplicationModels.optionsModel.coreSettings.entry("dbcache")
    readonly property CoreSettingEntryModel parSetting: ApplicationModels.optionsModel.coreSettings.entry("par")

    spacing: Theme.space.xxl

    ToastBanner {
        objectName: "developerRestartNotice"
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
            objectName: "developerDbcacheRow"
            Layout.fillWidth: true
            title: qsTr("Database cache size (MiB)")
            dividerColor: Theme.color.surface(root.surfaceLevel + 2)
            enabled: root.dbcacheSetting.canEdit
            supportingText: root.dbcacheSetting.infoText
            errorText: root.dbcacheError
            fieldObjectName: "developerDbcacheField"
            fieldWidth: 88
            tracksValue: true
            value: String(ApplicationModels.optionsModel.dbcacheSizeMiB)
            validator: IntegerInputValidator {
                id: dbcacheValidator
                bottom: ApplicationModels.optionsModel.minDbcacheSizeMiB
                top: ApplicationModels.optionsModel.maxDbcacheSizeMiB
                onInputRejected: dbcacheRow.editingFinished()
            }
            onTextEdited: root.dbcacheError = ""
            onEditingFinished: {
                root.dbcacheError = ApplicationModels.optionsModel.commitDbcacheSizeMiB(dbcacheRow.text, dbcacheValidator.locale)
                if (root.dbcacheError.length === 0) {
                    dbcacheRow.reset()
                }
            }
        }

        TextFieldRow {
            id: scriptThreadsRow
            objectName: "developerScriptThreadsRow"
            Layout.fillWidth: true
            title: qsTr("Script verification threads")
            showDivider: false
            enabled: root.parSetting.canEdit
            supportingText: root.parSetting.infoText
            errorText: root.scriptThreadsError
            fieldObjectName: "developerScriptThreadsField"
            fieldWidth: 88
            tracksValue: true
            value: String(ApplicationModels.optionsModel.scriptThreads)
            validator: IntegerInputValidator {
                id: scriptThreadsValidator
                bottom: ApplicationModels.optionsModel.minScriptThreads
                top: ApplicationModels.optionsModel.maxScriptThreads
                onInputRejected: scriptThreadsRow.editingFinished()
            }
            onTextEdited: root.scriptThreadsError = ""
            onEditingFinished: {
                root.scriptThreadsError = ApplicationModels.optionsModel.commitScriptThreads(scriptThreadsRow.text, scriptThreadsValidator.locale)
                if (root.scriptThreadsError.length === 0) {
                    scriptThreadsRow.reset()
                }
            }
        }
    }
}
