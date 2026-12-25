// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/paymenturihandler.h>

class PaymentUriHandlerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void requestsAreHandedOutInArrivalOrder();
    void emptyRequestsAreIgnored();
    void notifiesOnlyWhenTheFrontChanges();
    void deliversWhenEnvironmentReadyAndCompletesOnResolve();
    void interruptedSameWalletWaitsForSendWhileWalletSwitchDeliversImmediately();
    void noticesRespectModalBusyAndWalletDisabledStates();
};

void PaymentUriHandlerTests::requestsAreHandedOutInArrivalOrder()
{
    PaymentUriHandler handler;
    QVERIFY(!handler.hasPendingRequest());
    QVERIFY(handler.pendingRequest().isEmpty());

    handler.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});
    QVERIFY(handler.hasPendingRequest());
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:first"));

    // Reading does not consume: a UI that cannot take the request yet leaves it.
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:first"));

    handler.completePendingRequest();
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:second"));

    handler.completePendingRequest();
    QVERIFY(!handler.hasPendingRequest());

    handler.completePendingRequest();
    QVERIFY(!handler.hasPendingRequest());
}

void PaymentUriHandlerTests::emptyRequestsAreIgnored()
{
    PaymentUriHandler handler;
    handler.queueRequest(QString());
    handler.queueRequest(QStringLiteral(""));
    QVERIFY(!handler.hasPendingRequest());
}

void PaymentUriHandlerTests::notifiesOnlyWhenTheFrontChanges()
{
    PaymentUriHandler handler;
    QSignalSpy spy(&handler, &PaymentUriHandler::pendingRequestChanged);

    handler.queueRequest(QStringLiteral("bitcoin:first"));
    QCOMPARE(spy.count(), 1);

    handler.queueRequest(QStringLiteral("bitcoin:second"));
    QCOMPARE(spy.count(), 1);

    handler.completePendingRequest();
    QCOMPARE(spy.count(), 2);

    handler.completePendingRequest();
    QCOMPARE(spy.count(), 3);

    handler.completePendingRequest();
    QCOMPARE(spy.count(), 3);
}

void PaymentUriHandlerTests::deliversWhenEnvironmentReadyAndCompletesOnResolve()
{
    PaymentUriHandler handler;
    QObject wallet;
    QSignalSpy delivered(&handler, &PaymentUriHandler::deliveryRequested);

    handler.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});
    QCoreApplication::processEvents();
    QCOMPARE(delivered.count(), 0);

    handler.setUiReady(true);
    handler.setWalletAvailable(true);
    handler.setShellReady(true);
    handler.setWalletLoaded(true);
    handler.setActiveWallet(&wallet);
    handler.setOpenWallets({&wallet});
    handler.setSendPageReady(true);

    QTRY_COMPARE(delivered.count(), 1);
    QCOMPARE(delivered.at(0).at(0).toString(), QStringLiteral("bitcoin:first"));
    QVERIFY(handler.deliveryInFlight());
    QVERIFY(handler.hasPendingRequest());

    handler.reportDeliveryResolved();
    QVERIFY(!handler.deliveryInFlight());
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:second"));

    QTRY_COMPARE(delivered.count(), 2);
    QCOMPARE(delivered.at(1).at(0).toString(), QStringLiteral("bitcoin:second"));
    handler.reportDeliveryResolved();
    QVERIFY(!handler.hasPendingRequest());
}

void PaymentUriHandlerTests::interruptedSameWalletWaitsForSendWhileWalletSwitchDeliversImmediately()
{
    PaymentUriHandler handler;
    QObject wallet_a;
    QObject wallet_b;
    QSignalSpy delivered(&handler, &PaymentUriHandler::deliveryRequested);

    handler.queueRequest(QStringLiteral("bitcoin:first"));
    handler.setUiReady(true);
    handler.setShellReady(true);
    handler.setWalletLoaded(true);
    handler.setActiveWallet(&wallet_a);
    handler.setOpenWallets({&wallet_a, &wallet_b});
    handler.setSendPageVisible(true);
    handler.setSendPageReady(true);

    QTRY_COMPARE(delivered.count(), 1);
    QVERIFY(handler.deliveryInFlight());

    // Leaving Send while staying on wallet A waits for Send to become visible again.
    handler.setSendPageVisible(false);
    handler.reportDeliveryInterrupted(/*wait_for_send=*/true);
    QCoreApplication::processEvents();
    QVERIFY(!handler.deliveryInFlight());
    QCOMPARE(delivered.count(), 1);

    // Switching to wallet B while wallet A is still open continues waiting for Send.
    handler.setActiveWallet(&wallet_b);
    QCoreApplication::processEvents();
    QCOMPARE(delivered.count(), 1);

    // Opening Send on wallet B delivers immediately.
    handler.setSendPageVisible(true);
    QTRY_COMPARE(delivered.count(), 2);
    QVERIFY(handler.deliveryInFlight());

    // Switching wallets during an active delivery does NOT wait for Send on the new wallet.
    handler.reportDeliveryInterrupted(/*wait_for_send=*/false);
    handler.setSendPageVisible(false);
    handler.setActiveWallet(&wallet_a);
    QTRY_COMPARE(delivered.count(), 3);
}

void PaymentUriHandlerTests::noticesRespectModalBusyAndWalletDisabledStates()
{
    PaymentUriHandler handler;
    handler.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});

    // Wallet-disabled mode announces one request at a time.
    handler.setWalletAvailable(false);
    handler.setUiReady(true);
    QTRY_VERIFY(handler.showWalletDisabledNotice());
    QVERIFY(!handler.showNoWalletNotice());

    handler.completePendingRequest();
    QVERIFY(!handler.showWalletDisabledNotice());
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:second"));
    QTRY_VERIFY(handler.showWalletDisabledNotice());

    handler.completePendingRequest();
    QCoreApplication::processEvents();
    QVERIFY(!handler.showWalletDisabledNotice());
    QVERIFY(!handler.hasPendingRequest());

    // No-wallet mode respects modal blocking and walletBusy.
    handler.setWalletAvailable(true);
    handler.setShellReady(true);
    handler.setWalletLoaded(false);
    handler.setBlockedByModal(true);
    handler.queueRequest(QStringLiteral("bitcoin:third"));
    QCoreApplication::processEvents();
    QVERIFY(!handler.showNoWalletNotice());

    handler.setBlockedByModal(false);
    QTRY_VERIFY(handler.showNoWalletNotice());

    handler.dismissNotice();
    handler.setWalletBusy(true);
    QCoreApplication::processEvents();
    QVERIFY(!handler.showNoWalletNotice());

    handler.setWalletBusy(false);
    QTRY_VERIFY(handler.showNoWalletNotice());
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PaymentUriHandlerTests)
#else
QTEST_MAIN(PaymentUriHandlerTests)
#endif
#include "test_paymenturihandler.moc"
