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

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class NodeSession;
class PartiallySignedTransaction;
class PsbtQmlModel;
class WalletSession;

/** The payment a wallet has under review, and the one operation that runs on it.
 *
 * It prepares the Send form or imports a PSBT, and then signs, sends,
 * broadcasts or saves what is under review. What the form says comes in as a
 * value. An operation ends here whether or not a page still shows it. */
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
        Sending,
        SendingWithPassphrase,
        Broadcasting,
    };
    Q_ENUM(TransactionOperation)

private:
    Q_PROPERTY(WalletQmlModelTransaction* currentTransaction READ currentTransaction NOTIFY currentTransactionChanged)
    Q_PROPERTY(QVariantMap currentTransactionFlow READ currentTransactionFlow NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionSweepsWallet READ currentTransactionSweepsWallet NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionIsImportedPsbt READ currentTransactionIsImportedPsbt NOTIFY currentTransactionChanged)
    Q_PROPERTY(WalletPayment::TransactionOperation transactionOperation READ transactionOperation NOTIFY transactionOperationChanged)
    Q_PROPERTY(bool transactionOperationBusy READ transactionOperationBusy NOTIFY transactionOperationChanged)
    Q_PROPERTY(QString transactionError READ transactionError NOTIFY transactionErrorChanged)
    Q_PROPERTY(bool transactionNeedsUnlock READ transactionNeedsUnlock NOTIFY transactionNeedsUnlockChanged)
    Q_PROPERTY(bool currentTransactionCanSend READ currentTransactionCanSend NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanBroadcast READ currentTransactionCanBroadcast NOTIFY currentTransactionChanged)
    Q_PROPERTY(QString currentTransactionReviewMessage READ currentTransactionReviewMessage NOTIFY currentTransactionChanged)
    Q_PROPERTY(PsbtQmlModel* importedPsbt READ importedPsbt CONSTANT)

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
    //! The Send form, which belongs to the wallet model.
    struct Form {
        std::function<bool()> available{}; //!< False once the wallet closes.
        std::function<Request()> request{};
        std::function<PaymentDraft()> draft{};
        std::function<void(CAmount)> set_maximum_amount{};
        //! Shows the recipients of a PSBT.
        std::function<std::pair<PaymentDraft, BitcoinAmount::Unit>(const std::vector<PaymentDraft::Recipient>&)> fill{};
        std::function<void(const std::optional<PaymentDraft>&, bool preserve_selected_coins)> sent{};
        std::function<void()> discarded{};
        std::function<void()> security_changed{};
    };

    WalletPayment(std::shared_ptr<WalletSession> session, NodeSession* node_session, Form form, QObject* parent);
    ~WalletPayment() override;

    void setNodeSession(NodeSession* node_session);
    void setDisplayUnit(int unit);
    //! Nothing that still runs is reported afterwards.
    void stop();

    WalletQmlModelTransaction* currentTransaction() const { return m_current_transaction; }
    QVariantMap currentTransactionFlow() const;
    bool currentTransactionSweepsWallet() const { return m_current_transaction && m_current_transaction_source == CurrentTransactionSource::SendDraft && m_current_transaction_sweeps_wallet; }
    bool currentTransactionIsImportedPsbt() const { return m_current_transaction_source == CurrentTransactionSource::ImportedPsbt; }
    TransactionOperation transactionOperation() const { return m_transaction_operation; }
    bool transactionOperationBusy() const { return m_transaction_operation != TransactionOperation::Idle; }
    Q_INVOKABLE bool prepareTransaction();
    Q_INVOKABLE void approveExternalSignerTransaction();
    Q_INVOKABLE bool prepareTransactionWithPassphrase(const QString& passphrase);
    Q_INVOKABLE bool sendTransaction();
    Q_INVOKABLE bool sendTransactionWithPassphrase(const QString& passphrase);
    Q_INVOKABLE bool broadcastCurrentTransaction();
    Q_INVOKABLE bool importPsbtFromFile(const QString& path);
    Q_INVOKABLE bool saveCurrentTransactionAsPsbt(const QString& path);
    Q_INVOKABLE void discardCurrentTransaction();
    PsbtQmlModel* importedPsbt() const { return m_imported_psbt_model; }
    QString transactionError() const { return m_transaction_error; }
    bool transactionNeedsUnlock() const { return m_transaction_needs_unlock; }
    bool currentTransactionCanSend() const { return m_current_transaction && m_current_transaction_can_send; }
    bool currentTransactionCanBroadcast() const { return m_current_transaction && m_broadcast_tx; }
    QString currentTransactionReviewMessage() const { return m_current_transaction_review_message; }

Q_SIGNALS:
    void currentTransactionChanged();
    void transactionOperationChanged();
    void prepareTransactionFinished(bool success, bool needsUnlock, const QString& error);
    void sendTransactionFinished(bool success, const QString& txid, bool needsUnlock, const QString& error);
    void broadcastTransactionFinished(bool success, const QString& txid, const QString& error);
    void psbtImportFinished(WalletPayment::PsbtImportResult result);
    void psbtSaveFinished(const QString& error);
    void transactionErrorChanged();
    void transactionNeedsUnlockChanged();
    void externalSignerApprovalSucceeded();
    void externalSignerApprovalPartiallySucceeded();
    void externalSignerApprovalFailed(const QString& message, bool signerNotFound);

private:
    enum class CurrentTransactionSource {
        None,
        SendDraft,
        ImportedPsbt,
    };

    void setTransactionOperation(TransactionOperation operation);
    bool prepareTransactionInternal(std::optional<SecureString> passphrase);
    bool sendTransactionInternal(std::optional<SecureString> passphrase = std::nullopt);
    void clearTransactionStatus();
    void setTransactionStatus(const QString& error, bool needs_unlock = false);

    const std::shared_ptr<WalletSession> m_session;
    NodeSession* m_node_session;
    const Form m_form;
    bool m_stopping{false};
    int m_display_unit{0};
    std::unique_ptr<execution::AsyncTask> m_external_signer_task;
    std::unique_ptr<execution::AsyncTask> m_send_task;
    std::unique_ptr<execution::AsyncTask> m_psbt_save_task;
    TransactionOperation m_transaction_operation{TransactionOperation::Idle};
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
    PsbtQmlModel* m_imported_psbt_model;
    //! What the form said when the payment under review was prepared or imported.
    std::optional<PaymentDraft> m_reviewed_draft;
};

#endif // BITCOIN_QML_MODELS_WALLETPAYMENT_H
