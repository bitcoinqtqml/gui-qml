// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/paymenturicontroller.h>
#include <qml/controllers/postonboardingwalletroutecontroller.h>
#include <qml/paymenturihandler.h>

#include <QMetaMethod>
#include <QMetaProperty>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>

namespace {

enum class GateInput {
    Enabled,
    ShellReady,
    WalletManagerInitialized,
    WalletDirLoaded,
};

void ApplyGateInput(PostOnboardingWalletRouteController& controller, const GateInput input, const bool value)
{
    switch (input) {
    case GateInput::Enabled:
        controller.setEnabled(value);
        break;
    case GateInput::ShellReady:
        controller.setShellReady(value);
        break;
    case GateInput::WalletManagerInitialized:
        controller.setWalletManagerInitialized(value);
        break;
    case GateInput::WalletDirLoaded:
        controller.setWalletDirLoaded(value);
        break;
    }
}

QString GateInputName(const GateInput input)
{
    switch (input) {
    case GateInput::Enabled:
        return QStringLiteral("enabled");
    case GateInput::ShellReady:
        return QStringLiteral("shell");
    case GateInput::WalletManagerInitialized:
        return QStringLiteral("init");
    case GateInput::WalletDirLoaded:
        return QStringLiteral("dir");
    }
    return {};
}

} // namespace

class PostOnboardingWalletRouteControllerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void disabledControllerNeverResolves();
    void preReadyInputsResolveOnFirstEvaluation();
    void allReadinessOrdersResolveOnce_data();
    void allReadinessOrdersResolveOnce();
    void shutdownGatesResolutionAndCancelsHandoff();
    void oneShotConsumptionNeverReopensWhenFinalWalletCloses();
    void handoffBlocksPaymentUriControllerUntilModalCloses();
    void modalAlreadyVisibleDoesNotStickHandoffPending();
    void reentrantShutdownDuringResolutionSkipsOpenWalletCreation();
};

void PostOnboardingWalletRouteControllerTests::disabledControllerNeverResolves()
{
    PostOnboardingWalletRouteController controller;
    const QMetaObject* meta = controller.metaObject();
    const QMetaProperty resolved_prop = meta->property(meta->indexOfProperty("resolved"));
    QCOMPARE(resolved_prop.notifySignal(),
             QMetaMethod::fromSignal(&PostOnboardingWalletRouteController::outcomeChanged));

    QSignalSpy outcome_spy(&controller, &PostOnboardingWalletRouteController::outcomeChanged);
    QSignalSpy pending_spy(&controller, &PostOnboardingWalletRouteController::pendingChanged);
    QSignalSpy handoff_spy(&controller, &PostOnboardingWalletRouteController::pendingWalletCreationChanged);
    QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);

    QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
    QCOMPARE(controller.resolved(), false);
    QCOMPARE(controller.pending(), false);
    QCOMPARE(controller.pendingWalletCreation(), false);

    // Toggling enabled while Pending notifies pending independently of outcome.
    controller.setEnabled(true);
    QCOMPARE(controller.pending(), true);
    QCOMPARE(controller.resolved(), false);
    QCOMPARE(pending_spy.count(), 1);
    QCOMPARE(outcome_spy.count(), 0);
    controller.setEnabled(false);
    QCOMPARE(controller.pending(), false);
    QCOMPARE(controller.resolved(), false);
    QCOMPARE(pending_spy.count(), 2);
    QCOMPARE(outcome_spy.count(), 0);
    pending_spy.clear();

    controller.setShellReady(true);
    controller.setWalletManagerInitialized(true);
    controller.setWalletDirLoaded(true);
    controller.setNoWalletsFound(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

    QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
    QCOMPARE(controller.resolved(), false);
    QCOMPARE(controller.pending(), false);
    QCOMPARE(controller.pendingWalletCreation(), false);
    QCOMPARE(outcome_spy.count(), 0);
    QCOMPARE(pending_spy.count(), 0);
    QCOMPARE(handoff_spy.count(), 0);
    QCOMPARE(open_spy.count(), 0);
}

