// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETPAYMENT_H
#define BITCOIN_QML_MODELS_WALLETPAYMENT_H

#include <qml/asynctask.h>
#include <qml/bitcoinamount.h>
#include <qml/models/walletqmlmodeltransaction.h>
#include <qml/paymentdraft.h>

#include <consensus/amount.h>
#include <primitives/transaction.h>
#include <support/allocators/secure.h>
#include <wallet/coincontrol.h>
#include <wallet/wallet.h>

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <memory>
#include <optional>
#include <set>
#include <vector>

class NodeSession;
class PartiallySignedTransaction;
class WalletSession;

/** The payment a wallet has under review, and the one operation that runs on it.
 *
 * It prepares a payment from an explicit Send request or imports a PSBT, and
 * then signs, sends, broadcasts or saves what is under review. Imported PSBTs
 * stay independent from the Send form. An operation ends here whether or not a
 * page still shows it. */
class WalletPayment : public QObject
{
    Q_OBJECT

public:
    enum class PsbtImportResult {
        PsbtUnsupported = 0,
        WalletCanSign,
        WalletCannotSign,
        TransactionAlreadyKnown,
    };
    Q_ENUM(PsbtImportResult)

    enum class TransactionOperation {
        Idle = 0,
        Preparing,
        PreparingWithPassphrase,
        ImportingPsbt,
        ApprovingExternalSigner,
        EditingPsbt,
        Sending,
        SendingWithPassphrase,
        Broadcasting,
    };
    Q_ENUM(TransactionOperation)

    enum class ExternalSignerApprovalState {
        ExternalSignerInitial = 0,
        ExternalSignerWaiting,
        ExternalSignerSigned,
        ExternalSignerPartiallySigned,
        ExternalSignerFailed,
    };
    Q_ENUM(ExternalSignerApprovalState)

private:
    Q_PROPERTY(WalletQmlModelTransaction* currentTransaction READ currentTransaction NOTIFY currentTransactionChanged)
    Q_PROPERTY(QVariantMap currentTransactionFlow READ currentTransactionFlow NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionSweepsWallet READ currentTransactionSweepsWallet NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionIsImportedPsbt READ currentTransactionIsImportedPsbt NOTIFY currentTransactionChanged)
    Q_PROPERTY(WalletPayment::TransactionOperation transactionOperation READ transactionOperation NOTIFY transactionOperationChanged)
    Q_PROPERTY(bool transactionOperationBusy READ transactionOperationBusy NOTIFY transactionOperationChanged)
    Q_PROPERTY(WalletPayment::ExternalSignerApprovalState externalSignerApprovalState READ externalSignerApprovalState NOTIFY externalSignerApprovalChanged)
    Q_PROPERTY(QString externalSignerApprovalError READ externalSignerApprovalError NOTIFY externalSignerApprovalChanged)
    Q_PROPERTY(QString transactionError READ transactionError NOTIFY transactionErrorChanged)
    Q_PROPERTY(bool transactionNeedsUnlock READ transactionNeedsUnlock NOTIFY transactionNeedsUnlockChanged)
    Q_PROPERTY(bool currentTransactionCanSend READ currentTransactionCanSend NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanBroadcast READ currentTransactionCanBroadcast NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanEdit READ currentTransactionCanEdit NOTIFY currentTransactionChanged)
    Q_PROPERTY(QString currentTransactionReviewMessage READ currentTransactionReviewMessage NOTIFY currentTransactionChanged)
    Q_PROPERTY(QString importedPsbtError READ importedPsbtError NOTIFY importedPsbtStatusChanged)
    Q_PROPERTY(QString importedPsbtMatchedTxid READ importedPsbtMatchedTxid NOTIFY importedPsbtStatusChanged)

public:
    //! The Send form, ready for the wallet. Or why it isn't.
    struct Request {
        bool valid{false};
        QString error{};
        PaymentDraft draft{};
        std::vector<wallet::CRecipient> recipients{};
        wallet::CCoinControl coin_control{};
        BitcoinAmount::Unit unit{BitcoinAmount::Unit::BTC};
        //! What the review says about the fee.
        int target_blocks{0};
        QString fee_rate{};
    };

