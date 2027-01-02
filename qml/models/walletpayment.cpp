// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletpayment.h>

#include <qml/bitcoinunits.h>
#include <qml/guithread.h>
#include <qml/models/transactionflow.h>
#include <qml/models/walletunlock.h>
#include <qml/nodesession.h>
#include <qml/psbtutil.h>
#include <qml/util.h>
#include <qml/walletsession.h>
#include <qml/walletspend.h>

#include <addresstype.h>
#include <common/messages.h>
#include <common/types.h>
#include <consensus/tx_check.h>
#include <consensus/validation.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <logging.h>
#include <node/psbt.h>
#include <node/transaction.h>
#include <node/types.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <psbt.h>
#include <script/solver.h>
#include <util/rbf.h>
#include <util/result.h>
#include <wallet/types.h>

#include <QByteArray>
#include <QMap>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <exception>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
void ClearTransactionInputScripts(CMutableTransaction& tx)
{
    for (CTxIn& input : tx.vin) {
        input.scriptSig.clear();
        input.scriptWitness = {};
    }
}

Txid UnsignedTxid(const CTransaction& tx)
{
    CMutableTransaction mtx{tx};
    ClearTransactionInputScripts(mtx);
    return CTransaction{mtx}.GetHash();
}

bool CheckCommittedTxAccepted(interfaces::Wallet& wallet, const Txid& txid)
{
    interfaces::WalletTxStatus status{};
    std::vector<std::string> messages;
    std::vector<std::string> payment_requests;
    bool in_mempool{false};
    int num_blocks{0};
    const auto details = wallet.getWalletTxDetails(txid, status, messages, payment_requests, in_mempool, num_blocks);
    // Unit mocks that do not implement getWalletTxDetails return an empty tx.
    if (!details.tx) return true;
    return status.depth_in_main_chain > 0 || in_mempool;
}

void SaveSentRecipientLabelsOnStrand(interfaces::Wallet& wallet, const QMap<QString, QString>& recipient_labels)
{
    // Activity resolves outgoing notes through the address book, as the Qt
    // wallet does. Persist only user-provided notes after the transaction is
    // committed; do not relabel payment requests or write generated headings.
    for (auto it = recipient_labels.cbegin(); it != recipient_labels.cend(); ++it) {
        const CTxDestination destination{DecodeDestination(it.key().toStdString())};
        if (!IsValidDestination(destination)) continue;
        std::string old_label;
        const bool exists = wallet.getAddress(destination, &old_label, nullptr);
        const std::string label{it.value().toStdString()};
        if (exists && old_label == label) continue;
        // Preserve an existing address's purpose, including owned recipients.
        wallet.setAddressBook(destination, label,
            exists ? std::nullopt : std::optional{wallet::AddressPurpose::SEND});
    }
}

enum class WalletOutputKind {
    External,
    OwnReceive,
    OwnChange,
    AmbiguousOwn,
};

WalletOutputKind ClassifyWalletOutputOnStrand(interfaces::Wallet& wallet, const CTxOut& output, bool spends_any_wallet_input)
{
    if (!wallet.txoutIsMine(output)) {
        return WalletOutputKind::External;
    }
    if (!spends_any_wallet_input) {
        return WalletOutputKind::OwnReceive;
    }
    CTxDestination destination;
    const bool has_destination = ExtractDestination(output.scriptPubKey, destination);
    // Upstream interface gap: interfaces::Wallet does not expose whether an
    // owned output belongs to an internal (change) or external descriptor, and
    // CWallet::IsInternalScriptPubKeyMan() returns std::nullopt for inactive
    // descriptors (such as descriptors deactivated by wallet encryption).
    // Keep the raw wallet lookup isolated here and classify unknown roles as
    // AmbiguousOwn rather than assuming change or hiding potential payees.
    if (const wallet::CWallet* raw_wallet = wallet.wallet()) {
        LOCK(raw_wallet->cs_wallet);
        if (has_destination && raw_wallet->FindAddressBookEntry(destination)) {
            return WalletOutputKind::OwnReceive;
        }
        const auto spkms = raw_wallet->GetScriptPubKeyMans(output.scriptPubKey);
        bool saw_internal{false};
        bool saw_external{false};
        bool saw_unknown{false};
        for (wallet::ScriptPubKeyMan* spkm : spkms) {
            const auto internal = raw_wallet->IsInternalScriptPubKeyMan(spkm);
            if (!internal.has_value()) {
                saw_unknown = true;
            } else if (*internal) {
                saw_internal = true;
            } else {
                saw_external = true;
            }
        }
        if (saw_internal && !saw_external && !saw_unknown) {
            return WalletOutputKind::OwnChange;
        }
        if (saw_external && !saw_internal && !saw_unknown) {
            return WalletOutputKind::OwnReceive;
        }
        return WalletOutputKind::AmbiguousOwn;
    }
    if (has_destination && wallet.getAddress(destination, nullptr, nullptr)) {
        return WalletOutputKind::OwnReceive;
    }
    return WalletOutputKind::AmbiguousOwn;
}

struct NonAddressDescription {
    QString label;
    QString summary;
    QString full_hex;
};

NonAddressDescription DescribeNonAddressOutput(const CScript& script)
{
    constexpr qsizetype MAX_SUMMARY_HEX_CHARS{256};
    const QByteArray raw(reinterpret_cast<const char*>(script.data()), static_cast<qsizetype>(script.size()));
    const QString full_hex = QString::fromLatin1(raw.toHex());
    const QString summary = full_hex.size() <= MAX_SUMMARY_HEX_CHARS
        ? full_hex
        : full_hex.left(MAX_SUMMARY_HEX_CHARS) + QStringLiteral("…");
    if (script.IsUnspendable()) {
        if (!script.empty() && script.front() == OP_RETURN) {
            return {WalletPayment::tr("Unspendable (OP_RETURN)"), summary, full_hex};
        }
        return {WalletPayment::tr("Unspendable script"), summary, full_hex};
    }
    std::vector<std::vector<unsigned char>> solutions;
    switch (Solver(script, solutions)) {
    case TxoutType::MULTISIG:
        return {WalletPayment::tr("Bare multisig script"), summary, full_hex};
    case TxoutType::PUBKEY:
        return {WalletPayment::tr("Public key script"), summary, full_hex};
    case TxoutType::NONSTANDARD:
    case TxoutType::PUBKEYHASH:
    case TxoutType::SCRIPTHASH:
    case TxoutType::NULL_DATA:
    case TxoutType::WITNESS_V0_KEYHASH:
    case TxoutType::WITNESS_V0_SCRIPTHASH:
    case TxoutType::WITNESS_V1_TAPROOT:
    case TxoutType::ANCHOR:
    case TxoutType::WITNESS_UNKNOWN:
        return {WalletPayment::tr("Non-standard script"), summary, full_hex};
    }
    return {WalletPayment::tr("Non-standard script"), summary, full_hex};
}

QVariantMap BuildRawTransactionFlowOnStrand(
    interfaces::Wallet& wallet,
    const CTransactionRef& tx,
    const PartiallySignedTransaction* psbt,
    const std::set<size_t>& change_output_indices)
{
    if (!tx) return {};
    interfaces::WalletTx preview{};
    preview.tx = tx;
    preview.debit = 0;
    std::vector<std::optional<CTxOut>> prevouts;
    prevouts.reserve(tx->vin.size());
    for (size_t i = 0; i < tx->vin.size(); ++i) {
        const auto& input = tx->vin[i];
        preview.txin_is_mine.push_back(wallet.txinIsMine(input));
        preview.debit += wallet.getDebit(input);
        const auto parent = wallet.getTx(input.prevout.hash);
        if (parent && input.prevout.n < parent->vout.size()) {
            prevouts.emplace_back(parent->vout[input.prevout.n]);
        } else if (psbt && i < psbt->inputs.size()
                   && !psbt->inputs[i].witness_utxo.IsNull()) {
            prevouts.emplace_back(psbt->inputs[i].witness_utxo);
        } else if (psbt && i < psbt->inputs.size()
                   && psbt->inputs[i].non_witness_utxo
                   && input.prevout.n < psbt->inputs[i].non_witness_utxo->vout.size()) {
            prevouts.emplace_back(psbt->inputs[i].non_witness_utxo->vout[input.prevout.n]);
        } else {
            prevouts.emplace_back(std::nullopt);
        }
    }
    for (size_t i = 0; i < tx->vout.size(); ++i) {
        const auto& output = tx->vout[i];
        const bool owned = wallet.txoutIsMine(output);
        preview.txout_is_mine.push_back(owned);
        preview.txout_is_change.push_back(owned && change_output_indices.contains(i));
    }
    QVariantMap flow = BuildTransactionFlow(preview, prevouts);
    if (flow.isEmpty()) return flow;
    QVariantList inputs = flow.value(QStringLiteral("inputs")).toList();
    for (QVariant& value : inputs) {
        QVariantMap entry = value.toMap();
        if (entry.value(QStringLiteral("ownership")).toString() == QStringLiteral("wallet")) {
            const QString label = GetAddressLabelOnStrand(wallet, entry.value(QStringLiteral("address")).toString());
            if (!label.isEmpty()) entry.insert(QStringLiteral("label"), label);
        }
        value = entry;
    }
    flow.insert(QStringLiteral("inputs"), inputs);
    return flow;
}

QString FormatFeeRatePerKvB(CAmount fee_per_kvb)
{
    const CAmount whole = fee_per_kvb / 1000;
    CAmount frac = fee_per_kvb % 1000;
    if (frac == 0) {
        return QString::number(whole);
    }
    QString frac_str = QString::number(frac).rightJustified(3, QLatin1Char('0'));
    while (frac_str.endsWith(QLatin1Char('0'))) {
        frac_str.chop(1);
    }
    return QString::number(whole) + QLatin1Char('.') + frac_str;
}

