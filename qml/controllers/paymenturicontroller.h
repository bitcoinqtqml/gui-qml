// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_CONTROLLERS_PAYMENTURICONTROLLER_H
#define BITCOIN_QML_CONTROLLERS_PAYMENTURICONTROLLER_H

#include <qml/paymenturihandler.h>

#include <QList>
#include <QPointer>

/** Window-scoped presentation policy. The request queue can outlive the window. */
class PaymentUriController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(PaymentUriHandler* handler READ handler WRITE setHandler NOTIFY handlerChanged)
    Q_PROPERTY(bool enabled MEMBER m_enabled NOTIFY inputsChanged)
    Q_PROPERTY(bool walletAvailable MEMBER m_wallet_available NOTIFY inputsChanged)
    Q_PROPERTY(bool noWallet MEMBER m_no_wallet NOTIFY inputsChanged)
    Q_PROPERTY(bool modalOverlayActive MEMBER m_modal_overlay_active NOTIFY inputsChanged)
    Q_PROPERTY(bool sendVisible MEMBER m_send_visible NOTIFY inputsChanged)
    Q_PROPERTY(bool sendReady MEMBER m_send_ready NOTIFY inputsChanged)
    Q_PROPERTY(QList<QObject*> openWallets MEMBER m_open_wallets NOTIFY inputsChanged)

public:
    explicit PaymentUriController(QObject* parent = nullptr);
    PaymentUriHandler* handler() const { return m_handler.data(); }
    void setHandler(PaymentUriHandler* handler);
    Q_INVOKABLE void pauseNavigation(QObject* wallet);
    Q_INVOKABLE void reportNoWalletClosed();

Q_SIGNALS:
    void handlerChanged();
    void inputsChanged();
    void showWalletDisabled();
    void showNoWallet();
    void hideNoWallet();
    void navigateToSend();
    void deliver(const QString& uri);

private:
    void schedule();
    void evaluate();

    QPointer<PaymentUriHandler> m_handler;
    QPointer<QObject> m_paused_wallet;
    QList<QObject*> m_open_wallets;
    bool m_enabled{false};
    bool m_wallet_available{true};
    bool m_no_wallet{false};
    bool m_modal_overlay_active{false};
    bool m_send_visible{false};
    bool m_send_ready{false};
    bool m_scheduled{false};
    bool m_showing_no_wallet{false};
    bool m_no_wallet_dismissed{false};
    bool m_wallet_disabled_announced{false};
};

#endif // BITCOIN_QML_CONTROLLERS_PAYMENTURICONTROLLER_H
