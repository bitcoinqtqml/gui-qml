// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/filepaths.h>
#include <qml/guithread.h>
#include <qml/models/psbtqmlmodel.h>

#include <common/messages.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <node/psbt.h>
#include <node/transaction.h>
#include <node/types.h>
#include <policy/feerate.h>
#include <primitives/transaction.h>
#include <psbt.h>
#include <qml/bitcoinunits.h>
#include <script/script.h>
#include <script/solver.h>
#include <streams.h>
#include <util/result.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIODevice>
#include <QPointer>
#include <QSaveFile>

namespace {

QString FormatBtc(CAmount amount)
{
    return QmlBitcoinUnits::format(QmlBitcoinUnits::Unit::BTC, amount) + QStringLiteral(" BTC");
}

QString SerializePsbtBase64(const PartiallySignedTransaction& psbt)
{
    DataStream stream{};
    stream << psbt;
    return QString::fromStdString(EncodeBase64(stream.str()));
}

QString TransactionErrorText(node::TransactionError error)
{
    return QString::fromStdString(common::TransactionErrorString(error).translated);
}

std::optional<std::pair<int, int>> ExtractMultisigSigInfo(const CScript& script)
{
    if (script.empty()) {
        return std::nullopt;
    }

    std::vector<std::vector<unsigned char>> solutions;
    if (Solver(script, solutions) == TxoutType::MULTISIG
        && solutions.size() >= 2
        && !solutions.front().empty()
        && !solutions.back().empty()) {
        const int required{solutions.front()[0]};
        const int total{solutions.back()[0]};
        if (required > 0 && total >= required) {
            return std::pair{required, total};
        }
    }
    if (const auto multi_a{MatchMultiA(script)}) {
        return std::pair{multi_a->first, static_cast<int>(multi_a->second.size())};
    }
    return std::nullopt;
}

util::Result<PartiallySignedTransaction> DecodePsbtFromBytes(const QByteArray& bytes)
{
    std::vector<std::byte> raw;
    raw.reserve(bytes.size());
    for (const char ch : bytes) {
        raw.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    }
    return DecodeRawPSBT(std::span<const std::byte>{raw.data(), raw.size()});
}

QStringList BuildPsbtSummary(const PartiallySignedTransaction& psbt, interfaces::Wallet* wallet)
{
    QStringList lines;
    const auto unsigned_tx{psbt.GetUnsignedTx()};
    if (!unsigned_tx) {
        lines << PsbtQmlModel::tr("PSBT does not contain an unsigned transaction.");
        return lines;
    }

    CAmount total{0};
    for (const CTxOut& output : unsigned_tx->vout) {
        total += output.nValue;
        CTxDestination destination;
        const QString address{ExtractDestination(output.scriptPubKey, destination) ? QString::fromStdString(EncodeDestination(destination)) : PsbtQmlModel::tr("unknown destination")};
        const bool own_address{wallet && wallet->txoutIsMine(output)};
        lines << PsbtQmlModel::tr("Sends %1 to %2%3").arg(FormatBtc(output.nValue), address, own_address ? PsbtQmlModel::tr(" (own address)") : QString());
    }

    const node::PSBTAnalysis analysis{node::AnalyzePSBT(psbt)};
    if (!analysis.error.empty()) {
        lines << PsbtQmlModel::tr("Analysis: %1").arg(QString::fromStdString(analysis.error));
    }
    if (analysis.fee) {
        lines << PsbtQmlModel::tr("Pays transaction fee: %1").arg(FormatBtc(*analysis.fee));
    } else {
        lines << PsbtQmlModel::tr("Transaction fee is not available.");
    }
    lines << PsbtQmlModel::tr("Total output amount: %1").arg(FormatBtc(total));

    const int unsigned_inputs{static_cast<int>(CountPSBTUnsignedInputs(psbt))};
    if (unsigned_inputs > 0) {
        lines << PsbtQmlModel::tr("Unsigned inputs: %1").arg(unsigned_inputs);
    }
    return lines;
}

// Core skips finalized inputs during fill, but signing another Taproot input
// still needs the spent output of every input.
bool RecoverFinalizedParent(interfaces::Wallet& wallet, PSBTInput& input)
{
    if (!PSBTInputSigned(input) || input.non_witness_utxo || !input.witness_utxo.IsNull()) return false;
    const auto prevout = input.GetOutPoint();
    const auto parent = wallet.getTx(prevout.hash);
    if (!parent || parent->GetHash() != prevout.hash || prevout.n >= parent->vout.size()) return false;
    input.non_witness_utxo = parent;
    return true;
}

} // namespace

