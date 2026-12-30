// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/walletnavigationcontroller.h>

#include <QtTest/QtTest>

class WalletNavigationControllerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void controllerExposesNoPassThroughWalletRelays();
    void settingsSectionRoutingWaitsForTabAndViewInEitherOrder();
    void settingsSectionRoutingAppliesImmediatelyWhenReadyAndCancelsOnLeave();
    void backupStartsOnceWalletSettingsBecomesVisible();
    void backupCancelsOnWalletSwitchHideLeaveOrReplacement();
    void backupSwitchBeforeReadinessCancelsBackupSectionAndBackup();
    void backupDestructionBeforeReadinessCancelsBackupSectionAndBackup();
    void backupExplicitCancelBeforeReadinessCancelsBackupSection();
    void independentSettingsNavigationSurvivesWalletSwitchAndDestructionBeforeReadiness();
    void backupCancelsSafelyWhenPendingWalletIsDestroyed();
};

void WalletNavigationControllerTests::controllerExposesNoPassThroughWalletRelays()
{
    const QMetaObject& meta = WalletNavigationController::staticMetaObject;
    QCOMPARE(meta.indexOfMethod("requestOpenWalletSettings(QObject*)"), -1);
    QCOMPARE(meta.indexOfMethod("requestOpenReceive(QObject*)"), -1);
    QCOMPARE(meta.indexOfMethod("requestClosePaymentRequestDetail(QObject*)"), -1);
    QCOMPARE(meta.indexOfSignal("openWalletSettingsRequested(QObject*)"), -1);
    QCOMPARE(meta.indexOfSignal("openReceiveRequested(QObject*)"), -1);
    QCOMPARE(meta.indexOfSignal("closePaymentRequestDetailRequested(QObject*)"), -1);
}

void WalletNavigationControllerTests::settingsSectionRoutingWaitsForTabAndViewInEitherOrder()
{
    WalletNavigationController controller;
    QSignalSpy open_tab_spy(&controller, &WalletNavigationController::openSettingsTabRequested);
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);

    // Order 1: tab activates first, then view finishes loading.
    controller.requestSettingsSection(QStringLiteral("rpc-console"));
    QCOMPARE(open_tab_spy.count(), 1);
    QCOMPARE(select_spy.count(), 0);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("rpc-console"));

    // Overwriting before ready keeps only the latest section.
    controller.requestSettingsSection(QStringLiteral("network-traffic"));
    QCOMPARE(open_tab_spy.count(), 2);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("network-traffic"));

    controller.setSettingsTabActive(true);
    QCOMPARE(select_spy.count(), 0);
    controller.setSettingsViewReady(true);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("network-traffic"));
    QCOMPARE(controller.pendingSettingsSection(), QString{});

    // Order 2: view is already ready, then tab activates.
    controller.setSettingsTabActive(false);
    open_tab_spy.clear();
    select_spy.clear();

    controller.requestSettingsSection(QStringLiteral("display"));
    QCOMPARE(open_tab_spy.count(), 1);
    QCOMPARE(select_spy.count(), 0);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("display"));

    controller.setSettingsTabActive(true);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("display"));
    QCOMPARE(controller.pendingSettingsSection(), QString{});
}

void WalletNavigationControllerTests::settingsSectionRoutingAppliesImmediatelyWhenReadyAndCancelsOnLeave()
{
    WalletNavigationController controller;
    QSignalSpy open_tab_spy(&controller, &WalletNavigationController::openSettingsTabRequested);
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);

    controller.setSettingsTabActive(true);
    controller.setSettingsViewReady(true);

    controller.requestSettingsSection(QStringLiteral("about"));
    QCOMPARE(open_tab_spy.count(), 0);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("about"));
    QCOMPARE(controller.pendingSettingsSection(), QString{});

    // Empty section activates settings without forcing a section change.
    controller.setSettingsTabActive(false);
    select_spy.clear();
    controller.requestSettingsSection(QString{});
    QCOMPARE(open_tab_spy.count(), 1);
    controller.setSettingsTabActive(true);
    QCOMPARE(select_spy.count(), 0);

    // Leaving settings before the view finishes loading cancels the pending section.
    controller.setSettingsTabActive(false);
    controller.setSettingsViewReady(false);
    controller.requestSettingsSection(QStringLiteral("storage"));
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("storage"));
    controller.setSettingsTabActive(true);
    controller.setSettingsTabActive(false);
    QCOMPARE(controller.pendingSettingsSection(), QString{});
    controller.setSettingsViewReady(true);
    controller.setSettingsTabActive(true);
    QCOMPARE(select_spy.count(), 0);
}

