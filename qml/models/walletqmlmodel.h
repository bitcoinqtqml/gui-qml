// Copyright (c) 2024 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETQMLMODEL_H
#define BITCOIN_QML_MODELS_WALLETQMLMODEL_H

#include <qml/asynctask.h>
#include <qml/models/addresslistmodel.h>
#include <qml/models/bumptransactionmodel.h>
#include <qml/models/coinslistmodel.h>
#include <qml/models/paymentrequest.h>
#include <qml/models/receiveaddressmodel.h>
#include <qml/models/receiverequesthistorymodel.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>
#include <qml/models/signverifymessagemodel.h>
#include <qml/models/transactionactivitymodel.h>
#include <qml/models/walletbackupmodel.h>
#include <qml/models/walletdescriptorsmodel.h>
#include <qml/models/walletpayment.h>
#include <qml/models/walletpreferences.h>
#include <qml/models/walletsecuritymodel.h>
#include <qml/nodesession.h>
#include <qml/paymentdraft.h>
#include <qml/walletcoins.h>
#include <qml/wallethistory.h>
#include <qml/walletsession.h>

#include <consensus/amount.h>
#include <interfaces/handler.h>
#include <interfaces/wallet.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <support/allocators/secure.h>
#include <wallet/coincontrol.h>

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

struct SendFeePreview {
    CAmount fee{0};
    int inputs{0};
    CAmount rate_per_kvb{0};
    std::optional<CAmount> maximum_amount;
    bool sweeps_wallet{false};
    bool operator==(const SendFeePreview&) const = default;
};