    //! Result of preparing an ordinary Send draft on the wallet strand.
    struct PreparedPayment {
        PaymentDraft draft{};
        BitcoinAmount::Unit unit{BitcoinAmount::Unit::BTC};
        CTransactionRef tx{};
        CAmount fee{0};
        std::optional<unsigned int> change_pos{};
        std::optional<CAmount> maximum_amount{};
        bool sweeps_wallet{false};
        bool can_send{false};
        QVariantMap raw_flow{};
        int target_blocks{0};
        QString fee_rate{};
    };

    WalletPayment(std::shared_ptr<WalletSession> session, NodeSession* node_session, QObject* parent = nullptr);
    ~WalletPayment() override;

    void setNodeSession(NodeSession* node_session);
    void setDisplayUnit(int unit);
    void setAvailable(bool available);
    void clearSavedPsbtDraft();
    //! Nothing that still runs is reported afterwards.
    void stop();

    bool prepare(const Request& request, std::optional<SecureString> passphrase = std::nullopt);
    void acceptPreparedPayment(const PreparedPayment& prepared);
    void rejectStalePreparedPayment();
    void invalidateSendDraftIfChanged(const PaymentDraft& current_draft);

    WalletQmlModelTransaction* currentTransaction() const { return m_current_transaction; }
    QVariantMap currentTransactionFlow() const;
    bool currentTransactionSweepsWallet() const { return m_current_transaction && m_current_transaction_source == CurrentTransactionSource::SendDraft && m_current_transaction_sweeps_wallet; }
    bool currentTransactionIsImportedPsbt() const { return m_current_transaction_source == CurrentTransactionSource::ImportedPsbt; }
    TransactionOperation transactionOperation() const { return m_transaction_operation; }
    bool transactionOperationBusy() const { return m_transaction_operation != TransactionOperation::Idle; }
    ExternalSignerApprovalState externalSignerApprovalState() const { return m_external_signer_approval_state; }
    QString externalSignerApprovalError() const { return m_external_signer_approval_error; }
    Q_INVOKABLE bool approveExternalSignerTransaction();
    Q_INVOKABLE bool sendTransaction();
    Q_INVOKABLE bool sendTransactionWithPassphrase(const QString& passphrase);
    Q_INVOKABLE bool broadcastCurrentTransaction();
    Q_INVOKABLE bool importPsbtFromFile(const QString& path);
    Q_INVOKABLE bool saveCurrentTransactionAsPsbt(const QString& path);
    Q_INVOKABLE void discardCurrentTransaction();
    //! Send was left. What is still being prepared or imported is thrown away when
    //! it is ready, also when Send is shown again by then.
    Q_INVOKABLE void dropPendingReview();
    Q_INVOKABLE void clearImportedPsbtStatus();
    QString importedPsbtError() const { return m_imported_psbt_error; }
    QString importedPsbtMatchedTxid() const { return m_imported_psbt_matched_txid; }
    QString transactionError() const { return m_transaction_error; }
    bool transactionNeedsUnlock() const { return m_transaction_needs_unlock; }
    bool currentTransactionCanSend() const { return m_current_transaction && m_current_transaction_can_send; }
    bool currentTransactionCanBroadcast() const { return m_current_transaction && m_broadcast_tx; }
    bool currentTransactionCanEdit() const;
    const std::optional<PaymentDraft>& editablePsbtDraft() const { return m_editable_psbt_draft; }
    bool requestEdit();
    void completeEditCurrentPsbt();
    QString currentTransactionReviewMessage() const { return m_current_transaction_review_message; }

Q_SIGNALS:
    void currentTransactionChanged();
    void transactionOperationChanged();
    void prepareTransactionFinished(bool success, bool needsUnlock, const QString& error);
    void sendTransactionFinished(bool success, const QString& txid, bool needsUnlock, const QString& error);
    void broadcastTransactionFinished(bool success, const QString& txid, const QString& error);
    void psbtImportFinished(WalletPayment::PsbtImportResult result);
    void psbtSaveFinished(const QString& error);
    void importedPsbtStatusChanged();
    void transactionErrorChanged();
    void transactionNeedsUnlockChanged();
    void externalSignerApprovalChanged();
    void externalSignerApprovalSucceeded();
    void externalSignerApprovalPartiallySucceeded();
    void externalSignerApprovalFailed(const QString& message, bool signerNotFound);
    //! Emitted on the GUI thread when an ordinary Send preparation succeeds.
    void draftPrepared(const WalletPayment::PreparedPayment& prepared);
    //! Emitted on the GUI thread when an ordinary Send transaction succeeds.
    void draftSent(const PaymentDraft& draft);
    //! Emitted on the GUI thread when an eligible imported PSBT passed input revalidation for editing.
    void editDraftReady(const PaymentDraft& draft);
    //! Emitted on the GUI thread when an Edit request completes or fails.
    void editPsbtFinished(bool success, const QString& error);
    //! Emitted on the GUI thread when editing the Send draft discards the reviewed transaction.
    void reviewedDraftInvalidated(const QString& message);
    //! Emitted when a wallet unlock/relock operation may have changed lock state.
    void securityStateChanged();

private:
    enum class CurrentTransactionSource {
        None,
        SendDraft,
        ImportedPsbt,
    };