QString PsbtQmlModel::LoadPsbtFromFile(const QString& path, PartiallySignedTransaction& psbt)
{
    const QString local_path{FilePaths::LocalFilePath(path)};
    const QFileInfo info{local_path};
    if (info.exists() && !info.isFile()) {
        return tr("Could not open PSBT file: not a regular file.");
    }
    const auto too_large = [] { return tr("PSBT file must not exceed 100 MiB"); };
    if (info.exists() && info.size() > MAX_FILE_SIZE_PSBT) {
        return too_large();
    }
    QFile file(local_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return tr("Could not open PSBT file: %1").arg(file.errorString());
    }
    if (file.size() > MAX_FILE_SIZE_PSBT) {
        return too_large();
    }

    // Read in bounded chunks to handle partial reads and files growing after
    // the size check without allocating unbounded memory.
    constexpr qint64 CHUNK_SIZE{64 * 1024};
    QByteArray bytes;
    while (bytes.size() <= MAX_FILE_SIZE_PSBT) {
        const qint64 remaining{MAX_FILE_SIZE_PSBT + 1 - bytes.size()};
        const QByteArray chunk{file.read(std::min(CHUNK_SIZE, remaining))};
        if (chunk.isEmpty()) {
            if (file.error() != QFileDevice::NoError) {
                return tr("Could not read PSBT file: %1").arg(file.errorString());
            }
            if (file.atEnd()) break;
            return tr("Could not read PSBT file: unexpected empty read.");
        }
        bytes.append(chunk);
    }
    if (bytes.size() > MAX_FILE_SIZE_PSBT) {
        return too_large();
    }
    const auto raw_result{DecodePsbtFromBytes(bytes)};
    if (raw_result) {
        psbt = *raw_result;
        return {};
    }

    const auto base64_result{DecodeBase64PSBT(QString::fromUtf8(bytes).trimmed().toStdString())};
    if (base64_result) {
        psbt = *base64_result;
        return {};
    }

    const bilingual_str raw_error{util::ErrorString(raw_result)};
    const bilingual_str base64_error{util::ErrorString(base64_result)};
    const bilingual_str& decode_error{base64_error.original == "invalid base64" ? raw_error : base64_error};
    return tr("Could not decode PSBT: %1").arg(QString::fromStdString(decode_error.translated));
}

QByteArray PsbtQmlModel::SerializePsbtRaw(const PartiallySignedTransaction& psbt)
{
    DataStream stream{};
    stream << psbt;
    const std::string raw{stream.str()};
    return QByteArray(raw.data(), static_cast<qsizetype>(raw.size()));
}

QString PsbtQmlModel::PsbtErrorText(common::PSBTError error)
{
    return QString::fromStdString(common::PSBTErrorString(error).translated);
}

QString PsbtQmlModel::SavePsbtToFile(const PartiallySignedTransaction& psbt, const QString& path)
{
    QSaveFile file(FilePaths::LocalFilePath(path));
    if (!file.open(QIODevice::WriteOnly)) {
        return tr("Could not save PSBT: %1").arg(file.errorString());
    }

    const QByteArray raw{SerializePsbtRaw(psbt)};
    if (file.write(raw) != raw.size()) {
        file.cancelWriting();
        return tr("Could not write the complete PSBT file.");
    }
    if (!file.commit()) {
        return tr("Could not save PSBT: %1").arg(file.errorString());
    }
    return {};
}

bool PsbtQmlModel::IsMultisigPsbtInput(const PartiallySignedTransaction& psbt, std::size_t index)
{
    return MultisigPsbtInputSigInfo(psbt, index).has_value();
}

std::optional<std::pair<int, int>> PsbtQmlModel::MultisigPsbtInputSigInfo(const PartiallySignedTransaction& psbt, std::size_t index)
{
    const PSBTInput& input{psbt.inputs[index]};
    if (auto info{ExtractMultisigSigInfo(input.redeem_script)}) return info;
    if (auto info{ExtractMultisigSigInfo(input.witness_script)}) return info;

    CTxOut utxo;
    if (input.GetUTXO(utxo)) {
        if (auto info{ExtractMultisigSigInfo(utxo.scriptPubKey)}) return info;
    }
    return std::nullopt;
}

PsbtQmlModel::PsbtQmlModel(std::shared_ptr<WalletSession> session, NodeSession* node_session, QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
    , m_node_session(node_session)
{
    if (m_session) {
        m_wallet_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::CancelPrevious);
    }
}

PsbtQmlModel::~PsbtQmlModel()
{
    detachWallet();
}

void PsbtQmlModel::detachWallet()
{
    if (m_wallet_task) m_wallet_task->stop();
    m_session.reset();
}

void PsbtQmlModel::clear()
{
    m_psbt.reset();
    m_status.clear();
    m_error.clear();
    m_summary.clear();
    m_can_sign = false;
    m_broadcast_tx.reset();
    m_unsigned_inputs = 0;
    m_could_sign_inputs = 0;
    m_matched_txid.clear();
    Q_EMIT changed();
}

