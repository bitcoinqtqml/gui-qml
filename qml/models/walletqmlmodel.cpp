
// Copyright (c) 2024-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletqmlmodel.h>
#include <qml/guithread.h>

#include <qml/bitcoinamount.h>
#include <qml/localeformat.h>
#include <qml/models/addresslistmodel.h>
#include <qml/models/paymentrequest.h>
#include <qml/models/receiverequestentry.h>
#include <qml/models/receiverequesthistorymodel.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>
#include <qml/models/signverifymessagemodel.h>
#include <qml/models/walletunlock.h>
#include <qml/models/transactionactivity.h>
#include <qml/util.h>
#include <qml/walletspend.h>

#include <consensus/amount.h>
#include <interfaces/chain.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <addresstype.h>
#include <outputtype.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <qml/bitcoinunits.h>
#include <script/solver.h>
#include <support/allocators/secure.h>
#include <univalue.h>
#include <util/log.h>
#include <util/result.h>
#include <util/rbf.h>
#include <util/threadnames.h>
#include <util/translation.h>
#include <wallet/coincontrol.h>
#include <wallet/fees.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/spend.h>
#include <wallet/types.h>
#include <wallet/wallet.h>

#include <QDateTime>
#include <QLocale>
#include <QMetaObject>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <tuple>
#include <variant>
#include <vector>

namespace {
constexpr unsigned int DEFAULT_STANDARD_FEE_TARGET{6};
constexpr int FEE_ESTIMATE_DEBOUNCE_MS{250};
constexpr unsigned int FEE_RATE_BASIS_VBYTES{1000};
constexpr std::array<unsigned int, 3> STANDARD_FEE_TARGETS{2, DEFAULT_STANDARD_FEE_TARGET, 10};
constexpr std::array<unsigned int, 7> CUSTOM_FEE_TARGETS{2, 3, 4, 6, 10, 25, 50};
const QRegularExpression CUSTOM_FEE_RATE_PATTERN{QStringLiteral(R"(^(?:[0-9]+(?:\.[0-9]{0,3})?|\.[0-9]{1,3})$)")};

struct TransactionNotification {
    QString title;
    QString body;
};

// Use one net wallet impact per transaction, even for multiple recipients.
// Keep addresses, labels, transaction IDs and payment messages off the desktop.
TransactionNotification FormatTransactionNotification(const interfaces::WalletTx& tx, int display_unit, const QString& wallet_name)
{
    const auto activity = TransactionActivity::fromWalletTx(tx);
    if (!activity || !activity->replaced_by_txid.isEmpty()) return {};

    using Type = TransactionActivity::Type;
    QString title;
    switch (activity->type) {
    case Type::Mined:
        //: Desktop notification for a new mining reward, which may still be immature.
        title = WalletQmlModel::tr("Mined transaction");
        break;
    case Type::Consolidation:
    case Type::Split:
    case Type::InternalTransfer:
        //: Desktop notification for a transfer between addresses in the same wallet.
        title = WalletQmlModel::tr("Internal transfer");
        break;
    case Type::Receive:
        //: Desktop notification for a new incoming wallet payment.
        title = WalletQmlModel::tr("Incoming transaction");
        break;
    case Type::Send:
        //: Desktop notification for a new outgoing wallet payment.
        title = WalletQmlModel::tr("Sent transaction");
        break;
    case Type::Multiple:
    case Type::Other:
        //: Desktop notification for a transaction with several or mixed wallet actions.
        title = WalletQmlModel::tr("New transaction");
        break;
    }

    const auto unit = QmlBitcoinUnits::fromDisplayUnit(display_unit);
    const auto impact = activity->walletImpact();
    const QLocale locale;
    QString body = QmlBitcoinUnits::formatForDisplay(unit, impact, true, locale) + " " + QmlBitcoinUnits::label(unit, impact);
    if (!wallet_name.isEmpty()) body += "\n" + wallet_name.simplified();
    body += "\n" + LocaleFormat::formatShortDateTime(QDateTime::fromSecsSinceEpoch(activity->timestamp));
    return {title, body};
}

struct ReceiveRequestPaymentScan {
    std::map<Txid, std::map<QString, CAmount>> payments;
    std::map<QString, CAmount> totals;
    std::map<QString, std::set<Txid>> txids_by_address;
    std::set<Txid> unconfirmed_txids;
    std::set<QString> observed_addresses;
    bool receiving_address_paid{false};
};

struct UnconfirmedReceiveRequestPaymentCheck {
    std::set<Txid> inactive;
    std::set<Txid> confirmed;
};

bool WriteAddressBookLabelOnStrand(interfaces::Wallet& wallet, const QString& address, const QString& label)
{
    if (address.isEmpty()) return false;
    const CTxDestination destination{DecodeDestination(address.toStdString())};
    if (!IsValidDestination(destination)) return false;
    wallet::AddressPurpose purpose{wallet::AddressPurpose::RECEIVE};
    if (!wallet.getAddress(destination, nullptr, &purpose)) return false;
    return wallet.setAddressBook(destination, label.toStdString(), purpose);
}

void SyncAddressBookLabelForRequestOnStrand(
    interfaces::Wallet& wallet,
    const QString& address,
    const QString& note,
    const std::optional<QString>& previous_note)
{
    // Address book labels are private. Never copy public payment metadata
    // into them, or fan a request's note out to other requests on the address.
    const bool note_edited = !previous_note.has_value() || note != *previous_note;
    const QString address_label = GetAddressLabelOnStrand(wallet, address);
    if (note_edited && note != address_label &&
        (!note.isEmpty() || (previous_note && address_label == *previous_note))) {
        WriteAddressBookLabelOnStrand(wallet, address, note);
    }
}

void PersistPaidRequestsOnStrand(interfaces::Wallet& wallet,
                                 std::vector<QmlRecentRequestEntry>& entries,
                                 const std::set<QString>& observed_addresses)
{
    for (auto& entry : entries) {
        if (entry.payment_received) continue;
        const QString addr = QString::fromStdString(entry.recipient.address);
        if (!observed_addresses.contains(addr)) continue;
        entry.payment_received = true;
        const auto destination = DecodeDestination(entry.recipient.address);
        // Keep the in-memory lock even if persistence fails.
        wallet.setAddressReceiveRequest(destination, QString::number(entry.id).toStdString(),
            ReceiveRequestHistoryModel::SerializeEntry(entry));
    }
}

std::map<QString, CAmount> ScanReceiveRequestTransaction(const interfaces::WalletTx& tx,
    interfaces::Wallet& wallet, const QSet<QString>& request_addresses, std::set<QString>& observed, bool& unconfirmed)
{
    std::map<QString, CAmount> received;
    unconfirmed = false;
    if (!tx.tx) return received;
    for (size_t i = 0; i < tx.tx->vout.size(); ++i) {
        const auto& output = tx.tx->vout[i];
        if (output.nValue <= 0 || i >= tx.txout_is_mine.size() || !tx.txout_is_mine[i]) continue;
        CTxDestination destination;
        if (!ExtractDestination(output.scriptPubKey, destination)) continue;
        const QString address = QString::fromStdString(EncodeDestination(destination));
        if (!request_addresses.contains(address)) continue;
        observed.insert(address);
        received[address] += output.nValue;
    }
    if (received.empty()) return received;

    interfaces::WalletTxStatus status{};
    std::vector<std::string> messages;
    std::vector<std::string> payment_requests;
    bool in_mempool{false};
    int num_blocks{0};
    wallet.getWalletTxDetails(tx.tx->GetHash(), status, messages, payment_requests, in_mempool, num_blocks);
    const bool replaced{tx.replaced_by_txid.has_value()};
    // The receiver's wallet has no replacement marker on the original tx.
    // An unconfirmed transaction that left the mempool must not add to the
    // received total, but its address remains locked against reuse.
    if (status.depth_in_main_chain < 0 || status.is_abandoned ||
        (status.depth_in_main_chain == 0 && (!in_mempool || replaced))) received.clear();
    else unconfirmed = status.depth_in_main_chain == 0;
    return received;
}

QString FormatFeeEstimate(CAmount amount)
{
    BitcoinAmount bitcoin_amount;
    bitcoin_amount.setSatoshi(amount);
    return bitcoin_amount.displayWithUnit();
}

bool AmountPlusFeeExceedsBalance(const CAmount amount, const CAmount fee, const CAmount balance)
{
    if (amount > balance) {
        return true;
    }
    return fee > balance - amount;
}

void ApplySelectedInputsPolicy(wallet::CCoinControl& coin_control, bool avoid_reuse = false)
{
    // Manually selected coins should be the only wallet inputs used.
    coin_control.m_allow_other_inputs = !coin_control.HasSelected();
    if (avoid_reuse) coin_control.m_avoid_address_reuse = true;
}

CAmount MinimumCustomFeeRatePerKvB(const WalletSession* session)
{
    return session ? session->minimumRelayFeePerKvB() : DEFAULT_MIN_RELAY_TX_FEE;
}

std::optional<CAmount> ParseCustomFeeRatePerKvB(const QString& custom_fee_rate, CAmount minimum_fee_rate_per_kvb)
{
    QString trimmed = custom_fee_rate.trimmed();
    if (QLocale().decimalPoint() == QLatin1String(",")) trimmed.replace(QLatin1Char(','), QLatin1Char('.'));
    if (trimmed.isEmpty() || !CUSTOM_FEE_RATE_PATTERN.match(trimmed).hasMatch()) {
        return std::nullopt;
    }

    const QStringList parts = trimmed.split('.');
    bool whole_ok{parts.at(0).isEmpty()};
    const CAmount whole_part{whole_ok ? 0 : parts.at(0).toLongLong(&whole_ok)};
    if (!whole_ok || whole_part < 0) {
        return std::nullopt;
    }

    QString fractional_part = parts.size() == 2 ? parts.at(1) : QString{};
    while (fractional_part.size() < 3) {
        fractional_part += QLatin1Char{'0'};
    }

    bool fractional_ok{false};
    const CAmount fractional_value{
        fractional_part.isEmpty() ? 0 : fractional_part.toLongLong(&fractional_ok)};
    if (!fractional_part.isEmpty() && (!fractional_ok || fractional_value < 0)) {
        return std::nullopt;
    }

    if (whole_part > (MAX_MONEY - fractional_value) / FEE_RATE_BASIS_VBYTES) {
        return std::nullopt;
    }
    const CAmount fee_rate_per_kvb = (whole_part * FEE_RATE_BASIS_VBYTES) + fractional_value;
    if (fee_rate_per_kvb < minimum_fee_rate_per_kvb || !MoneyRange(fee_rate_per_kvb)) {
        return std::nullopt;
    }

    return fee_rate_per_kvb;
}

std::optional<CTxDestination> PreviewChangeDestination(const OutputType change_type)
{
    const uint160 dummy_key_hash{};
    switch (change_type) {
    case OutputType::BECH32M:
        return WitnessV1Taproot{XOnlyPubKey::NUMS_H};
    case OutputType::BECH32:
        return WitnessV0KeyHash{dummy_key_hash};
    case OutputType::P2SH_SEGWIT:
        return ScriptHash{GetScriptForDestination(WitnessV0KeyHash{dummy_key_hash})};
    case OutputType::LEGACY:
        return PKHash{dummy_key_hash};
    case OutputType::UNKNOWN:
        return std::nullopt;
    }
    return std::nullopt;
}

void ApplyPreviewChangeDestination(wallet::CCoinControl& coin_control, const OutputType change_type)
{
    if (const auto destination = PreviewChangeDestination(change_type)) {
        coin_control.destChange = *destination;
    }
}

// A failed fixed-amount preview can still report the fee needed to spend
// selected inputs when even a transaction without change is unaffordable.
std::optional<SendFeePreview> EstimateInsufficientSelectedInputsFee(
    interfaces::Wallet& wallet_interface, const std::vector<wallet::CRecipient>& recipients,
    const wallet::CCoinControl& control)
{
    auto* wallet = wallet_interface.wallet();
    if (!wallet || !control.HasSelected() || control.m_allow_other_inputs) return std::nullopt;

    LOCK(wallet->cs_wallet);
    const wallet::MinimumFeeRateResult min_fee_rate_result{wallet::GetMinimumFeeRate(*wallet, control)};
    if (min_fee_rate_result.fee_rate.GetFeePerK() <= 0
        || (control.m_feerate && min_fee_rate_result.fee_rate > *control.m_feerate)
        || (min_fee_rate_result.fee_reason == FeeReason::FALLBACK && !wallet->m_allow_fallback_fee)) {
        return std::nullopt;
    }

    CMutableTransaction tx;
    tx.version = control.m_version;
    CAmount input_amount{0};
    const auto inputs = control.ListSelected();
    for (const auto& input : inputs) {
        const auto* source = wallet->GetWalletTx(input.hash);
        if (!source || input.n >= source->GetTx()->vout.size() || wallet->IsSpent(input)
            || !wallet->IsMine(source->GetTx()->vout[input.n])) {
            return std::nullopt;
        }
        input_amount += source->GetTx()->vout[input.n].nValue;
        tx.vin.emplace_back(input);
    }

    CAmount send_amount{0};
    for (const auto& recipient : recipients) {
        send_amount += recipient.nAmount;
        tx.vout.emplace_back(recipient.nAmount, GetScriptForDestination(recipient.dest));
    }
    const auto size = wallet::CalculateMaximumSignedTxSize(CTransaction(tx), wallet, &control);
    if (size.vsize < 0) return std::nullopt;
    const CAmount fee = min_fee_rate_result.fee_rate.GetFee(size.vsize)
        + wallet->chain().calculateCombinedBumpFee(inputs, min_fee_rate_result.fee_rate).value_or(0);
    if (!AmountPlusFeeExceedsBalance(send_amount, fee, input_amount)) return std::nullopt;
    return SendFeePreview{fee, static_cast<int>(inputs.size()), min_fee_rate_result.fee_rate.GetFeePerK(), std::nullopt, false};
}

std::optional<SendFeePreview> TryPreviewFee(interfaces::Wallet& wallet,
                                     const std::vector<wallet::CRecipient>& recipients,
                                     const wallet::CCoinControl& coin_control, int remainder_index = -1)
{
    const auto result = remainder_index >= 0
        ? CreateSendAllTransaction(wallet, recipients, coin_control, remainder_index, /*sign=*/false)
        : wallet.createTransaction(recipients, coin_control, /*sign=*/false, /*change_pos=*/std::nullopt);
    if (!result) {
        return remainder_index < 0
            ? EstimateInsufficientSelectedInputsFee(wallet, recipients, coin_control)
            : std::nullopt;
    }

    const CAmount rate = coin_control.m_feerate
        ? coin_control.m_feerate->GetFeePerK()
        : wallet.getMinimumFee(FEE_RATE_BASIS_VBYTES, coin_control, nullptr, nullptr);
    return SendFeePreview{result->fee, result->tx ? static_cast<int>(result->tx->vin.size()) : 0, rate,
        remainder_index >= 0 ? std::make_optional(result->tx->vout[remainder_index].nValue) : std::nullopt,
        result->tx && !result->change_pos && TransactionSweepsAvailableFunds(wallet, *result->tx, coin_control)};
}

wallet::CCoinControl NetworkTargetCoinControl(interfaces::Wallet& wallet, const wallet::CCoinControl& base_coin_control, const unsigned int target)
{
    wallet::CCoinControl coin_control{base_coin_control};
    coin_control.m_feerate.reset();
    coin_control.m_confirm_target = target;
    ApplyRegtestStaticFeeOverride(wallet, coin_control);
    return coin_control;
}

std::optional<SendFeePreview> EstimatePreviewFee(interfaces::Wallet& wallet,
                                          const std::vector<wallet::CRecipient>& recipients,
                                          const wallet::CCoinControl& target_coin_control,
                                          const OutputType preview_change_type,
                                          int remainder_index = -1)
{
    wallet::CCoinControl coin_control{target_coin_control};
    ApplySelectedInputsPolicy(coin_control);
    ApplyPreviewChangeDestination(coin_control, preview_change_type);

    return TryPreviewFee(wallet, recipients, coin_control, remainder_index);
}

bool NetworkFeeEstimateUnavailable(interfaces::Wallet& wallet, const wallet::CCoinControl& target_coin_control)
{
    if (target_coin_control.m_feerate) return false;

    FeeReason reason{FeeReason::FEE_RATE_ESTIMATOR};
    wallet.getMinimumFee(FEE_RATE_BASIS_VBYTES, target_coin_control, nullptr, &reason);
    const auto* raw_wallet = wallet.wallet();
    return reason == FeeReason::FALLBACK && raw_wallet && !raw_wallet->m_allow_fallback_fee;
}

std::optional<SendFeePreview> EstimateCustomPreviewFee(interfaces::Wallet& wallet,
                                                const std::vector<wallet::CRecipient>& recipients,
                                                const wallet::CCoinControl& base_coin_control,
                                                const OutputType preview_change_type,
                                                const CAmount fee_rate_per_kvb, int remainder_index = -1)
{
    wallet::CCoinControl coin_control{base_coin_control};
    ApplySelectedInputsPolicy(coin_control);
    coin_control.m_confirm_target.reset();
    coin_control.m_feerate = CFeeRate{fee_rate_per_kvb};
    // An explicit custom rate may be below the wallet's automatic minimum.
    coin_control.fOverrideFeeRate = true;
    ApplyPreviewChangeDestination(coin_control, preview_change_type);

    if (const auto fee = TryPreviewFee(wallet, recipients, coin_control, remainder_index)) {
        return fee;
    }

    return std::nullopt;
}

std::optional<std::vector<wallet::CRecipient>> CaptureDraftRecipients(const SendRecipientsListModel& recipients)
{
    std::vector<wallet::CRecipient> vec_send;
    vec_send.reserve(recipients.recipients().size());

    for (const auto* recipient : recipients.recipients()) {
        if (recipient == nullptr) {
            return std::nullopt;
        }

        const CTxDestination destination = DecodeDestination(recipient->address()->address().toStdString());
        if (!IsValidDestination(destination)) {
            return std::nullopt;
        }

        vec_send.push_back({destination, recipient->cAmount(), false});
    }

    if (vec_send.empty()) {
        return std::nullopt;
    }

    return vec_send;
}

std::optional<std::vector<wallet::CRecipient>> BuildRecipients(const SendRecipientsListModel& recipients, const SendRecipient* maximum_recipient = nullptr)
{
    for (const auto* recipient : recipients.recipients()) {
        if (recipient == nullptr || (recipient != maximum_recipient && !recipient->isValid())) {
            return std::nullopt;
        }
    }

    return CaptureDraftRecipients(recipients);
}

bool WalletUsesMultiKeyDescriptor(const wallet::CWallet& wallet)
{
    for (const auto* spk_man : wallet.GetActiveScriptPubKeyMans()) {
        const auto* descriptor_spk_man = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(spk_man);
        if (!descriptor_spk_man) {
            continue;
        }

        std::string descriptor;
        if (descriptor_spk_man->GetDescriptorString(descriptor, /*priv=*/false) &&
            descriptor.find("multi(") != std::string::npos) {
            return true;
        }
    }

    return false;
}

} // namespace

