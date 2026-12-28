// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_PAYMENTURIHANDLER_H
#define BITCOIN_QML_PAYMENTURIHANDLER_H

#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>

/**
 * Queue and delivery lifecycle controller for incoming bitcoin: payment requests.
 *
 * Requests may arrive during init, before the shell, the wallet and the Send page
 * exist. They are held as raw strings because BitcoinUri::Parse validates the
 * address against a chain that SelectParams has not picked yet.
 *
 * A receiver can claim the front request for review. Only completion consumes
 * it. Navigation, presentation and the decision to retry belong to the UI.
 */
class PaymentUriHandler : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasPendingRequest READ hasPendingRequest NOTIFY pendingRequestChanged)
    Q_PROPERTY(bool deliveryInFlight READ deliveryInFlight NOTIFY deliveryInFlightChanged)

public:
    explicit PaymentUriHandler(QObject* parent = nullptr);

    void queueRequest(const QString& uri);
    void queueRequests(const QStringList& uris);

    bool hasPendingRequest() const { return !m_requests.isEmpty(); }
    bool deliveryInFlight() const { return m_delivery_in_flight; }
    Q_INVOKABLE QString pendingRequest() const;

    /** Coalesce receiver changes and offer the front request outside the caller's stack. */
    Q_INVOKABLE void requestDispatch();
    /** Claim the front request, or return an empty string if none is available. */
    Q_INVOKABLE QString beginDelivery();
    /** Discard a pending request from a notice, or consume a reviewed request. */
    Q_INVOKABLE void completePendingRequest();
    Q_INVOKABLE void reportDeliveryResolved();
    Q_INVOKABLE void reportDeliveryInterrupted();

Q_SIGNALS:
    void pendingRequestChanged();
    void deliveryInFlightChanged();
    void dispatchRequested();

protected:
    void resetState();

private:
    void setDeliveryInFlight(bool in_flight);

    QQueue<QString> m_requests;
    bool m_delivery_in_flight{false};
    bool m_dispatch_scheduled{false};
};

#endif // BITCOIN_QML_PAYMENTURIHANDLER_H