    bool available() const;
    void setTransactionOperation(TransactionOperation operation);
    //! Ends preparing or importing. Returns whether the result is still wanted.
    bool finishPendingReview();
    void setExternalSignerApprovalState(ExternalSignerApprovalState state, const QString& error = {});
    void resetExternalSignerApprovalState();
    bool sendTransactionInternal(std::optional<SecureString> passphrase = std::nullopt);
    void finishUncommittedSendFailure(bool submitted_send_draft, const QString& error, bool needs_unlock, bool refresh_security);
    void clearTransactionStatus();
    void setTransactionStatus(const QString& error, bool needs_unlock = false);
    void setImportedPsbtError(const QString& error);
    void setImportedPsbtMatchedTxid(const QString& txid);

    const std::shared_ptr<WalletSession> m_session;
    NodeSession* m_node_session;
    bool m_available{true};
    bool m_stopping{false};
    int m_display_unit{0};
    std::unique_ptr<execution::AsyncTask> m_external_signer_task;
    std::unique_ptr<execution::AsyncTask> m_send_task;
    std::unique_ptr<execution::AsyncTask> m_psbt_save_task;
    TransactionOperation m_transaction_operation{TransactionOperation::Idle};
    bool m_pending_review_dropped{false};
    ExternalSignerApprovalState m_external_signer_approval_state{ExternalSignerApprovalState::ExternalSignerInitial};
    QString m_external_signer_approval_error;
    WalletQmlModelTransaction* m_current_transaction{nullptr};
    std::unique_ptr<PartiallySignedTransaction> m_current_psbt;
    QVariantMap m_current_transaction_raw_flow;
    CurrentTransactionSource m_current_transaction_source{CurrentTransactionSource::None};
    bool m_current_transaction_can_send{false};
    bool m_current_transaction_sweeps_wallet{false};
    CTransactionRef m_broadcast_tx;
    QString m_current_transaction_review_message;
    QString m_transaction_error;
    bool m_transaction_needs_unlock{false};
    QString m_imported_psbt_error;
    QString m_imported_psbt_matched_txid;
    //! The Send draft that produced the currently reviewed ordinary payment.
    std::optional<PaymentDraft> m_reviewed_draft;
    //! Live originating draft saved as one or more PSBTs, keyed by its
    //! unsigned txids so sending or broadcasting a returned PSBT clears the
    //! form only if it still matches.
    struct SavedPsbtDraft {
        PaymentDraft draft;
        std::set<Txid> unsigned_txids;
    };
    std::optional<SavedPsbtDraft> m_saved_psbt_draft;
    //! Conservative editable draft extracted from an eligible imported PSBT.
    std::optional<PaymentDraft> m_editable_psbt_draft;
};

#endif // BITCOIN_QML_MODELS_WALLETPAYMENT_H