void PostOnboardingWalletRouteControllerTests::preReadyInputsResolveOnFirstEvaluation()
{
    for (const bool no_wallets : {false, true}) {
        PostOnboardingWalletRouteController controller;
        QSignalSpy outcome_spy(&controller, &PostOnboardingWalletRouteController::outcomeChanged);
        QSignalSpy pending_spy(&controller, &PostOnboardingWalletRouteController::pendingChanged);
        QSignalSpy handoff_spy(&controller, &PostOnboardingWalletRouteController::pendingWalletCreationChanged);
        QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);

        // Inputs are already ready before enabled flips true in the same burst.
        controller.setShellReady(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        controller.setNoWalletsFound(no_wallets);
        controller.setEnabled(true);

        // Resolution is coalesced onto the queued evaluation, not synchronous.
        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
        QCOMPARE(controller.resolved(), false);
        QCOMPARE(controller.pending(), true);
        QCOMPARE(pending_spy.count(), 1);
        QCOMPARE(open_spy.count(), 0);

        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

        QCOMPARE(controller.resolved(), true);
        QCOMPARE(controller.pending(), false);
        QCOMPARE(controller.outcome(),
                 no_wallets ? PostOnboardingWalletRouteController::OpenWalletCreation
                            : PostOnboardingWalletRouteController::KeepWalletShell);
        QCOMPARE(controller.pendingWalletCreation(), no_wallets);
        QCOMPARE(outcome_spy.count(), 1);
        QCOMPARE(pending_spy.count(), 2);
        QCOMPARE(handoff_spy.count(), no_wallets ? 1 : 0);
        QCOMPARE(open_spy.count(), no_wallets ? 1 : 0);
    }
}

void PostOnboardingWalletRouteControllerTests::allReadinessOrdersResolveOnce_data()
{
    QTest::addColumn<int>("first");
    QTest::addColumn<int>("second");
    QTest::addColumn<int>("third");
    QTest::addColumn<int>("fourth");
    QTest::addColumn<bool>("noWalletsFound");

    std::array<int, 4> order{0, 1, 2, 3};
    do {
        const QString base_name = QStringLiteral("%1_%2_%3_%4")
                                      .arg(GateInputName(static_cast<GateInput>(order[0])),
                                           GateInputName(static_cast<GateInput>(order[1])),
                                           GateInputName(static_cast<GateInput>(order[2])),
                                           GateInputName(static_cast<GateInput>(order[3])));
        for (const bool no_wallets : {false, true}) {
            const QString row_name = base_name + (no_wallets ? QStringLiteral("_no_wallets")
                                                             : QStringLiteral("_existing_wallets"));
            QTest::newRow(qPrintable(row_name))
                << order[0] << order[1] << order[2] << order[3] << no_wallets;
        }
    } while (std::next_permutation(order.begin(), order.end()));
}