void WalletNavigationControllerTests::backupStartsOnceWalletSettingsBecomesVisible()
{
    QObject alpha;
    QObject beta;
    WalletNavigationController controller;
    QSignalSpy open_tab_spy(&controller, &WalletNavigationController::openSettingsTabRequested);
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);

    controller.setActiveWallet(&alpha);

    // Non-active or null wallet cannot queue a backup.
    controller.requestWalletBackup(nullptr);
    controller.requestWalletBackup(&beta);
    QVERIFY(!controller.backupPending());
    QCOMPARE(open_tab_spy.count(), 0);

    // Active wallet queues backup, activates settings tab, selects "wallet",
    // and delivers startBackupRequested once wallet settings is visible.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    QCOMPARE(open_tab_spy.count(), 1);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));

    controller.setSettingsTabActive(true);
    controller.setSettingsViewReady(true);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("wallet"));

    // Not visible yet: queued evaluation preserves pending backup.
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QVERIFY(controller.backupPending());
    QCOMPARE(backup_spy.count(), 0);

    // Duplicate request while pending coalesces into a single emission.
    controller.requestWalletBackup(&alpha);
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QVERIFY(!controller.backupPending());
    QCOMPARE(backup_spy.count(), 1);
    QCOMPARE(backup_spy.at(0).at(0).value<QObject*>(), &alpha);
}

void WalletNavigationControllerTests::backupCancelsOnWalletSwitchHideLeaveOrReplacement()
{
    QObject alpha;
    QObject beta;
    WalletNavigationController controller;
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);

    controller.setActiveWallet(&alpha);
    controller.setSettingsTabActive(true);
    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);

    // Switching away and immediately back before delivery does not revive backup.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.setActiveWallet(&beta);
    QVERIFY(!controller.backupPending());
    controller.setActiveWallet(&alpha);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);

    // Leaving the settings tab and returning does not revive backup.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.setSettingsTabActive(false);
    QVERIFY(!controller.backupPending());
    controller.setSettingsTabActive(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);

    // Hiding the wallet settings stack (e.g. selecting another section) cancels backup.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.setWalletSettingsVisible(false);
    QVERIFY(!controller.backupPending());
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);

    // Requesting another settings section cancels pending backup.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.requestSettingsSection(QStringLiteral("display"));
    QVERIFY(!controller.backupPending());
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);

    // Explicit wallet-scoped cancellation ignores unrelated wallets and cancels matching wallet.
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.cancelPendingBackup(&beta);
    QVERIFY(controller.backupPending());
    controller.cancelPendingBackup(&alpha);
    QVERIFY(!controller.backupPending());
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);
}

void WalletNavigationControllerTests::backupSwitchBeforeReadinessCancelsBackupSectionAndBackup()
{
    QObject alpha;
    QObject beta;
    WalletNavigationController controller;
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);
    QSignalSpy section_spy(&controller, &WalletNavigationController::pendingSettingsSectionChanged);

    controller.setActiveWallet(&alpha);
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));

    controller.setSettingsTabActive(true);
    QCOMPARE(select_spy.count(), 0);

    // Switching wallets before the settings loader becomes ready cancels both
    // the pending backup and the "wallet" section request belonging to it.
    controller.setActiveWallet(&beta);
    QVERIFY(!controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QString{});
    QCOMPARE(section_spy.count(), 2);

    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(select_spy.count(), 0);
    QCOMPARE(backup_spy.count(), 0);
}

void WalletNavigationControllerTests::backupDestructionBeforeReadinessCancelsBackupSectionAndBackup()
{
    WalletNavigationController controller;
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);

    {
        QObject transient;
        controller.setActiveWallet(&transient);
        controller.requestWalletBackup(&transient);
        QVERIFY(controller.backupPending());
        QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));
        controller.setSettingsTabActive(true);
    }

    QCOMPARE(controller.activeWallet(), nullptr);
    QVERIFY(!controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QString{});

    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(select_spy.count(), 0);
    QCOMPARE(backup_spy.count(), 0);
}

