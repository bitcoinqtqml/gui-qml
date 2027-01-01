// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/walletspend.h>

#include <addresstype.h>
#include <chainparams.h>
#include <interfaces/chain.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <outputtype.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <policy/truc_policy.h>
#include <random.h>
#include <util/rbf.h>
#include <wallet/coincontrol.h>
#include <wallet/fees.h>

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <utility>

QString LocalizedString(const bilingual_str& value)
{
    return QString::fromStdString(value.translated.empty() ? value.original : value.translated);
}

QString GetAddressLabelOnStrand(interfaces::Wallet& wallet, const QString& address)
{
    if (address.isEmpty()) return {};
    const CTxDestination destination = DecodeDestination(address.toStdString());
    if (!IsValidDestination(destination)) return {};
    std::string label;
    if (wallet.getAddress(destination, &label, nullptr) && !label.empty()) {
        return QString::fromStdString(label);
    }
    for (const interfaces::WalletAddress& wallet_address : wallet.getAddresses()) {
        if (wallet_address.dest == destination) {
            return QString::fromStdString(wallet_address.name);
        }
    }
    return {};
}

void ApplyChangeTypeFallback(interfaces::Wallet& wallet, const std::vector<wallet::CRecipient>& recipients,
                             wallet::CCoinControl& coin_control)
{
    const wallet::CWallet* raw_wallet{wallet.wallet()};
    if (coin_control.m_change_type || !raw_wallet) return;
    // An import can change the active descriptors meanwhile.
    LOCK(raw_wallet->cs_wallet);
    if (raw_wallet->m_default_change_type) return;
    const auto has_change = [&](OutputType type) { return raw_wallet->GetScriptPubKeyMan(type, /*internal=*/true) != nullptr; };
    if (has_change(raw_wallet->TransactionChangeType(std::nullopt, recipients))) return;
    for (const OutputType type : {OutputType::BECH32M, OutputType::BECH32, OutputType::P2SH_SEGWIT, OutputType::LEGACY}) {
        if (has_change(type)) {
            coin_control.m_change_type = type;
            return;
        }
    }
}

void ApplyRegtestStaticFeeOverride(interfaces::Wallet& wallet, wallet::CCoinControl& coin_control)
{
    if (Params().GetChainType() != ChainType::REGTEST) {
        return;
    }

    // Regtest commonly runs without fee estimation, so use a fixed static fee
    // rate instead of target-based estimation, raised to what the wallet accepts.
    CFeeRate fee_rate{wallet::DEFAULT_TRANSACTION_MINFEE};
    if (const auto* raw_wallet = wallet.wallet()) {
        fee_rate = std::max(fee_rate, wallet::GetRequiredFeeRate(*raw_wallet));
    }
    coin_control.m_confirm_target.reset();
    coin_control.m_feerate = fee_rate;
}

std::vector<wallet::COutput> AvailableSendAllCoins(const wallet::CWallet& wallet, wallet::CCoinControl control)
{
    control.UnSelectAll();
    wallet::CoinFilterParams filter;
    filter.min_amount = 0;
    filter.skip_locked = true;
    return wallet::AvailableCoins(wallet, &control, std::nullopt, filter).All();
}

bool TransactionSweepsAvailableFunds(interfaces::Wallet& wallet_interface, const CTransaction& tx, const wallet::CCoinControl& control)
{
    auto* wallet = wallet_interface.wallet();
    if (!wallet) return false;
    LOCK(wallet->cs_wallet);
    // Selecting every coin is not a sweep if funds return to the wallet.
    for (const auto& output : tx.vout) {
        if (wallet->IsMine(output)) return false;
    }
    const auto available = AvailableSendAllCoins(*wallet, control);
    return !available.empty() && std::all_of(available.begin(), available.end(), [&tx](const auto& coin) {
        return std::any_of(tx.vin.begin(), tx.vin.end(), [&coin](const auto& input) {
            return input.prevout == coin.outpoint;
        });
    });
}