void PostOnboardingWalletRouteControllerTests::allReadinessOrdersResolveOnce()
{
    QFETCH(int, first);
    QFETCH(int, second);
    QFETCH(int, third);
    QFETCH(int, fourth);
    QFETCH(bool, noWalletsFound);

    PostOnboardingWalletRouteController controller;
    QSignalSpy outcome_spy(&controller, &PostOnboardingWalletRouteController::outcomeChanged);
    QSignalSpy pending_spy(&controller, &PostOnboardingWalletRouteController::pendingChanged);
    QSignalSpy handoff_spy(&controller, &PostOnboardingWalletRouteController::pendingWalletCreationChanged);
    QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);

    controller.setNoWalletsFound(noWalletsFound);
    const std::array<GateInput, 4> sequence{
        static_cast<GateInput>(first),
        static_cast<GateInput>(second),
        static_cast<GateInput>(third),
        static_cast<GateInput>(fourth),
    };

    for (size_t i = 0; i < 3; ++i) {
        ApplyGateInput(controller, sequence[i], true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
        QCOMPARE(controller.resolved(), false);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(open_spy.count(), 0);
    }

    ApplyGateInput(controller, sequence[3], true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

    QCOMPARE(controller.resolved(), true);
    QCOMPARE(controller.pending(), false);
    QCOMPARE(controller.outcome(),
             noWalletsFound ? PostOnboardingWalletRouteController::OpenWalletCreation
                            : PostOnboardingWalletRouteController::KeepWalletShell);
    QCOMPARE(controller.pendingWalletCreation(), noWalletsFound);
    QCOMPARE(outcome_spy.count(), 1);
    QCOMPARE(pending_spy.count(), 2);
    QCOMPARE(handoff_spy.count(), noWalletsFound ? 1 : 0);
    QCOMPARE(open_spy.count(), noWalletsFound ? 1 : 0);
}

void PostOnboardingWalletRouteControllerTests::shutdownGatesResolutionAndCancelsHandoff()
{
    // Shutdown before readiness completes blocks resolution.
    {
        PostOnboardingWalletRouteController controller;
        QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);
        controller.setEnabled(true);
        controller.setShellReady(true);
        controller.setNoWalletsFound(true);
        controller.setShutdownInProgress(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
        QCOMPARE(controller.resolved(), false);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(open_spy.count(), 0);
    }

    // Shutdown arriving in the same burst as readiness prevents stale evaluation from firing.
    {
        PostOnboardingWalletRouteController controller;
        QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);
        controller.setEnabled(true);
        controller.setShellReady(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        controller.setNoWalletsFound(true);
        controller.setShutdownInProgress(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::Pending);
        QCOMPARE(controller.resolved(), false);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(open_spy.count(), 0);
    }

    // Shutdown after OpenWalletCreation immediately clears a pending handoff.
    {
        PostOnboardingWalletRouteController controller;
        QSignalSpy handoff_spy(&controller, &PostOnboardingWalletRouteController::pendingWalletCreationChanged);
        controller.setEnabled(true);
        controller.setShellReady(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        controller.setNoWalletsFound(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.pendingWalletCreation(), true);
        QCOMPARE(handoff_spy.count(), 1);

        controller.setShutdownInProgress(true);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(handoff_spy.count(), 2);
    }
}

void PostOnboardingWalletRouteControllerTests::oneShotConsumptionNeverReopensWhenFinalWalletCloses()
{
    // Existing wallet found after onboarding: closing the final wallet later must never trigger creation.
    {
        PostOnboardingWalletRouteController controller;
        QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);
        QSignalSpy outcome_spy(&controller, &PostOnboardingWalletRouteController::outcomeChanged);
        QSignalSpy pending_spy(&controller, &PostOnboardingWalletRouteController::pendingChanged);

        controller.setEnabled(true);
        controller.setShellReady(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        controller.setNoWalletsFound(false);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::KeepWalletShell);
        QCOMPARE(open_spy.count(), 0);
        QCOMPARE(pending_spy.count(), 2);

        controller.setNoWalletsFound(true);
        controller.setWalletDirLoaded(false);
        controller.setWalletDirLoaded(true);
        controller.setWalletManagerInitialized(false);
        controller.setWalletManagerInitialized(true);
        controller.setShellReady(false);
        controller.setShellReady(true);
        controller.setEnabled(false);
        controller.setEnabled(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::KeepWalletShell);
        QCOMPARE(controller.resolved(), true);
        QCOMPARE(controller.pending(), false);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(outcome_spy.count(), 1);
        QCOMPARE(pending_spy.count(), 2);
        QCOMPARE(open_spy.count(), 0);
    }

    // No wallets found after onboarding: creating a wallet and closing it later must never re-open onboarding.
    {
        PostOnboardingWalletRouteController controller;
        QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);

        controller.setEnabled(true);
        controller.setShellReady(true);
        controller.setWalletManagerInitialized(true);
        controller.setWalletDirLoaded(true);
        controller.setNoWalletsFound(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::OpenWalletCreation);
        QCOMPARE(open_spy.count(), 1);
        QCOMPARE(controller.pendingWalletCreation(), true);

        controller.setWalletCreationModalVisible(true);
        QCOMPARE(controller.pendingWalletCreation(), false);

        // User creates a wallet, modal closes, and later closes the final wallet.
        controller.setNoWalletsFound(false);
        controller.setWalletCreationModalVisible(false);
        controller.setNoWalletsFound(true);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

        QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::OpenWalletCreation);
        QCOMPARE(controller.pendingWalletCreation(), false);
        QCOMPARE(open_spy.count(), 1);
    }
}