bool AreSelectedInputsAvailableOnStrand(interfaces::Wallet& wallet, const std::vector<COutPoint>& outpoints)
{
    if (outpoints.empty()) {
        return false;
    }
    if (const wallet::CWallet* raw_wallet = wallet.wallet()) {
        LOCK(raw_wallet->cs_wallet);
        for (const COutPoint& outpoint : outpoints) {
            const auto* wtx = raw_wallet->GetWalletTx(outpoint.hash);
            if (!wtx || outpoint.n >= wtx->GetTx()->vout.size()) {
                return false;
            }
            if (wtx->isAbandoned()
                || raw_wallet->IsSpent(outpoint)
                || raw_wallet->IsLockedCoin(outpoint)
                || raw_wallet->GetTxDepthInMainChain(*wtx) < 0
                || raw_wallet->GetTxBlocksToMaturity(*wtx) > 0
                || !raw_wallet->IsMine(wtx->GetTx()->vout[outpoint.n])) {
                return false;
            }
        }
        return true;
    }
    const auto coins = wallet.getCoins(outpoints);
    if (coins.size() != outpoints.size()) {
        return false;
    }
    for (size_t i = 0; i < outpoints.size(); ++i) {
        if (coins[i].txout.IsNull()
            || coins[i].is_spent
            || coins[i].depth_in_main_chain < 0
            || wallet.isLockedCoin(outpoints[i])) {
            return false;
        }
    }
    return true;
}

std::optional<PaymentDraft> BuildEditablePsbtDraftOnStrand(
    interfaces::Wallet& wallet,
    const PartiallySignedTransaction& psbt,
    const PartiallySignedTransaction& analysis_psbt,
    const CMutableTransaction& unsigned_tx,
    const CTransaction& analysis_tx,
    bool complete,
    bool multisig_sig_present,
    bool spends_only_wallet_inputs,
    const std::optional<CAmount>& effective_fee,
    const node::PSBTAnalysis& analysis,
    CAmount min_relay_fee_per_kvb)
{
    constexpr size_t MAX_SEND_RECIPIENTS{25};
    if (complete || multisig_sig_present || !spends_only_wallet_inputs || !effective_fee.has_value()) {
        return std::nullopt;
    }
    // Require a reliable signed-size estimate; falling back to unsigned vsize
    // omits witness/signature weight and inflates the reconstructed fee rate.
    if (!analysis.estimated_vsize || *analysis.estimated_vsize <= 0) {
        return std::nullopt;
    }
    if (psbt.inputs.size() != unsigned_tx.vin.size() || psbt.outputs.size() != unsigned_tx.vout.size()) {
        return std::nullopt;
    }
    // Reject non-default transaction versions and timestamp locktimes.
    if (unsigned_tx.version != 2 || unsigned_tx.nLockTime >= LOCKTIME_THRESHOLD) {
        return std::nullopt;
    }
    uint32_t expected_sequence{MAX_BIP125_RBF_SEQUENCE};
    if (const wallet::CWallet* raw_wallet = wallet.wallet()) {
        LOCK(raw_wallet->cs_wallet);
        if (unsigned_tx.nLockTime > 0 && unsigned_tx.nLockTime > static_cast<uint32_t>(raw_wallet->GetLastBlockHeight())) {
            return std::nullopt;
        }
        expected_sequence = raw_wallet->m_signal_rbf ? MAX_BIP125_RBF_SEQUENCE : CTxIn::MAX_SEQUENCE_NONFINAL;
    } else if (unsigned_tx.nLockTime > 0) {
        return std::nullopt;
    }
    // Reject modification restrictions, global xpubs, and unknown/proprietary metadata so editing cannot drop fields.
    if (psbt.m_tx_modifiable.has_value() && (!(*psbt.m_tx_modifiable)[0] || !(*psbt.m_tx_modifiable)[1])) {
        return std::nullopt;
    }
    if (!psbt.m_xpubs.empty() || !psbt.unknown.empty() || !psbt.m_proprietary.empty()) {
        return std::nullopt;
    }
    for (size_t i = 0; i < psbt.inputs.size(); ++i) {
        const CTxIn& txin = unsigned_tx.vin[i];
        const PSBTInput& in = psbt.inputs[i];
        if (!txin.scriptSig.empty() || !txin.scriptWitness.empty()) {
            return std::nullopt;
        }
        if (txin.nSequence != expected_sequence) {
            return std::nullopt;
        }
        if (PSBTInputSigned(in)
            || !in.final_script_sig.empty()
            || !in.final_script_witness.empty()
            || !in.partial_sigs.empty()
            || !in.m_tap_key_sig.empty()
            || !in.m_tap_script_sigs.empty()
            || !in.m_musig2_partial_sigs.empty()
            || !in.m_musig2_pubnonces.empty()
            || !in.m_musig2_participants.empty()
            || in.time_locktime.has_value()
            || in.height_locktime.has_value()
            || in.sighash_type.has_value()
            || !in.unknown.empty()
            || !in.m_proprietary.empty()
            || psbt::IsMultisigPsbtInput(analysis_psbt, i)) {
            return std::nullopt;
        }
    }
    for (const PSBTOutput& out : psbt.outputs) {
        if (!out.m_musig2_participants.empty() || !out.unknown.empty() || !out.m_proprietary.empty()) {
            return std::nullopt;
        }
    }

    // All inputs must be unique, unspent, unlocked coins owned by this wallet.
    std::set<COutPoint> required_inputs;
    for (const CTxIn& txin : unsigned_tx.vin) {
        if (!required_inputs.insert(txin.prevout).second) {
            return std::nullopt;
        }
    }
    std::vector<COutPoint> selected_coins(required_inputs.begin(), required_inputs.end());
    if (!AreSelectedInputsAvailableOnStrand(wallet, selected_coins)) {
        return std::nullopt;
    }

    // All outputs must be standard addresses with unambiguous change (at most 1 change output).
    PaymentDraft draft;
    draft.input_mode = PaymentDraft::InputMode::Manual;
    draft.selected_coins = std::move(selected_coins);
    size_t change_count{0};
    std::set<CTxDestination> seen_destinations;
    for (const CTxOut& output : analysis_tx.vout) {
        CTxDestination destination;
        if (!ExtractDestination(output.scriptPubKey, destination)) {
            return std::nullopt;
        }
        const WalletOutputKind kind = ClassifyWalletOutputOnStrand(wallet, output, /*spends_any_wallet_input=*/true);
        if (kind == WalletOutputKind::AmbiguousOwn) {
            return std::nullopt;
        }
        if (kind == WalletOutputKind::OwnChange) {
            ++change_count;
            if (change_count > 1) {
                return std::nullopt;
            }
            continue;
        }
        if (output.nValue <= 0 || !seen_destinations.insert(destination).second) {
            return std::nullopt;
        }
        const QString address = QString::fromStdString(EncodeDestination(destination));
        draft.recipients.push_back({
            .address = address,
            .label = GetAddressLabelOnStrand(wallet, address),
            .amount = output.nValue,
            .payment_request = false,
        });
    }
    if (draft.recipients.empty() || draft.recipients.size() > MAX_SEND_RECIPIENTS) {
        return std::nullopt;
    }
    // Without change, a single recipient behaves as Send Max so rounding
    // differences when recomputing fees never make the edited payment unspendable.
    // Multiple recipients without change cannot be represented safely as Send Max.
    if (change_count == 0) {
        if (draft.recipients.size() != 1) {
            return std::nullopt;
        }
        draft.maximum_index = 0;
    }

    const int64_t vsize = static_cast<int64_t>(*analysis.estimated_vsize);
    const CAmount fee_per_kvb = CFeeRate(*effective_fee, vsize).GetFeePerK();
    if (fee_per_kvb < min_relay_fee_per_kvb || !MoneyRange(fee_per_kvb)) {
        return std::nullopt;
    }
    draft.custom_fee_enabled = true;
    draft.custom_fee_rate = FormatFeeRatePerKvB(fee_per_kvb);
    return draft;
}

std::set<size_t> FindChangeOutputIndices(interfaces::Wallet& wallet, const CTransaction& tx, const QSet<QString>& reviewed_recipients)
{
    std::set<size_t> change_indices;
    for (size_t i = 0; i < tx.vout.size(); ++i) {
        const auto& output = tx.vout[i];
        if (!wallet.txoutIsMine(output)) continue;
        CTxDestination destination;
        const QString address = ExtractDestination(output.scriptPubKey, destination)
            ? QString::fromStdString(EncodeDestination(destination)) : QString{};
        if (!reviewed_recipients.contains(address)) {
            change_indices.insert(i);
        }
    }
    return change_indices;
}

} // namespace