void WalletNavigationControllerTests::backupExplicitCancelBeforeReadinessCancelsBackupSection()
{
    QObject alpha;
    QObject beta;
    WalletNavigationController controller;
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);

    controller.setActiveWallet(&alpha);
    controller.requestWalletBackup(&alpha);
    controller.setSettingsTabActive(true);
    QVERIFY(controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));

    controller.cancelPendingBackup(&beta);
    QVERIFY(controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));

    controller.cancelPendingBackup(&alpha);
    QVERIFY(!controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QString{});

    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(select_spy.count(), 0);
    QCOMPARE(backup_spy.count(), 0);
}

void WalletNavigationControllerTests::independentSettingsNavigationSurvivesWalletSwitchAndDestructionBeforeReadiness()
{
    QObject alpha;
    QObject beta;
    WalletNavigationController controller;
    QSignalSpy select_spy(&controller, &WalletNavigationController::selectSettingsSectionRequested);
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);

    // Independent non-wallet section survives active wallet switch before readiness.
    controller.setActiveWallet(&alpha);
    controller.requestSettingsSection(QStringLiteral("rpc-console"));
    controller.setSettingsTabActive(true);
    controller.setActiveWallet(&beta);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("rpc-console"));
    controller.setSettingsViewReady(true);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("rpc-console"));
    QCOMPARE(backup_spy.count(), 0);

    // Independent "wallet" section navigation survives wallet destruction before readiness.
    select_spy.clear();
    controller.setSettingsTabActive(false);
    controller.setSettingsViewReady(false);
    {
        QObject transient;
        controller.setActiveWallet(&transient);
        controller.requestSettingsSection(QStringLiteral("wallet"));
        controller.setSettingsTabActive(true);
    }
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));
    controller.setSettingsViewReady(true);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("wallet"));
    QCOMPARE(backup_spy.count(), 0);

    // Independent "wallet" navigation superseding a pending backup before readiness
    // cancels the backup and survives a subsequent wallet switch.
    select_spy.clear();
    controller.setSettingsTabActive(false);
    controller.setSettingsViewReady(false);
    controller.setActiveWallet(&alpha);
    controller.requestWalletBackup(&alpha);
    QVERIFY(controller.backupPending());
    controller.requestSettingsSection(QStringLiteral("wallet"));
    QVERIFY(!controller.backupPending());
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));
    controller.setSettingsTabActive(true);
    controller.setActiveWallet(&beta);
    QCOMPARE(controller.pendingSettingsSection(), QStringLiteral("wallet"));
    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(select_spy.count(), 1);
    QCOMPARE(select_spy.at(0).at(0).toString(), QStringLiteral("wallet"));
    QCOMPARE(backup_spy.count(), 0);
}

void WalletNavigationControllerTests::backupCancelsSafelyWhenPendingWalletIsDestroyed()
{
    WalletNavigationController controller;
    QSignalSpy backup_spy(&controller, &WalletNavigationController::startBackupRequested);
    QSignalSpy pending_spy(&controller, &WalletNavigationController::backupPendingChanged);
    QSignalSpy active_spy(&controller, &WalletNavigationController::activeWalletChanged);

    controller.setSettingsTabActive(true);
    controller.setSettingsViewReady(true);
    controller.setWalletSettingsVisible(true);

    {
        QObject transient;
        controller.setActiveWallet(&transient);
        active_spy.clear();
        pending_spy.clear();

        controller.requestWalletBackup(&transient);
        QVERIFY(controller.backupPending());
        QCOMPARE(pending_spy.count(), 1);
    }

    QCOMPARE(controller.activeWallet(), nullptr);
    QVERIFY(!controller.backupPending());
    QCOMPARE(pending_spy.count(), 2);
    QCOMPARE(active_spy.count(), 1);

    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(backup_spy.count(), 0);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletNavigationControllerTests)
#else
QTEST_MAIN(WalletNavigationControllerTests)
#endif
#include "test_walletnavigationcontroller.moc"
