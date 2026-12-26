// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_PAYMENTURIHANDLER_H
#define BITCOIN_QML_PAYMENTURIHANDLER_H

#include <QObject>
#include <QPointer>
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
 * Once the UI binds its environment state (shell readiness, loaded wallet, Send
 * page readiness, modal/busy blockers), this handler decides when to show the
 * no-wallet / wallet-disabled notices or deliver the front request to Send.
 */
class PaymentUriHandler : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasPendingRequest READ hasPendingRequest NOTIFY pendingRequestChanged)
    Q_PROPERTY(bool deliveryInFlight READ deliveryInFlight NOTIFY deliveryInFlightChanged)
    Q_PROPERTY(QObject* deliveredWallet READ deliveredWallet NOTIFY deliveredWalletChanged)
    Q_PROPERTY(bool showNoWalletNotice READ showNoWalletNotice NOTIFY showNoWalletNoticeChanged)
    Q_PROPERTY(bool showWalletDisabledNotice READ showWalletDisabledNotice NOTIFY showWalletDisabledNoticeChanged)

    Q_PROPERTY(bool uiReady READ uiReady WRITE setUiReady NOTIFY environmentChanged)
    Q_PROPERTY(bool walletAvailable READ walletAvailable WRITE setWalletAvailable NOTIFY environmentChanged)
    Q_PROPERTY(bool blockedByModal READ blockedByModal WRITE setBlockedByModal NOTIFY environmentChanged)
    Q_PROPERTY(bool shellReady READ shellReady WRITE setShellReady NOTIFY environmentChanged)
    Q_PROPERTY(bool walletLoaded READ walletLoaded WRITE setWalletLoaded NOTIFY environmentChanged)
    Q_PROPERTY(bool walletBusy READ walletBusy WRITE setWalletBusy NOTIFY environmentChanged)
    Q_PROPERTY(QObject* activeWallet READ activeWallet WRITE setActiveWallet NOTIFY environmentChanged)
    Q_PROPERTY(bool deliveredWalletOpen READ deliveredWalletOpen WRITE setDeliveredWalletOpen NOTIFY environmentChanged)
    Q_PROPERTY(bool sendPageVisible READ sendPageVisible WRITE setSendPageVisible NOTIFY environmentChanged)
    Q_PROPERTY(bool sendPageReady READ sendPageReady WRITE setSendPageReady NOTIFY environmentChanged)

public:
    explicit PaymentUriHandler(QObject* parent = nullptr);

    /** Append a request. Safe to call before the QML engine exists. */
    void queueRequest(const QString& uri);
    void queueRequests(const QStringList& uris);

    bool hasPendingRequest() const { return !m_requests.isEmpty(); }
    bool deliveryInFlight() const { return m_delivery_in_flight; }
    QObject* deliveredWallet() const { return m_delivered_wallet.data(); }
    bool showNoWalletNotice() const { return m_show_no_wallet_notice; }
    bool showWalletDisabledNotice() const { return m_show_wallet_disabled_notice; }

    bool uiReady() const { return m_ui_ready; }
    void setUiReady(bool ready);

    bool walletAvailable() const { return m_wallet_available; }
    void setWalletAvailable(bool available);

    bool blockedByModal() const { return m_blocked_by_modal; }
    void setBlockedByModal(bool blocked);

    bool shellReady() const { return m_shell_ready; }
    void setShellReady(bool ready);

    bool walletLoaded() const { return m_wallet_loaded; }
    void setWalletLoaded(bool loaded);

    bool walletBusy() const { return m_wallet_busy; }
    void setWalletBusy(bool busy);

    QObject* activeWallet() const { return m_active_wallet.data(); }
    void setActiveWallet(QObject* wallet);

    bool deliveredWalletOpen() const { return m_delivered_wallet_open; }
    void setDeliveredWalletOpen(bool open);

    bool sendPageVisible() const { return m_send_page_visible; }
    void setSendPageVisible(bool visible);

    bool sendPageReady() const { return m_send_page_ready; }
    void setSendPageReady(bool ready);

    /** The request at the front of the queue, or an empty string. */
    Q_INVOKABLE QString pendingRequest() const;

    /** Drop the front request, once the UI has applied, discarded or reported it. */
    Q_INVOKABLE void completePendingRequest();

    /** Mark the in-flight delivery as applied, discarded or rejected by Send. */
    Q_INVOKABLE void reportDeliveryResolved();

    /** Return the in-flight request to the queue after Send hid or lost focus/wallet. */
    Q_INVOKABLE void reportDeliveryInterrupted(bool wait_for_send = false);

    /** Dismiss the active notice while keeping the pending request queued. */
    Q_INVOKABLE void dismissNotice();

Q_SIGNALS:
    void pendingRequestChanged();
    void deliveryInFlightChanged();
    void deliveredWalletChanged();
    void showNoWalletNoticeChanged();
    void showWalletDisabledNoticeChanged();
    void environmentChanged();
    void deliveryRequested(const QString& uri);

protected:
    void resetState();

private:
    void scheduleEvaluation();
    void evaluate();
    void setDeliveryInFlight(bool in_flight);
    void setDeliveredWallet(QObject* wallet);
    void setNotices(bool no_wallet, bool wallet_disabled);

    QQueue<QString> m_requests;
    bool m_delivery_in_flight{false};
    bool m_show_no_wallet_notice{false};
    bool m_show_wallet_disabled_notice{false};
    bool m_notice_announced{false};
    bool m_waiting_for_send{false};
    bool m_eval_scheduled{false};
    QPointer<QObject> m_delivered_wallet;

    bool m_ui_ready{false};
    bool m_wallet_available{true};
    bool m_blocked_by_modal{false};
    bool m_shell_ready{false};
    bool m_wallet_loaded{false};
    bool m_wallet_busy{false};
    QPointer<QObject> m_active_wallet;
    bool m_delivered_wallet_open{false};
    bool m_send_page_visible{false};
    bool m_send_page_ready{false};
};

#endif // BITCOIN_QML_PAYMENTURIHANDLER_H