WalletPayment::WalletPayment(std::shared_ptr<WalletSession> session, NodeSession* node_session, QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
    , m_node_session(node_session)
{
    if (!m_session) return;
    const auto task = [this] {
        return std::make_unique<execution::AsyncTask>(m_session->strand(), execution::SingleFlightPolicy::RejectIfBusy);
    };
    m_send_task = task();
    m_external_signer_task = std::make_unique<execution::AsyncTask>(
        m_session->strand(), execution::SingleFlightPolicy::RejectIfBusy);
    m_psbt_save_task = task();
}

WalletPayment::~WalletPayment()
{
    stop();
}

bool WalletPayment::available() const
{
    return m_session && !m_session->isUnloaded() && !m_stopping && m_available;
}

void WalletPayment::setAvailable(bool available)
{
    m_available = available;
}

void WalletPayment::clearSavedPsbtDraft()
{
    m_saved_psbt_draft.reset();
}

void WalletPayment::stop()
{
    if (m_stopping) return;
    m_stopping = true;
    m_available = false;
    m_saved_psbt_draft.reset();
    m_editable_psbt_draft.reset();
    resetExternalSignerApprovalState();
    setTransactionOperation(TransactionOperation::Idle);
    if (m_external_signer_task) m_external_signer_task->stop();
    if (m_send_task) m_send_task->stop();
    if (m_psbt_save_task) m_psbt_save_task->stop();
}

void WalletPayment::setNodeSession(NodeSession* node_session)
{
    m_node_session = node_session;
}

void WalletPayment::setDisplayUnit(int unit)
{
    m_display_unit = unit;
    if (!m_current_transaction) return;
    m_current_transaction->setDisplayUnit(unit);
    Q_EMIT currentTransactionChanged();
}

void WalletPayment::setTransactionOperation(TransactionOperation operation)
{
    if (m_transaction_operation == operation) return;
    m_transaction_operation = operation;
    Q_EMIT transactionOperationChanged();
}

void WalletPayment::dropPendingReview()
{
    m_pending_review_dropped = m_transaction_operation == TransactionOperation::Preparing
        || m_transaction_operation == TransactionOperation::PreparingWithPassphrase
        || m_transaction_operation == TransactionOperation::ImportingPsbt;
}

bool WalletPayment::finishPendingReview()
{
    const bool dropped = std::exchange(m_pending_review_dropped, false);
    setTransactionOperation(TransactionOperation::Idle);
    return !dropped && !m_stopping;
}

void WalletPayment::setExternalSignerApprovalState(ExternalSignerApprovalState state, const QString& error)
{
    if (m_external_signer_approval_state == state && m_external_signer_approval_error == error) return;
    m_external_signer_approval_state = state;
    m_external_signer_approval_error = error;
    Q_EMIT externalSignerApprovalChanged();
}

void WalletPayment::resetExternalSignerApprovalState()
{
    setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerInitial);
}

void WalletPayment::setTransactionStatus(const QString& error, bool needs_unlock)
{
    if (m_transaction_error != error) {
        m_transaction_error = error;
        Q_EMIT transactionErrorChanged();
    }
    if (m_transaction_needs_unlock != needs_unlock) {
        m_transaction_needs_unlock = needs_unlock;
        Q_EMIT transactionNeedsUnlockChanged();
    }
}

void WalletPayment::clearImportedPsbtStatus()
{
    if (m_imported_psbt_error.isEmpty() && m_imported_psbt_matched_txid.isEmpty()) return;
    m_imported_psbt_error.clear();
    m_imported_psbt_matched_txid.clear();
    Q_EMIT importedPsbtStatusChanged();
}

void WalletPayment::setImportedPsbtError(const QString& error)
{
    if (m_imported_psbt_error == error && m_imported_psbt_matched_txid.isEmpty()) return;
    m_imported_psbt_error = error;
    m_imported_psbt_matched_txid.clear();
    Q_EMIT importedPsbtStatusChanged();
}

void WalletPayment::setImportedPsbtMatchedTxid(const QString& txid)
{
    if (m_imported_psbt_matched_txid == txid && m_imported_psbt_error.isEmpty()) return;
    m_imported_psbt_error.clear();
    m_imported_psbt_matched_txid = txid;
    Q_EMIT importedPsbtStatusChanged();
}

void WalletPayment::clearTransactionStatus()
{
    setTransactionStatus(QString());
}

bool WalletPayment::prepare(const Request& request, std::optional<SecureString> passphrase)
{
    const bool with_passphrase{passphrase.has_value()};
    auto clear_passphrase = [&passphrase] {
        if (passphrase.has_value()) {
            QmlUtil::ClearSecureString(*passphrase);
            passphrase.reset();
        }
    };
    auto fail_sync = [this, &clear_passphrase](const QString& error, bool needs_unlock = false) {
        clear_passphrase();
        setTransactionStatus(error, needs_unlock);
        Q_EMIT prepareTransactionFinished(false, needs_unlock, error);
        return false;
    };

    clearTransactionStatus();
    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    if (!m_session || !m_send_task) {
        return fail_sync(tr("Enter at least one valid recipient to continue."));
    }
    if (!request.valid) {
        return fail_sync(request.error);
    }
    QSet<QString> reviewed_addresses;
    for (const auto& recipient : request.draft.recipients) reviewed_addresses.insert(recipient.address);

    struct PrepareResult {
        bool ok{false};
        bool needs_unlock{false};
        bool refresh_security{false};
        QString error;
        CTransactionRef tx;
        CAmount fee{0};
        std::optional<unsigned int> change_pos;
        std::optional<int> target_blocks;
        bool sweeps_wallet{false};
        bool can_send{false};
        QVariantMap raw_flow;
    };

    const QPointer<WalletPayment> guard{this};
    const TransactionOperation active_operation{
        with_passphrase ? TransactionOperation::PreparingWithPassphrase : TransactionOperation::Preparing};
    auto secret = std::make_shared<std::optional<SecureString>>(std::move(passphrase));
    setTransactionOperation(active_operation);
    const bool accepted = m_session->run(*m_send_task,
        [guard, vec_send = request.recipients, coin_control = request.coin_control,
         custom_fee_enabled = request.draft.custom_fee_enabled, total = request.draft.total(),
         maximum_index = request.draft.maximum_index, reviewed_addresses = std::move(reviewed_addresses), secret](interfaces::Wallet& wallet) mutable -> PrepareResult {
            PrepareResult out;
            if (!custom_fee_enabled) {
                if (!coin_control.m_confirm_target.has_value()) {
                    const unsigned int wallet_target = wallet.getConfirmTarget();
                    out.target_blocks = static_cast<int>(wallet_target > 0 ? wallet_target : wallet::DEFAULT_TX_CONFIRM_TARGET);
                }
                ApplyRegtestStaticFeeOverride(wallet, coin_control);
            }
            if (!wallet.privateKeysDisabled() && wallet.isCrypted() && wallet.isLocked() && !secret->has_value()) {
                out.needs_unlock = true;
                out.refresh_security = true;
                out.error = tr("Enter your wallet password to prepare this transaction.");
                return out;
            }

            bool relock{false};
            if (secret->has_value()) {
                const auto unlock_res = TryUnlockWithPassphrase(wallet, **secret);
                secret->reset();
                if (unlock_res == WalletUnlockResult::IncorrectPassphrase) {
                    out.error = tr("The wallet password you entered was incorrect.");
                    return out;
                }
                if (unlock_res == WalletUnlockResult::UnlockedNowRelockRequired) {
                    relock = true;
                    out.refresh_security = true;
                }
            }
            WalletRelockGuard relock_guard{wallet, [guard] {
                guithread::PostToGui([guard] {
                    if (guard && !guard->m_stopping) Q_EMIT guard->securityStateChanged();
                });
            }, relock};

            wallet::CCoinControl effective_coin_control{coin_control};
            ApplyChangeTypeFallback(wallet, vec_send, effective_coin_control);

            const CAmount balance = wallet.getAvailableBalance(effective_coin_control);
            if (maximum_index < 0 && balance < total) {
                relock_guard.relock();
                out.error = effective_coin_control.HasSelected()
                    ? tr("Selected inputs do not cover the amount plus fee")
                    : tr("The wallet does not have enough balance for this transaction.");
                return out;
            }

            const bool sign = !wallet.privateKeysDisabled();
            const auto result = maximum_index >= 0
                ? CreateSendAllTransaction(wallet, vec_send, effective_coin_control, maximum_index, sign)
                : wallet.createTransaction(vec_send, effective_coin_control, sign, /*change_pos=*/std::nullopt);
            if (!result) {
                relock_guard.relock();
                out.error = LocalizedString(util::ErrorString(result));
                return out;
            }

            out.ok = true;
            out.tx = result->tx;
            out.fee = result->fee;
            out.change_pos = result->change_pos;
            out.sweeps_wallet = !result->change_pos && TransactionSweepsAvailableFunds(wallet, *result->tx, effective_coin_control);
            out.can_send = sign || wallet.hasExternalSigner();
            const auto change_indices = FindChangeOutputIndices(wallet, *result->tx, reviewed_addresses);
            out.raw_flow = BuildRawTransactionFlowOnStrand(wallet, result->tx, /*psbt=*/nullptr, change_indices);
            relock_guard.relock();
            return out;
        },
        [this, prepared = request.draft, unit = request.unit, target_blocks = request.target_blocks, fee_rate = request.fee_rate](PrepareResult out) mutable {
            const bool wanted = finishPendingReview();
            if (m_stopping) return;
            if (out.refresh_security) Q_EMIT securityStateChanged();
            if (!wanted) return;
            if (!out.ok || !out.tx) {
                setTransactionStatus(out.error, out.needs_unlock);
                Q_EMIT prepareTransactionFinished(false, out.needs_unlock, out.error);
                return;
            }
            PreparedPayment prepared_payment{
                .draft = std::move(prepared),
                .unit = unit,
                .tx = std::move(out.tx),
                .fee = out.fee,
                .change_pos = out.change_pos,
                .sweeps_wallet = out.sweeps_wallet,
                .can_send = out.can_send,
                .raw_flow = std::move(out.raw_flow),
                .target_blocks = out.target_blocks.value_or(target_blocks),
                .fee_rate = fee_rate,
            };
            if (prepared_payment.draft.maximum_index >= 0 &&
                static_cast<size_t>(prepared_payment.draft.maximum_index) < prepared_payment.tx->vout.size()) {
                prepared_payment.maximum_amount = prepared_payment.tx->vout[prepared_payment.draft.maximum_index].nValue;
            }
            Q_EMIT draftPrepared(prepared_payment);
        },
        [this](std::exception_ptr) {
            if (!finishPendingReview()) return;
            const QString err = tr("Failed to prepare transaction.");
            setTransactionStatus(err);
            Q_EMIT prepareTransactionFinished(false, false, err);
        });

    if (!accepted) {
        setTransactionOperation(TransactionOperation::Idle);
        if (secret && secret->has_value()) {
            QmlUtil::ClearSecureString(**secret);
            secret->reset();
        }
        const QString err = tr("Another transaction operation is already in progress.");
        setTransactionStatus(err);
        Q_EMIT prepareTransactionFinished(false, false, err);
        return false;
    }
    return true;
}

