// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/paymenturicontroller.h>

#include <QtTest/QtTest>

class PaymentUriControllerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void navigationPrecedesClaim();
    void leavingSendPausesNavigation();
    void noticesFollowTheQueue();
    void staleEvaluationDoesNotClaim();
    void newArrivalReannouncesClosedNoWalletNotice();
    void modalOverlayHoldsDeliveryWithoutBlockingNotices();
    void walletDisabledNoticeDeduplicatesOverlayToggleAndReannouncesNextRequest();
};

void PaymentUriControllerTests::navigationPrecedesClaim()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy navigate(&controller, &PaymentUriController::navigateToSend);
    QSignalSpy delivered(&controller, &PaymentUriController::deliver);
    queue.queueRequest(QStringLiteral("bitcoin:first"));
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("sendReady", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(navigate.count(), 0);

    QVERIFY(controller.setProperty("enabled", true));
    QCOMPARE(navigate.count(), 0);
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(navigate.count(), 1);
    QVERIFY(!queue.deliveryInFlight());

    // A manual importer takes the form during navigation.
    QVERIFY(controller.setProperty("sendVisible", true));
    QVERIFY(controller.setProperty("sendReady", false));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 0);
    QVERIFY(!queue.deliveryInFlight());

    QVERIFY(controller.setProperty("sendReady", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 1);
    QCOMPARE(delivered.first().first().toString(), QStringLiteral("bitcoin:first"));
    QVERIFY(queue.deliveryInFlight());
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 1);
}

void PaymentUriControllerTests::leavingSendPausesNavigation()
{
    QObject first;
    QObject second;
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy navigate(&controller, &PaymentUriController::navigateToSend);
    QSignalSpy delivered(&controller, &PaymentUriController::deliver);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("enabled", true));
    QVERIFY(controller.setProperty("sendReady", true));
    QVERIFY(controller.setProperty("sendVisible", true));
    QVERIFY(controller.setProperty("openWallets", QVariant::fromValue(QList<QObject*>{&first, &second})));
    queue.queueRequest(QStringLiteral("bitcoin:first"));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 1);

    QVERIFY(controller.setProperty("sendVisible", false));
    controller.pauseNavigation(&first);
    queue.reportDeliveryInterrupted();
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(navigate.count(), 0);
    QVERIFY(queue.hasPendingRequest());

    QVERIFY(controller.setProperty("openWallets", QVariant::fromValue(QList<QObject*>{&second})));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(navigate.count(), 1);
    QVERIFY(controller.setProperty("sendVisible", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 2);
}

void PaymentUriControllerTests::noticesFollowTheQueue()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy disabled(&controller, &PaymentUriController::showWalletDisabled);
    QSignalSpy show(&controller, &PaymentUriController::showNoWallet);
    QSignalSpy hide(&controller, &PaymentUriController::hideNoWallet);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("walletAvailable", false));
    QVERIFY(controller.setProperty("enabled", true));
    queue.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 1);
    queue.completePendingRequest();
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 2);

    QVERIFY(controller.setProperty("walletAvailable", true));
    QVERIFY(controller.setProperty("noWallet", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 1);
    QVERIFY(controller.setProperty("enabled", false));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(hide.count(), 1);
    QVERIFY(queue.hasPendingRequest());
    QVERIFY(controller.setProperty("enabled", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 2);
}

void PaymentUriControllerTests::staleEvaluationDoesNotClaim()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy delivered(&controller, &PaymentUriController::deliver);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("enabled", true));
    QVERIFY(controller.setProperty("sendReady", true));
    QVERIFY(controller.setProperty("sendVisible", true));
    queue.queueRequest(QStringLiteral("bitcoin:first"));
    queue.completePendingRequest();
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 0);
}

void PaymentUriControllerTests::newArrivalReannouncesClosedNoWalletNotice()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy show(&controller, &PaymentUriController::showNoWallet);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("enabled", true));
    QVERIFY(controller.setProperty("walletAvailable", true));
    QVERIFY(controller.setProperty("noWallet", true));

    queue.queueRequest(QStringLiteral("bitcoin:first"));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 1);

    // Direct close suppresses re-opening on unrelated input changes until a new request arrives.
    controller.reportNoWalletClosed();
    QVERIFY(controller.setProperty("sendVisible", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 1);

    queue.queueRequests({QString(), QStringLiteral("bitcoin:second")});
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 2);
    QCOMPARE(queue.pendingRequest(), QStringLiteral("bitcoin:first"));
}

void PaymentUriControllerTests::modalOverlayHoldsDeliveryWithoutBlockingNotices()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy navigate(&controller, &PaymentUriController::navigateToSend);
    QSignalSpy delivered(&controller, &PaymentUriController::deliver);
    QSignalSpy show(&controller, &PaymentUriController::showNoWallet);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("enabled", true));
    QVERIFY(controller.setProperty("walletAvailable", true));
    QVERIFY(controller.setProperty("sendReady", true));
    QVERIFY(controller.setProperty("sendVisible", true));
    QVERIFY(controller.setProperty("modalOverlayActive", true));

    queue.queueRequest(QStringLiteral("bitcoin:held"));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(navigate.count(), 0);
    QCOMPARE(delivered.count(), 0);
    QVERIFY(!queue.deliveryInFlight());

    QVERIFY(controller.setProperty("modalOverlayActive", false));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(delivered.count(), 1);
    QCOMPARE(delivered.first().first().toString(), QStringLiteral("bitcoin:held"));
    queue.reportDeliveryResolved();
    QVERIFY(!queue.hasPendingRequest());

    // Modal overlay does not block the no-wallet notice itself.
    QVERIFY(controller.setProperty("noWallet", true));
    QVERIFY(controller.setProperty("modalOverlayActive", true));
    queue.queueRequest(QStringLiteral("bitcoin:nowallet"));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(show.count(), 1);
}

void PaymentUriControllerTests::walletDisabledNoticeDeduplicatesOverlayToggleAndReannouncesNextRequest()
{
    PaymentUriHandler queue;
    PaymentUriController controller;
    QSignalSpy disabled(&controller, &PaymentUriController::showWalletDisabled);
    controller.setHandler(&queue);
    QVERIFY(controller.setProperty("walletAvailable", false));
    QVERIFY(controller.setProperty("enabled", true));

    queue.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 1);

    // Opening the notice flips modalOverlayActive; this must not re-emit showWalletDisabled.
    QVERIFY(controller.setProperty("modalOverlayActive", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 1);

    // A later request queued behind the current front does not re-open the active notice.
    queue.queueRequest(QStringLiteral("bitcoin:third"));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 1);

    // Dismissing the current request advances the queue and re-announces the next one.
    queue.completePendingRequest();
    QVERIFY(controller.setProperty("modalOverlayActive", false));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 2);

    QVERIFY(controller.setProperty("modalOverlayActive", true));
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 2);

    queue.completePendingRequest();
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 3);

    queue.completePendingRequest();
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    QCOMPARE(disabled.count(), 3);
    QVERIFY(!queue.hasPendingRequest());
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PaymentUriControllerTests)
#else
QTEST_MAIN(PaymentUriControllerTests)
#endif
#include "test_paymenturicontroller.moc"