WalletQmlModel::WalletQmlModel(std::shared_ptr<WalletSession> session, WalletPreferences preferences, QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
    , m_preferences(std::move(preferences))
    , m_node_session(m_session ? m_session->nodeSession() : nullptr)
{
    m_receive_requests = new ReceiveRequestHistoryModel(this);
    m_receive_payment_poll_timer.setInterval(1000);
    connect(&m_receive_payment_poll_timer, &QTimer::timeout, this, &WalletQmlModel::pollUnconfirmedReceiveRequestPayments);
    initializeBackend();
    if (m_session) {
        reloadReceiveRequests();
    }
    m_address_list_model = new AddressListModel(this);
    m_security_model = new WalletSecurityModel(m_session, this);
    connect(m_security_model, &WalletSecurityModel::securityStateChanged, this, &WalletQmlModel::securityStateChanged);
    connect(m_security_model, &WalletSecurityModel::encryptFinished, this, &WalletQmlModel::encryptFinished);
    connect(m_security_model, &WalletSecurityModel::passphraseChangeFinished, this, &WalletQmlModel::passphraseChangeFinished);
    connect(m_security_model, &WalletSecurityModel::errorChanged, this, [this] {
        if (!m_security_model->error().isEmpty()) setSettingsError(m_security_model->error());
    });
    m_backup_model = new WalletBackupModel(m_session, this);
    connect(m_backup_model, &WalletBackupModel::errorChanged, this, [this] {
        if (!m_backup_model->error().isEmpty()) setSettingsError(m_backup_model->error());
    });
    m_descriptors_model = new WalletDescriptorsModel(m_session, this);
    m_bump_transaction_model = new BumpTransactionModel(m_session, this);
    m_bump_transaction_model->setSecurityStateChangedFn([this]() { refreshSecurityState(); });
    m_coins_list_model = new CoinsListModel(this);
    m_send_recipients = new SendRecipientsListModel(this);
    connect(m_send_recipients, &SendRecipientsListModel::listCleared,
            this, [this] { setMaximumRecipient(nullptr); });
    connect(m_send_recipients, &SendRecipientsListModel::totalAmountChanged,
            this, &WalletQmlModel::sendAmountExhaustsBalanceChanged);
    connect(m_send_recipients, &SendRecipientsListModel::validationChanged,
            this, &WalletQmlModel::sendAmountExhaustsBalanceChanged);
    m_sign_verify_message_model = new SignVerifyMessageModel(m_session, this);
    m_sign_verify_message_model->setSecurityStateChangedFn([this]() { refreshSecurityState(); });
    m_current_payment_request = new PaymentRequest(this);
    m_receiving_address = new PaymentRequest(this);
    m_receive_address_model = new ReceiveAddressModel(
        m_session,
        m_preferences,
        m_receiving_address,
        m_current_payment_request,
        [this]() { refreshSecurityState(); },
        this);
    connect(m_receive_address_model, &ReceiveAddressModel::finished,
            this, &WalletQmlModel::receivingAddressFinished);
    connect(m_receive_address_model, &ReceiveAddressModel::availableAddressTypesChanged,
            this, &WalletQmlModel::availableReceiveAddressTypesChanged);
    m_detail_payment_request = new PaymentRequest(this);
    m_payment = new WalletPayment(m_session, m_node_session, this);
    connect(m_payment, &WalletPayment::draftPrepared, this, &WalletQmlModel::applyPreparedPayment);
    connect(m_payment, &WalletPayment::draftSent, this, &WalletQmlModel::clearSentDraft);
    connect(m_payment, &WalletPayment::editDraftReady, this, &WalletQmlModel::applyEditablePsbtDraft);
    connect(m_payment, &WalletPayment::securityStateChanged, this, &WalletQmlModel::refreshSecurityState);
    connect(m_send_recipients, &SendRecipientsListModel::listCleared, this, [this] {
        if (m_payment) m_payment->clearSavedPsbtDraft();
        resetDraftFeeOverrides();
    });
    initializeFeeEstimator();
    if (m_session) {
        refreshSecurityState();
        subscribeToWalletSignals();
    }
}

WalletQmlModel::WalletQmlModel(QObject* parent)
    : WalletQmlModel(std::shared_ptr<WalletSession>{}, {}, parent)
{
}

WalletQmlModel::~WalletQmlModel()
{
    beginShutdown();
    if (m_fee_estimation_timer) {
        m_fee_estimation_timer->stop();
    }
    delete m_payment;
    delete m_transaction_activity_model;
    delete m_address_list_model;
    delete m_coins_list_model;
    delete m_send_recipients;
    delete m_sign_verify_message_model;
    delete m_receive_address_model;
    delete m_current_payment_request;
    delete m_detail_payment_request;
    delete m_receive_requests;
}

TransactionActivityModel* WalletQmlModel::transactionActivityModel()
{
    // Instantiate when the activity screen first asks for it.
    if (!m_transaction_activity_model) m_transaction_activity_model = new TransactionActivityModel(this);
    return m_transaction_activity_model;
}

void WalletQmlModel::setNodeSession(NodeSession* node_session)
{
    m_node_session = node_session;
    if (m_node_session && m_session) {
        const QPointer<WalletQmlModel> guard{this};
        m_node_session->post([guard](interfaces::Node& node) {
            const CFeeRate fee = node.getDustRelayFee();
            guithread::PostToGui([guard, fee] {
                if (guard) guard->m_dust_relay_fee = fee;
            });
        });
    }
    if (m_payment) m_payment->setNodeSession(m_node_session);
}

void WalletQmlModel::initializeBackend()
{
    if (m_session) {
        m_dust_relay_fee = m_session->dustRelayFee();
        m_cached_balance = m_session->initialBalance();
        m_cached_available_balance = m_session->initialAvailableBalance();
        m_balance_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::Coalesce);
        m_fee_estimate_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::CancelPrevious);
        m_receive_reload_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::Coalesce);
    }
}

void WalletQmlModel::refreshBalance()
{
    if (m_stopping || !m_session || !m_balance_task) return;
    const bool has_selected = m_coin_control.HasSelected();
    const bool avoid_reuse = m_session->avoidReuse();
    wallet::CCoinControl selected_control{m_coin_control};
    ApplySelectedInputsPolicy(selected_control, avoid_reuse);
    const quint64 selected_revision = m_selected_balance_revision;

    struct BalanceSnapshot {
        CAmount balance{0};
        CAmount available_balance{0};
        std::optional<CAmount> selected_available_balance;
    };

    m_session->run(*m_balance_task, [has_selected, selected_control](interfaces::Wallet& wallet) -> BalanceSnapshot {
        BalanceSnapshot snap;
        snap.balance = wallet.getBalance();
        snap.available_balance = wallet.getAvailableBalance(wallet::CCoinControl{});
        if (has_selected) {
            snap.selected_available_balance = wallet.getAvailableBalance(selected_control);
        }
        return snap;
    }, [this, selected_revision](BalanceSnapshot snap) {
        if (m_stopping) return;
        const bool balances_changed = (m_cached_balance != snap.balance || m_cached_available_balance != snap.available_balance);
        bool selected_changed{false};
        if (selected_revision == m_selected_balance_revision && snap.selected_available_balance.has_value()) {
            selected_changed = (m_cached_selected_available_balance != snap.selected_available_balance);
            m_cached_selected_available_balance = snap.selected_available_balance;
        }
        if (balances_changed) {
            m_cached_balance = snap.balance;
            m_cached_available_balance = snap.available_balance;
            Q_EMIT balanceChanged();
        }
        if (balances_changed || selected_changed) {
            Q_EMIT sendAmountExhaustsBalanceChanged();
            if (m_maximum_recipient && m_maximum_recipient->address()->address().isEmpty()) {
                CAmount remainder = availableBalanceForCurrentControl();
                for (const auto* recipient : m_send_recipients->recipients()) {
                    if (recipient != m_maximum_recipient) remainder -= recipient->cAmount();
                }
                QScopedValueRollback<bool> updating{m_updating_maximum, true};
                m_maximum_recipient->amount()->setSatoshi(std::max(CAmount{0}, remainder));
            }
        }
    });
}

void WalletQmlModel::refreshSelectedBalance()
{
    if (m_stopping || !m_session) return;
    const quint64 revision = ++m_selected_balance_revision;
    const bool has_selected = m_coin_control.HasSelected();
    wallet::CCoinControl coin_control{m_coin_control};
    ApplySelectedInputsPolicy(coin_control, m_session->avoidReuse());
    if (!has_selected) {
        m_cached_selected_available_balance.reset();
    }
    const QPointer<WalletQmlModel> guard{this};
    m_session->post([guard, revision, has_selected, coin_control](interfaces::Wallet& wallet) {
        const CAmount available = wallet.getAvailableBalance(coin_control);
        guithread::PostToGui([guard, revision, has_selected, available] {
            if (!guard || guard->m_stopping || revision != guard->m_selected_balance_revision) return;
            bool changed{false};
            if (has_selected) {
                changed = (guard->m_cached_selected_available_balance != available);
                guard->m_cached_selected_available_balance = available;
            } else {
                changed = (guard->m_cached_available_balance != available);
                guard->m_cached_available_balance = available;
            }
            if (changed) {
                Q_EMIT guard->sendAmountExhaustsBalanceChanged();
                if (guard->m_maximum_recipient && guard->m_maximum_recipient->address()->address().isEmpty()) {
                    CAmount remainder = available;
                    for (const auto* recipient : guard->m_send_recipients->recipients()) {
                        if (recipient != guard->m_maximum_recipient) remainder -= recipient->cAmount();
                    }
                    QScopedValueRollback<bool> updating{guard->m_updating_maximum, true};
                    guard->m_maximum_recipient->amount()->setSatoshi(std::max(CAmount{0}, remainder));
                }
            }
        });
    });
}

CAmount WalletQmlModel::availableBalanceForCurrentControl() const
{
    if (!m_coin_control.HasSelected()) {
        return m_cached_available_balance;
    }
    if (m_cached_selected_available_balance.has_value()) {
        return *m_cached_selected_available_balance;
    }
    return m_coins_list_model ? m_coins_list_model->totalSelectedSatoshi() : 0;
}