bool WalletPayment::currentTransactionCanEdit() const
{
    return m_current_transaction
        && m_current_transaction_source == CurrentTransactionSource::ImportedPsbt
        && m_editable_psbt_draft.has_value()
        && m_transaction_operation != TransactionOperation::ApprovingExternalSigner
        && m_external_signer_approval_state != ExternalSignerApprovalState::ExternalSignerWaiting
        && m_external_signer_approval_state != ExternalSignerApprovalState::ExternalSignerSigned
        && m_external_signer_approval_state != ExternalSignerApprovalState::ExternalSignerPartiallySigned;
}

void WalletPayment::acceptPreparedPayment(const PreparedPayment& prepared)
{
    PaymentDraft display_draft{prepared.draft};
    if (prepared.maximum_amount && display_draft.maximum_index >= 0 &&
        static_cast<size_t>(display_draft.maximum_index) < display_draft.recipients.size()) {
        display_draft.recipients[display_draft.maximum_index].amount = *prepared.maximum_amount;
    }
    auto next_transaction = std::make_unique<WalletQmlModelTransaction>(display_draft, prepared.unit, this);
    next_transaction->setWtx(prepared.tx);
    if (!next_transaction->captureReviewedRecipients(display_draft)) {
        const QString err = tr("Unable to match the prepared transaction's recipients.");
        setTransactionStatus(err);
        Q_EMIT prepareTransactionFinished(false, false, err);
        return;
    }
    next_transaction->setTransactionFee(prepared.fee);
    const int completion_target = prepared.draft.custom_fee_enabled ? 0 : prepared.target_blocks;
    next_transaction->setReviewFeeDetails(prepared.target_blocks, prepared.fee_rate, completion_target);
    if (display_draft.maximum_index >= 0) {
        next_transaction->reassignAmounts(
            prepared.change_pos ? static_cast<int>(*prepared.change_pos) : -1);
    }
    next_transaction->setDisplayUnit(m_display_unit);

    delete m_current_transaction;
    m_current_transaction = next_transaction.release();
    m_reviewed_draft = prepared.draft;
    m_editable_psbt_draft.reset();
    if (m_saved_psbt_draft && m_saved_psbt_draft->draft != prepared.draft) {
        m_saved_psbt_draft.reset();
    }
    m_current_psbt.reset();
    m_current_transaction_raw_flow = prepared.raw_flow;
    m_current_transaction_source = CurrentTransactionSource::SendDraft;
    m_current_transaction_sweeps_wallet = prepared.sweeps_wallet;
    m_current_transaction_can_send = prepared.can_send;
    m_broadcast_tx.reset();
    m_current_transaction_review_message.clear();
    resetExternalSignerApprovalState();
    Q_EMIT currentTransactionChanged();
    Q_EMIT prepareTransactionFinished(true, false, {});
}

void WalletPayment::rejectStalePreparedPayment()
{
    const QString err = tr("The payment was changed while it was being prepared. Review it again.");
    setTransactionStatus(err);
    Q_EMIT prepareTransactionFinished(false, false, err);
}

void WalletPayment::invalidateSendDraftIfChanged(const PaymentDraft& current_draft)
{
    if (m_current_transaction_source != CurrentTransactionSource::SendDraft
        || !m_reviewed_draft.has_value()
        || *m_reviewed_draft == current_draft) {
        return;
    }
    if (m_transaction_operation == TransactionOperation::Idle
        || m_transaction_operation == TransactionOperation::ApprovingExternalSigner) {
        discardCurrentTransaction();
        Q_EMIT reviewedDraftInvalidated(tr("The payment was changed. Review it again."));
    } else if (m_transaction_operation == TransactionOperation::Sending
               || m_transaction_operation == TransactionOperation::SendingWithPassphrase) {
        // Keep m_current_transaction intact while sending so a commit whose own
        // coin spend triggers invalidation before on_success still completes cleanly.
        m_reviewed_draft.reset();
        m_current_transaction_source = CurrentTransactionSource::None;
        m_current_transaction_can_send = false;
    }
}

bool WalletPayment::approveExternalSignerTransaction()
{
    if (m_transaction_operation != TransactionOperation::Idle) {
        Q_EMIT externalSignerApprovalFailed(tr("Another transaction operation is already in progress."), false);
        return false;
    }
    if (!available() || !m_session || !m_external_signer_task || !m_current_transaction) {
        const QString err = tr("External signer not available.");
        if (m_current_transaction) {
            setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerFailed, err);
        }
        Q_EMIT externalSignerApprovalFailed(err, true);
        return false;
    }

    CTransactionRef& current_tx = m_current_transaction->getWtx();
    if (!current_tx) {
        const QString err = tr("Couldn't prepare transaction for external signing.");
        setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerFailed, err);
        Q_EMIT externalSignerApprovalFailed(err, false);
        return false;
    }

    CMutableTransaction empty_tx;
    PartiallySignedTransaction initial_psbt{empty_tx, /*version=*/0};
    if (m_current_psbt) {
        initial_psbt = *m_current_psbt;
    } else {
        CMutableTransaction unsigned_tx{*current_tx};
        ClearTransactionInputScripts(unsigned_tx);
        initial_psbt = PartiallySignedTransaction{unsigned_tx, /*version=*/0};
    }

    struct ApprovalResult {
        enum class Outcome { Succeeded, Partial, Failed } outcome{Outcome::Failed};
        std::unique_ptr<PartiallySignedTransaction> psbt;
        CTransactionRef signed_tx;
        QString error;
        bool signer_not_found{false};
    };

    const QPointer<WalletQmlModelTransaction> origin_tx{m_current_transaction};
    setTransactionOperation(TransactionOperation::ApprovingExternalSigner);
    setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerWaiting);
    if (m_editable_psbt_draft.has_value()) {
        Q_EMIT currentTransactionChanged();
    }

    const bool accepted = m_session->run(*m_external_signer_task, [psbtx = std::move(initial_psbt)](interfaces::Wallet& wallet) mutable -> ApprovalResult {
        ApprovalResult out;
        if (!wallet.hasExternalSigner()) {
            out.error = tr("External signer not available.");
            out.signer_not_found = true;
            return out;
        }
        try {
            bool complete{false};
            const auto draft_err = wallet.fillPSBT({.sign = false, .bip32_derivs = true},
                /*n_signed=*/nullptr, psbtx, complete);
            if (draft_err) {
                out.error = psbt::PsbtErrorText(*draft_err);
                out.signer_not_found = *draft_err == common::PSBTError::EXTERNAL_SIGNER_NOT_FOUND;
                return out;
            }

            if (!complete) {
                const auto sign_err = wallet.fillPSBT({.sign = true, .bip32_derivs = true},
                    /*n_signed=*/nullptr, psbtx, complete);
                if (sign_err) {
                    out.signer_not_found = *sign_err == common::PSBTError::EXTERNAL_SIGNER_NOT_FOUND;
                    switch (*sign_err) {
                    case common::PSBTError::EXTERNAL_SIGNER_NOT_FOUND:
                        out.error = tr("External signer not found. Connect one device and try again.");
                        break;
                    case common::PSBTError::EXTERNAL_SIGNER_FAILED:
                        out.error = tr("External signer failed to sign. Try again.");
                        break;
                    default:
                        out.error = psbt::PsbtErrorText(*sign_err);
                        break;
                    }
                    return out;
                }
            }

            CMutableTransaction signed_tx;
            FinalizePSBT(psbtx);
            auto verification = psbt::VerificationCopy(wallet, psbtx);
            if (!FinalizeAndExtractPSBT(verification, signed_tx)) {
                out.outcome = ApprovalResult::Outcome::Partial;
                out.psbt = std::make_unique<PartiallySignedTransaction>(std::move(psbtx));
                return out;
            }

            out.outcome = ApprovalResult::Outcome::Succeeded;
            out.psbt = std::make_unique<PartiallySignedTransaction>(std::move(psbtx));
            out.signed_tx = MakeTransactionRef(std::move(signed_tx));
            return out;
        } catch (const std::runtime_error& err) {
            out.error = QString::fromStdString(err.what());
            return out;
        }
    }, [this, origin_tx](ApprovalResult out) {
        if (m_stopping) {
            setTransactionOperation(TransactionOperation::Idle);
            return;
        }
        if (!origin_tx || origin_tx != m_current_transaction) {
            if (m_transaction_operation == TransactionOperation::ApprovingExternalSigner) {
                setTransactionOperation(TransactionOperation::Idle);
            }
            return;
        }
        setTransactionOperation(TransactionOperation::Idle);
        if (out.outcome == ApprovalResult::Outcome::Failed) {
            setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerFailed, out.error);
            if (m_editable_psbt_draft.has_value()) {
                Q_EMIT currentTransactionChanged();
            }
            Q_EMIT externalSignerApprovalFailed(out.error, out.signer_not_found);
            return;
        }
        if (out.outcome == ApprovalResult::Outcome::Partial) {
            m_current_psbt = std::move(out.psbt);
            m_editable_psbt_draft.reset();
            m_current_transaction_can_send = false;
            m_broadcast_tx.reset();
            m_current_transaction_review_message = tr("Signed on external signer. More signatures are required.");
            setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerPartiallySigned);
            Q_EMIT currentTransactionChanged();
            Q_EMIT externalSignerApprovalPartiallySucceeded();
            return;
        }
        m_current_psbt = std::move(out.psbt);
        m_editable_psbt_draft.reset();
        m_current_transaction->setWtx(out.signed_tx);
        m_current_transaction_can_send = true;
        m_broadcast_tx.reset();
        m_current_transaction_review_message.clear();
        setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerSigned);
        Q_EMIT currentTransactionChanged();
        Q_EMIT externalSignerApprovalSucceeded();
    }, [this, origin_tx](std::exception_ptr) {
        if (m_stopping) {
            setTransactionOperation(TransactionOperation::Idle);
            return;
        }
        if (!origin_tx || origin_tx != m_current_transaction) {
            if (m_transaction_operation == TransactionOperation::ApprovingExternalSigner) {
                setTransactionOperation(TransactionOperation::Idle);
            }
            return;
        }
        setTransactionOperation(TransactionOperation::Idle);
        const QString err = tr("External signer failed to sign. Try again.");
        setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerFailed, err);
        if (m_editable_psbt_draft.has_value()) {
            Q_EMIT currentTransactionChanged();
        }
        Q_EMIT externalSignerApprovalFailed(err, false);
    });

    if (!accepted) {
        setTransactionOperation(TransactionOperation::Idle);
        const QString err = tr("External signer not available.");
        setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerFailed, err);
        if (m_editable_psbt_draft.has_value()) {
            Q_EMIT currentTransactionChanged();
        }
        Q_EMIT externalSignerApprovalFailed(err, true);
        return false;
    }
    return true;
}