void PsbtQmlModel::setError(const QString& error)
{
    m_psbt.reset();
    m_status.clear();
    m_error = error;
    m_summary.clear();
    m_can_sign = false;
    m_broadcast_tx.reset();
    m_unsigned_inputs = 0;
    m_could_sign_inputs = 0;
    m_matched_txid.clear();
    Q_EMIT changed();
}

void PsbtQmlModel::setMatchedTxid(const QString& txid)
{
    m_matched_txid = txid;
    Q_EMIT changed();
}

QString PsbtQmlModel::loadFromFile(const QString& path)
{
    CMutableTransaction empty_tx;
    PartiallySignedTransaction psbt{empty_tx, /*version=*/2};
    QString error{LoadPsbtFromFile(path, psbt)};
    if (!error.isEmpty()) {
        setError(error);
        return error;
    }

    m_broadcast_tx.reset();
    m_psbt = std::make_unique<PartiallySignedTransaction>(std::move(psbt));
    refreshState();
    return QString{};
}

PartiallySignedTransaction PsbtQmlModel::VerificationCopy(interfaces::Wallet& wallet, PartiallySignedTransaction psbt)
{
    for (auto& input : psbt.inputs) RecoverFinalizedParent(wallet, input);
    return psbt;
}

std::optional<common::PSBTError> PsbtQmlModel::SignWithWallet(interfaces::Wallet& wallet, PartiallySignedTransaction& psbt, size_t& signed_inputs)
{
    // Only enrich a local signing copy. Never forward wallet history to a
    // device or retain it in a partially signed document returned for export.
    std::vector<size_t> recovered;
    if (!wallet.hasExternalSigner()) {
        for (size_t i{0}; i < psbt.inputs.size(); ++i) {
            if (RecoverFinalizedParent(wallet, psbt.inputs[i])) recovered.push_back(i);
        }
    }
    bool complete{false};
    const auto error = wallet.fillPSBT({.sign = true, .bip32_derivs = true}, &signed_inputs, psbt, complete);
    for (const auto i : recovered) {
        psbt.inputs[i].non_witness_utxo.reset();
        psbt.inputs[i].witness_utxo.SetNull();
    }
    return error;
}

void PsbtQmlModel::sign()
{
    if (!m_psbt || !m_session || !m_wallet_task) {
        setError(tr("No signable PSBT is loaded."));
        return;
    }

    struct SignResult {
        PartiallySignedTransaction psbt;
        QString status;
    };

    PartiallySignedTransaction psbt_copy{*m_psbt};
    if (!m_session->run(*m_wallet_task, [psbt = std::move(psbt_copy)](interfaces::Wallet& wallet) mutable -> SignResult {
        if (wallet.privateKeysDisabled()) {
            return {std::move(psbt), tr("This wallet cannot sign transactions because private keys are disabled.")};
        }
        size_t signed_inputs{0};
        const auto error = SignWithWallet(wallet, psbt, signed_inputs);
        QString status;
        if (error) {
            status = tr("Could not sign PSBT: %1").arg(PsbtErrorText(*error));
        } else if (auto verification = VerificationCopy(wallet, psbt); FinalizePSBT(verification)) {
            status = tr("PSBT signed. Transaction is ready for broadcast.");
        } else if (signed_inputs > 0) {
            status = tr("Signed %n input(s). More signatures are still required.", "", static_cast<int>(signed_inputs));
        } else {
            status = tr("This wallet could not add any signatures to the PSBT.");
        }
        return {std::move(psbt), std::move(status)};
    }, [this](SignResult out) {
        m_broadcast_tx.reset();
        m_psbt = std::make_unique<PartiallySignedTransaction>(std::move(out.psbt));
        refreshState(out.status);
    })) {
        setError(tr("Could not sign PSBT because the wallet is closing."));
    }
}

void PsbtQmlModel::broadcast()
{
    if (!m_psbt) {
        setError(tr("No PSBT is loaded."));
        return;
    }
    if (!m_node_session) {
        refreshState(tr("Cannot broadcast from this context because the node interface is unavailable."));
        return;
    }

    if (!m_broadcast_tx) {
        refreshState(tr("PSBT is not complete and cannot be broadcast."));
        return;
    }

    const CTransactionRef tx{m_broadcast_tx};
    const QPointer<PsbtQmlModel> guard{this};
    if (!m_node_session->post([tx, guard](interfaces::Node& node) {
        std::string error_string;
        const node::TransactionError error{node.broadcastTransaction(
            tx, node::DEFAULT_MAX_RAW_TX_FEE_RATE.GetFeePerK(), node::DEFAULT_MAX_RAW_TX_FEE_RATE, error_string)};
        QString status;
        if (error == node::TransactionError::OK) {
            status = tr("Transaction broadcast successfully. Transaction ID: %1").arg(QString::fromStdString(tx->GetHash().ToString()));
        } else {
            QString message{TransactionErrorText(error)};
            if (!error_string.empty()) {
                message += QStringLiteral(": ") + QString::fromStdString(error_string);
            }
            status = tr("Transaction broadcast failed: %1").arg(message);
        }
        guithread::PostToGui([guard, status = std::move(status)] {
            if (guard) guard->refreshState(status);
        });
    })) {
        refreshState(tr("Transaction broadcast failed because the node is shutting down."));
    }
}