void WalletQmlModel::beginShutdown(bool remove_wallet)
{
    if (m_stopping) return;
    m_stopping = true;
    const bool was_available{available()};
    m_unload_requested->store(true);
    if (m_receive_address_model) m_receive_address_model->stop();
    m_preferences.beginShutdown();
    clearPendingRebroadcasts();
    clearRebroadcastFeedback();
    if (m_payment) m_payment->stop();
    if (was_available) Q_EMIT availableChanged();
    m_receive_payment_poll_timer.stop();
    if (m_transaction_activity_model) m_transaction_activity_model->stop();
    if (m_address_list_model) m_address_list_model->stop();
    if (m_coins_list_model) m_coins_list_model->stop();
    if (m_fee_estimation_timer) m_fee_estimation_timer->stop();
    if (m_balance_task) m_balance_task->stop();
    if (m_fee_estimate_task) m_fee_estimate_task->stop();
    if (m_receive_reload_task) m_receive_reload_task->stop();
    if (m_bump_transaction_model) m_bump_transaction_model->detachWallet();
    if (m_security_model) m_security_model->stop();
    if (m_backup_model) m_backup_model->stop();
    if (m_descriptors_model) m_descriptors_model->stop();
    m_sign_verify_message_model->detachWallet();
    m_sign_verify_message_model->setSecurityStateChangedFn({});
    const QPointer<WalletQmlModel> guard{this};
    auto finish = [guard] {
        if (!guard) return;
        guard->m_preferences.drain([guard] {
            if (guard) Q_EMIT guard->shutdownFinished();
        });
    };
    if (m_session) {
        disconnect(m_session.get(), nullptr, this, nullptr);
        auto session = m_session;
        session->close(remove_wallet, std::move(finish));
    } else {
        finish();
    }
}

void WalletQmlModel::initializeFeeEstimator()
{
    m_fee_estimation_timer = new QTimer(this);
    m_fee_estimation_timer->setSingleShot(true);
    m_fee_estimation_timer->setInterval(FEE_ESTIMATE_DEBOUNCE_MS);
    connect(m_fee_estimation_timer, &QTimer::timeout, this, &WalletQmlModel::requestFeeEstimatesNow);
}

QString WalletQmlModel::balance() const
{
    if (!m_session) {
        return "0";
    }
    return QmlBitcoinUnits::formatForDisplay(QmlBitcoinUnits::fromDisplayUnit(m_display_unit), m_cached_balance);
}

qint64 WalletQmlModel::balanceSatoshi() const
{
    if (!m_session) {
        return 0;
    }
    return m_cached_balance;
}

QString WalletQmlModel::estimatedFee() const
{
    if (m_custom_fee_enabled) {
        return customFeeRateValid() && m_custom_fee_estimate.has_value()
            ? FormatFeeEstimate(m_custom_fee_estimate->fee)
            : QString{};
    }
    return estimatedFeeForTarget(feeTargetBlocks());
}

std::optional<SendFeePreview> WalletQmlModel::selectedFeePreview() const
{
    if (m_custom_fee_enabled) return customFeeRateValid() ? m_custom_fee_estimate : std::nullopt;
    const auto it = m_fee_estimates.constFind(feeTargetBlocks());
    return it == m_fee_estimates.constEnd() ? std::nullopt : std::make_optional(it.value());
}

std::optional<CAmount> WalletQmlModel::selectedFeeEstimate() const
{
    const auto preview = selectedFeePreview();
    return preview ? std::make_optional(preview->fee) : std::nullopt;
}

qint64 WalletQmlModel::estimatedFeeSatoshi() const
{
    return selectedFeeEstimate().value_or(-1);
}

QString WalletQmlModel::estimatedFeeRate() const
{
    const auto preview = selectedFeePreview();
    return preview && preview->rate_per_kvb > 0
        ? QString::number(preview->rate_per_kvb / 1000.0, 'f', 3).remove(QRegularExpression("0+$")).remove(QRegularExpression("\\.$"))
        : QString{};
}

int WalletQmlModel::estimatedInputCount() const
{
    const auto preview = selectedFeePreview();
    return preview ? preview->inputs : 0;
}

qint64 WalletQmlModel::sendTotalSatoshi() const
{
    if (!m_send_recipients) return 0;
    const auto fee = selectedFeeEstimate();
    return m_send_recipients->totalAmountSatoshi()
        + (fee ? *fee : 0);
}

qint64 WalletQmlModel::availableSendBalanceSatoshi() const
{
    return m_session ? m_cached_available_balance : 0;
}

bool WalletQmlModel::sendDraftSweepsWallet() const
{
    return m_send_draft_sweeps_wallet;
}

void WalletQmlModel::notifyFeePreviewChanged()
{
    const auto preview = selectedFeePreview();
    const bool sweeps = preview && preview->sweeps_wallet;
    const bool sweeps_changed = (m_send_draft_sweeps_wallet != sweeps);
    m_send_draft_sweeps_wallet = sweeps;
    Q_EMIT estimatedFeeChanged();
    Q_EMIT sendAmountExhaustsBalanceChanged();
    if (sweeps_changed) {
        Q_EMIT sendDraftSweepsWalletChanged();
    }
}

void WalletQmlModel::useMaximum()
{
    if (!m_session || !m_send_recipients || !m_send_recipients->currentRecipient()) return;
    setMaximumRecipient(m_send_recipients->currentRecipient());
    refreshBalance();
    scheduleFeeEstimates();
}

void WalletQmlModel::clearMaximum()
{
    setMaximumRecipient(nullptr);
}

void WalletQmlModel::setMaximumRecipient(SendRecipient* recipient)
{
    if (m_maximum_recipient == recipient) return;
    QObject::disconnect(m_maximum_amount_connection);
    QObject::disconnect(m_maximum_recipient_destroyed_connection);
    m_maximum_recipient = recipient;
    if (recipient) {
        m_maximum_amount_connection = connect(recipient->amount(), &BitcoinAmount::amountChanged, this, [this] {
            // Editing the prefilled amount switches back to a fixed-amount payment.
            if (!m_updating_maximum) setMaximumRecipient(nullptr);
        });
        m_maximum_recipient_destroyed_connection = connect(recipient, &QObject::destroyed, this, [this] {
            m_maximum_recipient.clear();
            Q_EMIT maximumRecipientChanged();
        });
    }
    Q_EMIT maximumRecipientChanged();
}

void WalletQmlModel::updateMaximumAmount()
{
    const auto preview = selectedFeePreview();
    if (!m_maximum_recipient || !preview || !preview->maximum_amount) return;
    QScopedValueRollback<bool> updating{m_updating_maximum, true};
    m_maximum_recipient->amount()->setSatoshi(*preview->maximum_amount);
}

void WalletQmlModel::setCustomFeeTarget(unsigned int target)
{
    if (!m_session || target < 1 || target > 1008) return;
    const wallet::CCoinControl base_coin_control{m_coin_control};
    setCustomFeeEnabled(true);
    // Explicit slider selection takes precedence over an inferred target when
    // several targets currently have the same estimated fee rate.
    setFeeTargetBlocks(target);

    const quint64 lookup_id = ++m_custom_fee_lookup_id;
    const QPointer<WalletQmlModel> guard{this};
    m_session->post([guard, lookup_id, base_coin_control, target](interfaces::Wallet& wallet) {
        const wallet::CCoinControl control{NetworkTargetCoinControl(wallet, base_coin_control, target)};
        const CAmount rate = control.m_feerate ? control.m_feerate->GetFeePerK()
            : wallet.getMinimumFee(FEE_RATE_BASIS_VBYTES, control, nullptr, nullptr);
        guithread::PostToGui([guard, lookup_id, rate] {
            if (!guard || guard->m_stopping || lookup_id != guard->m_custom_fee_lookup_id) return;
            // Without an estimate, preserve a manually entered rate, but clear a
            // previous automatic suggestion so the slider does not pair a new
            // target with an unrelated old estimate.
            if (rate <= 0 && !guard->m_custom_fee_rate_auto_suggested) return;
            const bool was_valid = guard->customFeeRateValid();
            const QString formatted = rate > 0 ? QString::number(rate / 1000.0, 'f', 3) : QString{};
            guard->m_custom_fee_rate_auto_suggested = rate > 0;
            if (guard->m_custom_fee_rate != formatted) {
                guard->m_custom_fee_rate = formatted;
                guard->m_custom_fee_estimate.reset();
                Q_EMIT guard->customFeeRateChanged();
                if (was_valid != guard->customFeeRateValid()) Q_EMIT guard->customFeeRateValidChanged();
                guard->notifyFeePreviewChanged();
                guard->scheduleFeeEstimates();
            }
        });
    });
}

CFeeRate WalletQmlModel::dustRelayFee() const
{
    return m_dust_relay_fee;
}

bool WalletQmlModel::sendAmountExhaustsBalance() const
{
    if (!m_session || !m_send_recipients || !m_send_recipients->allValid()) {
        return false;
    }

    const CAmount balance{availableBalanceForCurrentControl()};
    const CAmount total_amount{m_send_recipients->totalAmountSatoshi()};
    if (total_amount > balance) {
        return true;
    }
    if (const auto fee = selectedFeeEstimate()) {
        return AmountPlusFeeExceedsBalance(total_amount, *fee, balance);
    }

    // Without an estimate, a fixed-amount send cannot safely spend the full
    // balance because prepareTransaction() will still need to add a fee.
    return total_amount >= balance;
}

bool WalletQmlModel::feeEstimationUnavailable() const
{
    return m_unavailable_fee_targets.contains(feeTargetBlocks());
}

bool WalletQmlModel::customFeeRateValid() const
{
    return ParseCustomFeeRatePerKvB(m_custom_fee_rate, MinimumCustomFeeRatePerKvB(m_session.get())).has_value();
}

double WalletQmlModel::minimumCustomFeeRate() const
{
    return static_cast<double>(MinimumCustomFeeRatePerKvB(m_session.get())) / FEE_RATE_BASIS_VBYTES;
}

QString WalletQmlModel::estimatedFeeForTarget(const unsigned int target_blocks) const
{
    const auto estimate = m_fee_estimates.constFind(target_blocks);
    if (estimate != m_fee_estimates.constEnd()) {
        return FormatFeeEstimate(estimate.value().fee);
    }

    return {};
}

int WalletQmlModel::feeTargetIndex(const unsigned int target_blocks) const
{
    for (size_t i = 0; i < STANDARD_FEE_TARGETS.size(); ++i) {
        if (STANDARD_FEE_TARGETS[i] == target_blocks) {
            return static_cast<int>(i);
        }
    }

    return 1;
}

QString WalletQmlModel::name() const
{
    return m_session ? m_session->walletName() : QString();
}

QString WalletQmlModel::displayName() const
{
    if (!m_display_name.isEmpty()) {
        return m_display_name;
    }
    return name();
}

void WalletQmlModel::setDisplayName(const QString& display_name)
{
    if (m_display_name != display_name) {
        m_display_name = display_name;
        Q_EMIT displayNameChanged();
    }
}

QString WalletQmlModel::keyScheme() const
{
    if (!m_session) {
        return {};
    }
    return keySchemeDisplayText(keySchemeKind());
}

WalletQmlModel::KeyScheme WalletQmlModel::keySchemeKind() const
{
    if (!m_session) {
        return KeyScheme::SingleKey;
    }
    if (m_session->isExternalSignerKeyScheme()) {
        return KeyScheme::ExternalSigner;
    }
    if (m_session->privateKeysDisabled()) {
        return KeyScheme::WatchOnly;
    }
    if (m_session->isMultiKey()) {
        return KeyScheme::MultiKey;
    }
    return KeyScheme::SingleKey;
}

WalletQmlModel::KeyScheme WalletQmlModel::keySchemeForWallet(interfaces::Wallet& wallet)
{
    const wallet::CWallet* raw_wallet = wallet.wallet();
    if (raw_wallet) {
        LOCK(raw_wallet->cs_wallet);
        if (raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_EXTERNAL_SIGNER)) {
            return KeyScheme::ExternalSigner;
        }
        if (raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
            return KeyScheme::WatchOnly;
        }
        if (WalletUsesMultiKeyDescriptor(*raw_wallet)) {
            return KeyScheme::MultiKey;
        }
        return KeyScheme::SingleKey;
    }
    if (wallet.privateKeysDisabled()) {
        return KeyScheme::WatchOnly;
    }
    return KeyScheme::SingleKey;
}

QString WalletQmlModel::keySchemeDisplayText(KeyScheme scheme)
{
    switch (scheme) {
    case KeyScheme::WatchOnly:
        return tr("Watch-only");
    case KeyScheme::MultiKey:
        return tr("Multi-key");
    case KeyScheme::ExternalSigner:
        return tr("External signer");
    case KeyScheme::SingleKey:
        return tr("Single-key");
    } // no default case, so the compiler can warn about missing cases
    return tr("Single-key");
}

QString WalletQmlModel::privateKeysStatus() const
{
    if (!m_session) {
        return {};
    }
    return m_session->privateKeysDisabled() ? tr("Disabled") : tr("Enabled");
}

QString WalletQmlModel::externalSignerStatus() const
{
    if (!m_session) {
        return {};
    }
    return m_session->hasExternalSigner() ? tr("Enabled") : tr("None");
}

bool WalletQmlModel::canManagePassphrase() const
{
    return m_session && !m_session->privateKeysDisabled();
}

bool WalletQmlModel::encryptWallet(const QString& passphrase)
{
    clearSettingsError();
    if (!m_session || !m_security_model) {
        setSettingsError(tr("No wallet is selected."));
        return false;
    }
    if (!available()) {
        setSettingsError(tr("This wallet is closing."));
        return false;
    }
    if (passphrase.isEmpty()) {
        setSettingsError(tr("Enter a new wallet password."));
        return false;
    }
    return m_security_model->encryptWallet(passphrase);
}

bool WalletQmlModel::changeWalletPassphrase(const QString& old_passphrase, const QString& new_passphrase)
{
    clearSettingsError();
    if (!m_session || !m_security_model) {
        setSettingsError(tr("No wallet is selected."));
        return false;
    }
    if (!available()) {
        setSettingsError(tr("This wallet is closing."));
        return false;
    }
    if (old_passphrase.isEmpty()) {
        setSettingsError(tr("Enter the current wallet password."));
        return false;
    }
    if (new_passphrase.isEmpty()) {
        setSettingsError(tr("Enter a new wallet password."));
        return false;
    }
    return m_security_model->changeWalletPassphrase(old_passphrase, new_passphrase);
}