bool WalletPayment::requestEdit()
{
    auto fail_sync = [this](const QString& error) {
        setTransactionStatus(error);
        Q_EMIT editPsbtFinished(false, error);
        return false;
    };

    clearTransactionStatus();
    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    if (!m_session || !m_send_task || !currentTransactionCanEdit() || !m_editable_psbt_draft || m_editable_psbt_draft->selected_coins.empty()) {
        return fail_sync(tr("This transaction cannot be edited."));
    }

    const QPointer<WalletQmlModelTransaction> origin_tx{m_current_transaction};
    const PaymentDraft draft{*m_editable_psbt_draft};
    setTransactionOperation(TransactionOperation::EditingPsbt);
    const bool accepted = m_session->run(*m_send_task,
        [selected_coins = draft.selected_coins](interfaces::Wallet& wallet) {
            return AreSelectedInputsAvailableOnStrand(wallet, selected_coins);
        },
        [this, origin_tx, draft](bool inputs_available) {
            setTransactionOperation(TransactionOperation::Idle);
            if (m_stopping) return;
            if (!origin_tx || origin_tx != m_current_transaction || !currentTransactionCanEdit()
                || !m_editable_psbt_draft || *m_editable_psbt_draft != draft) {
                const QString err = tr("The reviewed transaction is no longer available to edit.");
                setTransactionStatus(err);
                Q_EMIT editPsbtFinished(false, err);
                return;
            }
            if (!inputs_available) {
                m_editable_psbt_draft.reset();
                Q_EMIT currentTransactionChanged();
                const QString err = tr("One or more inputs in this PSBT are no longer available to spend.");
                setTransactionStatus(err);
                Q_EMIT editPsbtFinished(false, err);
                return;
            }
            Q_EMIT editDraftReady(draft);
        },
        [this](std::exception_ptr) {
            setTransactionOperation(TransactionOperation::Idle);
            if (m_stopping) return;
            const QString err = tr("Failed to verify inputs for editing.");
            setTransactionStatus(err);
            Q_EMIT editPsbtFinished(false, err);
        });

    if (!accepted) {
        setTransactionOperation(TransactionOperation::Idle);
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    return true;
}

void WalletPayment::completeEditCurrentPsbt()
{
    clearSavedPsbtDraft();
    discardCurrentTransaction();
    Q_EMIT editPsbtFinished(true, {});
}

bool WalletPayment::sendTransaction()
{
    return sendTransactionInternal();
}

bool WalletPayment::sendTransactionWithPassphrase(const QString& passphrase)
{
    return sendTransactionInternal(std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)});
}

bool WalletPayment::broadcastCurrentTransaction()
{
    auto fail_sync = [this](const QString& error) {
        setTransactionStatus(error);
        Q_EMIT broadcastTransactionFinished(false, {}, error);
        return false;
    };

    clearTransactionStatus();
    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(m_transaction_operation == TransactionOperation::Broadcasting
            ? tr("A transaction broadcast is already in progress.")
            : tr("Another transaction operation is already in progress."));
    }
    if (!m_node_session || !m_current_transaction || !m_current_psbt || !m_broadcast_tx) {
        return fail_sync(tr("This transaction is not ready to broadcast."));
    }

    // Import already authenticated the fee and extracted this exact transaction
    // on the wallet strand. The original export document may lack prevouts.
    const CTransactionRef tx{m_broadcast_tx};
    setTransactionOperation(TransactionOperation::Broadcasting);
    const QPointer<WalletPayment> guard{this};
    const bool posted = m_node_session->post([guard, tx](interfaces::Node& node) {
        std::string error_string;
        const node::TransactionError error{
            node.broadcastTransaction(tx, node::DEFAULT_MAX_RAW_TX_FEE_RATE.GetFeePerK(), node::DEFAULT_MAX_RAW_TX_FEE_RATE, error_string)};
        QString error_message;
        if (error != node::TransactionError::OK) {
            error_message = QString::fromStdString(common::TransactionErrorString(error).translated);
            if (!error_string.empty()) {
                error_message += QStringLiteral(": ") + QString::fromStdString(error_string);
            }
            error_message = tr("Transaction broadcast failed: %1").arg(error_message);
        }
        guithread::PostToGui([guard, tx, error, error_message] {
            if (!guard) return;
            guard->setTransactionOperation(TransactionOperation::Idle);
            if (guard->m_stopping) return;
            if (error != node::TransactionError::OK) {
                guard->setTransactionStatus(error_message);
                Q_EMIT guard->broadcastTransactionFinished(false, {}, error_message);
                return;
            }
            const QString txid = QString::fromStdString(tx->GetHash().GetHex());
            if (guard->m_current_transaction) {
                guard->m_current_transaction->setWtx(tx);
            }
            guard->m_current_psbt.reset();
            guard->m_reviewed_draft.reset();
            guard->m_editable_psbt_draft.reset();
            guard->m_current_transaction_source = CurrentTransactionSource::None;
            guard->m_current_transaction_can_send = false;
            guard->m_broadcast_tx.reset();
            guard->m_current_transaction_review_message.clear();
            guard->resetExternalSignerApprovalState();
            guard->clearTransactionStatus();
            std::optional<PaymentDraft> saved_draft;
            if (guard->m_saved_psbt_draft && guard->m_saved_psbt_draft->unsigned_txids.contains(UnsignedTxid(*tx))) {
                saved_draft = std::move(guard->m_saved_psbt_draft->draft);
                guard->m_saved_psbt_draft.reset();
            }
            if (saved_draft) {
                Q_EMIT guard->draftSent(*saved_draft);
            }
            Q_EMIT guard->currentTransactionChanged();
            Q_EMIT guard->broadcastTransactionFinished(true, txid, {});
        });
    });
    if (!posted) {
        setTransactionOperation(TransactionOperation::Idle);
        return fail_sync(tr("Node is shutting down."));
    }
    return true;
}