void PostOnboardingWalletRouteControllerTests::handoffBlocksPaymentUriControllerUntilModalCloses()
{
    PostOnboardingWalletRouteController route;
    PaymentUriHandler queue;
    PaymentUriController payment;
    bool modal_visible = false;

    const auto sync_payment_bindings = [&] {
        const bool nav_enabled = !route.pending() && !route.pendingWalletCreation() && !modal_visible;
        QVERIFY(payment.setProperty("enabled", nav_enabled));
        QVERIFY(payment.setProperty("modalOverlayActive", modal_visible || route.pendingWalletCreation()));
    };

    connect(&route, &PostOnboardingWalletRouteController::pendingChanged, &payment, sync_payment_bindings);
    connect(&route, &PostOnboardingWalletRouteController::pendingWalletCreationChanged, &payment, sync_payment_bindings);

    QSignalSpy show_no_wallet(&payment, &PaymentUriController::showNoWallet);
    QSignalSpy navigate(&payment, &PaymentUriController::navigateToSend);
    QSignalSpy deliver(&payment, &PaymentUriController::deliver);
    QSignalSpy open_creation(&route, &PostOnboardingWalletRouteController::openWalletCreation);

    payment.setHandler(&queue);
    QVERIFY(payment.setProperty("walletAvailable", true));
    QVERIFY(payment.setProperty("noWallet", true));
    QVERIFY(payment.setProperty("sendReady", true));
    QVERIFY(payment.setProperty("sendVisible", true));

    route.setEnabled(true);
    route.setShellReady(true);
    route.setNoWalletsFound(true);
    sync_payment_bindings();

    queue.queueRequest(QStringLiteral("bitcoin:bcrt1qhandoff"));
    QCoreApplication::sendPostedEvents(&route, QEvent::MetaCall);
    QCoreApplication::sendPostedEvents(&payment, QEvent::MetaCall);
    QCOMPARE(show_no_wallet.count(), 0);
    QCOMPARE(navigate.count(), 0);
    QCOMPARE(deliver.count(), 0);

    // Resolve onboarding route without opening the modal yet: pendingWalletCreation holds the gate.
    route.setWalletManagerInitialized(true);
    route.setWalletDirLoaded(true);
    QCoreApplication::sendPostedEvents(&route, QEvent::MetaCall);
    QCOMPARE(open_creation.count(), 1);
    QCOMPARE(route.resolved(), true);
    QCOMPARE(route.pending(), false);
    QCOMPARE(route.pendingWalletCreation(), true);
    QCOMPARE(payment.property("enabled").toBool(), false);
    QCOMPARE(payment.property("modalOverlayActive").toBool(), true);

    QCoreApplication::sendPostedEvents(&payment, QEvent::MetaCall);
    QCOMPARE(show_no_wallet.count(), 0);
    QCOMPARE(deliver.count(), 0);

    // Even if enabled were forced true during handoff, modalOverlayActive still blocks delivery.
    QVERIFY(payment.setProperty("noWallet", false));
    QVERIFY(payment.setProperty("enabled", true));
    QCoreApplication::sendPostedEvents(&payment, QEvent::MetaCall);
    QCOMPARE(deliver.count(), 0);
    QVERIFY(!queue.deliveryInFlight());

    // Restore bindings and complete handoff when modal opens.
    QVERIFY(payment.setProperty("noWallet", true));
    sync_payment_bindings();
    modal_visible = true;
    route.setWalletCreationModalVisible(true);
    sync_payment_bindings();
    QCOMPARE(route.pendingWalletCreation(), false);
    QCOMPARE(payment.property("enabled").toBool(), false);
    QCOMPARE(payment.property("modalOverlayActive").toBool(), true);
    QCoreApplication::sendPostedEvents(&payment, QEvent::MetaCall);
    QCOMPARE(show_no_wallet.count(), 0);

    // Closing the modal without creating a wallet releases the no-wallet notice.
    modal_visible = false;
    route.setWalletCreationModalVisible(false);
    sync_payment_bindings();
    QCoreApplication::sendPostedEvents(&payment, QEvent::MetaCall);
    QCOMPARE(route.pendingWalletCreation(), false);
    QCOMPARE(show_no_wallet.count(), 1);
}

void PostOnboardingWalletRouteControllerTests::modalAlreadyVisibleDoesNotStickHandoffPending()
{
    PostOnboardingWalletRouteController controller;
    QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);
    QSignalSpy handoff_spy(&controller, &PostOnboardingWalletRouteController::pendingWalletCreationChanged);

    controller.setWalletCreationModalVisible(true);
    controller.setEnabled(true);
    controller.setShellReady(true);
    controller.setWalletManagerInitialized(true);
    controller.setWalletDirLoaded(true);
    controller.setNoWalletsFound(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

    QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::OpenWalletCreation);
    QCOMPARE(controller.pendingWalletCreation(), false);
    QCOMPARE(handoff_spy.count(), 0);
    QCOMPARE(open_spy.count(), 1);
}

void PostOnboardingWalletRouteControllerTests::reentrantShutdownDuringResolutionSkipsOpenWalletCreation()
{
    PostOnboardingWalletRouteController controller;
    QSignalSpy open_spy(&controller, &PostOnboardingWalletRouteController::openWalletCreation);

    connect(&controller, &PostOnboardingWalletRouteController::outcomeChanged, &controller, [&] {
        controller.setShutdownInProgress(true);
    });

    controller.setEnabled(true);
    controller.setShellReady(true);
    controller.setWalletManagerInitialized(true);
    controller.setWalletDirLoaded(true);
    controller.setNoWalletsFound(true);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);

    QCOMPARE(controller.outcome(), PostOnboardingWalletRouteController::OpenWalletCreation);
    QCOMPARE(controller.pendingWalletCreation(), false);
    QCOMPARE(open_spy.count(), 0);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PostOnboardingWalletRouteControllerTests)
#else
QTEST_MAIN(PostOnboardingWalletRouteControllerTests)
#endif
#include "test_postonboardingwalletroutecontroller.moc"