bool WalletQmlModel::backupWallet(const QString& path)
{
    clearSettingsError();
    if (!m_session || !m_backup_model) {
        setSettingsError(tr("No wallet is selected."));
        return false;
    }
    if (!available()) {
        setSettingsError(tr("This wallet is closing."));
        return false;
    }
    if (path.trimmed().isEmpty()) {
        setSettingsError(tr("Choose a location for the wallet backup."));
        return false;
    }
    // A backup restored elsewhere loses the state that finishes the import.
    // An import that can't finish by itself may be backed up as it is.
    if (m_history_recovery == QStringLiteral("running")) {
        setSettingsError(tr("This wallet's import hasn't finished, so a backup could be missing older transactions. Back it up once the import is done."));
        return false;
    }
    return m_backup_model->backupWallet(path);
}

bool WalletQmlModel::newAddressesPaused() const
{
    // An incomplete import has no rescan to wait for.
    return m_history_recovery == QStringLiteral("running") || m_history_recovery == QStringLiteral("failed");
}

void WalletQmlModel::setHistoryRecovery(const QString& state, int progress)
{
    if (m_history_recovery == state && m_history_recovery_progress == progress) return;
    m_history_recovery = state;
    m_history_recovery_progress = progress;
    if (m_backup_model) {
        m_backup_model->setHistoryRecoveryRunning(m_history_recovery == QStringLiteral("running"));
    }
    if (m_receive_address_model) {
        m_receive_address_model->setPaused(newAddressesPaused());
    }
    Q_EMIT historyRecoveryChanged();
}

void WalletQmlModel::clearSettingsError()
{
    setSettingsError(QString());
}

QVariantList WalletQmlModel::availableReceiveAddressTypes() const
{
    return m_receive_address_model ? m_receive_address_model->availableAddressTypes() : QVariantList{};
}

void WalletQmlModel::setSupportedReceiveAddressTypes(std::vector<OutputType> types)
{
    if (m_receive_address_model) {
        m_receive_address_model->setSupportedAddressTypes(std::move(types));
    }
}

QString WalletQmlModel::defaultReceiveAddressType() const
{
    return m_receive_address_model ? m_receive_address_model->defaultAddressType() : QString{};
}

void WalletQmlModel::setDefaultReceiveAddressType(const QString& address_type)
{
    if (m_stopping || !m_receive_address_model) return;
    m_receive_address_model->setDefaultAddressType(address_type);
}

QString WalletQmlModel::receiveAddressTypeLabel(const QString& address_type) const
{
    return m_receive_address_model ? m_receive_address_model->addressTypeLabel(address_type) : QString{};
}

bool WalletQmlModel::setCurrentPaymentRequestAddress(QString address)
{
    if (m_stopping || !m_session || !m_current_payment_request || address.isEmpty()) {
        return false;
    }

    const CTxDestination destination{DecodeDestination(address.toStdString())};
    if (!IsValidDestination(destination)) {
        return false;
    }

    // A request already saved for this address is loaded for editing, not
    // duplicated: reopening the action on such an address means changing
    // the saved request, and silently minting a second request for the
    // same address multiplies rows that all describe one ask.
    if (m_receive_requests) {
        const QVariantList existing = m_receive_requests->matchingEntriesForAddress(address);
        if (!existing.isEmpty()) {
            const QString request_id = existing.first().toMap().value(QStringLiteral("requestId")).toString();
            if (!loadPaymentRequest(request_id)) {
                return false;
            }
            m_current_payment_request->setIsEditing(true);
            return true;
        }
    }

    // An address that has received a payment is not offered for a new
    // request. Refuse it here too: the Receive page would otherwise
    // replace it with a fresh address without telling the user.
    const QString canonical{QString::fromStdString(EncodeDestination(destination))};
    if (m_address_list_model && m_address_list_model->entryForAddress(canonical).value(QStringLiteral("isUsed")).toBool()) {
        return false;
    }

    if (m_receive_address_model) m_receive_address_model->setSuppressEvaluation(true);
    m_current_payment_request->clear();
    m_current_payment_request->setDestination(destination);
    // The explicit Receive action in Addresses must keep the chosen address.
    if (m_receive_address_model) {
        m_receive_address_model->setPickedAddress(destination);
        m_receive_address_model->setSuppressEvaluation(false);
    }

    const QPointer<WalletQmlModel> guard{this};
    m_session->post([address, guard](interfaces::Wallet& wallet) {
        const QString label = GetAddressLabelOnStrand(wallet, address);
        if (label.isEmpty()) return;
        guithread::PostToGui([guard, address, label] {
            if (!guard || guard->m_stopping || !guard->m_current_payment_request) return;
            if (guard->m_current_payment_request->id().isEmpty() &&
                guard->m_current_payment_request->address() == address &&
                guard->m_current_payment_request->noteSelf().isEmpty()) {
                guard->m_current_payment_request->setNoteSelf(label);
            }
        });
    });
    return true;
}

bool WalletQmlModel::ensureReceivingAddress(bool next, const QString& address_type)
{
    return m_receive_address_model && m_receive_address_model->ensureAddress(next, address_type);
}

bool WalletQmlModel::ensureReceivingAddressWithPassphrase(const QString& passphrase, bool next, const QString& address_type)
{
    return m_receive_address_model && m_receive_address_model->ensureAddressWithPassphrase(passphrase, next, address_type);
}

bool WalletQmlModel::commitReceivingPaymentRequest()
{
    return commitPaymentRequestInternal(std::nullopt, /*from_receiving=*/true);
}

bool WalletQmlModel::commitPaymentRequest()
{
    return commitPaymentRequestInternal(std::nullopt, /*from_receiving=*/false);
}

bool WalletQmlModel::commitPaymentRequestWithPassphrase(const QString& passphrase)
{
    return commitPaymentRequestInternal(
        std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)},
        /*from_receiving=*/false);
}

bool WalletQmlModel::commitPaymentRequestInternal(std::optional<SecureString> passphrase, bool from_receiving)
{
    auto clear_pass = [&] {
        if (passphrase.has_value()) {
            QmlUtil::ClearSecureString(*passphrase);
            passphrase.reset();
        }
    };
    if (!available() || !m_session || !m_current_payment_request || newAddressesPaused()) {
        clear_pass();
        return false;
    }
    if (!MoneyRange(m_current_payment_request->amount()->satoshi())) {
        clear_pass();
        return false;
    }
    if (from_receiving) {
        if (!m_receiving_address || !m_current_payment_request->id().isEmpty() ||
            m_receiving_address->address().isEmpty() || m_receiving_address->paymentReceived()) {
            clear_pass();
            return false;
        }
    }

    const bool is_update = !m_current_payment_request->id().isEmpty();
    if (is_update && (receiveRequestReconciliationPending() || hasPendingTransactionNotifications())) {
        clear_pass();
        return false;
    }

    const QString request_id_text = is_update
        ? m_current_payment_request->id()
        : QString::number(nextPaymentRequestId());
    bool parse_ok{false};
    const int64_t request_id{request_id_text.toLongLong(&parse_ok)};
    if (!parse_ok || request_id <= 0) {
        clear_pass();
        return false;
    }

    std::optional<QString> previous_note;
    bool existing_payment_received{false};
    QDateTime entry_date = is_update ? m_current_payment_request->created() : QDateTime::currentDateTime();
    if (is_update) {
        if (!m_receive_requests) {
            clear_pass();
            return false;
        }
        const auto existing = m_receive_requests->entryById(request_id_text);
        if (!existing || m_current_payment_request->address().toStdString() != existing->recipient.address) {
            clear_pass();
            return false;
        }
        previous_note = QString::fromStdString(existing->recipient.noteSelf);
        existing_payment_received = existing->payment_received;
        if (existing->payment_received &&
            (m_current_payment_request->amount()->satoshi() != existing->recipient.amount ||
             m_current_payment_request->label().toStdString() != existing->recipient.label ||
             m_current_payment_request->message().toStdString() != existing->recipient.message)) {
            clear_pass();
            return false;
        }
        entry_date = existing->date;
    }

    QString initial_address = from_receiving
        ? m_receiving_address->address()
        : m_current_payment_request->address();
    CTxDestination initial_dest = from_receiving
        ? m_receiving_address->destination()
        : m_current_payment_request->destination();

    OutputType output_type = m_session->defaultAddressType();
    if (initial_address.isEmpty()) {
        const QString address_type_id = m_current_payment_request->addressType().isEmpty()
            ? defaultReceiveAddressType()
            : m_current_payment_request->addressType();
        if (!address_type_id.isEmpty()) {
            const auto parsed_type = ParseOutputType(address_type_id.toStdString());
            if (!parsed_type) {
                clear_pass();
                return false;
            }
            output_type = *parsed_type;
        }
    }

    QmlRecentRequestEntry request_entry;
    request_entry.id = request_id;
    request_entry.date = entry_date;
    request_entry.payment_received = existing_payment_received;
    request_entry.recipient.address = initial_address.toStdString();
    request_entry.recipient.label = m_current_payment_request->label().toStdString();
    request_entry.recipient.amount = m_current_payment_request->amount()->satoshi();
    request_entry.recipient.message = m_current_payment_request->message().toStdString();
    request_entry.recipient.noteSelf = m_current_payment_request->noteSelf().toStdString();

    auto secure_pass = passphrase
        ? std::make_shared<SecureString>(std::move(*passphrase))
        : std::shared_ptr<SecureString>{};

    struct CommitResult {
        bool ok{false};
        bool from_receiving{false};
        bool receiving_paid{false};
        bool is_update{false};
        bool needs_unlock{false};
        bool security_changed{false};
        bool generated_destination{false};
        QString unlock_error;
        QString address_type;
        CTxDestination destination{CNoDestination{}};
        QmlRecentRequestEntry entry;
    };

    const QPointer<WalletQmlModel> guard{this};
    const bool posted = m_session->post(
        [guard, secure_pass, from_receiving, is_update, request_id_text,
         initial_address, initial_dest, output_type, previous_note,
         request_entry = std::move(request_entry)](interfaces::Wallet& wallet) mutable {
            CommitResult out;
            out.from_receiving = from_receiving;
            out.is_update = is_update;
            out.entry = request_entry;
            out.destination = initial_dest;

            bool relock{false};
            if (secure_pass) {
                const auto unlock_res = TryUnlockWithPassphrase(wallet, *secure_pass);
                QmlUtil::ClearSecureString(*secure_pass);
                if (unlock_res == WalletUnlockResult::IncorrectPassphrase) {
                    out.needs_unlock = true;
                    out.unlock_error = tr("The wallet password you entered was incorrect.");
                    guithread::PostToGui([guard, out = std::move(out)]() mutable {
                        if (!guard || guard->m_stopping || !guard->m_current_payment_request) return;
                        guard->m_current_payment_request->setUnlockError(out.unlock_error);
                        Q_EMIT guard->paymentRequestCommitted(false, QString{}, true, out.unlock_error);
                    });
                    return;
                }
                relock = unlock_res == WalletUnlockResult::UnlockedNowRelockRequired;
                out.security_changed = relock;
            }
            WalletRelockGuard relock_guard{wallet, [&] { out.security_changed = true; }, relock};

            if (from_receiving) {
                // Reconcile before committing: never silently attach a draft to a
                // different address if a payment landed while the user was editing.
                for (const auto& tx : wallet.getWalletTxs()) {
                    if (ReceiveAddressModel::TxPaysAddress(tx, initial_address)) {
                        out.receiving_paid = true;
                        break;
                    }
                }
                if (out.receiving_paid) {
                    relock_guard.relock();
                    guithread::PostToGui([guard, initial_address, out = std::move(out)]() mutable {
                        if (!guard || guard->m_stopping) return;
                        if (out.security_changed) guard->refreshSecurityState();
                        if (guard->m_receive_address_model) {
                            guard->m_receive_address_model->markAddressPaid(initial_address);
                        }
                        Q_EMIT guard->paymentRequestCommitted(false, QString{}, false, QString{});
                    });
                    return;
                }
            }

            QString final_address = initial_address;
            if (final_address.isEmpty()) {
                const auto destination = wallet.getNewDestination(output_type, out.entry.recipient.noteSelf);
                if (!destination || !IsValidDestination(*destination)) {
                    out.needs_unlock = wallet.isCrypted() && wallet.isLocked();
                    relock_guard.relock();
                    guithread::PostToGui([guard, out = std::move(out)]() mutable {
                        if (!guard || guard->m_stopping || !guard->m_current_payment_request) return;
                        if (out.security_changed) guard->refreshSecurityState();
                        if (out.needs_unlock) guard->m_current_payment_request->setNeedsUnlock(true);
                        Q_EMIT guard->paymentRequestCommitted(false, QString{}, out.needs_unlock, QString{});
                    });
                    return;
                }
                out.destination = *destination;
                out.address_type = QmlUtil::OutputTypeId(output_type);
                out.generated_destination = true;
                final_address = QString::fromStdString(EncodeDestination(*destination));
                out.entry.recipient.address = final_address.toStdString();
            }

            const bool saved = wallet.setAddressReceiveRequest(
                out.destination,
                request_id_text.toStdString(),
                ReceiveRequestHistoryModel::SerializeEntry(out.entry));
            if (saved) {
                out.ok = true;
                SyncAddressBookLabelForRequestOnStrand(
                    wallet, final_address, QString::fromStdString(out.entry.recipient.noteSelf), previous_note);
            }
            relock_guard.relock();

            guithread::PostToGui([guard, request_id_text, out = std::move(out)]() mutable {
                if (!guard || guard->m_stopping || !guard->m_current_payment_request) return;
                if (out.security_changed) guard->refreshSecurityState();
                if (!out.ok) {
                    Q_EMIT guard->paymentRequestCommitted(false, QString{}, out.needs_unlock, out.unlock_error);
                    return;
                }
                auto* req = guard->m_current_payment_request;
                if (out.from_receiving) {
                    req->setDestination(out.destination);
                } else if (out.generated_destination) {
                    req->setAddressType(out.address_type);
                    req->setDestination(out.destination);
                }
                if (!out.is_update) {
                    req->setCreated(out.entry.date);
                    req->setId(static_cast<unsigned int>(out.entry.id));
                }
                if (guard->m_receive_requests) {
                    guard->m_receive_requests->prependOrReplace(out.entry);
                    guard->m_receive_request_addresses.insert(req->address());
                    if (!out.is_update && guard->m_receive_reconciliation_pending) {
                        guard->m_receive_reconciliation_requested = true;
                    }
                }
                req->setIsEditing(false);
                req->setNeedsUnlock(false);
                req->setUnlockError(QString{});
                if (out.from_receiving && guard->m_receive_address_model) {
                    guard->m_receive_address_model->clearAfterCommit();
                }
                if (guard->m_detail_payment_request && guard->m_detail_payment_request->id() == req->id()) {
                    guard->loadPaymentRequestDetail(req->id());
                }
                Q_EMIT guard->paymentRequestCommitted(true, req->id(), false, QString{});
            });
        });
    if (!posted && secure_pass) QmlUtil::ClearSecureString(*secure_pass);
    return posted;
}

