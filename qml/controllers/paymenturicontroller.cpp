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
    if (handler) {
        connect(handler, &PaymentUriHandler::pendingRequestChanged, this, [this] {
            m_paused_wallet.clear();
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
    if (m_showing_no_wallet && !(pending && m_wallet_available && m_no_wallet)) {
        m_showing_no_wallet = false;
        Q_EMIT hideNoWallet();
    }
    if (!pending) return;
    if (!m_wallet_available) {
        Q_EMIT showWalletDisabled();
        return;
    }
    if (m_no_wallet) {
        m_showing_no_wallet = true;
        Q_EMIT showNoWallet();
        return;
    }
    if (!m_send_ready) return;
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
