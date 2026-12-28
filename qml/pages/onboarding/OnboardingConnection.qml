// Copyright (c) 2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15
import QtQuick.Layouts 1.15
import "../../controls"
import "../../components"
import "../settings"

OnboardingView {
    id: root
    objectName: "onboardingConnection"
    signal back()
    signal next()
    required property var settingsModel

    surfaceLevel: 0
    backButtonInFooter: true
    backButtonObjectName: "onboardingWizardBackButton"
    autoNavigateBack: false
    maximumContentWidth: 640
    childTopMargin: 24
    heading: qsTr("Connect to the network")
    subheading: qsTr("The application will connect to the Bitcoin network and start downloading and verifying transactions. This may take several hours, or even days, based on your connection.")
    imageSource: Theme.image.storage
    imageSize: 200
    primaryButtonText: qsTr("Start")
    primaryButtonObjectName: "onboardingConnectionButton"
    primaryButtonEnabled: root.settingsModel.canFinish
    onBackClicked: {
        root.settingsModel.cancelSubmission()
        root.back()
    }
    onPrimaryClicked: root.next()

    childView: ColumnLayout {
        spacing: Theme.space.l

        LinkButton {
            objectName: "connectionSettingsButton"
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Network settings")
            enabled: !root.settingsModel.submissionPending
            onClicked: connectionPopup.open()
        }

        CoreText {
            objectName: "onboardingConnectionSubmissionError"
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.settingsModel.submissionError
            color: Theme.color.dangerText
            textStyle: Theme.text.description
        }
    }

    OnboardingSettingsPopup {
        id: connectionPopup
        objectName: "onboardingConnectionSettingsPopup"
        closeButtonObjectName: "onboardingConnectionSettingsCloseButton"
        initialPage: ConnectionSettingsPage {
            settingsModel: root.settingsModel
            onboardingModal: true
        }
    }
}
