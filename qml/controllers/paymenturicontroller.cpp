// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/paymenturicontroller.h>

PaymentUriController::PaymentUriController(QObject* parent)
    : QObject(parent)
{
    connect(this, &PaymentUriController::inputsChanged, this, &PaymentUriController::schedule);
}

void PaymentUriController::setHandler(PaymentUriHandler* handler)
{
    if (m_handler == handler) return;
    if (m_handler) disconnect(m_handler, nullptr, this, nullptr);
    m_handler = handler;
    m_paused_wallet.clear();
    m_no_wallet_dismissed = false;
    m_wallet_disabled_announced = false;
    if (handler) {
        connect(handler, &PaymentUriHandler::pendingRequestChanged, this, [this] {
            m_paused_wallet.clear();
            m_no_wallet_dismissed = false;
            m_wallet_disabled_announced = false;
            schedule();
        });
        connect(handler, &PaymentUriHandler::requestQueued, this, [this] {
            m_no_wallet_dismissed = false;
            schedule();
        });
        connect(handler, &PaymentUriHandler::deliveryInFlightChanged, this, &PaymentUriController::schedule);
    }
    Q_EMIT handlerChanged();
    schedule();
}

void PaymentUriController::pauseNavigation(QObject* wallet)
{
    // Leaving Send deliberately pauses auto-navigation until Send is opened
    // again or the wallet is closed. Switching wallets alone does not resume it.
    m_paused_wallet = wallet;
}

void PaymentUriController::reportNoWalletClosed()
{
    if (!m_showing_no_wallet) return;
    m_showing_no_wallet = false;
    m_no_wallet_dismissed = true;
}

void PaymentUriController::schedule()
{
    if (m_scheduled) return;
    m_scheduled = true;
    QMetaObject::invokeMethod(this, &PaymentUriController::evaluate, Qt::QueuedConnection);
}

void PaymentUriController::evaluate()
{
    m_scheduled = false;
    const bool pending = m_enabled && m_handler && m_handler->hasPendingRequest() && !m_handler->deliveryInFlight();
    if (!(pending && !m_wallet_available)) {
        m_wallet_disabled_announced = false;
    }
    if (!(pending && m_wallet_available && m_no_wallet)) {
        m_no_wallet_dismissed = false;
        if (m_showing_no_wallet) {
            m_showing_no_wallet = false;
            Q_EMIT hideNoWallet();
        }
    }
    if (!pending) return;
    if (!m_wallet_available) {
        if (!m_wallet_disabled_announced) {
            m_wallet_disabled_announced = true;
            Q_EMIT showWalletDisabled();
        }
        return;
    }
    if (m_no_wallet) {
        if (!m_showing_no_wallet && !m_no_wallet_dismissed) {
            m_showing_no_wallet = true;
            Q_EMIT showNoWallet();
        }
        return;
    }
    if (m_modal_overlay_active || !m_send_ready) return;
    if (!m_send_visible) {
        // Navigation can change the wallet or give the form to a manual
        // importer. Only a later evaluation of the visible form may claim it.
        if (!m_paused_wallet || !m_open_wallets.contains(m_paused_wallet.data())) {
            Q_EMIT navigateToSend();
        }
        return;
    }
    m_paused_wallet.clear();
    const QString uri = m_handler->beginDelivery();
    if (!uri.isEmpty()) Q_EMIT deliver(uri);
}
