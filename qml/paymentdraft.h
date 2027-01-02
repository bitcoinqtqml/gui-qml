// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_PAYMENTDRAFT_H
#define BITCOIN_QML_PAYMENTDRAFT_H

#include <consensus/amount.h>
#include <primitives/transaction.h>

#include <QString>

#include <vector>

class SendRecipient;
class SendRecipientsListModel;

/** What the Send form says, as a value.
 *
 * The wallet prepares a payment from one, and the review is built from that
 * same one. The form can be edited while the wallet works, so it says whether
 * the prepared payment is still the one the user asked for. */
struct PaymentDraft {
    struct Recipient {
        QString address{}, label{};
        CAmount amount{0};
        bool payment_request{false};
        bool operator==(const Recipient&) const = default;
    };
    std::vector<Recipient> recipients{};
    //! The recipient that gets what is left, or -1. Its amount is 0 here: it
    //! follows the fee, so it is known only once the wallet has answered.
    int maximum_index{-1};
    //! Manual can mean no inputs yet. Only Automatic may choose others.
    enum class InputMode { Automatic, Manual };
    InputMode input_mode{InputMode::Automatic};
    std::vector<COutPoint> selected_coins{};
    //! Whether a custom fee rate is active; otherwise confirmation target applies.
    bool custom_fee_enabled{false};
    QString custom_fee_rate{};
    unsigned int target_blocks{0};

    bool operator==(const PaymentDraft&) const = default;

    CAmount total() const;
    //! The recipients of the form. The caller adds the coins and the fee.
    static PaymentDraft Of(const SendRecipientsListModel& form, const SendRecipient* maximum = nullptr);
};

#endif // BITCOIN_QML_PAYMENTDRAFT_H
