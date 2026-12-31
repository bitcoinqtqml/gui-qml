// Copyright (c) 2011-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletqmlmodeltransaction.h>

#include <qml/bitcoinunits.h>
#include <qml/models/bitcoinaddress.h>

#include <key_io.h>
#include <addresstype.h>

#include <algorithm>
#include <QVariantMap>

namespace {
BitcoinAmount::Unit DisplayUnitToAmountUnit(int display_unit)
{
    switch (QmlBitcoinUnits::fromDisplayUnit(display_unit)) {
    case QmlBitcoinUnits::Unit::BTC: return BitcoinAmount::Unit::BTC;
    case QmlBitcoinUnits::Unit::mBTC: return BitcoinAmount::Unit::MilliBTC;
    case QmlBitcoinUnits::Unit::uBTC: return BitcoinAmount::Unit::MicroBTC;
    case QmlBitcoinUnits::Unit::SAT: return BitcoinAmount::Unit::SAT;
    }
    return BitcoinAmount::Unit::BTC;
}
} // namespace

WalletQmlModelTransaction::WalletQmlModelTransaction(const PaymentDraft& draft, BitcoinAmount::Unit unit, QObject* parent)
    : QObject(parent),
      m_amount(draft.total()),
      m_amount_amount(new BitcoinAmount(this)),
      m_fee_amount(new BitcoinAmount(this)),
      m_total_amount(new BitcoinAmount(this)),
      m_wtx(nullptr)
{
    for (const auto& recipient : draft.recipients) {
        if (!recipient.label.trimmed().isEmpty()) {
            m_recipient_labels.insert(recipient.address, recipient.label);
        }
    }
    m_amount_amount->setUnit(unit);
    m_amount_amount->setSatoshi(m_amount);
    m_fee_amount->setUnit(unit);
    m_fee_amount->setSatoshi(m_fee);
    m_total_amount->setUnit(unit);
    m_total_amount->setSatoshi(m_amount);
}

WalletQmlModelTransaction::WalletQmlModelTransaction(const std::vector<ReviewedRecipient>& recipients,
                                                     int display_unit,
                                                     QObject* parent)
    : QObject(parent),
      m_amount(0),
      m_amount_amount(new BitcoinAmount(this)),
      m_fee_amount(new BitcoinAmount(this)),
      m_total_amount(new BitcoinAmount(this)),
      m_wtx(nullptr),
      m_display_unit(display_unit)
{
    for (const auto& recipient : recipients) {
        m_amount += recipient.amount;
        if (!recipient.address.isEmpty() && !recipient.label.trimmed().isEmpty()) {
            m_recipient_labels.insert(recipient.address, recipient.label);
        }
    }
    const BitcoinAmount::Unit unit = DisplayUnitToAmountUnit(display_unit);
    m_amount_amount->setUnit(unit);
    m_amount_amount->setSatoshi(m_amount);
    m_fee_amount->setUnit(unit);
    m_fee_amount->setSatoshi(m_fee);
    m_total_amount->setUnit(unit);
    m_total_amount->setSatoshi(m_amount);
}

BitcoinAmount* WalletQmlModelTransaction::amountAmount() const
{
    return m_amount_amount;
}

QString WalletQmlModelTransaction::formatWithUnit(CAmount value, int display_unit)
{
    const QmlBitcoinUnits::Unit unit = QmlBitcoinUnits::fromDisplayUnit(display_unit);
    return QmlBitcoinUnits::formatForDisplay(unit, value) + QLatin1Char(' ')
        + QmlBitcoinUnits::label(unit, value);
}

QString WalletQmlModelTransaction::amount() const
{
    return formatWithUnit(m_amount, m_display_unit);
}

BitcoinAmount* WalletQmlModelTransaction::feeAmount() const
{
    return m_fee_amount;
}

BitcoinAmount* WalletQmlModelTransaction::totalAmount() const
{
    return m_total_amount;
}