void WalletQmlModel::reloadReceiveRequests()
{
    if (!m_receive_requests) return;
    if (!m_session || !m_receive_reload_task) {
        m_receive_requests->setEntries({});
        m_receive_request_payments.clear();
        m_receive_request_totals.clear();
        m_receive_request_txids_by_address.clear();
        m_receive_request_unconfirmed_txids.clear();
        ++m_receive_payment_revision;
        m_receive_payment_poll_timer.stop();
        m_receive_request_addresses.clear();
        return;
    }

    struct LoadEntriesResult {
        std::vector<QmlRecentRequestEntry> entries;
        bool failed{false};
    };

    const bool was_pending = receiveRequestReconciliationPending();
    m_receive_reconciliation_pending = true;
    if (!was_pending) Q_EMIT receiveRequestReconciliationPendingChanged();

    m_session->run(*m_receive_reload_task, [](interfaces::Wallet& wallet) -> LoadEntriesResult {
        LoadEntriesResult out;
        try {
            out.entries = ReceiveRequestHistoryModel::DeserializeEntries(wallet.getAddressReceiveRequests());
        } catch (...) {
            out.failed = true;
        }
        return out;
    }, [this](LoadEntriesResult out) {
        if (out.failed || m_stopping) {
            m_receive_reconciliation_pending = false;
            Q_EMIT receiveRequestReconciliationPendingChanged();
            return;
        }
        m_receive_requests->setEntries(std::move(out.entries));
        m_receive_request_addresses = m_receive_requests->requestAddresses();
        m_receive_request_payments.clear();
        m_receive_request_totals.clear();
        m_receive_request_txids_by_address.clear();
        m_receive_request_unconfirmed_txids.clear();
        ++m_receive_payment_revision;
        m_receive_payment_poll_timer.stop();
        // Hand off directly into Stage 2 (history scan) without dropping
        // receiveRequestReconciliationPending in between.
        m_receive_reconciliation_pending = false;
        m_receive_reconciliation_requested = false;
        refreshReceiveRequestPayments();
        if (!receiveRequestReconciliationPending()) {
            Q_EMIT receiveRequestReconciliationPendingChanged();
        }
    });
}

bool WalletQmlModel::removeReceiveRequest(const QString& request_id)
{
    if (!available() || !m_session || !m_receive_requests) return false;
    const auto entry = m_receive_requests->entryById(request_id);
    if (!entry) return false;
    const CTxDestination destination = DecodeDestination(entry->recipient.address);
    if (!IsValidDestination(destination)) return false;

    const QPointer<WalletQmlModel> guard{this};
    return m_session->post([guard, destination, request_id](interfaces::Wallet& wallet) {
        const bool removed = wallet.setAddressReceiveRequest(destination, request_id.toStdString(), std::string{});
        guithread::PostToGui([guard, request_id, removed] {
            if (!guard || guard->m_stopping) return;
            if (removed) {
                if (guard->m_receive_requests) {
                    guard->m_receive_requests->removeByRequestId(request_id);
                    guard->m_receive_request_addresses = guard->m_receive_requests->requestAddresses();
                    guard->refreshReceiveRequestPayments();
                }
                if (guard->m_current_payment_request && guard->m_current_payment_request->id() == request_id) {
                    guard->m_current_payment_request->clear();
                }
            }
            Q_EMIT guard->paymentRequestRemoved(request_id, removed);
        });
    });
}

bool WalletQmlModel::loadPaymentRequest(const QString& request_id)
{
    if (!m_current_payment_request || !m_receive_requests) return false;
    const auto entry = m_receive_requests->entryById(request_id);
    if (!entry) return false;
    if (entry->id < 0 || entry->id > std::numeric_limits<unsigned int>::max()) return false;

    const CTxDestination destination = DecodeDestination(entry->recipient.address);
    if (!IsValidDestination(destination)) return false;

    m_current_payment_request->clear();
    m_current_payment_request->setDestination(destination);
    m_current_payment_request->setLabel(QString::fromStdString(entry->recipient.label));
    m_current_payment_request->setMessage(QString::fromStdString(entry->recipient.message));
    m_current_payment_request->setNoteSelf(QString::fromStdString(entry->recipient.noteSelf));
    m_current_payment_request->amount()->setSatoshi(entry->recipient.amount);
    m_current_payment_request->setId(static_cast<unsigned int>(entry->id));
    m_current_payment_request->setCreated(entry->date);
    m_current_payment_request->setReceivedAmountSatoshi(receivedPaymentRequestAmount(m_current_payment_request->address()));
    m_current_payment_request->setPaymentReceived(entry->payment_received);
    m_current_payment_request->setIsEditing(false);
    return true;
}

bool WalletQmlModel::loadPaymentRequestDetail(const QString& request_id)
{
    if (!m_detail_payment_request || !m_receive_requests) return false;
    const auto entry = m_receive_requests->entryById(request_id);
    if (!entry) return false;
    if (entry->id < 0 || entry->id > std::numeric_limits<unsigned int>::max()) return false;

    const CTxDestination destination = DecodeDestination(entry->recipient.address);
    if (!IsValidDestination(destination)) return false;

    m_detail_payment_request->clear();
    m_detail_payment_request->setDestination(destination);
    m_detail_payment_request->setLabel(QString::fromStdString(entry->recipient.label));
    m_detail_payment_request->setMessage(QString::fromStdString(entry->recipient.message));
    m_detail_payment_request->setNoteSelf(QString::fromStdString(entry->recipient.noteSelf));
    m_detail_payment_request->amount()->setSatoshi(entry->recipient.amount);
    m_detail_payment_request->setId(static_cast<unsigned int>(entry->id));
    m_detail_payment_request->setCreated(entry->date);
    m_detail_payment_request->setReceivedAmountSatoshi(receivedPaymentRequestAmount(m_detail_payment_request->address()));
    m_detail_payment_request->setPaymentReceived(entry->payment_received);
    m_detail_payment_request->setIsEditing(false);
    return true;
}

bool WalletQmlModel::updatePaymentRequest(const QString& request_id, qint64 amount,
                                          const QString& label, const QString& message, const QString& note)
{
    if (!available() || !m_session || !m_receive_requests || !MoneyRange(amount)) return false;
    if (receiveRequestReconciliationPending() || hasPendingTransactionNotifications()) return false;
    const auto existing = m_receive_requests->entryById(request_id);
    if (!existing || existing->id <= 0 || existing->id > std::numeric_limits<unsigned int>::max()) return false;

    const std::string edited_label = label.toStdString();
    const std::string edited_message = message.toStdString();
    if (existing->payment_received &&
        (amount != existing->recipient.amount ||
         edited_label != existing->recipient.label ||
         edited_message != existing->recipient.message)) {
        return false;
    }

    const CTxDestination destination = DecodeDestination(existing->recipient.address);
    if (!IsValidDestination(destination)) return false;

    QmlRecentRequestEntry updated = *existing;
    updated.recipient.amount = amount;
    updated.recipient.label = edited_label;
    updated.recipient.message = edited_message;
    updated.recipient.noteSelf = note.toStdString();
    const QString address = QString::fromStdString(existing->recipient.address);
    const std::optional<QString> previous_note = QString::fromStdString(existing->recipient.noteSelf);

    const QPointer<WalletQmlModel> guard{this};
    return m_session->post(
        [guard, destination, request_id, address, note, previous_note,
         updated = std::move(updated)](interfaces::Wallet& wallet) mutable {
            const bool saved = wallet.setAddressReceiveRequest(
                destination,
                request_id.toStdString(),
                ReceiveRequestHistoryModel::SerializeEntry(updated));
            if (saved) {
                SyncAddressBookLabelForRequestOnStrand(wallet, address, note, previous_note);
            }
            guithread::PostToGui([guard, request_id, saved, updated = std::move(updated)]() mutable {
                if (!guard || guard->m_stopping) return;
                if (saved && guard->m_receive_requests) {
                    guard->m_receive_requests->prependOrReplace(updated);
                    guard->m_receive_request_addresses.insert(QString::fromStdString(updated.recipient.address));
                    if (guard->m_detail_payment_request && guard->m_detail_payment_request->id() == request_id) {
                        guard->loadPaymentRequestDetail(request_id);
                    }
                    if (guard->m_current_payment_request && guard->m_current_payment_request->id() == request_id) {
                        guard->loadPaymentRequest(request_id);
                    }
                }
                Q_EMIT guard->paymentRequestUpdated(request_id, saved);
            });
        });
}

void WalletQmlModel::refreshReceiveRequestPayments()
{
    if (m_stopping || !m_session || !m_receive_requests) return;
    if (m_receive_reconciliation_pending) {
        m_receive_reconciliation_requested = true;
        return;
    }
    if (m_receive_requests->count() == 0) {
        m_receive_request_payments.clear();
        m_receive_request_totals.clear();
        m_receive_request_txids_by_address.clear();
        m_receive_request_unconfirmed_txids.clear();
        ++m_receive_payment_revision;
        m_receive_payment_poll_timer.stop();
        updateReceivedPaymentRequestAmounts();
        return;
    }

    const auto addresses = m_receive_request_addresses;
    const QString active_receiving_address = m_receiving_address ? m_receiving_address->address() : QString{};
    std::vector<QmlRecentRequestEntry> current_entries;
    for (const QString& addr : addresses) {
        for (const auto& entry : m_receive_requests->entriesForAddress(addr)) {
            if (!entry.payment_received) current_entries.push_back(entry);
        }
    }

    const QPointer<WalletQmlModel> guard{this};
    m_receive_reconciliation_pending = true;
    m_session->post([addresses, active_receiving_address,
                         entries = std::move(current_entries), guard](interfaces::Wallet& wallet) mutable {
        ReceiveRequestPaymentScan scan;
        bool failed{false};
        try {
            for (const auto& tx : wallet.getWalletTxs()) {
                if (!active_receiving_address.isEmpty() && ReceiveAddressModel::TxPaysAddress(tx, active_receiving_address)) {
                    scan.receiving_address_paid = true;
                }
                std::set<QString> observed;
                bool unconfirmed{false};
                auto received = ScanReceiveRequestTransaction(tx, wallet, addresses, observed, unconfirmed);
                scan.observed_addresses.insert(observed.begin(), observed.end());
                if (!received.empty()) {
                    const Txid txid = tx.tx->GetHash();
                    if (unconfirmed) scan.unconfirmed_txids.insert(txid);
                    for (const auto& [address, amount] : received) {
                        scan.totals[address] += amount;
                        scan.txids_by_address[address].insert(txid);
                    }
                    scan.payments.emplace(txid, std::move(received));
                }
            }
            PersistPaidRequestsOnStrand(wallet, entries, scan.observed_addresses);
        } catch (...) {
            failed = true;
        }
        guithread::PostToGui([guard, failed, active_receiving_address, scan = std::move(scan), entries = std::move(entries)]() mutable {
            if (!guard) return;
            guard->m_receive_reconciliation_pending = false;
            if (failed) {
                Q_EMIT guard->receiveRequestReconciliationPendingChanged();
                return;
            }
            if (guard->m_stopping) return;
            if (guard->m_receive_reconciliation_requested) {
                guard->m_receive_reconciliation_requested = false;
                guard->refreshReceiveRequestPayments();
                if (!guard->receiveRequestReconciliationPending()) Q_EMIT guard->receiveRequestReconciliationPendingChanged();
                return;
            }
            guard->m_receive_reconciliation_applying = true;
            guard->m_receive_request_payments = std::move(scan.payments);
            guard->m_receive_request_totals = std::move(scan.totals);
            guard->m_receive_request_txids_by_address = std::move(scan.txids_by_address);
            guard->m_receive_request_unconfirmed_txids = std::move(scan.unconfirmed_txids);
            ++guard->m_receive_payment_revision;
            if (scan.receiving_address_paid && guard->m_receive_address_model) {
                guard->m_receive_address_model->markAddressPaid(active_receiving_address);
            }
            for (const auto& entry : entries) {
                if (!entry.payment_received) continue;
                const QString id = QString::number(entry.id);
                guard->m_receive_requests->prependOrReplace(entry);
                for (auto* held : {guard->m_current_payment_request, guard->m_detail_payment_request}) {
                    if (!held || held->id() != id) continue;
                    held->setPaymentReceived(true);
                    held->amount()->setSatoshi(entry.recipient.amount);
                    held->setLabel(QString::fromStdString(entry.recipient.label));
                    held->setMessage(QString::fromStdString(entry.recipient.message));
                }
            }
            guard->updateReceivedPaymentRequestAmounts();
            guard->updateReceivePaymentPollTimer();
            guard->m_receive_reconciliation_applying = false;
            Q_EMIT guard->receiveRequestReconciliationPendingChanged();
        });
    });
    Q_EMIT receiveRequestReconciliationPendingChanged();
}

bool WalletQmlModel::hasPendingTransactionNotifications() const
{
    return m_pending_tx_reconciliations > 0 || (m_session && m_session->pendingTransactionEventCount() > 0);
}

void WalletQmlModel::setTransactionNotifications(std::optional<int> display_unit, bool include_wallet)
{
    if (m_notification_unit == display_unit && m_include_notification_wallet == include_wallet) return;
    m_notification_unit = display_unit;
    m_include_notification_wallet = include_wallet;
    ++m_notification_generation;
    m_notification_min_seq = m_session ? m_session->latestTransactionEventSeq() : 0;
}

