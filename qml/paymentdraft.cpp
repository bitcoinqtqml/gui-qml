// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/paymentdraft.h>

#include <qml/bitcoinamount.h>
#include <qml/models/bitcoinaddress.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>

CAmount PaymentDraft::total() const
{
    CAmount total{0};
    for (const auto& recipient : recipients) total += recipient.amount;
    return total;
}

PaymentDraft PaymentDraft::Of(const SendRecipientsListModel& form, const SendRecipient* maximum)
{
    PaymentDraft draft;
    for (const auto* recipient : form.recipients()) {
        if (!recipient) continue;
        const bool is_maximum{maximum && recipient == maximum};
        if (is_maximum) draft.maximum_index = static_cast<int>(draft.recipients.size());
        draft.recipients.push_back({recipient->address()->address(), recipient->label(),
                                    is_maximum ? 0 : recipient->cAmount(), recipient->hasPaymentRequest()});
    }
    return draft;
}
