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
        m_delivered_wallet = nullptr;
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
    m_delivered_wallet = nullptr;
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

void PaymentUriHandler::setOpenWallets(const QList<QObject*>& wallets)
{
    if (m_open_wallets == wallets) {
        return;
    }
    m_open_wallets = wallets;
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
    m_delivered_wallet = nullptr;
    m_ui_ready = false;
    m_wallet_available = true;
    m_blocked_by_modal = false;
    m_shell_ready = false;
    m_wallet_loaded = false;
    m_wallet_busy = false;
    m_active_wallet = nullptr;
    m_open_wallets.clear();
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

    const bool wait_for_send{m_waiting_for_send && isDeliveredWalletOpen()};
    if ((wait_for_send && !m_send_page_visible) || !m_send_page_ready) {
        return;
    }

    m_delivered_wallet = m_active_wallet;
    setDeliveryInFlight(true);
    Q_EMIT deliveryRequested(m_requests.head());
}

bool PaymentUriHandler::isDeliveredWalletOpen() const
{
    return m_delivered_wallet && m_open_wallets.contains(m_delivered_wallet.data());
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