void WalletQmlModel::handleReceiveTransactionUpdate(
    const Txid& id, ChangeType change,
    std::optional<quint64> notification_generation)
{
    if (m_stopping || !m_session || !m_receive_requests) {
        return;
    }

    if (m_receive_reconciliation_pending) {
        m_receive_reconciliation_requested = true;
    }

    if (change == CT_DELETED) {
        removeReceiveRequestPayment(id);
        updateReceivedPaymentRequestAmounts();
        Q_EMIT transactionChanged(QString::fromStdString(id.ToString()), change);
        refreshBalance();
        return;
    }

    const auto request_addresses = m_receive_request_addresses;
    const QString active_receiving_address = m_receiving_address ? m_receiving_address->address() : QString{};
    const auto txids_by_address = m_receive_request_txids_by_address;
    std::vector<QmlRecentRequestEntry> unpaid_entries;
    for (const QString& addr : request_addresses) {
        for (const auto& entry : m_receive_requests->entriesForAddress(addr)) {
            if (!entry.payment_received) unpaid_entries.push_back(entry);
        }
    }

    const auto notification_unit = notification_generation == m_notification_generation ? m_notification_unit : std::nullopt;
    const QString notification_wallet = notification_unit && m_include_notification_wallet ? displayName() : QString{};
    struct TxUpdateResult {
        TransactionNotification notification;
        std::map<QString, CAmount> received;
        std::set<Txid> inactive_related;
        std::vector<QmlRecentRequestEntry> newly_paid_entries;
        bool unconfirmed{false};
        bool receiving_address_paid{false};
    };

    ++m_pending_tx_reconciliations;
    const QPointer<WalletQmlModel> guard{this};
    const bool posted = m_session->post(
        [guard, id, change, notification_generation, notification_unit, notification_wallet,
         request_addresses, active_receiving_address,
         txids_by_address, unpaid_entries = std::move(unpaid_entries)](interfaces::Wallet& wallet) mutable {
            TxUpdateResult out;
            try {
                const auto tx = wallet.getWalletTx(id);
                if (tx.tx) {
                    if (!active_receiving_address.isEmpty() && ReceiveAddressModel::TxPaysAddress(tx, active_receiving_address)) {
                        out.receiving_address_paid = true;
                    }
                    std::set<QString> observed;
                    out.received = ScanReceiveRequestTransaction(tx, wallet, request_addresses, observed, out.unconfirmed);
                    for (auto& entry : unpaid_entries) {
                        const QString addr = QString::fromStdString(entry.recipient.address);
                        if (!observed.contains(addr)) continue;
                        entry.payment_received = true;
                        const auto destination = DecodeDestination(entry.recipient.address);
                        wallet.setAddressReceiveRequest(destination, QString::number(entry.id).toStdString(),
                            ReceiveRequestHistoryModel::SerializeEntry(entry));
                        out.newly_paid_entries.push_back(entry);
                    }
                    // Recheck sibling unconfirmed/prior transactions on the same paid addresses
                    // (e.g., RBF replacement where Core doesn't notify the replaced tx).
                    std::set<Txid> related;
                    for (const auto& [address, amount] : out.received) {
                        Q_UNUSED(amount);
                        const auto it = txids_by_address.find(address);
                        if (it != txids_by_address.end()) related.insert(it->second.begin(), it->second.end());
                    }
                    related.erase(id);
                    for (const Txid& rel_id : related) {
                        interfaces::WalletTxStatus status{};
                        std::vector<std::string> messages;
                        std::vector<std::string> payment_requests;
                        bool in_mempool{false};
                        int num_blocks{0};
                        const auto rel_tx = wallet.getWalletTxDetails(rel_id, status, messages, payment_requests, in_mempool, num_blocks);
                        const bool replaced{rel_tx.replaced_by_txid.has_value()};
                        if (status.depth_in_main_chain < 0 || status.is_abandoned ||
                            (status.depth_in_main_chain == 0 && (!in_mempool || replaced))) {
                            out.inactive_related.insert(rel_id);
                        }
                    }
                    if (notification_unit) {
                        out.notification = FormatTransactionNotification(tx, *notification_unit, notification_wallet);
                    }
                }
            } catch (...) {
            }
            guithread::PostToGui([guard, id, change, notification_generation, active_receiving_address, out = std::move(out)]() mutable {
                if (!guard) return;
                --guard->m_pending_tx_reconciliations;
                if (guard->m_stopping) return;
                guard->removeReceiveRequestPayment(id);
                for (const Txid& rel_id : out.inactive_related) {
                    guard->removeReceiveRequestPayment(rel_id);
                }
                if (out.receiving_address_paid && guard->m_receive_address_model) {
                    guard->m_receive_address_model->markAddressPaid(active_receiving_address);
                }
                for (const auto& entry : out.newly_paid_entries) {
                    const QString req_id = QString::number(entry.id);
                    if (guard->m_receive_requests) guard->m_receive_requests->prependOrReplace(entry);
                    for (auto* held : {guard->m_current_payment_request, guard->m_detail_payment_request}) {
                        if (!held || held->id() != req_id) continue;
                        held->setPaymentReceived(true);
                        held->amount()->setSatoshi(entry.recipient.amount);
                        held->setLabel(QString::fromStdString(entry.recipient.label));
                        held->setMessage(QString::fromStdString(entry.recipient.message));
                    }
                }
                if (!out.received.empty()) {
                    if (out.unconfirmed) guard->m_receive_request_unconfirmed_txids.insert(id);
                    ++guard->m_receive_payment_revision;
                    for (const auto& [address, amount] : out.received) {
                        guard->m_receive_request_totals[address] += amount;
                        guard->m_receive_request_txids_by_address[address].insert(id);
                    }
                    guard->m_receive_request_payments.emplace(id, std::move(out.received));
                    guard->updateReceivePaymentPollTimer();
                }
                guard->updateReceivedPaymentRequestAmounts();
                Q_EMIT guard->transactionChanged(QString::fromStdString(id.ToString()), change);
                guard->refreshBalance();
                if (!out.notification.title.isEmpty() && guard && !guard->m_stopping && guard->available() &&
                    notification_generation == guard->m_notification_generation) {
                    Q_EMIT guard->transactionNotification(out.notification.title, out.notification.body);
                }
            });
        });
    if (!posted) {
        --m_pending_tx_reconciliations;
    }
}

void WalletQmlModel::removeReceiveRequestPayment(const Txid& txid)
{
    m_receive_request_unconfirmed_txids.erase(txid);
    ++m_receive_payment_revision;
    updateReceivePaymentPollTimer();
    const auto it = m_receive_request_payments.find(txid);
    if (it == m_receive_request_payments.end()) return;
    for (const auto& [address, amount] : it->second) {
        auto txids = m_receive_request_txids_by_address.find(address);
        if (txids != m_receive_request_txids_by_address.end()) {
            txids->second.erase(txid);
            if (txids->second.empty()) m_receive_request_txids_by_address.erase(txids);
        }
        auto total = m_receive_request_totals.find(address);
        if (total != m_receive_request_totals.end()) {
            total->second -= amount;
            if (total->second == 0) m_receive_request_totals.erase(total);
        }
    }
    m_receive_request_payments.erase(it);
}

void WalletQmlModel::updateReceivePaymentPollTimer()
{
    if (m_stopping || m_receive_request_unconfirmed_txids.empty()) m_receive_payment_poll_timer.stop();
    else if (!m_receive_payment_poll_timer.isActive()) m_receive_payment_poll_timer.start();
}

void WalletQmlModel::pollUnconfirmedReceiveRequestPayments()
{
    if (m_stopping || !m_session || m_receive_payment_poll_pending || receiveRequestReconciliationPending() ||
        hasPendingTransactionNotifications()) return;
    const auto txids = m_receive_request_unconfirmed_txids;
    const auto revision = m_receive_payment_revision;
    const QPointer<WalletQmlModel> guard{this};
    m_receive_payment_poll_pending = true;
    m_session->post([txids, revision, guard](interfaces::Wallet& wallet) {
        UnconfirmedReceiveRequestPaymentCheck check;
        bool failed{false};
        try {
            for (const Txid& txid : txids) {
                interfaces::WalletTxStatus status{};
                std::vector<std::string> messages;
                std::vector<std::string> payment_requests;
                bool in_mempool{false};
                int num_blocks{0};
                const auto tx = wallet.getWalletTxDetails(txid, status, messages, payment_requests, in_mempool, num_blocks);
                const bool replaced{tx.replaced_by_txid.has_value()};
                if (!tx.tx || status.depth_in_main_chain < 0 || status.is_abandoned ||
                    (status.depth_in_main_chain == 0 && (!in_mempool || replaced))) check.inactive.insert(txid);
                else if (status.depth_in_main_chain > 0) check.confirmed.insert(txid);
            }
        } catch (...) {
            failed = true;
        }
        guithread::PostToGui([guard, revision, failed, check = std::move(check)]() mutable {
            if (!guard) return;
            guard->m_receive_payment_poll_pending = false;
            if (failed || guard->m_stopping) return;
            if (revision != guard->m_receive_payment_revision || guard->receiveRequestReconciliationPending() ||
                guard->hasPendingTransactionNotifications()) return;
            for (const Txid& txid : check.inactive) guard->removeReceiveRequestPayment(txid);
            for (const Txid& txid : check.confirmed) guard->m_receive_request_unconfirmed_txids.erase(txid);
            guard->updateReceivePaymentPollTimer();
            if (!check.inactive.empty()) guard->updateReceivedPaymentRequestAmounts();
        });
    });
}

CAmount WalletQmlModel::receivedPaymentRequestAmount(const QString& address) const
{
    const auto it = m_receive_request_totals.find(address);
    return it == m_receive_request_totals.end() ? 0 : it->second;
}

void WalletQmlModel::updateReceivedPaymentRequestAmounts()
{
    for (auto* request : {m_current_payment_request, m_detail_payment_request}) {
        if (request && !request->id().isEmpty()) {
            request->setReceivedAmountSatoshi(receivedPaymentRequestAmount(request->address()));
        }
    }
}

bool WalletQmlModel::usePaymentRequestAsTemplate(const QString& request_id)
{
    if (m_stopping || !available() || !m_current_payment_request || !m_receive_requests) return false;
    const auto entry = m_receive_requests->entryById(request_id);
    if (!entry) return false;
    const CTxDestination destination = DecodeDestination(entry->recipient.address);

    // Suppress evaluation while invalidating the previous reservation and
    // publishing the template draft atomically so a single fresh reservation
    // runs once the template address type is set (immediately if active, or
    // when Receive becomes active).
    if (m_receive_address_model) {
        m_receive_address_model->setSuppressEvaluation(true);
        m_receive_address_model->resetForTemplate();
    }
    m_current_payment_request->applyTemplate(
        QString::fromStdString(entry->recipient.label),
        QString::fromStdString(entry->recipient.message),
        QString::fromStdString(entry->recipient.noteSelf),
        entry->recipient.amount,
        QmlUtil::OutputTypeIdFromDestination(destination));
    if (m_receive_address_model) {
        m_receive_address_model->setSuppressEvaluation(false);
    }
    return true;
}

unsigned int WalletQmlModel::nextPaymentRequestId() const
{
    if (!m_receive_requests) return 1;
    const int64_t max_id = m_receive_requests->maxId();
    if (max_id <= 0 || max_id >= std::numeric_limits<unsigned int>::max() - 1) return 1;
    return static_cast<unsigned int>(max_id + 1);
}

void WalletQmlModel::applyPersistedPaymentRequestNoteUpdates(const std::vector<QmlRecentRequestEntry>& updated_entries)
{
    if (!m_receive_requests) return;
    for (const auto& entry : updated_entries) {
        const QString request_id = QString::number(entry.id);
        const QString label = QString::fromStdString(entry.recipient.noteSelf);
        m_receive_requests->prependOrReplace(entry);
        if (m_detail_payment_request && m_detail_payment_request->id() == request_id) {
            m_detail_payment_request->setNoteSelf(label);
        }
        if (m_current_payment_request && m_current_payment_request->id() == request_id &&
            !m_current_payment_request->isEditing()) {
            m_current_payment_request->setNoteSelf(label);
        }
    }
}

bool WalletQmlModel::setAddressLabel(const QString& address, const QString& label)
{
    if (!m_session || address.isEmpty()) return false;
    const CTxDestination destination{DecodeDestination(address.toStdString())};
    if (!IsValidDestination(destination)) return false;

    std::vector<QmlRecentRequestEntry> entries_to_sync;
    if (m_receive_requests) {
        for (QmlRecentRequestEntry entry : m_receive_requests->entriesForAddress(address)) {
            if (QString::fromStdString(entry.recipient.noteSelf) == label) continue;
            entry.recipient.noteSelf = label.toStdString();
            entries_to_sync.push_back(std::move(entry));
        }
    }

    const QPointer<WalletQmlModel> guard{this};
    return m_session->post(
        [guard, destination, address, label,
         entries = std::move(entries_to_sync)](interfaces::Wallet& wallet) mutable {
            if (!WriteAddressBookLabelOnStrand(wallet, address, label)) return;
            std::vector<QmlRecentRequestEntry> persisted;
            for (auto& entry : entries) {
                if (wallet.setAddressReceiveRequest(destination, QString::number(entry.id).toStdString(),
                                                    ReceiveRequestHistoryModel::SerializeEntry(entry))) {
                    persisted.push_back(std::move(entry));
                }
            }
            guithread::PostToGui([guard, persisted = std::move(persisted)]() mutable {
                if (!guard || guard->m_stopping) return;
                guard->applyPersistedPaymentRequestNoteUpdates(persisted);
                guard->refreshReceiveRequestPayments();
            });
        });
}

void WalletQmlModel::syncPaymentRequestNoteToAddress(const QString& address, const QString& label)
{
    if (!m_session || !m_receive_requests) return;
    const CTxDestination destination{DecodeDestination(address.toStdString())};
    if (!IsValidDestination(destination)) return;

    std::vector<QmlRecentRequestEntry> entries_to_sync;
    for (QmlRecentRequestEntry entry : m_receive_requests->entriesForAddress(address)) {
        if (QString::fromStdString(entry.recipient.noteSelf) == label) continue;
        entry.recipient.noteSelf = label.toStdString();
        entries_to_sync.push_back(std::move(entry));
    }

    refreshReceiveRequestPayments();
    if (entries_to_sync.empty()) return;

    const QPointer<WalletQmlModel> guard{this};
    m_session->post([guard, destination, entries = std::move(entries_to_sync)](interfaces::Wallet& wallet) mutable {
        std::vector<QmlRecentRequestEntry> persisted;
        for (auto& entry : entries) {
            if (wallet.setAddressReceiveRequest(destination, QString::number(entry.id).toStdString(),
                                                ReceiveRequestHistoryModel::SerializeEntry(entry))) {
                persisted.push_back(std::move(entry));
            }
        }
        if (persisted.empty()) return;
        guithread::PostToGui([guard, persisted = std::move(persisted)]() mutable {
            if (!guard || guard->m_stopping) return;
            guard->applyPersistedPaymentRequestNoteUpdates(persisted);
        });
    });
}

