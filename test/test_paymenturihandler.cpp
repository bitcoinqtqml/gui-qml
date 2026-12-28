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
    void deliveryClaimsOnlyTheFrontRequest();
    void interruptedDeliveryKeepsTheRequest();
    void notifiesEveryArrivalAndTracksCount();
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

void PaymentUriHandlerTests::deliveryClaimsOnlyTheFrontRequest()
{
    PaymentUriHandler handler;
    QSignalSpy changed(&handler, &PaymentUriHandler::deliveryInFlightChanged);
    QVERIFY(handler.beginDelivery().isEmpty());

    handler.queueRequests({QStringLiteral("bitcoin:first"), QStringLiteral("bitcoin:second")});

    QCOMPARE(handler.beginDelivery(), QStringLiteral("bitcoin:first"));
    QVERIFY(handler.deliveryInFlight());
    QVERIFY(handler.beginDelivery().isEmpty());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:first"));

    handler.reportDeliveryResolved();
    handler.reportDeliveryResolved();
    QVERIFY(!handler.deliveryInFlight());
    QCOMPARE(changed.count(), 2);
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:second"));
    QCOMPARE(handler.beginDelivery(), QStringLiteral("bitcoin:second"));
    handler.reportDeliveryResolved();
    QVERIFY(!handler.hasPendingRequest());
}

void PaymentUriHandlerTests::interruptedDeliveryKeepsTheRequest()
{
    PaymentUriHandler handler;
    handler.queueRequest(QStringLiteral("bitcoin:first"));
    QCOMPARE(handler.beginDelivery(), QStringLiteral("bitcoin:first"));
    handler.reportDeliveryInterrupted();
    handler.reportDeliveryResolved();
    QVERIFY(!handler.deliveryInFlight());
    QCOMPARE(handler.pendingRequest(), QStringLiteral("bitcoin:first"));
    QCOMPARE(handler.beginDelivery(), QStringLiteral("bitcoin:first"));
}

void PaymentUriHandlerTests::notifiesEveryArrivalAndTracksCount()
{
    PaymentUriHandler handler;
    QSignalSpy spy(&handler, &PaymentUriHandler::requestQueued);

    QCOMPARE(handler.pendingCount(), 0);
    handler.queueRequests({QStringLiteral("bitcoin:first"), QString(), QStringLiteral("bitcoin:second")});
    QCOMPARE(handler.pendingCount(), 2);
    QCOMPARE(spy.count(), 2);

    handler.completePendingRequest();
    QCOMPARE(handler.pendingCount(), 1);
    QCOMPARE(spy.count(), 2);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PaymentUriHandlerTests)
#else
QTEST_MAIN(PaymentUriHandlerTests)
#endif
#include "test_paymenturihandler.moc"