QString WalletQmlModelTransaction::fee() const
{
    return formatWithUnit(m_fee, m_display_unit);
}

QString WalletQmlModelTransaction::total() const
{
    return formatWithUnit(m_amount + m_fee, m_display_unit);
}

QString WalletQmlModelTransaction::label() const
{
    return m_label;
}

QString WalletQmlModelTransaction::txid() const
{
    return m_wtx ? QString::fromStdString(m_wtx->GetHash().ToString()) : QString{};
}

QVariantList WalletQmlModelTransaction::formatOutputs(const std::vector<ReviewedRecipient>& outputs) const
{
    QVariantList result;
    result.reserve(outputs.size());
    for (const auto& recipient : outputs) {
        result.push_back(QVariantMap{
            {QStringLiteral("address"), recipient.address},
            {QStringLiteral("formattedAddress"), !recipient.display_destination.isEmpty()
                ? recipient.display_destination
                : BitcoinAddress::formattedAddress(recipient.address)},
            {QStringLiteral("label"), recipient.label},
            {QStringLiteral("amount"), formatWithUnit(recipient.amount, m_display_unit)},
            {QStringLiteral("hasPaymentRequest"), recipient.payment_request},
            {QStringLiteral("scriptHex"), recipient.script_hex},
        });
    }
    return result;
}

QVariantList WalletQmlModelTransaction::reviewedRecipients() const
{
    return formatOutputs(m_reviewed_recipients);
}

QVariantList WalletQmlModelTransaction::walletOwnedOutputs() const
{
    return formatOutputs(m_wallet_owned_outputs);
}

QVariantList WalletQmlModelTransaction::dataOutputs() const
{
    return formatOutputs(m_data_outputs);
}

bool WalletQmlModelTransaction::isReviewedRecipient(const QString& address) const
{
    if (address.isEmpty()) return false;
    const CTxDestination target = DecodeDestination(address.toStdString());
    return std::any_of(m_reviewed_recipients.begin(), m_reviewed_recipients.end(), [&](const auto& recipient) {
        if (recipient.address.isEmpty()) return false;
        if (recipient.address == address) return true;
        if (!IsValidDestination(target)) return false;
        return DecodeDestination(recipient.address.toStdString()) == target;
    });
}

bool WalletQmlModelTransaction::captureReviewedRecipients(const PaymentDraft& draft)
{
    std::vector<ReviewedRecipient> recipients;
    recipients.reserve(draft.recipients.size());
    for (const auto& recipient : draft.recipients) {
        recipients.push_back({recipient.address, recipient.label, recipient.amount, recipient.payment_request});
    }
    return captureReviewedRecipients(recipients);
}

bool WalletQmlModelTransaction::captureReviewedRecipients(const std::vector<ReviewedRecipient>& recipients)
{
    if (!m_wtx) return false;
    std::vector<ReviewedRecipient> captured;
    captured.reserve(recipients.size());
    std::vector<bool> used(m_wtx->vout.size(), false);
    for (const auto& recipient : recipients) {
        if (recipient.output_index.has_value()) {
            const size_t idx = *recipient.output_index;
            if (idx >= m_wtx->vout.size() || used[idx] || m_wtx->vout[idx].nValue != recipient.amount) {
                return false;
            }
            used[idx] = true;
            captured.push_back({
                recipient.address,
                recipient.label,
                m_wtx->vout[idx].nValue,
                recipient.payment_request,
                recipient.display_destination,
                recipient.output_index,
                recipient.script_hex,
            });
            continue;
        }
        const CTxDestination destination = DecodeDestination(recipient.address.toStdString());
        if (!IsValidDestination(destination)) return false;
        const CScript script = GetScriptForDestination(destination);
        size_t match = m_wtx->vout.size();
        for (size_t i = 0; i < m_wtx->vout.size(); ++i) {
            if (used[i] || m_wtx->vout[i].scriptPubKey != script) continue;
            if (match == m_wtx->vout.size()) match = i;
            if (m_wtx->vout[i].nValue == recipient.amount) {
                match = i;
                break;
            }
        }
        if (match == m_wtx->vout.size()) return false;
        used[match] = true;
        captured.push_back({recipient.address, recipient.label, m_wtx->vout[match].nValue, recipient.payment_request});
    }
    m_reviewed_recipients = std::move(captured);
    Q_EMIT reviewedRecipientsChanged();
    return true;
}