void WalletQmlModel::scheduleFeeEstimates()
{
    if (m_updating_maximum || m_fee_estimation_timer == nullptr) {
        return;
    }
    m_fee_estimation_timer->stop();

    // Until a destination is entered, show the gross remainder. A valid
    // address enables the sendall preview, which replaces it with the net amount.
    if (m_session && m_maximum_recipient && m_maximum_recipient->address()->address().isEmpty()) {
        CAmount remainder = availableBalanceForCurrentControl();
        for (const auto* recipient : m_send_recipients->recipients()) {
            if (recipient != m_maximum_recipient) remainder -= recipient->cAmount();
        }
        QScopedValueRollback<bool> updating{m_updating_maximum, true};
        m_maximum_recipient->amount()->setSatoshi(std::max(CAmount{0}, remainder));
        refreshBalance();
    }

    if (!m_session || !m_send_recipients || !BuildRecipients(*m_send_recipients, m_maximum_recipient).has_value()) {
        clearFeeEstimates();
        return;
    }

    ++m_fee_estimate_request_id;

    bool estimates_changed{!m_fee_estimates.isEmpty()};
    bool custom_estimate_changed{m_custom_fee_estimate.has_value()};
    if (estimates_changed) {
        m_fee_estimates.clear();
    }
    if (custom_estimate_changed) {
        m_custom_fee_estimate.reset();
    }
    if (estimates_changed || custom_estimate_changed) {
        notifyFeePreviewChanged();
    }

    bool pending_changed{!m_fee_estimate_pending};
    if (pending_changed) {
        m_fee_estimate_pending = true;
        Q_EMIT feeEstimatePendingChanged();
    }

    m_fee_estimation_timer->start();
}

void WalletQmlModel::requestFeeEstimatesNow()
{
    if (!m_session || !m_send_recipients) {
        clearFeeEstimates();
        return;
    }

    const auto recipients = BuildRecipients(*m_send_recipients, m_maximum_recipient);
    if (!recipients.has_value()) {
        clearFeeEstimates();
        return;
    }

    const int remainder_index = m_send_recipients->recipients().indexOf(m_maximum_recipient);
    const quint64 request_id = ++m_fee_estimate_request_id;
    const wallet::CCoinControl base_coin_control{m_coin_control};
    const bool custom_fee_enabled{m_custom_fee_enabled};
    const std::optional<CAmount> custom_fee_rate_per_kvb{
        ParseCustomFeeRatePerKvB(m_custom_fee_rate, MinimumCustomFeeRatePerKvB(m_session.get()))};
    if (!m_session || !m_fee_estimate_task) return;

    if (!m_fee_estimate_pending) {
        m_fee_estimate_pending = true;
        Q_EMIT feeEstimatePendingChanged();
    }

    struct FeeEstimateResult {
        QHash<unsigned int, SendFeePreview> estimates;
        QSet<unsigned int> unavailable_targets;
        std::optional<SendFeePreview> custom_estimate;
        unsigned int default_target{wallet::DEFAULT_TX_CONFIRM_TARGET};
        CAmount balance{0};
        CAmount available_balance{0};
        std::optional<CAmount> selected_available_balance;
    };

    const quint64 selected_revision = m_selected_balance_revision;
    m_session->run(*m_fee_estimate_task, [remainder_index, recipients = *recipients, base_coin_control, custom_fee_enabled, custom_fee_rate_per_kvb](interfaces::Wallet& wallet, const std::atomic_bool& cancelled) {
        FeeEstimateResult out;

        if (cancelled.load(std::memory_order_acquire)) {
            return out;
        }

        wallet::CCoinControl effective_coin_control{base_coin_control};
        ApplyChangeTypeFallback(wallet, recipients, effective_coin_control);
        const OutputType preview_change_type{effective_coin_control.m_change_type.value_or(wallet.getDefaultAddressType())};

        out.balance = wallet.getBalance();
        out.available_balance = wallet.getAvailableBalance(wallet::CCoinControl{});
        if (effective_coin_control.HasSelected()) {
            out.selected_available_balance = wallet.getAvailableBalance(effective_coin_control);
        }

        const unsigned int raw_default_target = wallet.getConfirmTarget();
        const unsigned int default_target = raw_default_target > 0
            ? raw_default_target
            : wallet::DEFAULT_TX_CONFIRM_TARGET;
        out.default_target = default_target;

        std::vector<unsigned int> preview_targets(STANDARD_FEE_TARGETS.begin(), STANDARD_FEE_TARGETS.end());
        if (std::find(preview_targets.begin(), preview_targets.end(), default_target) == preview_targets.end()) {
            preview_targets.push_back(default_target);
        }
        if (!custom_fee_enabled && base_coin_control.m_confirm_target.has_value()
            && std::find(preview_targets.begin(), preview_targets.end(), *base_coin_control.m_confirm_target) == preview_targets.end()) {
            preview_targets.push_back(*base_coin_control.m_confirm_target);
        }

        for (const unsigned int target : preview_targets) {
            if (cancelled.load(std::memory_order_acquire)) break;
            const wallet::CCoinControl target_coin_control{NetworkTargetCoinControl(wallet, effective_coin_control, target)};
            if (NetworkFeeEstimateUnavailable(wallet, target_coin_control)) {
                out.unavailable_targets.insert(target);
                continue;
            }
            if (const auto estimate = EstimatePreviewFee(wallet,
                                                         recipients,
                                                         target_coin_control,
                                                         preview_change_type,
                                                         remainder_index)) {
                out.estimates.insert(target, *estimate);
            }
        }

        if (!cancelled.load(std::memory_order_acquire) && custom_fee_enabled && custom_fee_rate_per_kvb.has_value()) {
            if (const auto estimate = EstimateCustomPreviewFee(wallet,
                                                               recipients,
                                                               effective_coin_control,
                                                               preview_change_type,
                                                               *custom_fee_rate_per_kvb, remainder_index)) {
                out.custom_estimate = *estimate;
            }
        }

        return out;
    }, [this, request_id, selected_revision](FeeEstimateResult result) {
        bool balances_changed{false};
        bool selected_changed{false};
        if (request_id == m_fee_estimate_request_id) {
            balances_changed = (m_cached_balance != result.balance || m_cached_available_balance != result.available_balance);
            if (selected_revision == m_selected_balance_revision && result.selected_available_balance.has_value()) {
                selected_changed = (m_cached_selected_available_balance != result.selected_available_balance);
                m_cached_selected_available_balance = result.selected_available_balance;
            }
            if (balances_changed) {
                m_cached_balance = result.balance;
                m_cached_available_balance = result.available_balance;
            }
        }
        applyFeeEstimates(result.estimates, result.unavailable_targets, result.custom_estimate, result.default_target, request_id);
        if (balances_changed) {
            Q_EMIT balanceChanged();
        }
        if (balances_changed || selected_changed) {
            Q_EMIT sendAmountExhaustsBalanceChanged();
        }
    }, [this, request_id](std::exception_ptr) {
        applyFeeEstimates({}, {}, {}, m_default_fee_target, request_id);
    });
}

void WalletQmlModel::applyFeeEstimates(const QHash<unsigned int, SendFeePreview>& estimates,
                                       const QSet<unsigned int>& unavailable_targets,
                                       const std::optional<SendFeePreview>& custom_estimate,
                                       const unsigned int default_target,
                                       const quint64 request_id)
{
    if (request_id != m_fee_estimate_request_id) {
        return;
    }

    const unsigned int previous_target = feeTargetBlocks();
    m_default_fee_target = default_target;
    const bool target_changed = (feeTargetBlocks() != previous_target);

    bool estimates_changed{m_fee_estimates != estimates || m_unavailable_fee_targets != unavailable_targets};
    m_unavailable_fee_targets = unavailable_targets;
    bool custom_estimate_changed{m_custom_fee_estimate != custom_estimate};
    if (estimates_changed) {
        m_fee_estimates = estimates;
    }
    if (custom_estimate_changed) {
        m_custom_fee_estimate = custom_estimate;
    }
    if (target_changed) {
        Q_EMIT feeTargetBlocksChanged();
    }
    updateMaximumAmount();
    if (estimates_changed || custom_estimate_changed || target_changed) {
        notifyFeePreviewChanged();
    }

    bool pending_changed{m_fee_estimate_pending};
    if (pending_changed) {
        m_fee_estimate_pending = false;
        Q_EMIT feeEstimatePendingChanged();
    }
}

void WalletQmlModel::clearFeeEstimates()
{
    ++m_fee_estimate_request_id;

    bool estimates_changed{!m_fee_estimates.isEmpty() || !m_unavailable_fee_targets.isEmpty()};
    bool custom_estimate_changed{m_custom_fee_estimate.has_value()};
    if (estimates_changed) {
        m_fee_estimates.clear();
        m_unavailable_fee_targets.clear();
    }
    if (custom_estimate_changed) {
        m_custom_fee_estimate.reset();
    }
    if (estimates_changed || custom_estimate_changed) {
        notifyFeePreviewChanged();
    }

    bool pending_changed{m_fee_estimate_pending};
    if (pending_changed) {
        m_fee_estimate_pending = false;
        Q_EMIT feeEstimatePendingChanged();
    }
}

PaymentDraft WalletQmlModel::currentDraft() const
{
    PaymentDraft draft{PaymentDraft::Of(*m_send_recipients, m_maximum_recipient)};
    draft.selected_coins = m_coin_control.ListSelected();
    draft.custom_fee_enabled = m_custom_fee_enabled;
    if (m_custom_fee_enabled) {
        draft.custom_fee_rate = m_custom_fee_rate;
    } else {
        // 0 means no explicit target override (use Core's wallet default).
        draft.target_blocks = m_coin_control.m_confirm_target.value_or(0);
    }
    return draft;
}

WalletPayment::Request WalletQmlModel::paymentRequest() const
{
    WalletPayment::Request request;
    const auto fail = [&request](const QString& error) {
        request.error = error;
        return request;
    };
    if (!m_session) {
        return fail(tr("Enter at least one valid recipient to continue."));
    }
    // Change could go to an address the rescan hasn't reached.
    if (newAddressesPaused()) {
        return fail(tr("This wallet's import hasn't finished, so it can't send yet."));
    }
    if (!m_send_recipients || m_send_recipients->recipients().empty()) {
        return fail(tr("Enter at least one valid recipient to continue."));
    }
    if (!m_send_recipients->allValid()) {
        return fail(m_send_recipients->validationError());
    }
    auto recipients = BuildRecipients(*m_send_recipients, m_maximum_recipient);
    if (!recipients.has_value()) {
        return fail(tr("Enter at least one valid recipient to continue."));
    }

    wallet::CCoinControl coin_control{m_coin_control};
    ApplySelectedInputsPolicy(coin_control, m_session->avoidReuse());
    if (m_custom_fee_enabled) {
        const auto custom_fee_rate_per_kvb = ParseCustomFeeRatePerKvB(m_custom_fee_rate, MinimumCustomFeeRatePerKvB(m_session.get()));
        if (!custom_fee_rate_per_kvb.has_value()) {
            return fail(QString{});
        }
        coin_control.m_confirm_target.reset();
        coin_control.m_feerate = CFeeRate{*custom_fee_rate_per_kvb};
        coin_control.fOverrideFeeRate = true;
    } else {
        coin_control.m_feerate.reset();
        coin_control.fOverrideFeeRate = false;
    }

    request.valid = true;
    request.draft = currentDraft();
    request.recipients = std::move(*recipients);
    request.coin_control = std::move(coin_control);
    request.unit = m_send_recipients->recipients().at(0)->amount()->unit();
    request.target_blocks = static_cast<int>(feeTargetBlocks());
    request.fee_rate = estimatedFeeRate();
    return request;
}

bool WalletQmlModel::prepareTransaction()
{
    return m_payment && m_payment->prepare(paymentRequest());
}

bool WalletQmlModel::prepareTransactionWithPassphrase(const QString& passphrase)
{
    return m_payment && m_payment->prepare(
        paymentRequest(),
        std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)});
}

void WalletQmlModel::applyPreparedPayment(const WalletPayment::PreparedPayment& prepared)
{
    if (!m_payment) return;
    if (currentDraft() != prepared.draft) {
        m_payment->rejectStalePreparedPayment();
        return;
    }
    if (prepared.maximum_amount && m_maximum_recipient) {
        // Fee estimates can change between editing and opening review.
        // Show the recipient's actual output amount in the form as well.
        QScopedValueRollback<bool> updating{m_updating_maximum, true};
        m_maximum_recipient->amount()->setSatoshi(*prepared.maximum_amount);
    }
    m_payment->acceptPreparedPayment(prepared);
}

void WalletQmlModel::clearSentDraft(const PaymentDraft& sent)
{
    // The user may have started another payment since.
    if (currentDraft() != sent) return;
    m_send_recipients->clear();
}

bool WalletQmlModel::hasSendDraft() const
{
    if (m_maximum_recipient != nullptr || m_coin_control.HasSelected()) {
        return true;
    }
    if (!m_send_recipients) {
        return false;
    }
    if (m_send_recipients->count() > 1) {
        return true;
    }
    for (const auto* recipient : m_send_recipients->recipients()) {
        if (!recipient) continue;
        if (!recipient->address()->address().trimmed().isEmpty()
            || !recipient->label().trimmed().isEmpty()
            || !recipient->message().trimmed().isEmpty()
            || recipient->amount()->satoshi() > 0
            || recipient->hasPaymentRequest()) {
            return true;
        }
    }
    return false;
}

bool WalletQmlModel::editCurrentPsbtReplacesDraft() const
{
    if (!hasSendDraft()) {
        return false;
    }
    if (!m_payment || !m_payment->currentTransactionCanEdit() || !m_payment->editablePsbtDraft() || !m_send_recipients) {
        return false;
    }
    // PaymentDraft does not store recipient message notes, which replaceDraft() clears.
    for (const auto* recipient : m_send_recipients->recipients()) {
        if (recipient && !recipient->message().trimmed().isEmpty()) {
            return true;
        }
    }

    PaymentDraft replacement = *m_payment->editablePsbtDraft();
    if (replacement.maximum_index >= 0
        && static_cast<size_t>(replacement.maximum_index) < replacement.recipients.size()) {
        replacement.recipients[replacement.maximum_index].amount = 0;
    }
    return currentDraft() != replacement;
}

bool WalletQmlModel::editCurrentPsbt()
{
    return m_payment && m_payment->requestEdit();
}

void WalletQmlModel::applyEditablePsbtDraft(const PaymentDraft& draft)
{
    if (!m_payment || !m_send_recipients) return;
    ++m_custom_fee_lookup_id;
    const unsigned int previous_target = feeTargetBlocks();
    m_coin_control.m_confirm_target.reset();
    if (feeTargetBlocks() != previous_target) {
        Q_EMIT feeTargetBlocksChanged();
    }
    setMaximumRecipient(nullptr);
    m_send_recipients->replaceDraft(draft.recipients);
    setSelectedCoins(draft.selected_coins);
    setCustomFeeEnabled(true);
    setCustomFeeRate(draft.custom_fee_rate);
    if (draft.maximum_index >= 0 && draft.maximum_index < m_send_recipients->count()) {
        setMaximumRecipient(m_send_recipients->recipients().at(draft.maximum_index));
    }
    m_payment->completeEditCurrentPsbt();
}