void PsbtQmlModel::copyToClipboard()
{
    if (!m_psbt) {
        return;
    }
    QGuiApplication::clipboard()->setText(SerializePsbtBase64(*m_psbt));
    refreshState(tr("PSBT copied to clipboard."));
}

QString PsbtQmlModel::saveToFile(const QString& path)
{
    if (!m_psbt) {
        QString err{tr("No PSBT is loaded.")};
        refreshState(err);
        return err;
    }
    QString err{SavePsbtToFile(*m_psbt, path)};
    if (!err.isEmpty()) {
        refreshState(err);
        return err;
    }
    refreshState(tr("PSBT saved."));
    return QString{};
}

void PsbtQmlModel::refreshState(const QString& status_override)
{
    if (!m_psbt) {
        return;
    }

    if (!m_session || !m_wallet_task) {
        CMutableTransaction tx;
        const bool complete{FinalizeAndExtractPSBT(*m_psbt, tx)};
        m_error.clear();
        m_broadcast_tx = complete ? MakeTransactionRef(std::move(tx)) : nullptr;
        m_could_sign_inputs = 0;
        m_unsigned_inputs = static_cast<int>(CountPSBTUnsignedInputs(*m_psbt));
        m_can_sign = false;
        m_summary = BuildPsbtSummary(*m_psbt, nullptr);
        if (!status_override.isEmpty()) {
            m_status = status_override;
        } else if (complete) {
            m_status = tr("Transaction is fully signed and ready for broadcast.");
        } else {
            m_status = tr("No wallet is loaded. You can inspect, copy, or save this PSBT.");
        }
        Q_EMIT changed();
        return;
    }

    struct RefreshResult {
        PartiallySignedTransaction psbt;
        QString error{};
        QString status{};
        QStringList summary{};
        CTransactionRef broadcast_tx{};
        bool can_sign{false};
        int could_sign{0};
        int unsigned_inputs{0};
    };

    PartiallySignedTransaction psbt_copy{*m_psbt};
    // Coalesced best-effort PSBT analysis refresh; rejected only while closing.
    (void)m_session->run(*m_wallet_task, [psbt = std::move(psbt_copy), status_override](interfaces::Wallet& wallet) mutable -> RefreshResult {
        RefreshResult out{.psbt = std::move(psbt)};
        bool complete{FinalizePSBT(out.psbt)};
        size_t could_sign{0};
        std::optional<common::PSBTError> fill_error{
            wallet.fillPSBT({.sign = false, .bip32_derivs = true}, &could_sign, out.psbt, complete)};
        out.error = fill_error ? PsbtErrorText(*fill_error) : QString();
        auto verification = VerificationCopy(wallet, out.psbt);
        CMutableTransaction tx;
        complete = !fill_error && FinalizeAndExtractPSBT(verification, tx);
        if (complete) out.broadcast_tx = MakeTransactionRef(std::move(tx));
        out.could_sign = static_cast<int>(could_sign);
        out.unsigned_inputs = static_cast<int>(CountPSBTUnsignedInputs(verification));
        out.can_sign = !complete && !wallet.privateKeysDisabled() && could_sign > 0;
        out.summary = BuildPsbtSummary(verification, &wallet);
        if (!status_override.isEmpty()) {
            out.status = status_override;
        } else if (!out.error.isEmpty()) {
            out.status = out.error;
        } else if (complete) {
            out.status = tr("Transaction is fully signed and ready for broadcast.");
        } else if (wallet.privateKeysDisabled()) {
            out.status = tr("This wallet cannot sign transactions because private keys are disabled.");
        } else if (could_sign > 0) {
            out.status = tr("This wallet can sign %n input(s).", "", static_cast<int>(could_sign));
        } else {
            out.status = tr("This wallet does not have the right keys to sign this PSBT.");
        }
        return out;
    }, [this](RefreshResult out) {
        if (!m_psbt) return;
        m_psbt = std::make_unique<PartiallySignedTransaction>(std::move(out.psbt));
        m_error = std::move(out.error);
        m_broadcast_tx = std::move(out.broadcast_tx);
        m_could_sign_inputs = out.could_sign;
        m_unsigned_inputs = out.unsigned_inputs;
        m_can_sign = out.can_sign;
        m_summary = std::move(out.summary);
        m_status = std::move(out.status);
        Q_EMIT changed();
    });
}
