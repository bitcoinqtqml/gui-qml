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
        m_notice_announced = false;
        m_waiting_for_send = false;
        setDeliveredWallet(nullptr);
        Q_EMIT pendingRequestChanged();
        scheduleEvaluation();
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

void PaymentUriHandler::completePendingRequest()
{
    if (m_requests.isEmpty()) {
        return;
    }
    m_requests.dequeue();
    setDeliveryInFlight(false);
    m_notice_announced = false;
    m_waiting_for_send = false;
    setDeliveredWallet(nullptr);
    setNotices(false, false);
    Q_EMIT pendingRequestChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::reportDeliveryResolved()
{
    if (!m_delivery_in_flight) {
        return;
    }
    completePendingRequest();
}

void PaymentUriHandler::reportDeliveryInterrupted(bool wait_for_send)
{
    if (!m_delivery_in_flight) {
        return;
    }
    setDeliveryInFlight(false);
    m_waiting_for_send = wait_for_send;
    scheduleEvaluation();
}

void PaymentUriHandler::dismissNotice()
{
    m_notice_announced = false;
    setNotices(false, false);
}

void PaymentUriHandler::setUiReady(bool ready)
{
    if (m_ui_ready == ready) {
        return;
    }
    m_ui_ready = ready;
    Q_EMIT environmentChanged();
    if (m_ui_ready) {
        scheduleEvaluation();
    }
}

void PaymentUriHandler::setWalletAvailable(bool available)
{
    if (m_wallet_available == available) {
        return;
    }
    m_wallet_available = available;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setBlockedByModal(bool blocked)
{
    if (m_blocked_by_modal == blocked) {
        return;
    }
    m_blocked_by_modal = blocked;
    if (m_blocked_by_modal && m_show_no_wallet_notice) {
        dismissNotice();
    }
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setShellReady(bool ready)
{
    if (m_shell_ready == ready) {
        return;
    }
    m_shell_ready = ready;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setWalletLoaded(bool loaded)
{
    if (m_wallet_loaded == loaded) {
        return;
    }
    m_wallet_loaded = loaded;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setWalletBusy(bool busy)
{
    if (m_wallet_busy == busy) {
        return;
    }
    m_wallet_busy = busy;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setActiveWallet(QObject* wallet)
{
    if (m_active_wallet.data() == wallet) {
        return;
    }
    m_active_wallet = wallet;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setDeliveredWalletOpen(bool open)
{
    if (m_delivered_wallet_open == open) {
        return;
    }
    m_delivered_wallet_open = open;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setSendPageVisible(bool visible)
{
    if (m_send_page_visible == visible) {
        return;
    }
    m_send_page_visible = visible;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::setSendPageReady(bool ready)
{
    if (m_send_page_ready == ready) {
        return;
    }
    m_send_page_ready = ready;
    Q_EMIT environmentChanged();
    scheduleEvaluation();
}

void PaymentUriHandler::resetState()
{
    const bool had_pending{!m_requests.isEmpty()};
    m_requests.clear();
    setDeliveryInFlight(false);
    setNotices(false, false);
    m_notice_announced = false;
    m_waiting_for_send = false;
    setDeliveredWallet(nullptr);
    m_ui_ready = false;
    m_wallet_available = true;
    m_blocked_by_modal = false;
    m_shell_ready = false;
    m_wallet_loaded = false;
    m_wallet_busy = false;
    m_active_wallet = nullptr;
    m_delivered_wallet_open = false;
    m_send_page_visible = false;
    m_send_page_ready = false;
    if (had_pending) {
        Q_EMIT pendingRequestChanged();
    }
    Q_EMIT environmentChanged();
}

void PaymentUriHandler::scheduleEvaluation()
{
    if (!m_ui_ready || m_eval_scheduled) {
        return;
    }
    m_eval_scheduled = true;
    QMetaObject::invokeMethod(this, &PaymentUriHandler::evaluate, Qt::QueuedConnection);
}

void PaymentUriHandler::evaluate()
{
    m_eval_scheduled = false;

    if (!m_ui_ready || m_delivery_in_flight) {
        return;
    }
    if (m_requests.isEmpty()) {
        setNotices(false, false);
        return;
    }
    if (m_blocked_by_modal) {
        if (m_show_no_wallet_notice) {
            dismissNotice();
        }
        return;
    }
    if (!m_wallet_available) {
        if (!m_notice_announced) {
            m_notice_announced = true;
            setNotices(false, true);
        }
        return;
    }
    if (!m_shell_ready) {
        return;
    }
    if (!m_wallet_loaded) {
        if (!m_wallet_busy && !m_notice_announced) {
            m_notice_announced = true;
            setNotices(true, false);
        }
        return;
    }

    m_notice_announced = false;
    setNotices(false, false);

    const bool wait_for_send{m_waiting_for_send && m_delivered_wallet != nullptr && m_delivered_wallet_open};
    if ((wait_for_send && !m_send_page_visible) || !m_send_page_ready) {
        return;
    }

    setDeliveredWallet(m_active_wallet.data());
    setDeliveryInFlight(true);
    Q_EMIT deliveryRequested(m_requests.head());
}

void PaymentUriHandler::setDeliveredWallet(QObject* wallet)
{
    if (m_delivered_wallet.data() == wallet) {
        return;
    }
    m_delivered_wallet = wallet;
    Q_EMIT deliveredWalletChanged();
}

void PaymentUriHandler::setDeliveryInFlight(bool in_flight)
{
    if (m_delivery_in_flight == in_flight) {
        return;
    }
    m_delivery_in_flight = in_flight;
    Q_EMIT deliveryInFlightChanged();
}

void PaymentUriHandler::setNotices(bool no_wallet, bool wallet_disabled)
{
    if (m_show_no_wallet_notice != no_wallet) {
        m_show_no_wallet_notice = no_wallet;
        Q_EMIT showNoWalletNoticeChanged();
    }
    if (m_show_wallet_disabled_notice != wallet_disabled) {
        m_show_wallet_disabled_notice = wallet_disabled;
        Q_EMIT showWalletDisabledNoticeChanged();
    }
}