void WalletQmlModel::resetDraftFeeOverrides()
{
    ++m_custom_fee_lookup_id;
    const bool custom_enabled_changed = m_custom_fee_enabled;
    const bool was_valid = customFeeRateValid();
    const bool custom_rate_changed = !m_custom_fee_rate.isEmpty();
    const unsigned int previous_target = feeTargetBlocks();
    const bool had_target_override = m_coin_control.m_confirm_target.has_value();

    m_custom_fee_enabled = false;
    m_custom_fee_rate.clear();
    m_custom_fee_rate_auto_suggested = false;
    m_custom_fee_estimate.reset();
    m_coin_control.m_confirm_target.reset();

    const bool target_changed = (feeTargetBlocks() != previous_target);
    if (custom_enabled_changed) {
        Q_EMIT customFeeEnabledChanged();
    }
    if (custom_rate_changed) {
        Q_EMIT customFeeRateChanged();
        if (was_valid != customFeeRateValid()) {
            Q_EMIT customFeeRateValidChanged();
        }
    }
    if (target_changed) {
        Q_EMIT feeTargetBlocksChanged();
    }
    if (custom_enabled_changed || custom_rate_changed || target_changed || had_target_override) {
        notifyFeePreviewChanged();
        scheduleFeeEstimates();
    }
}

QStringList WalletQmlModel::pendingRebroadcastTxids() const
{
    QStringList txids(m_pending_rebroadcast_txids.cbegin(), m_pending_rebroadcast_txids.cend());
    txids.sort();
    return txids;
}

void WalletQmlModel::clearPendingRebroadcasts()
{
    if (m_pending_rebroadcast_txids.isEmpty()) return;
    m_pending_rebroadcast_txids.clear();
    Q_EMIT pendingRebroadcastTxidsChanged();
}

QString WalletQmlModel::rebroadcastFeedbackTxid() const
{
    return m_rebroadcast_feedback.empty() ? QString{} : m_rebroadcast_feedback.front().txid;
}

QString WalletQmlModel::rebroadcastFeedbackError() const
{
    return m_rebroadcast_feedback.empty() ? QString{} : m_rebroadcast_feedback.front().error;
}

bool WalletQmlModel::rebroadcastFeedbackIsError() const
{
    return !m_rebroadcast_feedback.empty() && m_rebroadcast_feedback.front().isError();
}

void WalletQmlModel::dismissRebroadcastFeedback()
{
    if (m_rebroadcast_feedback.empty()) return;
    m_rebroadcast_feedback.pop_front();
    Q_EMIT rebroadcastFeedbackChanged();
    if (!m_rebroadcast_feedback.empty()) {
        Q_EMIT rebroadcastFeedbackPresented();
    }
}

void WalletQmlModel::clearRebroadcastFeedback()
{
    if (m_rebroadcast_feedback.empty()) return;
    m_rebroadcast_feedback.clear();
    Q_EMIT rebroadcastFeedbackChanged();
}

void WalletQmlModel::finishRebroadcastTransaction(const QString& txid, const QString& error)
{
    if (m_pending_rebroadcast_txids.remove(txid)) {
        Q_EMIT pendingRebroadcastTxidsChanged();
    }
    RebroadcastNotice notice{txid, error};
    if (m_rebroadcast_feedback.empty()) {
        m_rebroadcast_feedback.push_back(std::move(notice));
        Q_EMIT rebroadcastFeedbackChanged();
        Q_EMIT rebroadcastFeedbackPresented();
    } else if (m_rebroadcast_feedback.front().isError()) {
        // Keep an active error visible until explicitly dismissed. Keep queued
        // errors in FIFO order ahead of at most one trailing transient success
        // so repeated successes never postpone an error.
        if (notice.isError()) {
            const auto insert_pos = !m_rebroadcast_feedback.back().isError()
                ? m_rebroadcast_feedback.end() - 1
                : m_rebroadcast_feedback.end();
            m_rebroadcast_feedback.insert(insert_pos, std::move(notice));
        } else if (!m_rebroadcast_feedback.back().isError()) {
            m_rebroadcast_feedback.back() = std::move(notice);
        } else {
            m_rebroadcast_feedback.push_back(std::move(notice));
        }
    } else {
        // Active notice is a transient success; by invariant no errors are queued
        // behind it, so a newer result replaces it directly.
        m_rebroadcast_feedback.front() = std::move(notice);
        Q_EMIT rebroadcastFeedbackChanged();
        Q_EMIT rebroadcastFeedbackPresented();
    }
    Q_EMIT transactionRebroadcastFinished(txid, error);
}

void WalletQmlModel::rebroadcastTransaction(const QString& txid)
{
    if (!available()) {
        finishRebroadcastTransaction(txid, tr("The wallet is not available."));
        return;
    }
    const auto txid_opt{Txid::FromHex(txid.toStdString())};
    if (!txid_opt.has_value()) {
        finishRebroadcastTransaction(txid, tr("Could not parse transaction id: %1").arg(txid));
        return;
    }

    const QString canonical_txid{QString::fromStdString(txid_opt->ToString())};
    if (m_pending_rebroadcast_txids.contains(canonical_txid)) {
        return;
    }
    m_pending_rebroadcast_txids.insert(canonical_txid);
    Q_EMIT pendingRebroadcastTxidsChanged();

    const QPointer<WalletQmlModel> guard{this};
    const bool queued = m_session->post([guard, canonical_txid, target = *txid_opt](interfaces::Wallet& wallet) {
        bool succeeded{false};
        QString error;
        try {
            const auto result{wallet.rebroadcastTransaction(target)};
            if (result) {
                succeeded = true;
            } else {
                error = LocalizedString(result.error().message);
                if (error.isEmpty()) {
                    error = tr("Could not rebroadcast transaction.");
                }
            }
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
            if (error.isEmpty()) {
                error = tr("Unexpected exception while rebroadcasting the transaction.");
            }
        } catch (...) {
            error = tr("Unexpected exception while rebroadcasting the transaction.");
        }
        guithread::PostToGui([guard, canonical_txid, succeeded, error = std::move(error)]() {
            if (!guard || guard->m_stopping || guard->m_unload_requested->load()) return;
            guard->finishRebroadcastTransaction(canonical_txid, succeeded ? QString{} : error);
        });
    });

    if (!queued) {
        finishRebroadcastTransaction(canonical_txid, tr("Could not schedule the rebroadcast job in the background."));
    }
}
void WalletQmlModel::selectCoin(const COutPoint& output)
{
    const bool was_selected{m_coin_control.IsSelected(output)};
    m_coin_control.Select(output);
    if (!was_selected) {
        m_cached_selected_available_balance.reset();
        Q_EMIT sendAmountExhaustsBalanceChanged();
        refreshSelectedBalance();
    }
    scheduleFeeEstimates();
}

void WalletQmlModel::unselectCoin(const COutPoint& output)
{
    const bool was_selected{m_coin_control.IsSelected(output)};
    m_coin_control.UnSelect(output);
    if (was_selected) {
        m_cached_selected_available_balance.reset();
        Q_EMIT sendAmountExhaustsBalanceChanged();
        refreshSelectedBalance();
    }
    scheduleFeeEstimates();
}

bool WalletQmlModel::isSelectedCoin(const COutPoint& output)
{
    return m_coin_control.IsSelected(output);
}

std::vector<COutPoint> WalletQmlModel::listSelectedCoins() const
{
    return m_coin_control.ListSelected();
}

void WalletQmlModel::clearSelectedCoins()
{
    setMaximumRecipient(nullptr);
    if (m_coin_control.HasSelected()) setSelectedCoins({});
}

void WalletQmlModel::setSelectedCoins(const std::vector<COutPoint>& outputs)
{
    // Restoring a cancelled coin-picker edit preserves the maximum recipient.
    m_coin_control.UnSelectAll();
    for (const auto& output : outputs) m_coin_control.Select(output);
    m_cached_selected_available_balance.reset();
    if (m_coins_list_model) m_coins_list_model->refreshSelection();
    Q_EMIT sendAmountExhaustsBalanceChanged();
    refreshSelectedBalance();
    scheduleFeeEstimates();
}

unsigned int WalletQmlModel::feeTargetBlocks() const
{
    return m_coin_control.m_confirm_target.value_or(m_default_fee_target);
}

void WalletQmlModel::setFeeTargetBlocks(unsigned int target_blocks)
{
    if (!m_custom_fee_enabled) {
        ++m_custom_fee_lookup_id;
    }
    const unsigned int previous_target = feeTargetBlocks();
    if (m_coin_control.m_confirm_target != target_blocks) {
        m_coin_control.m_confirm_target = target_blocks;
        const bool missing_preview = !m_custom_fee_enabled && !m_fee_estimates.contains(target_blocks);
        updateMaximumAmount();
        if (feeTargetBlocks() != previous_target) {
            Q_EMIT feeTargetBlocksChanged();
        }
        notifyFeePreviewChanged();
        if (m_unavailable_fee_targets.contains(target_blocks) || missing_preview) {
            scheduleFeeEstimates();
        }
    }
}

void WalletQmlModel::setCustomFeeEnabled(const bool enabled)
{
    if (!enabled) {
        ++m_custom_fee_lookup_id;
    }
    if (m_custom_fee_enabled != enabled) {
        m_custom_fee_enabled = enabled;
        Q_EMIT customFeeEnabledChanged();
        notifyFeePreviewChanged();
        scheduleFeeEstimates();
    }
}

void WalletQmlModel::setCustomFeeRate(const QString& fee_rate)
{
    const QString trimmed_fee_rate = fee_rate.trimmed();
    const bool was_valid = customFeeRateValid();
    m_custom_fee_rate_auto_suggested = false;

    if (m_custom_fee_rate == trimmed_fee_rate) {
        return;
    }

    m_custom_fee_rate = trimmed_fee_rate;
    m_custom_fee_estimate.reset();
    const quint64 lookup_id = ++m_custom_fee_lookup_id;

    if (m_session) {
        if (const auto requested_rate = ParseCustomFeeRatePerKvB(m_custom_fee_rate, MinimumCustomFeeRatePerKvB(m_session.get()))) {
            const wallet::CCoinControl base_control{m_coin_control};
            const QPointer<WalletQmlModel> guard{this};
            m_session->post([guard, lookup_id, base_control, requested = *requested_rate](interfaces::Wallet& wallet) {
                std::array<CAmount, CUSTOM_FEE_TARGETS.size()> target_rates{};
                for (size_t i = 0; i < CUSTOM_FEE_TARGETS.size(); ++i) {
                    wallet::CCoinControl control{base_control};
                    control.m_feerate.reset();
                    control.m_confirm_target = CUSTOM_FEE_TARGETS[i];
                    target_rates[i] = wallet.getMinimumFee(FEE_RATE_BASIS_VBYTES, control, nullptr, nullptr);
                }

                // When the estimator has no target-specific data, moving the thumb
                // would imply a confirmation estimate we do not actually have.
                if (!std::any_of(target_rates.begin() + 1, target_rates.end(), [&](CAmount rate) {
                        return rate != target_rates.front();
                    })) {
                    return;
                }
                unsigned int inferred_target = CUSTOM_FEE_TARGETS.back();
                for (size_t i = 0; i < CUSTOM_FEE_TARGETS.size(); ++i) {
                    if (target_rates[i] > 0 && requested >= target_rates[i]) {
                        inferred_target = CUSTOM_FEE_TARGETS[i];
                        break;
                    }
                }
                guithread::PostToGui([guard, lookup_id, inferred_target] {
                    if (!guard || guard->m_stopping || lookup_id != guard->m_custom_fee_lookup_id) return;
                    guard->setFeeTargetBlocks(inferred_target);
                });
            });
        }
    }

    Q_EMIT customFeeRateChanged();
    if (was_valid != customFeeRateValid()) {
        Q_EMIT customFeeRateValidChanged();
    }
    notifyFeePreviewChanged();
    scheduleFeeEstimates();
}

void WalletQmlModel::setDisplayUnit(int unit)
{
    if (unit != m_display_unit) {
        m_display_unit = unit;
        if (m_address_list_model) {
            m_address_list_model->setDisplayUnit(unit);
        }
        if (m_bump_transaction_model) {
            m_bump_transaction_model->setDisplayUnit(unit);
        }
        m_payment->setDisplayUnit(unit);
        Q_EMIT balanceChanged();
        Q_EMIT displayUnitChanged(unit);
    }
}

void WalletQmlModel::subscribeToWalletSignals()
{
    if (m_stopping || !m_session) return;
    connect(m_session.get(), &WalletSession::statusChanged, this, [this] {
        if (m_stopping) return;
        refreshSecurityState();
        refreshBalance();
    });
    connect(m_session.get(), &WalletSession::addressBookChanged, this, [this] {
        if (!m_stopping) Q_EMIT addressListChanged();
    });
    const QPointer<WalletQmlModel> guard{this};
    connect(m_session.get(), &WalletSession::canGetAddressesChanged, this, [this, guard] {
        if (m_stopping || !m_session) return;
        m_session->post([guard](interfaces::Wallet& w) {
            auto types = WalletSession::SupportedReceiveAddressTypes(w);
            guithread::PostToGui([guard, types = std::move(types)]() mutable {
                if (guard && !guard->m_stopping) {
                    guard->setSupportedReceiveAddressTypes(std::move(types));
                }
            });
        });
    });
    connect(m_session.get(), &WalletSession::transactionChanged, this,
            [this](const Txid& id, ChangeType change, bool during_scan, quint64 event_seq) {
                if (m_stopping) return;
                std::optional<quint64> notification_generation;
                if (change == CT_NEW && !during_scan && event_seq > m_notification_min_seq) {
                    notification_generation = m_notification_generation;
                }
                handleReceiveTransactionUpdate(id, change, notification_generation);
            });
    auto handle_unload = [this] {
        if (m_stopping) return;
        m_unload_requested->store(true);
        if (m_receive_address_model) m_receive_address_model->setAvailable(false);
        if (m_payment) m_payment->setAvailable(false);
        clearPendingRebroadcasts();
        clearRebroadcastFeedback();
        Q_EMIT availableChanged();
        Q_EMIT walletUnloaded();
    };
    connect(m_session.get(), &WalletSession::unloaded, this, handle_unload);
    if (m_session->isUnloaded()) {
        guithread::PostToGui([guard, handle_unload] {
            if (guard && !guard->m_stopping) handle_unload();
        });
    }
}

void WalletQmlModel::refreshSecurityState()
{
    if (m_security_model) m_security_model->refreshState();
}

void WalletQmlModel::setSettingsError(const QString& error)
{
    if (m_settings_error != error) {
        m_settings_error = error;
        Q_EMIT settingsErrorChanged();
    }
}