bool WalletPayment::sendTransactionInternal(std::optional<SecureString> passphrase)
{
    const bool with_passphrase{passphrase.has_value()};
    auto clear_passphrase = [&passphrase] {
        if (passphrase.has_value()) {
            QmlUtil::ClearSecureString(*passphrase);
            passphrase.reset();
        }
    };
    auto fail_sync = [this, &clear_passphrase](const QString& error, bool needs_unlock = false) {
        clear_passphrase();
        setTransactionStatus(error, needs_unlock);
        Q_EMIT sendTransactionFinished(false, {}, needs_unlock, error);
        return false;
    };

    clearTransactionStatus();
    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    if (!m_session || !m_send_task || !m_current_transaction) {
        return fail_sync(tr("Review a transaction before sending it."));
    }

    const bool has_psbt = m_current_psbt != nullptr;
    if (!m_current_transaction_can_send) {
        if (!m_current_transaction_review_message.isEmpty()) {
            return fail_sync(m_current_transaction_review_message);
        }
        return fail_sync(has_psbt
            ? tr("This transaction cannot be sent from this wallet.")
            : tr("This wallet cannot sign transactions."));
    }

    CTransactionRef prepared_tx;
    std::unique_ptr<PartiallySignedTransaction> psbt_copy;
    if (has_psbt) {
        psbt_copy = std::make_unique<PartiallySignedTransaction>(*m_current_psbt);
    } else {
        clear_passphrase();
        prepared_tx = m_current_transaction->getWtx();
        if (!prepared_tx) {
            return fail_sync(tr("Review a transaction before sending it."));
        }
    }

    const bool submitted_send_draft{m_current_transaction_source == CurrentTransactionSource::SendDraft};
    const std::optional<PaymentDraft> submitted_draft{submitted_send_draft ? m_reviewed_draft : std::nullopt};
    const QMap<QString, QString> recipient_labels =
        submitted_send_draft ? m_current_transaction->recipientLabels() : QMap<QString, QString>{};

    struct SendResult {
        bool ok{false};
        bool committed{false};
        bool needs_unlock{false};
        bool refresh_security{false};
        bool from_psbt{false};
        QString error;
        CTransactionRef signed_tx;
    };

    const QPointer<WalletPayment> guard{this};
    const TransactionOperation active_operation{
        with_passphrase ? TransactionOperation::SendingWithPassphrase : TransactionOperation::Sending};
    auto secret = std::make_shared<std::optional<SecureString>>(std::move(passphrase));
    auto psbt_shared = std::shared_ptr<PartiallySignedTransaction>(std::move(psbt_copy));

    setTransactionOperation(active_operation);
    const bool accepted = m_session->run(*m_send_task,
        [guard, has_psbt, prepared_tx, psbt_shared, recipient_labels, secret](interfaces::Wallet& wallet) mutable -> SendResult {
            SendResult out;
            out.from_psbt = has_psbt;
            auto clear_secret = [&secret] {
                if (secret && secret->has_value()) {
                    QmlUtil::ClearSecureString(**secret);
                    secret->reset();
                }
            };
            auto finish_committed = [&wallet, &recipient_labels, &out](const CTransactionRef& tx) -> SendResult {
                out.committed = true;
                out.signed_tx = tx;
                try {
                    SaveSentRecipientLabelsOnStrand(wallet, recipient_labels);
                } catch (const std::exception& err) {
                    LogWarning("Failed to save sent recipient labels after transaction commit: %s", err.what());
                } catch (...) {
                    LogWarning("Failed to save sent recipient labels after transaction commit.");
                }
                try {
                    if (!CheckCommittedTxAccepted(wallet, tx->GetHash())) {
                        out.error = tr("The transaction was saved to the wallet, but could not be broadcast to the mempool.");
                        return out;
                    }
                } catch (const std::exception& err) {
                    LogWarning("Failed to check mempool acceptance after transaction commit: %s", err.what());
                    out.error = tr("The transaction was saved to the wallet, but mempool acceptance could not be confirmed.");
                    return out;
                } catch (...) {
                    LogWarning("Failed to check mempool acceptance after transaction commit.");
                    out.error = tr("The transaction was saved to the wallet, but mempool acceptance could not be confirmed.");
                    return out;
                }
                out.ok = true;
                return out;
            };

            if (has_psbt && psbt_shared) {
                PartiallySignedTransaction psbt{*psbt_shared};
                CMutableTransaction mutable_tx;
                auto finalized_psbt = psbt::VerificationCopy(wallet, psbt);
                const bool complete{FinalizeAndExtractPSBT(finalized_psbt, mutable_tx)};

                if (!complete) {
                    if (wallet.privateKeysDisabled() && !wallet.hasExternalSigner()) {
                        clear_secret();
                        out.error = tr("This wallet cannot sign transactions.");
                        return out;
                    }
                    if (!wallet.privateKeysDisabled() && wallet.isCrypted() && wallet.isLocked() && !secret->has_value()) {
                        out.needs_unlock = true;
                        out.refresh_security = true;
                        out.error = tr("Enter your wallet password to send this transaction.");
                        return out;
                    }

                    bool relock{false};
                    if (secret->has_value()) {
                        const auto unlock_res = TryUnlockWithPassphrase(wallet, **secret);
                        secret->reset();
                        if (unlock_res == WalletUnlockResult::IncorrectPassphrase) {
                            out.error = tr("The wallet password you entered was incorrect.");
                            return out;
                        }
                        if (unlock_res == WalletUnlockResult::UnlockedNowRelockRequired) {
                            relock = true;
                            out.refresh_security = true;
                        }
                    }
                    WalletRelockGuard relock_guard{wallet, [guard] {
                        guithread::PostToGui([guard] {
                            if (guard && !guard->m_stopping) Q_EMIT guard->securityStateChanged();
                        });
                    }, relock};

                    size_t signed_inputs{0};
                    const auto fill_error = psbt::SignWithWallet(wallet, psbt, signed_inputs);
                    if (fill_error) {
                        out.error = psbt::PsbtErrorText(*fill_error);
                        return out;
                    }
                    finalized_psbt = psbt::VerificationCopy(wallet, std::move(psbt));
                    if (!FinalizeAndExtractPSBT(finalized_psbt, mutable_tx)) {
                        out.error = tr("Only PSBTs this wallet can fully sign are supported right now.");
                        return out;
                    }
                    relock_guard.relock();
                } else {
                    clear_secret();
                }

                const CTransactionRef signed_tx{MakeTransactionRef(std::move(mutable_tx))};
                wallet.commitTransaction(/*tx=*/signed_tx, /*messages=*/{});
                return finish_committed(signed_tx);
            }

            clear_secret();
            if (wallet.privateKeysDisabled() && !wallet.hasExternalSigner()) {
                out.error = tr("This wallet cannot sign transactions.");
                return out;
            }

            wallet.commitTransaction(/*tx=*/prepared_tx, /*messages=*/{});
            return finish_committed(prepared_tx);
        },
        [this, submitted_send_draft, submitted_draft](SendResult out) {
            if (m_stopping) {
                setTransactionOperation(TransactionOperation::Idle);
                return;
            }
            if (!out.committed || !out.signed_tx) {
                finishUncommittedSendFailure(submitted_send_draft, out.error, out.needs_unlock, out.refresh_security);
                return;
            }
            const QString txid = QString::fromStdString(out.signed_tx->GetHash().GetHex());
            if (out.from_psbt && m_current_transaction) {
                m_current_transaction->setWtx(out.signed_tx);
            }
            m_current_psbt.reset();
            m_current_transaction_source = CurrentTransactionSource::None;
            m_current_transaction_can_send = false;
            m_broadcast_tx.reset();
            m_current_transaction_review_message.clear();
            resetExternalSignerApprovalState();
            if (out.ok) {
                clearTransactionStatus();
            } else {
                setTransactionStatus(out.error, false);
            }
            std::optional<PaymentDraft> saved_draft;
            if (m_saved_psbt_draft && m_saved_psbt_draft->unsigned_txids.contains(UnsignedTxid(*out.signed_tx))) {
                saved_draft = std::move(m_saved_psbt_draft->draft);
                m_saved_psbt_draft.reset();
            }
            m_editable_psbt_draft.reset();
            m_reviewed_draft.reset();
            if (submitted_send_draft && submitted_draft && m_saved_psbt_draft && m_saved_psbt_draft->draft == *submitted_draft) {
                m_saved_psbt_draft.reset();
            }
            // Publish Idle only after resend is disabled and committed state is cleared.
            setTransactionOperation(TransactionOperation::Idle);
            if (out.refresh_security) Q_EMIT securityStateChanged();
            if (submitted_send_draft && submitted_draft) {
                Q_EMIT draftSent(*submitted_draft);
            } else if (saved_draft) {
                Q_EMIT draftSent(*saved_draft);
            }
            Q_EMIT currentTransactionChanged();
            Q_EMIT sendTransactionFinished(out.ok, out.ok ? txid : QString{}, false, out.ok ? QString{} : out.error);
        },
        [this, submitted_send_draft](std::exception_ptr) {
            if (m_stopping) {
                setTransactionOperation(TransactionOperation::Idle);
                return;
            }
            finishUncommittedSendFailure(submitted_send_draft, tr("Failed to send transaction."), /*needs_unlock=*/false, /*refresh_security=*/false);
        });

    if (!accepted) {
        setTransactionOperation(TransactionOperation::Idle);
        if (secret && secret->has_value()) {
            QmlUtil::ClearSecureString(**secret);
            secret->reset();
        }
        const QString err = tr("Another transaction operation is already in progress.");
        setTransactionStatus(err);
        Q_EMIT sendTransactionFinished(false, {}, false, err);
        return false;
    }
    return true;
}

void WalletPayment::finishUncommittedSendFailure(bool submitted_send_draft, const QString& error, bool needs_unlock, bool refresh_security)
{
    const bool draft_changed = submitted_send_draft && !m_reviewed_draft.has_value();
    if (draft_changed) {
        discardCurrentTransaction();
    }
    const QString status_error = draft_changed ? tr("The payment was changed. Review it again.") : error;
    const bool effective_needs_unlock = !draft_changed && needs_unlock;
    setTransactionStatus(status_error, effective_needs_unlock);
    setTransactionOperation(TransactionOperation::Idle);
    if (refresh_security) Q_EMIT securityStateChanged();
    if (draft_changed) Q_EMIT reviewedDraftInvalidated(status_error);
    Q_EMIT sendTransactionFinished(false, {}, effective_needs_unlock, status_error);
}