bool WalletQmlModelTransaction::setWalletOwnedOutputs(std::vector<ReviewedRecipient> outputs)
{
    if (!m_wtx) return false;
    std::vector<bool> used(m_wtx->vout.size(), false);
    for (const auto& output : outputs) {
        if (output.output_index.has_value()) {
            const size_t idx = *output.output_index;
            if (idx >= m_wtx->vout.size() || used[idx] || m_wtx->vout[idx].nValue != output.amount) {
                return false;
            }
            used[idx] = true;
        }
    }
    m_wallet_owned_outputs = std::move(outputs);
    Q_EMIT reviewedRecipientsChanged();
    return true;
}

bool WalletQmlModelTransaction::setDataOutputs(std::vector<ReviewedRecipient> outputs)
{
    if (!m_wtx) return false;
    std::vector<bool> used(m_wtx->vout.size(), false);
    for (const auto& output : outputs) {
        if (output.output_index.has_value()) {
            const size_t idx = *output.output_index;
            if (idx >= m_wtx->vout.size() || used[idx] || m_wtx->vout[idx].nValue != output.amount) {
                return false;
            }
            used[idx] = true;
        }
    }
    m_data_outputs = std::move(outputs);
    Q_EMIT reviewedRecipientsChanged();
    return true;
}

void WalletQmlModelTransaction::setReviewFeeDetails(int target_blocks, const QString& fee_rate, int completion_target_blocks)
{
    m_review_target_blocks = target_blocks;
    m_completion_target_blocks = completion_target_blocks;
    m_review_fee_rate = fee_rate;
}

void WalletQmlModelTransaction::setDisplayUnit(int unit)
{
    if (unit != m_display_unit) {
        m_display_unit = unit;
        Q_EMIT amountChanged();
        Q_EMIT feeChanged();
        Q_EMIT totalChanged();
        Q_EMIT reviewedRecipientsChanged();
    }
}

CTransactionRef& WalletQmlModelTransaction::getWtx()
{
    return m_wtx;
}

void WalletQmlModelTransaction::setWtx(const CTransactionRef& newTx)
{
    const QString old_txid{txid()};
    m_wtx = newTx;
    if (txid() != old_txid) {
        Q_EMIT txidChanged();
    }
}

CAmount WalletQmlModelTransaction::getTransactionFee() const
{
    return m_fee;
}

CAmount WalletQmlModelTransaction::getTotalTransactionAmount() const
{
    return m_amount + m_fee;
}

void WalletQmlModelTransaction::setTransactionFee(const CAmount& newFee)
{
    if (m_fee != newFee) {
        m_fee = newFee;
        m_fee_amount->setSatoshi(m_fee);
        m_total_amount->setSatoshi(m_amount + m_fee);
    }
}

void WalletQmlModelTransaction::reassignAmounts(int nChangePosRet)
{
    const CTransaction* wallet_transaction = m_wtx.get();
    if (!wallet_transaction) {
        return;
    }

    CAmount reassigned_amount = 0;
    for (size_t recipient_index = 0; recipient_index < wallet_transaction->vout.size(); ++recipient_index) {
        if (static_cast<int>(recipient_index) == nChangePosRet) {
            continue;
        }

        reassigned_amount += wallet_transaction->vout[recipient_index].nValue;
    }

    if (m_amount != reassigned_amount) {
        m_amount = reassigned_amount;
        m_amount_amount->setSatoshi(m_amount);
        m_total_amount->setSatoshi(m_amount + m_fee);
    }
}
