// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WALLETSPEND_H
#define BITCOIN_QML_WALLETSPEND_H

#include <sync.h>
#include <util/result.h>
#include <util/translation.h>
#include <wallet/spend.h>
#include <wallet/wallet.h>

#include <QString>

#include <vector>

namespace interfaces { class Wallet; }

// What the fee preview and the payment itself both ask of the wallet. All of
// it runs on the wallet's strand.

QString LocalizedString(const bilingual_str& value);
QString GetAddressLabelOnStrand(interfaces::Wallet& wallet, const QString& address);

//! Core picks a change type from the recipients, then Taproot, SegWit and the
//! default address type. A wallet that only watches nested SegWit or legacy
//! addresses may have no change descriptor of that type, so use one it has.
void ApplyChangeTypeFallback(interfaces::Wallet& wallet, const std::vector<wallet::CRecipient>& recipients,
                             wallet::CCoinControl& coin_control);
void ApplyRegtestStaticFeeOverride(interfaces::Wallet& wallet, wallet::CCoinControl& coin_control);

//! Use the same available input set for automatic sendall and sweep detection.
//! Clear manual selections because AvailableCoins otherwise omits those outputs.
std::vector<wallet::COutput> AvailableSendAllCoins(const wallet::CWallet& wallet, wallet::CCoinControl control)
    EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
bool TransactionSweepsAvailableFunds(interfaces::Wallet& wallet_interface, const CTransaction& tx, const wallet::CCoinControl& control);

//! Build the no-change transaction using the same rules as Core's sendall RPC.
//! Calling the RPC itself would also sign (including invoking external signers),
//! which must not happen while the user is editing the form or previewing fees.
util::Result<wallet::CreatedTransactionResult> CreateSendAllTransaction(
    interfaces::Wallet& wallet_interface,
    const std::vector<wallet::CRecipient>& recipients,
    const wallet::CCoinControl& control, int remainder_index, bool sign);

#endif // BITCOIN_QML_WALLETSPEND_H