bool WalletPayment::importPsbtFromFile(const QString& path)
{
    auto fail_sync = [this](const QString& error) {
        if (!error.isEmpty()) {
            setImportedPsbtError(error);
        }
        Q_EMIT psbtImportFinished(PsbtImportResult::PsbtUnsupported);
        return false;
    };

    clearTransactionStatus();
    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    if (!m_session || !m_send_task) {
        return fail_sync(tr("No wallet is loaded."));
    }

    struct ImportResult {
        PsbtImportResult status{PsbtImportResult::PsbtUnsupported};
        QString error;
        QString matched_txid;
        std::vector<WalletQmlModelTransaction::ReviewedRecipient> recipients;
        std::vector<WalletQmlModelTransaction::ReviewedRecipient> wallet_owned_outputs;
        std::vector<WalletQmlModelTransaction::ReviewedRecipient> data_outputs;
        CTransactionRef analysis_tx;
        std::optional<CAmount> fee;
        std::unique_ptr<PartiallySignedTransaction> psbt;
        bool can_send{false};
        CTransactionRef broadcast_tx;
        QString review_message;
        QVariantMap raw_flow;
        std::optional<PaymentDraft> editable_draft;
    };

    const CAmount min_relay_fee_per_kvb = m_session->minimumRelayFeePerKvB();
    setTransactionOperation(TransactionOperation::ImportingPsbt);
    const bool accepted = m_session->run(*m_send_task,
        [path, min_relay_fee_per_kvb](interfaces::Wallet& wallet) -> ImportResult {
            ImportResult out;

            CMutableTransaction empty_tx;
            PartiallySignedTransaction psbt{empty_tx, /*version=*/0};
            const QString load_err{psbt::LoadPsbtFromFile(path, psbt)};
            if (!load_err.isEmpty()) {
                out.error = load_err;
                return out;
            }

            const auto unsigned_tx{psbt.GetUnsignedTx()};
            if (!unsigned_tx) {
                out.error = tr("The PSBT does not contain an unsigned transaction.");
                return out;
            }
            const Txid psbt_txid{unsigned_tx->GetHash()};
            if (wallet.getTx(psbt_txid)) {
                out.status = PsbtImportResult::TransactionAlreadyKnown;
                out.matched_txid = QString::fromStdString(psbt_txid.GetHex());
                return out;
            }

            if (unsigned_tx->vin.empty() || unsigned_tx->vout.empty()) {
                out.error = tr("The PSBT has no inputs or outputs.");
                return out;
            }
            if (psbt.inputs.size() != unsigned_tx->vin.size() || psbt.outputs.size() != unsigned_tx->vout.size()) {
                out.error = tr("The PSBT is malformed.");
                return out;
            }
            TxValidationState tx_state;
            if (!CheckTransaction(CTransaction(*unsigned_tx), tx_state)) {
                out.error = tr("The PSBT transaction is invalid.");
                return out;
            }

            const bool spends_any_wallet_input{std::any_of(unsigned_tx->vin.begin(), unsigned_tx->vin.end(), [&wallet](const CTxIn& input) {
                return wallet.txinIsMine(input);
            })};
            const bool spends_only_wallet_inputs{std::all_of(unsigned_tx->vin.begin(), unsigned_tx->vin.end(), [&wallet](const CTxIn& input) {
                return wallet.txinIsMine(input);
            })};

            PartiallySignedTransaction analysis_psbt{psbt};
            bool complete{FinalizePSBT(analysis_psbt)};
            size_t could_sign{0};
            const std::optional<common::PSBTError> fill_error{
                wallet.fillPSBT({.sign = false, .bip32_derivs = false}, &could_sign, analysis_psbt, complete)};
            if (fill_error) {
                out.error = psbt::PsbtErrorText(*fill_error);
                return out;
            }
            analysis_psbt = psbt::VerificationCopy(wallet, std::move(analysis_psbt));
            complete = FinalizePSBT(analysis_psbt);
            if (complete) {
                CMutableTransaction finalized_tx;
                PartiallySignedTransaction extract_copy{analysis_psbt};
                if (FinalizeAndExtractPSBT(extract_copy, finalized_tx)) {
                    out.broadcast_tx = MakeTransactionRef(std::move(finalized_tx));
                    const Txid finalized_txid{out.broadcast_tx->GetHash()};
                    if (finalized_txid != psbt_txid && wallet.getTx(finalized_txid)) {
                        out.status = PsbtImportResult::TransactionAlreadyKnown;
                        out.matched_txid = QString::fromStdString(finalized_txid.GetHex());
                        return out;
                    }
                }
            }
            const auto analysis_tx{analysis_psbt.GetUnsignedTx()};
            if (!analysis_tx) {
                out.error = tr("The PSBT does not contain an unsigned transaction.");
                return out;
            }

            std::optional<std::pair<int, int>> multisig_sig_info;
            if (!complete) {
                for (size_t i{0}; i < analysis_psbt.inputs.size(); ++i) {
                    if (auto info{psbt::MultisigPsbtInputSigInfo(analysis_psbt, i)}) {
                        multisig_sig_info = info;
                        break;
                    }
                }
            }

            // Authenticate input UTXO amounts before trusting the PSBT fee (#1063).
            // Legacy (non-witness) inputs must provide a matching non_witness_utxo
            // or match a transaction known to this wallet.
            std::optional<CAmount> authenticated_fee;
            {
                CAmount input_total{0};
                CAmount output_total{0};
                bool all_inputs_authenticated{true};
                for (const CTxOut& output : analysis_tx->vout) {
                    if (!MoneyRange(output.nValue) || !MoneyRange(output_total + output.nValue)) {
                        all_inputs_authenticated = false;
                        break;
                    }
                    output_total += output.nValue;
                }
                for (size_t i{0}; all_inputs_authenticated && i < analysis_tx->vin.size(); ++i) {
                    const COutPoint& prevout = analysis_tx->vin[i].prevout;
                    const PSBTInput& psbt_in = analysis_psbt.inputs[i];
                    std::optional<CTxOut> utxo;
                    if (psbt_in.non_witness_utxo) {
                        if (psbt_in.non_witness_utxo->GetHash() == prevout.hash &&
                            prevout.n < psbt_in.non_witness_utxo->vout.size()) {
                            utxo = psbt_in.non_witness_utxo->vout[prevout.n];
                        }
                    } else if (!psbt_in.witness_utxo.IsNull()) {
                        const CScript& spk = psbt_in.witness_utxo.scriptPubKey;
                        int wit_version{0};
                        std::vector<unsigned char> wit_program;
                        const bool is_witness_script = spk.IsPayToWitnessScriptHash() || spk.IsPayToScriptHash() || spk.IsWitnessProgram(wit_version, wit_program);
                        if (is_witness_script) {
                            utxo = psbt_in.witness_utxo;
                        } else if (const auto prev_tx = wallet.getTx(prevout.hash);
                                   prev_tx && prevout.n < prev_tx->vout.size() &&
                                   prev_tx->vout[prevout.n] == psbt_in.witness_utxo) {
                            utxo = prev_tx->vout[prevout.n];
                        }
                    }
                    if (!utxo || !MoneyRange(utxo->nValue) || !MoneyRange(input_total + utxo->nValue)) {
                        all_inputs_authenticated = false;
                        break;
                    }
                    input_total += utxo->nValue;
                }
                if (all_inputs_authenticated && input_total >= output_total && MoneyRange(input_total - output_total)) {
                    authenticated_fee = input_total - output_total;
                }
            }

            const node::PSBTAnalysis analysis{node::AnalyzePSBT(analysis_psbt)};
            const std::optional<CAmount> effective_fee = authenticated_fee && analysis.fee && *analysis.fee >= 0
                ? authenticated_fee : std::nullopt;
            const bool fee_is_known{effective_fee.has_value()};
            const size_t unsigned_inputs{CountPSBTUnsignedInputs(analysis_psbt)};
            const bool wallet_has_signer{!wallet.privateKeysDisabled() || wallet.hasExternalSigner()};
            const bool can_send{fee_is_known && !multisig_sig_info && spends_only_wallet_inputs && (complete || (wallet_has_signer && unsigned_inputs > 0 && could_sign >= unsigned_inputs))};
            const bool can_broadcast{fee_is_known && out.broadcast_tx};
            const QString review_message{
                !fee_is_known
                    ? tr("The transaction fee is missing or invalid. Add valid input information before broadcasting.")
                    : multisig_sig_info
                        ? tr("This transaction requires %1 of %2 signatures.").arg(multisig_sig_info->first).arg(multisig_sig_info->second)
                        : can_send || can_broadcast
                            ? QString{}
                            : tr("This wallet does not have the keys to sign this transaction.")};

            std::vector<WalletQmlModelTransaction::ReviewedRecipient> display_recipients;
            std::vector<WalletQmlModelTransaction::ReviewedRecipient> ambiguous_own_outputs;
            std::vector<WalletQmlModelTransaction::ReviewedRecipient> change_recipients;
            std::vector<WalletQmlModelTransaction::ReviewedRecipient> zero_value_data_outputs;
            std::set<size_t> change_indices;
            for (size_t i = 0; i < analysis_tx->vout.size(); ++i) {
                const CTxOut& output = analysis_tx->vout[i];
                CTxDestination destination;
                if (!ExtractDestination(output.scriptPubKey, destination)) {
                    const NonAddressDescription desc = DescribeNonAddressOutput(output.scriptPubKey);
                    WalletQmlModelTransaction::ReviewedRecipient rec{
                        {}, desc.label, output.nValue, /*payment_request=*/false, desc.summary, i, desc.full_hex};
                    if (output.nValue == 0 && output.scriptPubKey.IsUnspendable()) {
                        zero_value_data_outputs.push_back(std::move(rec));
                    } else {
                        display_recipients.push_back(std::move(rec));
                    }
                    continue;
                }
                const QString address{QString::fromStdString(EncodeDestination(destination))};
                WalletQmlModelTransaction::ReviewedRecipient rec{
                    address, GetAddressLabelOnStrand(wallet, address), output.nValue, /*payment_request=*/false, {}, i};
                const WalletOutputKind kind = ClassifyWalletOutputOnStrand(wallet, output, spends_any_wallet_input);
                if (kind == WalletOutputKind::OwnChange) {
                    change_recipients.push_back(std::move(rec));
                    change_indices.insert(i);
                } else if (kind == WalletOutputKind::AmbiguousOwn) {
                    ambiguous_own_outputs.push_back(std::move(rec));
                } else {
                    // External outputs and explicit receive/address-book outputs
                    // stay visible in Recipients.
                    display_recipients.push_back(std::move(rec));
                }
            }

            if (!display_recipients.empty()) {
                out.recipients = std::move(display_recipients);
                out.wallet_owned_outputs = std::move(ambiguous_own_outputs);
                out.data_outputs = std::move(zero_value_data_outputs);
            } else if (!ambiguous_own_outputs.empty() || !change_recipients.empty()) {
                // Self-transfer / consolidation PSBTs whose outputs are all wallet-owned.
                out.recipients = std::move(ambiguous_own_outputs);
                out.recipients.insert(out.recipients.end(),
                    std::make_move_iterator(change_recipients.begin()),
                    std::make_move_iterator(change_recipients.end()));
                change_indices.clear();
                out.data_outputs = std::move(zero_value_data_outputs);
            } else if (!zero_value_data_outputs.empty()) {
                out.recipients = std::move(zero_value_data_outputs);
            } else {
                out.error = tr("The PSBT does not have any recipient outputs to review.");
                return out;
            }

            out.analysis_tx = MakeTransactionRef(*analysis_tx);
            out.fee = effective_fee;
            out.psbt = std::make_unique<PartiallySignedTransaction>(psbt);
            out.can_send = can_send;
            if (!can_broadcast) out.broadcast_tx.reset();
            out.review_message = review_message;
            out.raw_flow = BuildRawTransactionFlowOnStrand(wallet, out.analysis_tx, out.psbt.get(), change_indices);
            out.editable_draft = BuildEditablePsbtDraftOnStrand(
                wallet, *out.psbt, analysis_psbt, *unsigned_tx, *out.analysis_tx,
                complete, multisig_sig_info.has_value(), spends_only_wallet_inputs,
                effective_fee, analysis, min_relay_fee_per_kvb);
            out.status = can_send ? PsbtImportResult::WalletCanSign : PsbtImportResult::WalletCannotSign;
            return out;
        },
        [this](ImportResult out) {
            if (!finishPendingReview()) return;
            if (out.status == PsbtImportResult::TransactionAlreadyKnown) {
                setImportedPsbtMatchedTxid(out.matched_txid);
                Q_EMIT psbtImportFinished(PsbtImportResult::TransactionAlreadyKnown);
                return;
            }
            if (out.status == PsbtImportResult::PsbtUnsupported || !out.analysis_tx || !out.psbt) {
                setImportedPsbtError(out.error.isEmpty() ? tr("This PSBT is not supported yet.") : out.error);
                Q_EMIT psbtImportFinished(PsbtImportResult::PsbtUnsupported);
                return;
            }

            auto next_transaction = std::make_unique<WalletQmlModelTransaction>(out.recipients, m_display_unit, this);
            next_transaction->setWtx(out.analysis_tx);
            if (!next_transaction->captureReviewedRecipients(out.recipients)
                || !next_transaction->setWalletOwnedOutputs(std::move(out.wallet_owned_outputs))
                || !next_transaction->setDataOutputs(std::move(out.data_outputs))) {
                setImportedPsbtError(tr("Unable to match the imported transaction's recipients."));
                Q_EMIT psbtImportFinished(PsbtImportResult::PsbtUnsupported);
                return;
            }
            if (out.fee) {
                next_transaction->setTransactionFee(*out.fee);
            }
            delete m_current_transaction;
            m_current_transaction = next_transaction.release();
            m_reviewed_draft.reset();
            m_editable_psbt_draft = std::move(out.editable_draft);
            m_current_psbt = std::move(out.psbt);
            m_current_transaction_raw_flow = std::move(out.raw_flow);
            m_current_transaction_source = CurrentTransactionSource::ImportedPsbt;
            m_current_transaction_can_send = out.can_send;
            m_broadcast_tx = std::move(out.broadcast_tx);
            m_current_transaction_review_message = out.review_message;
            resetExternalSignerApprovalState();
            clearImportedPsbtStatus();
            Q_EMIT currentTransactionChanged();
            Q_EMIT psbtImportFinished(out.status);
        },
        [this](std::exception_ptr) {
            if (!finishPendingReview()) return;
            setImportedPsbtError(tr("This PSBT is not supported yet."));
            Q_EMIT psbtImportFinished(PsbtImportResult::PsbtUnsupported);
        });

    if (!accepted) {
        setTransactionOperation(TransactionOperation::Idle);
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    return true;
}

bool WalletPayment::saveCurrentTransactionAsPsbt(const QString& path)
{
    auto fail_sync = [this](const QString& error) {
        Q_EMIT psbtSaveFinished(error);
        return false;
    };

    if (m_session && !available()) {
        return fail_sync(tr("This wallet is closing."));
    }
    if (m_transaction_operation != TransactionOperation::Idle) {
        return fail_sync(tr("Another transaction operation is already in progress."));
    }
    if (!m_session || !m_psbt_save_task || !m_current_transaction) {
        return fail_sync(tr("No transaction is prepared."));
    }
    CTransactionRef current_tx = m_current_transaction->getWtx();
    if (!current_tx) {
        return fail_sync(tr("No transaction is prepared."));
    }

    const bool has_psbt = m_current_psbt != nullptr;
    const bool skip_fill = has_psbt &&
        (m_current_transaction_source == CurrentTransactionSource::ImportedPsbt || !m_current_transaction_can_send);
    std::shared_ptr<PartiallySignedTransaction> psbt_copy =
        has_psbt ? std::make_shared<PartiallySignedTransaction>(*m_current_psbt) : nullptr;
    std::optional<std::pair<Txid, PaymentDraft>> saved_draft;
    if (m_current_transaction_source == CurrentTransactionSource::SendDraft && m_reviewed_draft) {
        saved_draft.emplace(UnsignedTxid(*current_tx), *m_reviewed_draft);
    }

    const bool accepted = m_session->run(*m_psbt_save_task,
        [path, current_tx, psbt_copy, skip_fill](interfaces::Wallet& wallet) -> QString {
            CMutableTransaction empty_tx;
            PartiallySignedTransaction psbtx{empty_tx, /*version=*/0};
            try {
                if (psbt_copy) {
                    psbtx = *psbt_copy;
                    if (skip_fill) {
                        return psbt::SavePsbtToFile(psbtx, path);
                    }
                } else {
                    CMutableTransaction mtx{*current_tx};
                    ClearTransactionInputScripts(mtx);
                    psbtx = PartiallySignedTransaction{mtx, /*version=*/0};
                }

                bool complete{false};
                const auto err{wallet.fillPSBT({.sign = false, .bip32_derivs = true},
                                               /*n_signed=*/nullptr, psbtx, complete)};
                if (err) {
                    return psbt::PsbtErrorText(*err);
                }
            } catch (const std::runtime_error& err) {
                return QString::fromStdString(err.what());
            }

            return psbt::SavePsbtToFile(psbtx, path);
        },
        [this, saved_draft = std::move(saved_draft)](QString error) {
            if (m_stopping) return;
            if (error.isEmpty() && saved_draft) {
                if (m_saved_psbt_draft && m_saved_psbt_draft->draft == saved_draft->second) {
                    m_saved_psbt_draft->unsigned_txids.insert(saved_draft->first);
                } else {
                    m_saved_psbt_draft = SavedPsbtDraft{saved_draft->second, {saved_draft->first}};
                }
            }
            Q_EMIT psbtSaveFinished(error);
        },
        [this](std::exception_ptr) {
            if (m_stopping) return;
            Q_EMIT psbtSaveFinished(tr("Failed to save PSBT."));
        });

    if (!accepted) {
        return fail_sync(tr("Another PSBT save is already in progress."));
    }
    return true;
}

QVariantMap WalletPayment::currentTransactionFlow() const
{
    if (m_current_transaction_raw_flow.isEmpty()) return {};

    QVariantMap flow = m_current_transaction_raw_flow;
    const auto unit = QmlBitcoinUnits::fromDisplayUnit(m_display_unit);
    const auto format_amount = [unit](CAmount amount) -> QString {
        return QmlBitcoinUnits::formatForDisplay(unit, amount) + QLatin1Char(' ')
            + QmlBitcoinUnits::label(unit, amount);
    };
    for (const QString& side : {QStringLiteral("inputs"), QStringLiteral("outputs")}) {
        QVariantList entries = flow.value(side).toList();
        for (QVariant& value : entries) {
            QVariantMap entry = value.toMap();
            if (entry.value(QStringLiteral("amountKnown")).toBool()) {
                entry.insert(QStringLiteral("amount"), format_amount(entry.value(QStringLiteral("amountSat")).toLongLong()));
            }
            value = entry;
        }
        flow.insert(side, entries);
    }
    if (flow.value(QStringLiteral("feeKnown")).toBool()) {
        flow.insert(QStringLiteral("feeAmount"), format_amount(flow.value(QStringLiteral("feeSat")).toLongLong()));
    }
    return flow;
}

void WalletPayment::discardCurrentTransaction()
{
    const bool had_transaction_state{
        m_current_transaction ||
        m_current_psbt ||
        m_current_transaction_can_send ||
        m_broadcast_tx ||
        !m_current_transaction_review_message.isEmpty()};

    delete m_current_transaction;
    m_current_transaction = nullptr;
    m_reviewed_draft.reset();
    m_editable_psbt_draft.reset();
    m_current_psbt.reset();
    m_current_transaction_raw_flow.clear();
    m_current_transaction_source = CurrentTransactionSource::None;
    m_current_transaction_can_send = false;
    m_broadcast_tx.reset();
    m_current_transaction_review_message.clear();
    resetExternalSignerApprovalState();
    clearTransactionStatus();

    if (had_transaction_state) {
        Q_EMIT currentTransactionChanged();
    }
}
