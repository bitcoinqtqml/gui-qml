// Copyright (c) 2011-2025 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETQMLMODELTRANSACTION_H
#define BITCOIN_QML_MODELS_WALLETQMLMODELTRANSACTION_H

#include <qml/bitcoinamount.h>
#include <qml/paymentdraft.h>

#include <consensus/amount.h>
#include <primitives/transaction.h>

#include <QMap>
#include <QVariantList>

#include <cstddef>
#include <optional>
#include <vector>

class WalletQmlModelTransaction : public QObject
{
    Q_OBJECT
    Q_PROPERTY(BitcoinAmount* amountAmount READ amountAmount CONSTANT)
    Q_PROPERTY(BitcoinAmount* feeAmount READ feeAmount CONSTANT)
    Q_PROPERTY(BitcoinAmount* totalAmount READ totalAmount CONSTANT)
    Q_PROPERTY(QString amount READ amount NOTIFY amountChanged)
    Q_PROPERTY(QString fee READ fee NOTIFY feeChanged)
    Q_PROPERTY(QString total READ total NOTIFY totalChanged)
    Q_PROPERTY(QString label READ label CONSTANT)
    Q_PROPERTY(QString txid READ txid NOTIFY txidChanged)
    Q_PROPERTY(QVariantList reviewedRecipients READ reviewedRecipients NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QVariantList walletOwnedOutputs READ walletOwnedOutputs NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QVariantList dataOutputs READ dataOutputs NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(int reviewTargetBlocks READ reviewTargetBlocks CONSTANT)
    Q_PROPERTY(int completionTargetBlocks READ completionTargetBlocks CONSTANT)
    Q_PROPERTY(QString reviewFeeRate READ reviewFeeRate CONSTANT)
public:
    struct ReviewedRecipient {
        QString address;
        QString label;
        CAmount amount{0};
        bool payment_request{false};
        QString display_destination{};
        std::optional<size_t> output_index{};
        QString script_hex{};
    };

    WalletQmlModelTransaction(const PaymentDraft& draft, BitcoinAmount::Unit unit, QObject* parent = nullptr);
    WalletQmlModelTransaction(const std::vector<ReviewedRecipient>& recipients, int display_unit, QObject* parent = nullptr);

    BitcoinAmount* amountAmount() const;
    BitcoinAmount* feeAmount() const;
    BitcoinAmount* totalAmount() const;
    QString amount() const;
    QString fee() const;
    QString total() const;
    QString label() const;
    QString txid() const;
    QVariantList reviewedRecipients() const;
    QVariantList walletOwnedOutputs() const;
    QVariantList dataOutputs() const;
    bool isReviewedRecipient(const QString& address) const;
    int reviewTargetBlocks() const { return m_review_target_blocks; }
    int completionTargetBlocks() const { return m_completion_target_blocks; }
    QString reviewFeeRate() const { return m_review_fee_rate; }
    const QMap<QString, QString>& recipientLabels() const { return m_recipient_labels; }

    CTransactionRef& getWtx();
    void setWtx(const CTransactionRef&);

    void setTransactionFee(const CAmount& newFee);
    CAmount getTransactionFee() const;

    CAmount getTotalTransactionAmount() const;

    void setDisplayUnit(int unit);
    //! Pairs the recipients with the outputs that pay them. False if one has none.
    bool captureReviewedRecipients(const PaymentDraft& draft);
    bool captureReviewedRecipients(const std::vector<ReviewedRecipient>& recipients);
    bool setWalletOwnedOutputs(std::vector<ReviewedRecipient> outputs);
    bool setDataOutputs(std::vector<ReviewedRecipient> outputs);
    void setReviewFeeDetails(int target_blocks, const QString& fee_rate, int completion_target_blocks = 0);

    void reassignAmounts(int nChangePosRet); // synchronize review totals with the transaction outputs

Q_SIGNALS:
    void amountChanged();
    void feeChanged();
    void totalChanged();
    void txidChanged();
    void reviewedRecipientsChanged();

private:
    static QString formatWithUnit(CAmount value, int display_unit);
    QVariantList formatOutputs(const std::vector<ReviewedRecipient>& outputs) const;

    QString m_address;
    QString m_label;
    // Keep the reviewed notes even if the send form is edited or reset later.
    QMap<QString, QString> m_recipient_labels;
    std::vector<ReviewedRecipient> m_reviewed_recipients;
    std::vector<ReviewedRecipient> m_wallet_owned_outputs;
    std::vector<ReviewedRecipient> m_data_outputs;
    int m_review_target_blocks{0};
    int m_completion_target_blocks{0};
    QString m_review_fee_rate;
    CAmount m_amount;
    CAmount m_fee{0};
    BitcoinAmount* m_amount_amount;
    BitcoinAmount* m_fee_amount;
    BitcoinAmount* m_total_amount;
    CTransactionRef m_wtx;
    int m_display_unit{0};
};

#endif // BITCOIN_QML_MODELS_WALLETQMLMODELTRANSACTION_H