class WalletQmlModel : public QObject
{
    Q_OBJECT

public:
    enum class KeyScheme {
        SingleKey = 0,
        WatchOnly,
        MultiKey,
        ExternalSigner,
    };
    Q_ENUM(KeyScheme)


private:
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    Q_PROPERTY(QString displayName READ displayName NOTIFY displayNameChanged)
    Q_PROPERTY(QString balance READ balance NOTIFY balanceChanged)
    Q_PROPERTY(qint64 balanceSatoshi READ balanceSatoshi NOTIFY balanceChanged)
    Q_PROPERTY(bool hasExternalSigner READ hasExternalSigner CONSTANT)
    Q_PROPERTY(TransactionActivityModel* transactionActivityModel READ transactionActivityModel CONSTANT)
    Q_PROPERTY(AddressListModel* addressListModel READ addressListModel CONSTANT)
    Q_PROPERTY(CoinsListModel* coinsListModel READ coinsListModel CONSTANT)
    Q_PROPERTY(SendRecipientsListModel* recipients READ sendRecipientList CONSTANT)
    Q_PROPERTY(SignVerifyMessageModel* signVerifyMessageModel READ signVerifyMessageModel CONSTANT)
    Q_PROPERTY(PaymentRequest* currentPaymentRequest READ currentPaymentRequest CONSTANT)
    Q_PROPERTY(PaymentRequest* receivingAddress READ receivingAddress CONSTANT)
    Q_PROPERTY(ReceiveAddressModel* receiveAddress READ receiveAddress CONSTANT)
    Q_PROPERTY(PaymentRequest* detailPaymentRequest READ detailPaymentRequest CONSTANT)
    Q_PROPERTY(ReceiveRequestHistoryModel* receiveRequests READ receiveRequests CONSTANT)
    Q_PROPERTY(bool receiveRequestReconciliationPending READ receiveRequestReconciliationPending NOTIFY receiveRequestReconciliationPendingChanged)
    Q_PROPERTY(bool sendDraftSweepsWallet READ sendDraftSweepsWallet NOTIFY sendDraftSweepsWalletChanged)
    Q_PROPERTY(unsigned int targetBlocks READ feeTargetBlocks WRITE setFeeTargetBlocks NOTIFY feeTargetBlocksChanged)
    Q_PROPERTY(qint64 estimatedFeeSatoshi READ estimatedFeeSatoshi NOTIFY estimatedFeeChanged)
    Q_PROPERTY(QString estimatedFeeRate READ estimatedFeeRate NOTIFY estimatedFeeChanged)
    Q_PROPERTY(int estimatedInputCount READ estimatedInputCount NOTIFY estimatedFeeChanged)
    Q_PROPERTY(qint64 sendTotalSatoshi READ sendTotalSatoshi NOTIFY sendAmountExhaustsBalanceChanged)
    Q_PROPERTY(qint64 availableSendBalanceSatoshi READ availableSendBalanceSatoshi NOTIFY balanceChanged)
    Q_PROPERTY(SendRecipient* maximumRecipient READ maximumRecipient NOTIFY maximumRecipientChanged)
    Q_PROPERTY(QString estimatedFee READ estimatedFee NOTIFY estimatedFeeChanged)
    Q_PROPERTY(bool manualInputs READ manualInputs WRITE setManualInputs NOTIFY manualInputsChanged)
    Q_PROPERTY(bool sendAmountExhaustsBalance READ sendAmountExhaustsBalance NOTIFY sendAmountExhaustsBalanceChanged)
    Q_PROPERTY(bool customFeeEnabled READ customFeeEnabled WRITE setCustomFeeEnabled NOTIFY customFeeEnabledChanged)
    Q_PROPERTY(QString customFeeRate READ customFeeRate WRITE setCustomFeeRate NOTIFY customFeeRateChanged)
    Q_PROPERTY(bool customFeeRateValid READ customFeeRateValid NOTIFY customFeeRateValidChanged)
    Q_PROPERTY(double minimumCustomFeeRate READ minimumCustomFeeRate CONSTANT)
    Q_PROPERTY(bool feeEstimatePending READ feeEstimatePending NOTIFY feeEstimatePendingChanged)
    Q_PROPERTY(bool feeEstimationUnavailable READ feeEstimationUnavailable NOTIFY estimatedFeeChanged)
    Q_PROPERTY(BumpTransactionModel* bumpModel READ bumpModel CONSTANT)
    Q_PROPERTY(WalletPayment* payment READ payment CONSTANT)
    Q_PROPERTY(WalletSecurityModel* security READ security CONSTANT)
    Q_PROPERTY(WalletBackupModel* backup READ backup CONSTANT)
    Q_PROPERTY(WalletDescriptorsModel* descriptors READ descriptors CONSTANT)
    Q_PROPERTY(bool isWalletLoaded READ isWalletLoaded NOTIFY walletIsLoadedChanged)
    Q_PROPERTY(int displayUnit READ displayUnit WRITE setDisplayUnit NOTIFY displayUnitChanged)
    Q_PROPERTY(bool isEncrypted READ isEncrypted NOTIFY securityStateChanged)
    Q_PROPERTY(bool isLocked READ isLocked NOTIFY securityStateChanged)
    Q_PROPERTY(QString keyScheme READ keyScheme CONSTANT)
    Q_PROPERTY(WalletQmlModel::KeyScheme keySchemeKind READ keySchemeKind CONSTANT)
    Q_PROPERTY(QString privateKeysStatus READ privateKeysStatus CONSTANT)
    Q_PROPERTY(QString externalSignerStatus READ externalSignerStatus CONSTANT)
    Q_PROPERTY(bool canManagePassphrase READ canManagePassphrase CONSTANT)
    Q_PROPERTY(QString settingsError READ settingsError NOTIFY settingsErrorChanged)
    Q_PROPERTY(QStringList pendingRebroadcastTxids READ pendingRebroadcastTxids NOTIFY pendingRebroadcastTxidsChanged)
    Q_PROPERTY(bool hasRebroadcastFeedback READ hasRebroadcastFeedback NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(QString rebroadcastFeedbackTxid READ rebroadcastFeedbackTxid NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(QString rebroadcastFeedbackError READ rebroadcastFeedbackError NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(bool rebroadcastFeedbackIsError READ rebroadcastFeedbackIsError NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(QVariantList availableReceiveAddressTypes READ availableReceiveAddressTypes NOTIFY availableReceiveAddressTypesChanged)
    //! Finishing an import a crash interrupted: "running", "failed", "incomplete", or empty.
    Q_PROPERTY(QString historyRecovery READ historyRecovery NOTIFY historyRecoveryChanged)
    //! Percent done while running, or -1.
    Q_PROPERTY(int historyRecoveryProgress READ historyRecoveryProgress NOTIFY historyRecoveryChanged)
    //! Until the rescan ends, an address it hasn't reached may have been used.
    Q_PROPERTY(bool newAddressesPaused READ newAddressesPaused NOTIFY historyRecoveryChanged)
    Q_PROPERTY(bool rescanning READ rescanning NOTIFY rescanStateChanged)
    Q_PROPERTY(int rescanProgress READ rescanProgress NOTIFY rescanStateChanged)
    Q_PROPERTY(QString rescanTitle READ rescanTitle NOTIFY rescanStateChanged)
    Q_PROPERTY(bool rescanCancelling READ rescanCancelling NOTIFY rescanStateChanged)

public:
    explicit WalletQmlModel(std::shared_ptr<WalletSession> session, WalletPreferences preferences = {}, QObject* parent = nullptr);
    WalletQmlModel(QObject *parent = nullptr);
    ~WalletQmlModel();

    QString name() const;
    QString displayName() const;
    void setDisplayName(const QString& display_name);
    QString balance() const;
    qint64 balanceSatoshi() const;
    bool hasExternalSigner() const { return m_session && m_session->hasExternalSigner(); }
    Q_INVOKABLE bool commitPaymentRequest();
    Q_INVOKABLE bool commitPaymentRequestWithPassphrase(const QString& passphrase);
    Q_INVOKABLE void reloadReceiveRequests();
    Q_INVOKABLE bool removeReceiveRequest(const QString& request_id);
    Q_INVOKABLE bool loadPaymentRequest(const QString& request_id);
    Q_INVOKABLE bool loadPaymentRequestDetail(const QString& request_id);
    Q_INVOKABLE bool updatePaymentRequest(const QString& request_id, qint64 amount, const QString& label, const QString& message, const QString& note);
    Q_INVOKABLE bool usePaymentRequestAsTemplate(const QString& request_id);

    TransactionActivityModel* transactionActivityModel();
    AddressListModel* addressListModel();
    BumpTransactionModel* bumpModel() const { return m_bump_transaction_model; }
    WalletPayment* payment() const { return m_payment; }
    WalletSecurityModel* security() const { return m_security_model; }
    WalletBackupModel* backup() const { return m_backup_model; }
    WalletDescriptorsModel* descriptors();
    CoinsListModel* coinsListModel() const { return m_coins_list_model; }
    SendRecipientsListModel* sendRecipientList() const { return m_send_recipients; }
    SignVerifyMessageModel* signVerifyMessageModel() const { return m_sign_verify_message_model; }
    PaymentRequest* currentPaymentRequest() const { return m_current_payment_request; }
    PaymentRequest* receivingAddress() const { return m_receiving_address; }
    ReceiveAddressModel* receiveAddress() const { return m_receive_address_model; }
    Q_INVOKABLE bool ensureReceivingAddress(bool next = false, const QString& address_type = {});
    Q_INVOKABLE bool ensureReceivingAddressWithPassphrase(const QString& passphrase, bool next = false, const QString& address_type = {});
    Q_INVOKABLE bool commitReceivingPaymentRequest();
    PaymentRequest* detailPaymentRequest() const { return m_detail_payment_request; }
    WalletHistory* history() const { return m_history; }
    WalletCoins* coins() const { return m_coins; }
    ReceiveRequestHistoryModel* receiveRequests() const { return m_receive_requests; }
    bool receiveRequestReconciliationPending() const { return m_receive_reconciliation_pending; }
    bool sendDraftSweepsWallet() const;
    bool hasSendDraft() const;
    Q_INVOKABLE bool editCurrentPsbtReplacesDraft() const;
    Q_INVOKABLE bool editCurrentPsbt();
    QString estimatedFee() const;
    qint64 estimatedFeeSatoshi() const;
    QString estimatedFeeRate() const;
    int estimatedInputCount() const;
    qint64 sendTotalSatoshi() const;
    qint64 availableSendBalanceSatoshi() const;
    SendRecipient* maximumRecipient() const { return m_maximum_recipient.data(); }
    Q_INVOKABLE void useMaximum();
    Q_INVOKABLE void clearMaximum();
    Q_INVOKABLE bool prepareTransaction();
    Q_INVOKABLE bool prepareTransactionWithPassphrase(const QString& passphrase);
    Q_INVOKABLE void setCustomFeeTarget(unsigned int target);
    CFeeRate dustRelayFee() const;
    bool sendAmountExhaustsBalance() const;
    bool customFeeEnabled() const { return m_custom_fee_enabled; }
    QString customFeeRate() const { return m_custom_fee_rate; }
    bool customFeeRateValid() const;
    double minimumCustomFeeRate() const;
    bool feeEstimatePending() const { return m_fee_estimate_pending; }
    bool feeEstimationUnavailable() const;
    QVariantList availableReceiveAddressTypes() const;
    Q_INVOKABLE QString defaultReceiveAddressType() const;
    Q_INVOKABLE QString estimatedFeeForTarget(unsigned int target_blocks) const;
    Q_INVOKABLE int feeTargetIndex(unsigned int target_blocks) const;
    Q_INVOKABLE void scheduleFeeEstimates();
    void onNewBlockForFeeEstimates();
    Q_INVOKABLE bool setCurrentPaymentRequestAddress(QString address);
    Q_INVOKABLE bool encryptWallet(const QString& passphrase);
    Q_INVOKABLE bool changeWalletPassphrase(const QString& old_passphrase, const QString& new_passphrase);
    Q_INVOKABLE bool backupWallet(const QString& path);
    Q_INVOKABLE void clearSettingsError();
    Q_INVOKABLE void setDefaultReceiveAddressType(const QString& address_type);
    Q_INVOKABLE QString receiveAddressTypeLabel(const QString& address_type) const;
    Q_INVOKABLE void rebroadcastTransaction(const QString& txid);
    Q_INVOKABLE void cancelRescan();
    Q_INVOKABLE void dismissRebroadcastFeedback();
    Q_INVOKABLE void clearRebroadcastFeedback();
    QStringList pendingRebroadcastTxids() const;
    bool hasRebroadcastFeedback() const { return !m_rebroadcast_feedback.empty(); }
    QString rebroadcastFeedbackTxid() const;
    QString rebroadcastFeedbackError() const;
    bool rebroadcastFeedbackIsError() const;
    std::shared_ptr<WalletSession> walletSession() const { return m_session; }
    NodeSession* nodeSession() const { return m_node_session; }
    // False once the wallet is unloading or closing. Set from the unload
    // notification's own thread, before the GUI hears about it.
    bool available() const { return m_session && !m_session->isUnloaded() && !m_unload_requested->load(); }
    void beginShutdown(bool remove_wallet = false);

    // Gives the saved requests for an address the same note as the address.
    // Call it with the label's own save, and then show what it returns.
    static std::vector<QmlRecentRequestEntry> saveRequestNotesOnStrand(
        interfaces::Wallet& wallet, const QString& address, const QString& note);
    void applySavedRequestNotes(const std::vector<QmlRecentRequestEntry>& updated_entries);

    void selectCoin(const COutPoint& output);
    void unselectCoin(const COutPoint& output);
    bool isSelectedCoin(const COutPoint& output);
    std::vector<COutPoint> listSelectedCoins() const;
    CAmount selectedCoinsTotal() const;
    //! Forget the selected coins and let Core choose the inputs again.
    Q_INVOKABLE void clearSelectedCoins();
    //! Whether only selected coins may be spent. Selecting a coin turns this on.
    //! It stays on when the last selected coin is spent or locked, so the payment
    //! waits for another choice and doesn't take other coins.
    bool manualInputs() const { return !m_coin_control.m_allow_other_inputs; }
    void setManualInputs(bool manual);
    void setSelectedCoins(const std::vector<COutPoint>& outputs);
    unsigned int feeTargetBlocks() const;
    void setFeeTargetBlocks(unsigned int target_blocks);
    void setCustomFeeEnabled(bool enabled);
    void setCustomFeeRate(const QString& fee_rate);

    bool isWalletLoaded() const { return m_is_wallet_loaded; }
    void setWalletLoaded(bool loaded);
    int displayUnit() const { return m_display_unit; }
    void setDisplayUnit(int unit);
    bool isEncrypted() const { return m_security_model && m_security_model->isEncrypted(); }
    bool isLocked() const { return m_security_model && m_security_model->isLocked(); }
    QString keyScheme() const;
    KeyScheme keySchemeKind() const;
    static KeyScheme keySchemeForWallet(interfaces::Wallet& wallet);
    static QString keySchemeDisplayText(KeyScheme scheme);
    QString privateKeysStatus() const;
    QString externalSignerStatus() const;
    bool canManagePassphrase() const;
    QString settingsError() const { return m_settings_error; }
    QString historyRecovery() const { return m_history_recovery; }
    int historyRecoveryProgress() const { return m_history_recovery_progress; }
    bool newAddressesPaused() const;
    bool rescanning() const { return m_rescanning; }
    int rescanProgress() const { return m_rescan_progress; }
    QString rescanTitle() const { return m_rescan_title; }
    bool rescanCancelling() const { return m_rescan_cancelling; }
    void setHistoryRecovery(const QString& state, int progress = -1);
    void setNodeSession(NodeSession* node_session);
    void setTransactionNotifications(std::optional<int> display_unit, bool include_wallet);

Q_SIGNALS:
    void shutdownFinished();
    void nameChanged();
    void displayNameChanged();
    void balanceChanged();
    void feeTargetBlocksChanged();
    void estimatedFeeChanged();
    void sendAmountExhaustsBalanceChanged();
    void customFeeEnabledChanged();
    void customFeeRateChanged();
    void customFeeRateValidChanged();
    void feeEstimatePendingChanged();
    void sendDraftSweepsWalletChanged();
    void maximumRecipientChanged();
    void walletIsLoadedChanged();
    void receiveRequestReconciliationPendingChanged();
    void receivingAddressFinished(bool success, bool needsUnlock, const QString& error);
    void paymentRequestCommitted(bool success, const QString& requestId, bool needsUnlock, const QString& error);
    void paymentRequestUpdated(const QString& requestId, bool success);
    void paymentRequestRemoved(const QString& requestId, bool success);
    void displayUnitChanged(int unit);
    void securityStateChanged();
    void encryptFinished(bool success, const QString& error);
    void passphraseChangeFinished(bool success, const QString& error);
    void availableChanged();
    void manualInputsChanged();
    void walletUnloaded();
    void settingsErrorChanged();
    void addressListChanged();
    void availableReceiveAddressTypesChanged();
    void historyRecoveryChanged();
    void rescanStateChanged();
    // Forwarded on the GUI thread; models must not read wallet state from the
    // Core callback while it holds the wallet lock.
    void transactionChanged(const QString& txid, int change);
    void transactionNotification(const QString& title, const QString& body);
    void pendingRebroadcastTxidsChanged();
    void rebroadcastFeedbackChanged();
    void rebroadcastFeedbackPresented();
    void transactionRebroadcastFinished(const QString& txid, const QString& error);

private:
    void initializeBackend();
    void coinsChanged();
    void updateMaximumRemainder();
    void updateManualInputs(bool manual);
    bool missingManualInputs() const;
    CAmount availableBalanceForCurrentControl() const;
    void initializeFeeEstimator();
    void setMaximumRecipient(SendRecipient* recipient);
    void updateMaximumAmount();
    void requestFeeEstimatesNow();
    void applyFeeEstimates(const QHash<unsigned int, SendFeePreview>& estimates,
                           const QSet<unsigned int>& unavailable_targets,
                           const std::optional<SendFeePreview>& custom_estimate,
                           unsigned int default_target,
                           quint64 request_id);
    std::optional<CAmount> selectedFeeEstimate() const;
    std::optional<SendFeePreview> selectedFeePreview() const;
    void notifyFeePreviewChanged();
    void clearFeeEstimates();
    unsigned int nextPaymentRequestId() const;
    void subscribeToWalletSignals();
    void refreshSecurityState();
    //! The Send form as it is now.
    PaymentDraft currentDraft() const;
    void invalidateReviewedDraft();
    void applyPreparedPayment(const WalletPayment::PreparedPayment& prepared);
    //! The payment under review was sent. Its form must not offer it again.
    void clearSentDraft(const PaymentDraft& sent);
    void applyEditablePsbtDraft(const PaymentDraft& draft);
    void resetDraftFeeOverrides();
    WalletPayment::Request paymentRequest() const;
    bool commitPaymentRequestInternal(std::optional<SecureString> passphrase, bool from_receiving);
    void updateReceiveRequestReconciliationPending();
    void historyChanged(const WalletHistory::Change& change);
    void markPaidRequests(const QSet<QString>& addresses);
    //! A payment may have arrived that is not in the history yet.
    bool hasUnreadPayments() const;
    void handleTransactionChanged(const Txid& id, ChangeType change,
                                  std::optional<quint64> notification_generation);
    void updateReceivedPaymentRequestAmounts();
    void setSettingsError(const QString& error);
    void setSupportedReceiveAddressTypes(std::vector<OutputType> types);
    void clearPendingRebroadcasts();
    void finishRebroadcastTransaction(const QString& txid, const QString& error);

    std::shared_ptr<WalletSession> m_session;
    WalletPreferences m_preferences;
    WalletHistory* m_history{nullptr};
    WalletCoins* m_coins{nullptr};
    std::unique_ptr<execution::AsyncTask> m_fee_estimate_task;
    std::unique_ptr<execution::AsyncTask> m_receive_reload_task;
    quint64 m_custom_fee_lookup_id{0};
    struct RebroadcastNotice {
        QString txid;
        QString error;
        bool isError() const { return !error.isEmpty(); }
    };

    QSet<QString> m_pending_rebroadcast_txids;
    std::deque<RebroadcastNotice> m_rebroadcast_feedback;
    CFeeRate m_dust_relay_fee{DUST_RELAY_TX_FEE};
    bool m_stopping{false};
    NodeSession* m_node_session{nullptr};
    QMetaObject::Connection m_node_notifications_connection;
    TransactionActivityModel* m_transaction_activity_model{nullptr};
    AddressListModel* m_address_list_model{nullptr};
    BumpTransactionModel* m_bump_transaction_model{nullptr};
    WalletPayment* m_payment{nullptr};
    WalletSecurityModel* m_security_model{nullptr};
    WalletBackupModel* m_backup_model{nullptr};
    WalletDescriptorsModel* m_descriptors_model{nullptr};
    CoinsListModel* m_coins_list_model{nullptr};
    SendRecipientsListModel* m_send_recipients{nullptr};
    SignVerifyMessageModel* m_sign_verify_message_model{nullptr};
    PaymentRequest* m_current_payment_request{nullptr};
    PaymentRequest* m_receiving_address{nullptr};
    ReceiveAddressModel* m_receive_address_model{nullptr};
    PaymentRequest* m_detail_payment_request{nullptr};
    ReceiveRequestHistoryModel* m_receive_requests{nullptr};
    bool m_receive_requests_loading{false};
    bool m_receive_reconciliation_pending{false};
    wallet::CCoinControl m_coin_control;
    QPointer<SendRecipient> m_maximum_recipient;
    QMetaObject::Connection m_maximum_amount_connection;
    QMetaObject::Connection m_maximum_recipient_destroyed_connection;
    bool m_updating_maximum{false};
    QTimer* m_fee_estimation_timer{nullptr};
    QHash<unsigned int, SendFeePreview> m_fee_estimates;
    QSet<unsigned int> m_unavailable_fee_targets;
    unsigned int m_default_fee_target{6};
    std::optional<SendFeePreview> m_custom_fee_estimate;
    QString m_custom_fee_rate;
    quint64 m_fee_estimate_request_id{0};
    bool m_send_draft_sweeps_wallet{false};
    bool m_custom_fee_enabled{false};
    bool m_custom_fee_rate_auto_suggested{false};
    bool m_fee_estimate_pending{false};
    bool m_fee_retry_after_pending{false};
    bool m_is_wallet_loaded{false};
    QString m_settings_error;
    QString m_display_name;
    QString m_history_recovery;
    int m_history_recovery_progress{-1};
    bool m_rescanning{false};
    int m_rescan_progress{0};
    QString m_rescan_title;
    bool m_rescan_cancelling{false};
    // Core callbacks can precede both GUI dispatch and wallet-strand completion.
    // Invalidate queued notifications whenever the presentation policy changes.
    quint64 m_notification_generation{0};
    quint64 m_notification_min_seq{0};
    std::optional<int> m_notification_unit;
    bool m_include_notification_wallet{false};
    std::shared_ptr<std::atomic<bool>> m_unload_requested{std::make_shared<std::atomic<bool>>(false)};
    int m_display_unit{0};
};

#endif // BITCOIN_QML_MODELS_WALLETQMLMODEL_H
