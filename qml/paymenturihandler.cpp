// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/paymenturihandler.h>

#include <QMetaObject>

PaymentUriHandler::PaymentUriHandler(QObject* parent)
    : QObject(parent)
{
}

void PaymentUriHandler::queueRequest(const QString& uri)
{
    if (uri.isEmpty()) {
        return;
    }
    const bool was_empty{m_requests.isEmpty()};
    m_requests.enqueue(uri);
    if (was_empty) {
        Q_EMIT pendingRequestChanged();
        requestDispatch();
    }
}

void PaymentUriHandler::queueRequests(const QStringList& uris)
{
    for (const QString& uri : uris) {
        queueRequest(uri);
    }
}

QString PaymentUriHandler::pendingRequest() const
{
    return m_requests.isEmpty() ? QString() : m_requests.head();
}

void PaymentUriHandler::requestDispatch()
{
    if (m_dispatch_scheduled || m_delivery_in_flight || m_requests.isEmpty()) return;
    m_dispatch_scheduled = true;
    QMetaObject::invokeMethod(this, [this] {
        m_dispatch_scheduled = false;
        if (!m_delivery_in_flight && !m_requests.isEmpty()) Q_EMIT dispatchRequested();
    }, Qt::QueuedConnection);
}

QString PaymentUriHandler::beginDelivery()
{
    if (m_delivery_in_flight || m_requests.isEmpty()) return {};
    const QString uri = m_requests.head();
    setDeliveryInFlight(true);
    return uri;
}

void PaymentUriHandler::completePendingRequest()
{
    if (m_requests.isEmpty()) return;
    m_requests.dequeue();
    setDeliveryInFlight(false);
    Q_EMIT pendingRequestChanged();
    requestDispatch();
}

void PaymentUriHandler::reportDeliveryResolved()
{
    if (m_delivery_in_flight) completePendingRequest();
}

void PaymentUriHandler::reportDeliveryInterrupted()
{
    if (!m_delivery_in_flight) return;
    setDeliveryInFlight(false);
    requestDispatch();
}

void PaymentUriHandler::resetState()
{
    const bool had_pending = !m_requests.isEmpty();
    m_requests.clear();
    setDeliveryInFlight(false);
    if (had_pending) Q_EMIT pendingRequestChanged();
}

void PaymentUriHandler::setDeliveryInFlight(bool in_flight)
{
    if (m_delivery_in_flight == in_flight) {
        return;
    }
    m_delivery_in_flight = in_flight;
    Q_EMIT deliveryInFlightChanged();
}
