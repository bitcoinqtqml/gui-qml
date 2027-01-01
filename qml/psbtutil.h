// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_PSBTUTIL_H
#define BITCOIN_QML_PSBTUTIL_H

#include <common/messages.h>
#include <psbt.h>

#include <cstddef>
#include <optional>
#include <utility>

#include <QByteArray>
#include <QString>

namespace interfaces {
class Wallet;
} // namespace interfaces

namespace psbt {

PartiallySignedTransaction VerificationCopy(interfaces::Wallet& wallet, PartiallySignedTransaction psbt);
std::optional<common::PSBTError> SignWithWallet(interfaces::Wallet& wallet, PartiallySignedTransaction& psbt, size_t& signed_inputs);
QString LoadPsbtFromFile(const QString& path, PartiallySignedTransaction& psbt);
QByteArray SerializePsbtRaw(const PartiallySignedTransaction& psbt);
QString SavePsbtToFile(const PartiallySignedTransaction& psbt, const QString& path);
QString PsbtErrorText(common::PSBTError error);
bool IsMultisigPsbtInput(const PartiallySignedTransaction& psbt, std::size_t index);
// Returns (required, total) signers for a multisig PSBT input, or nullopt if not multisig.
std::optional<std::pair<int, int>> MultisigPsbtInputSigInfo(const PartiallySignedTransaction& psbt, std::size_t index);

} // namespace psbt

#endif // BITCOIN_QML_PSBTUTIL_H
