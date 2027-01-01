// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/psbtutil.h>

#include <qml/filepaths.h>

#include <common/messages.h>
#include <interfaces/wallet.h>
#include <node/psbt.h>
#include <psbt.h>
#include <script/script.h>
#include <script/solver.h>
#include <streams.h>
#include <util/result.h>
#include <util/translation.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QSaveFile>

namespace {

struct Tr {
    Q_DECLARE_TR_FUNCTIONS(PsbtUtil)
};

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

namespace psbt {

QString LoadPsbtFromFile(const QString& path, PartiallySignedTransaction& psbt)
{
    const QString local_path{FilePaths::LocalFilePath(path)};
    const QFileInfo info{local_path};
    if (info.exists() && !info.isFile()) {
        return Tr::tr("Could not open PSBT file: not a regular file.");
    }
    const auto too_large = [] { return Tr::tr("PSBT file must not exceed 100 MiB"); };
    if (info.exists() && info.size() > MAX_FILE_SIZE_PSBT) {
        return too_large();
    }
    QFile file(local_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return Tr::tr("Could not open PSBT file: %1").arg(file.errorString());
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
                return Tr::tr("Could not read PSBT file: %1").arg(file.errorString());
            }
            if (file.atEnd()) break;
            return Tr::tr("Could not read PSBT file: unexpected empty read.");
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
    return Tr::tr("Could not decode PSBT: %1").arg(QString::fromStdString(decode_error.translated));
}

QByteArray SerializePsbtRaw(const PartiallySignedTransaction& psbt)
{
    DataStream stream{};
    stream << psbt;
    const std::string raw{stream.str()};
    return QByteArray(raw.data(), static_cast<qsizetype>(raw.size()));
}

QString PsbtErrorText(common::PSBTError error)
{
    return QString::fromStdString(common::PSBTErrorString(error).translated);
}

QString SavePsbtToFile(const PartiallySignedTransaction& psbt, const QString& path)
{
    QSaveFile file(FilePaths::LocalFilePath(path));
    if (!file.open(QIODevice::WriteOnly)) {
        return Tr::tr("Could not save PSBT: %1").arg(file.errorString());
    }

    const QByteArray raw{SerializePsbtRaw(psbt)};
    if (file.write(raw) != raw.size()) {
        file.cancelWriting();
        return Tr::tr("Could not write the complete PSBT file.");
    }
    if (!file.commit()) {
        return Tr::tr("Could not save PSBT: %1").arg(file.errorString());
    }
    return {};
}

bool IsMultisigPsbtInput(const PartiallySignedTransaction& psbt, std::size_t index)
{
    return MultisigPsbtInputSigInfo(psbt, index).has_value();
}

std::optional<std::pair<int, int>> MultisigPsbtInputSigInfo(const PartiallySignedTransaction& psbt, std::size_t index)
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

PartiallySignedTransaction VerificationCopy(interfaces::Wallet& wallet, PartiallySignedTransaction psbt)
{
    for (auto& input : psbt.inputs) RecoverFinalizedParent(wallet, input);
    return psbt;
}

std::optional<common::PSBTError> SignWithWallet(interfaces::Wallet& wallet, PartiallySignedTransaction& psbt, size_t& signed_inputs)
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

} // namespace psbt