util::Result<wallet::CreatedTransactionResult> CreateSendAllTransaction(
    interfaces::Wallet& wallet_interface,
    const std::vector<wallet::CRecipient>& recipients,
    const wallet::CCoinControl& control, int remainder_index, bool sign)
{
    auto* wallet = wallet_interface.wallet();
    if (!wallet || remainder_index < 0 || static_cast<size_t>(remainder_index) >= recipients.size()) {
        return util::Error{Untranslated("Unable to prepare a send-all transaction.")};
    }
    LOCK(wallet->cs_wallet);
    const wallet::MinimumFeeRateResult min_fee_rate_result{wallet::GetMinimumFeeRate(*wallet, control)};
    if (control.m_feerate && min_fee_rate_result.fee_rate > *control.m_feerate) {
        return util::Error{Untranslated("Fee rate is below the minimum fee rate.")};
    }
    if (min_fee_rate_result.fee_reason == FeeReason::FALLBACK && !wallet->m_allow_fallback_fee) {
        return util::Error{Untranslated("Fee estimation failed. Fallbackfee is disabled.")};
    }
    // Explicit selections restrict sendall; otherwise use all available coins
    // without changing the form's coin-control selection.
    auto inputs = control.ListSelected();
    if (inputs.empty() && control.m_allow_other_inputs) {
        for (const auto& coin : AvailableSendAllCoins(*wallet, control)) {
            inputs.push_back(coin.outpoint);
        }
    }
    if (inputs.empty()) return util::Error{Untranslated("No available inputs to use maximum.")};
    CMutableTransaction tx;
    tx.version = control.m_version;
    CAmount total{0};
    for (const auto& input : inputs) {
        const auto* source = wallet->GetWalletTx(input.hash);
        if (!source || input.n >= source->GetTx()->vout.size()
            || source->isAbandoned()
            || wallet->IsSpent(input)
            || wallet->GetTxDepthInMainChain(*source) < 0
            || wallet->GetTxBlocksToMaturity(*source) > 0
            || !wallet->IsMine(source->GetTx()->vout[input.n])) {
            return util::Error{Untranslated("A selected input is no longer available.")};
        }
        if (wallet->GetTxDepthInMainChain(*source) == 0 && source->GetTx()->version == TRUC_VERSION) {
            return util::Error{Untranslated("Cannot spend an unconfirmed version 3 input in this transaction.")};
        }
        total += source->GetTx()->vout[input.n].nValue;
        const uint32_t sequence = wallet->m_signal_rbf ? MAX_BIP125_RBF_SEQUENCE : CTxIn::MAX_SEQUENCE_NONFINAL;
        tx.vin.emplace_back(input, CScript{}, sequence);
    }
    CAmount fixed_amount{0};
    std::set<CTxDestination> destinations;
    for (size_t i = 0; i < recipients.size(); ++i) {
        const auto& recipient = recipients[i];
        if (!destinations.insert(recipient.dest).second) {
            return util::Error{Untranslated("Each recipient must have a different address when using maximum.")};
        }
        const CAmount amount = static_cast<int>(i) == remainder_index ? 0 : recipient.nAmount;
        fixed_amount += amount;
        tx.vout.emplace_back(amount, GetScriptForDestination(recipient.dest));
    }
    const auto size = wallet::CalculateMaximumSignedTxSize(CTransaction(tx), wallet);
    if (size.vsize < 0) return util::Error{Untranslated("Unable to determine the transaction size.")};
    if (size.weight > MAX_STANDARD_TX_WEIGHT) return util::Error{Untranslated("Transaction too large.")};
    const CAmount fee = min_fee_rate_result.fee_rate.GetFee(size.vsize)
        + wallet->chain().calculateCombinedBumpFee(inputs, min_fee_rate_result.fee_rate).value_or(0);
    if (fee > wallet->m_max_tx_fee) return util::Error{Untranslated("Transaction fee exceeds the maximum configured fee.")};
    if (fee > wallet->m_max_tx_fee_rate.GetFee(size.vsize)) {
        return util::Error{Untranslated("Transaction fee rate exceeds the maximum configured fee rate.")};
    }
    if (total <= fee || fixed_amount > total - fee) {
        return util::Error{Untranslated("Selected inputs do not cover the amount plus fee")};
    }
    tx.vout[remainder_index].nValue = total - fee - fixed_amount;
    for (const auto& output : tx.vout) {
        if (IsDust(output, wallet->chain().relayDustFee())) {
            return util::Error{Untranslated("The amount after fees is below the dust threshold.")};
        }
    }
    FastRandomContext rng;
    wallet::DiscourageFeeSniping(tx, rng, wallet->chain(), wallet->GetLastBlockHash(), wallet->GetLastBlockHeight());
    if (sign && !wallet->SignTransaction(tx)) return util::Error{Untranslated("Signing transaction failed.")};
    return wallet::CreatedTransactionResult{MakeTransactionRef(std::move(tx)), fee, std::nullopt, min_fee_rate_result.fee_reason};
}
