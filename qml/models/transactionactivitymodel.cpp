// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/transactionactivitymodel.h>

#include <qml/asynctask.h>
#include <qml/bitcoinunits.h>
#include <qml/guithread.h>
#include <qml/models/transactionflow.h>
#include <qml/models/walletqmlmodel.h>

#include <core_io.h>
#include <key_io.h>

#include <QDateTime>

#include <exception>
#include <tuple>
#include <utility>

namespace {
using Type = TransactionActivity::Type;
using Direction = TransactionAction::Direction;

int LegacyType(Type type)
{
    switch (type) {
    case Type::Send: return Transaction::SendToAddress;
    case Type::Receive: return Transaction::RecvWithAddress;
    case Type::Mined: return Transaction::Generated;
    case Type::Consolidation:
    case Type::Split:
    case Type::InternalTransfer: return Transaction::SendToSelf;
    default: return Transaction::Other;
    }
}

} // namespace

TransactionActivityModel::TransactionActivityModel(WalletQmlModel* wallet_model)
    : QAbstractListModel(wallet_model)
    , m_wallet_model(wallet_model)
    , m_display_unit(wallet_model->displayUnit())
{
    if (const auto session = wallet_model->walletSession()) {
        m_read_task = std::make_unique<execution::AsyncTask>(
            session->strand(), execution::SingleFlightPolicy::Coalesce);
    }
    connect(wallet_model, &WalletQmlModel::transactionChanged, this, &TransactionActivityModel::updateTransaction);
    connect(wallet_model, &WalletQmlModel::addressListChanged, this, [this] {
        ++m_generation;
        m_pending.labels = true;
        schedule();
    });
    connect(wallet_model->receiveRequests(), &ReceiveRequestHistoryModel::entriesChanged, this, [this] {
        if (m_stopped) return;
        if (!m_wallet_model->receiveRequestReconciliationApplying()) {
            if (!m_request_rebuild_pending) rebuildRows();
            return;
        }
        if (m_request_rebuild_pending) return;
        m_request_rebuild_pending = true;
        QTimer::singleShot(0, this, [this] {
            m_request_rebuild_pending = false;
            if (!m_stopped) rebuildRows();
        });
    });
    connect(wallet_model, &WalletQmlModel::displayUnitChanged, this, &TransactionActivityModel::setDisplayUnit);
    connect(wallet_model, &WalletQmlModel::walletUnloaded, this, &TransactionActivityModel::stop);
    connect(&m_timer, &QTimer::timeout, this, &TransactionActivityModel::poll);
    reload();
    if (m_read_task) m_timer.start(1000);
}

execution::Executor* TransactionActivityModel::exportExecutor() const
{
    const auto session = m_wallet_model->walletSession();
    return session ? &session->pool() : nullptr;
}

int TransactionActivityModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant TransactionActivityModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.model() != this || index.column() != 0 || index.row() < 0 || index.row() >= m_rows.size()) return {};
    return m_rows.at(index.row()).value(role);
}

QHash<int, QByteArray> TransactionActivityModel::roleNames() const
{
    return {
        {AddressRole, "address"}, {AmountRole, "amount"},
        {DateTimeRole, "date"}, {DepthRole, "depth"},
        {LabelRole, "label"}, {StatusRole, "status"},
        {TypeRole, "type"}, {TxidRole, "txid"},
        {CanBumpRole, "canBump"}, {CanRebroadcastRole, "canRebroadcast"},
        {ReplacesTxidRole, "replacesTxid"},
        {ReplacedByTxidRole, "replacedByTxid"}, {TimestampRole, "timestamp"},
        {IsPendingRequestRole, "isPendingRequest"}, {RequestIdRole, "requestId"},
        {NetAmountSatRole, "netAmountSat"},
        {IdRole, "activityId"}, {ActivityTypeRole, "activityType"},
        {ActionsRole, "actions"}, {PreviewActionsRole, "previewActions"}, {ActionCountRole, "actionCount"},
        {WalletDebitSatRole, "walletDebitSat"}, {WalletCreditSatRole, "walletCreditSat"},
        {FeeSatRole, "feeSat"}, {FeeKnownRole, "feeKnown"},
        {StatusKnownRole, "statusKnown"}, {IsPendingRole, "isPending"},
        {IsInactiveRole, "isInactive"}, {PaymentRequestsRole, "paymentRequests"},
        {HasPaymentRequestRole, "hasPaymentRequest"}, {SearchTextRole, "searchText"},
        {BlocksToMaturityRole, "blocksToMaturity"},
    };
}

namespace {
QString AddressLabel(interfaces::Wallet& wallet, const QString& address)
{
    if (address.isEmpty()) return {};
    const auto destination = DecodeDestination(address.toStdString());
    if (!IsValidDestination(destination)) return {};
    std::string label;
    if (wallet.getAddress(destination, &label, nullptr)) return QString::fromStdString(label);
    return {};
}
}

void TransactionActivityModel::updateLabels(interfaces::Wallet& wallet, Record& record)
{
    record.labels.clear();
    for (const auto& action : record.activity.actions) {
        record.labels.append(AddressLabel(wallet, action.address));
    }
}

bool TransactionActivityModel::updateStatus(interfaces::Wallet& wallet, Record& record)
{
    interfaces::WalletTxStatus status{};
    int blocks{0};
    int64_t block_time{0};
    const uint256 txid{uint256::FromHex(record.activity.txid.toStdString()).value()};
    if (!wallet.tryGetTxStatus(Txid::FromUint256(txid), status, blocks, block_time)) {
        // Preserve the last known cached status snapshot (including rebroadcast
        // eligibility) when cs_wallet is transiently busy; callers queue a retry.
        return false;
    }

    record.status_known = true;
    record.depth = status.depth_in_main_chain;
    record.blocks_to_maturity = status.blocks_to_maturity;
    record.block_height = record.depth > 0 ? status.block_height : 0;
    const bool rebroadcast_candidate = record.depth == 0 && !status.is_abandoned && record.activity.type != Type::Mined;
    bool in_mempool{true};
    if (rebroadcast_candidate) {
        interfaces::WalletTxStatus details_status{};
        std::vector<std::string> messages;
        std::vector<std::string> payment_requests;
        int details_blocks{0};
        bool details_in_mempool{false};
        const auto details_wtx = wallet.getWalletTxDetails(
            Txid::FromUint256(txid), details_status, messages, payment_requests, details_in_mempool, details_blocks);
        if (details_wtx.tx) {
            in_mempool = details_in_mempool;
        }
    }
    record.can_rebroadcast = rebroadcast_candidate && wallet.transactionCanBeBroadcast(Txid::FromUint256(txid));
    if (record.activity.type == Type::Mined) {
        record.status = !status.is_in_main_chain ? Transaction::NotAccepted
            : status.blocks_to_maturity > 0 ? Transaction::Immature : Transaction::Confirmed;
    } else {
        record.status = record.depth < 0 ? Transaction::Conflicted
            : status.is_abandoned ? Transaction::Abandoned
            : record.depth == 0 ? (in_mempool ? Transaction::Unconfirmed : Transaction::NotAccepted)
            : record.depth < 6 ? Transaction::Confirming : Transaction::Confirmed;
    }
    return true;
}

TransactionActivityModel::~TransactionActivityModel()
{
    stop();
}

void TransactionActivityModel::stop()
{
    if (m_stopped) return;
    m_stopped = true;
    m_timer.stop();
    if (m_read_task) m_read_task->stop();
    m_pending = {};
    m_loading = m_details_loading = false;
    Q_EMIT detailSourceUpdated({}, true);
    Q_EMIT loadingChanged();
}

void TransactionActivityModel::Work::merge(const Work& other)
{
    reload |= other.reload;
    labels |= other.labels;
    statuses |= other.statuses;
    poll |= other.poll;
    details |= other.details;
    transactions.unite(other.transactions);
}

void TransactionActivityModel::reload()
{
    ++m_generation;
    m_pending.reload = true;
    schedule();
}

void TransactionActivityModel::updateTransaction(const QString& txid, int change)
{
    Q_UNUSED(change);
    ++m_generation;
    m_pending.transactions.insert(txid);
    schedule();
}

void TransactionActivityModel::refreshStatuses()
{
    m_pending.statuses = true;
    schedule();
}

void TransactionActivityModel::poll()
{
    m_pending.poll = true;
    schedule();
}

TransactionActivityModel::DetailStatus TransactionActivityModel::computeDetailStatus() const
{
    if (m_detail_txid.isEmpty()) return DetailNone;
    if (m_detail_missing) return m_detail_was_present ? DetailRemoved : DetailMissing;
    if (!m_load_error.isEmpty() && !m_details_loading) return DetailError;
    return m_detail_was_present ? DetailReady : DetailLoading;
}

void TransactionActivityModel::clearTransactionDetails()
{
    if (m_stopped) return;
    const bool had_txid = !m_detail_txid.isEmpty();
    if (!had_txid && !m_detail_was_present && !m_details_loading && !m_detail_missing && !m_detail_can_bump
        && m_detail_flow.isEmpty() && !m_detail_flow_resolved && m_detail_labels.isEmpty()
        && m_detail_raw_transaction.isEmpty() && !m_pending.details) {
        return;
    }
    const DetailStatus previous_status = m_detail_status;
    ++m_detail_generation;
    m_detail_txid.clear();
    m_detail_was_present = false;
    m_detail_flow.clear();
    m_detail_flow_resolved = false;
    m_detail_labels.clear();
    m_detail_raw_transaction.clear();
    m_detail_can_bump = false;
    m_detail_missing = false;
    m_details_loading = false;
    m_pending.details = false;
    const bool settle_loading = m_loading && m_pending.empty() && (!m_read_task || !m_read_task->busy());
    if (settle_loading) m_loading = false;
    m_detail_status = computeDetailStatus();
    if (had_txid) Q_EMIT detailTxidChanged();
    if (m_detail_status != previous_status) Q_EMIT detailStatusChanged();
    Q_EMIT transactionDetailsChanged();
    if (settle_loading) Q_EMIT loadingChanged();
}

void TransactionActivityModel::requestTransactionDetails(const QString& txid)
{
    if (m_stopped) return;
    if (txid.isEmpty()) {
        clearTransactionDetails();
        return;
    }
    const DetailStatus previous_status = m_detail_status;
    ++m_detail_generation;
    const bool txid_changed = (m_detail_txid != txid);
    const bool present = m_transactions.contains(txid);
    if (txid_changed) {
        m_detail_flow.clear();
        m_detail_flow_resolved = false;
        m_detail_labels.clear();
        m_detail_raw_transaction.clear();
        m_detail_can_bump = false;
        m_detail_was_present = present;
    } else {
        m_detail_was_present = m_detail_was_present || present;
    }
    m_detail_txid = txid;
    if (m_detail_flow.isEmpty()) {
        m_detail_flow_resolved = false;
        m_detail_raw_transaction.clear();
        m_detail_can_bump = false;
        const auto record = m_transactions.constFind(txid);
        if (record != m_transactions.cend()) {
            interfaces::WalletTx cached{};
            cached.tx = record->transaction;
            cached.debit = record->activity.wallet_debit;
            cached.txin_is_mine = record->inputs_mine;
            cached.txout_is_mine = record->outputs_mine;
            cached.txout_is_change = record->outputs_change;
            // Wallet outputs and their request notes can be shown before any
            // input lookup or fee-bump check finishes. Unknown inputs remain
            // unknown; hidden outputs only need their count and total amount.
            m_detail_flow = BuildTransactionFlow(cached, {}, true);
        }
    }
    m_detail_missing = false;
    m_details_loading = true;
    m_pending.details = true;
    const bool emit_loading = scheduleWork();
    m_detail_status = computeDetailStatus();
    if (txid_changed) Q_EMIT detailTxidChanged();
    if (m_detail_status != previous_status) Q_EMIT detailStatusChanged();
    Q_EMIT transactionDetailsChanged();
    if (emit_loading) Q_EMIT loadingChanged();
}

bool TransactionActivityModel::scheduleWork(bool* cleared_error)
{
    if (m_stopped || m_pending.empty() || !m_read_task) return false;
    const bool clear_error = !m_load_error.isEmpty() && (m_pending.reload || m_pending.details);
    if (cleared_error) *cleared_error = clear_error;
    const bool emit_loading = !m_loading || clear_error;
    if (emit_loading) {
        m_loading = true;
        if (clear_error) m_load_error.clear();
    }
    // Merge notifications in Work until the current snapshot is applied.
    // Building a follow-up earlier would copy the stale transaction cache.
    if (!m_read_task->busy() && !m_scheduled) {
        m_scheduled = true;
        QTimer::singleShot(0, this, &TransactionActivityModel::startWork);
    }
    return emit_loading;
}

void TransactionActivityModel::schedule()
{
    const DetailStatus previous_status = m_detail_status;
    bool cleared_error = false;
    const bool emit_loading = scheduleWork(&cleared_error);
    m_detail_status = computeDetailStatus();
    if (m_detail_status != previous_status) Q_EMIT detailStatusChanged();
    if (cleared_error && !m_detail_txid.isEmpty()) {
        Q_EMIT transactionDetailsChanged();
    }
    if (emit_loading) Q_EMIT loadingChanged();
}

void TransactionActivityModel::startWork()
{
    m_scheduled = false;
    if (m_stopped || !m_read_task || m_read_task->busy()) return;
    if (m_pending.empty()) {
        if (m_loading) {
            m_loading = false;
            Q_EMIT loadingChanged();
        }
        return;
    }
    const auto session = m_wallet_model->walletSession();
    if (!session) return;
    const Work work = std::exchange(m_pending, {});
    const auto generation = m_generation, detail_generation = m_detail_generation;
    Snapshot snapshot;
    snapshot.records = m_transactions;
    snapshot.retry = m_retry;
    snapshot.tip = m_last_tip;
    snapshot.detail_txid = m_detail_txid;
    snapshot.raw_transaction = m_detail_raw_transaction;
    snapshot.flow = m_detail_flow;
    snapshot.flow_resolved = m_detail_flow_resolved;
    snapshot.detail_labels = m_detail_labels;
    snapshot.can_bump = m_detail_can_bump;
    snapshot.detail_missing = m_detail_missing;
    const auto finish = [this, work, generation, detail_generation](std::optional<Snapshot> result) {
        const DetailStatus previous_status = m_detail_status;
        const bool previous_loading = m_loading;
        const QString previous_load_error = m_load_error;
        bool emit_details = false;
        if (generation != m_generation) {
            // A wallet notification or reload superseded this snapshot.
            Work retry_work = work;
            retry_work.details = retry_work.details && !m_detail_txid.isEmpty();
            m_pending.merge(retry_work);
        } else if (!result) {
            const bool detail_current = (detail_generation == m_detail_generation);
            const bool has_history_work = work.reload || work.labels || work.statuses || work.poll || !work.transactions.isEmpty();
            if (detail_current || has_history_work) {
                m_load_error = tr("Wallet activity could not be loaded. Please try again.");
            }
            if (detail_current) {
                m_details_loading = false;
                emit_details = !m_detail_txid.isEmpty();
            }
        } else {
            m_transactions = std::move(result->records);
            m_retry = std::move(result->retry);
            m_last_tip = result->tip;
            const bool detail_current = (detail_generation == m_detail_generation);
            if (detail_current) {
                m_detail_flow = std::move(result->flow);
                m_detail_flow_resolved = result->flow_resolved;
                m_detail_raw_transaction = std::move(result->raw_transaction);
                m_detail_labels = std::move(result->detail_labels);
                m_detail_can_bump = result->can_bump;
                m_detail_missing = result->detail_missing;
                m_details_loading = false;
                if (!m_detail_missing && !m_detail_txid.isEmpty() && m_transactions.contains(m_detail_txid)) {
                    m_detail_was_present = true;
                }
            }
            if (result->rows_changed) {
                syncRows();
                emit_details = true;
            } else if (detail_current && result->details_changed) {
                emit_details = true;
            }
        }
        m_detail_status = computeDetailStatus();
        const bool status_changed = (m_detail_status != previous_status);
        m_loading = !m_pending.empty();
        if (status_changed) Q_EMIT detailStatusChanged();
        if (emit_details && (!status_changed || detail_generation == m_detail_generation)) {
            Q_EMIT transactionDetailsChanged();
        }
        if (m_loading != previous_loading || m_load_error != previous_load_error) {
            Q_EMIT loadingChanged();
        }
        if (!result) {
            Q_EMIT detailSourceUpdated({}, true);
        } else if (result->rows_changed) {
            const bool reload_all = work.reload || work.labels || work.statuses || work.poll;
            Q_EMIT detailSourceUpdated(reload_all ? QSet<QString>{} : work.transactions, reload_all);
        }
        schedule();
    };
    const bool accepted = session->run(*m_read_task,
        [snapshot = std::move(snapshot), work](interfaces::Wallet& wallet, const std::atomic_bool& cancelled) mutable {
            return readSnapshot(wallet, std::move(snapshot), work, cancelled);
        },
        finish,
        [finish](std::exception_ptr) { finish(std::nullopt); });
    if (!accepted) finish(std::nullopt);
}

TransactionActivityModel::Snapshot TransactionActivityModel::readSnapshot(
    interfaces::Wallet& wallet, Snapshot snapshot, const Work& work, const std::atomic_bool& cancelled)
{
    const auto read_record = [&](const interfaces::WalletTx& wtx) {
        auto activity = TransactionActivity::fromWalletTx(wtx);
        if (!activity) return;
        Record record = snapshot.records.value(activity->txid);
        record.activity = std::move(*activity);
        record.transaction = wtx.tx;
        record.inputs_mine = wtx.txin_is_mine;
        record.outputs_mine = wtx.txout_is_mine;
        record.outputs_change = wtx.txout_is_change;
        updateLabels(wallet, record);
        if (updateStatus(wallet, record)) snapshot.retry.remove(record.activity.txid);
        else snapshot.retry.insert(record.activity.txid);
        snapshot.records.insert(record.activity.txid, record);
    };
    if (work.reload) {
        QSet<QString> present;
        for (const auto& wtx : wallet.getWalletTxs()) {
            if (cancelled.load()) return snapshot;
            if (wtx.tx) present.insert(QString::fromStdString(wtx.tx->GetHash().ToString()));
            read_record(wtx);
        }
        for (auto it = snapshot.records.begin(); it != snapshot.records.end();) {
            if (!present.contains(it.key())) {
                snapshot.retry.remove(it.key());
                it = snapshot.records.erase(it);
            } else ++it;
        }
    }
    for (const auto& txid : work.transactions) {
        if (cancelled.load()) return snapshot;
        const auto hash = uint256::FromHex(txid.toStdString());
        if (!hash) continue;
        const auto tx = wallet.getWalletTx(Txid::FromUint256(*hash));
        if (tx.tx) read_record(tx);
        else { snapshot.records.remove(txid); snapshot.retry.remove(txid); }
    }
    if (work.labels) {
        for (auto& record : snapshot.records) {
            if (cancelled.load()) return snapshot;
            updateLabels(wallet, record);
        }
    }
    bool statuses = work.statuses;
    if (work.poll) {
        interfaces::WalletBalances balances{};
        uint256 tip;
        if (wallet.tryGetBalances(balances, tip) && (!snapshot.tip || *snapshot.tip != tip)) {
            snapshot.tip = tip;
            statuses = true;
        }
    }
    const auto is_depth_zero_poll_candidate = [](const Record& r) {
        return r.status_known && r.depth == 0
            && (r.status == Transaction::Unconfirmed
                || (r.status == Transaction::NotAccepted
                    && r.activity.type != Type::Mined
                    && r.activity.replaced_by_txid.isEmpty()));
    };
    const bool retry = work.poll && !snapshot.retry.isEmpty();
    const bool check_unconfirmed = work.poll && std::any_of(snapshot.records.cbegin(), snapshot.records.cend(),
        is_depth_zero_poll_candidate);
    bool status_changed{false};
    if (statuses || retry || check_unconfirmed) {
        const auto status_state = [](const Record& r) {
            return std::make_tuple(
                r.status_known, r.status, r.depth, r.blocks_to_maturity, r.block_height, r.can_rebroadcast);
        };
        for (auto& record : snapshot.records) {
            if (cancelled.load()) return snapshot;
            const bool is_unconfirmed = is_depth_zero_poll_candidate(record);
            if (!statuses && !snapshot.retry.contains(record.activity.txid) && !(check_unconfirmed && is_unconfirmed)) continue;
            const auto before = status_state(record);
            if (updateStatus(wallet, record)) snapshot.retry.remove(record.activity.txid);
            else snapshot.retry.insert(record.activity.txid);
            if (status_state(record) != before) status_changed = true;
        }
    }
    snapshot.rows_changed = work.reload || work.labels || work.statuses || status_changed || !work.transactions.isEmpty();
    snapshot.details_changed = work.details || snapshot.rows_changed;
    if (snapshot.detail_txid.isEmpty() || cancelled.load()) return snapshot;
    if (!snapshot.details_changed) {
        if (work.poll) {
            const auto it = snapshot.records.constFind(snapshot.detail_txid);
            if (it != snapshot.records.cend()
                && it->status_known
                && it->status == Transaction::Unconfirmed
                && it->activity.replaced_by_txid.isEmpty()) {
                if (const auto hash = uint256::FromHex(snapshot.detail_txid.toStdString())) {
                    const bool can_bump = wallet.transactionCanBeBumped(Txid::FromUint256(*hash));
                    if (can_bump != snapshot.can_bump) {
                        snapshot.can_bump = can_bump;
                        snapshot.details_changed = true;
                    }
                }
            }
        }
        return snapshot;
    }

    // A send-result link may arrive before its queued transaction notification.
    const auto hash = uint256::FromHex(snapshot.detail_txid.toStdString());
    if (hash && !snapshot.records.contains(snapshot.detail_txid)) {
        read_record(wallet.getWalletTx(Txid::FromUint256(*hash)));
        if (snapshot.records.contains(snapshot.detail_txid)) snapshot.rows_changed = true;
    }
    snapshot.detail_missing = !hash || !snapshot.records.contains(snapshot.detail_txid);
    snapshot.can_bump = false;
    if (snapshot.detail_missing) {
        snapshot.flow.clear();
        snapshot.flow_resolved = false;
        snapshot.raw_transaction.clear();
        return snapshot;
    }
    if (!snapshot.flow_resolved || snapshot.flow.isEmpty() || work.reload || !work.transactions.isEmpty()) {
        const auto wtx = wallet.getWalletTx(Txid::FromUint256(*hash));
        if (!wtx.tx) {
            snapshot.detail_missing = true;
            snapshot.flow.clear();
            snapshot.flow_resolved = false;
            snapshot.raw_transaction.clear();
            return snapshot;
        }
        std::map<Txid, CTransactionRef> parents;
        std::vector<std::optional<CTxOut>> prevouts;
        if (!wtx.tx->IsCoinBase()) {
            for (const auto& input : wtx.tx->vin) {
                if (cancelled.load()) return snapshot;
                auto [it, inserted] = parents.try_emplace(input.prevout.hash);
                if (inserted) it->second = wallet.getTx(input.prevout.hash);
                prevouts.push_back(it->second && input.prevout.n < it->second->vout.size()
                    ? std::optional{it->second->vout[input.prevout.n]} : std::nullopt);
            }
        }
        snapshot.flow = BuildTransactionFlow(wtx, prevouts);
        snapshot.flow_resolved = true;
        snapshot.raw_transaction = QString::fromStdString(EncodeHexTx(*wtx.tx));
        snapshot.detail_labels.clear();
    }
    if (work.labels) snapshot.detail_labels.clear();
    for (const QString& side : {QStringLiteral("inputs"), QStringLiteral("outputs")}) {
        for (const auto& value : snapshot.flow.value(side).toList()) {
            if (cancelled.load()) return snapshot;
            const auto address = value.toMap().value("address").toString();
            if (!snapshot.detail_labels.contains(address)) snapshot.detail_labels.insert(address, AddressLabel(wallet, address));
        }
    }
    const auto& record = snapshot.records[snapshot.detail_txid];
    if (record.status_known && record.status == Transaction::Unconfirmed && record.activity.replaced_by_txid.isEmpty()) {
        snapshot.can_bump = wallet.transactionCanBeBumped(Txid::FromUint256(*hash));
    }
    return snapshot;
}

QString TransactionActivityModel::formatAmount(CAmount amount, bool receive) const
{
    const auto unit = QmlBitcoinUnits::fromDisplayUnit(m_display_unit);
    return QmlBitcoinUnits::formatForDisplay(unit, qAbs(amount), receive) + QLatin1Char(' ')
        + QmlBitcoinUnits::label(unit, amount);
}

void TransactionActivityModel::setDisplayUnit(int unit)
{
    if (m_display_unit == unit) return;
    m_display_unit = unit;
    rebuildRows();
}

void TransactionActivityModel::rebuildRows()
{
    syncRows();
    Q_EMIT detailSourceUpdated({}, true);
    Q_EMIT transactionDetailsChanged();
}

void TransactionActivityModel::syncRows()
{
    QMap<QString, QVariantList> requests_by_address;
    auto* history = m_wallet_model->receiveRequests();
    for (int i = 0; i < history->rowCount(); ++i) {
        const QString address = history->index(i).data(ReceiveRequestHistoryModel::AddressRole).toString();
        if (!requests_by_address.contains(address)) requests_by_address.insert(address, history->matchingEntriesForAddress(address));
    }

    QMap<QString, Row> rows;
    QSet<QString> fulfilled;
    for (const auto& record : m_transactions) {
        const auto& tx = record.activity;
        // Replacement metadata is historical. An original transaction that
        // subsequently confirms is active even if the marker is still stored.
        const bool replaced = !tx.replaced_by_txid.isEmpty() && (!record.status_known || record.depth <= 0);
        const bool inactive = replaced || (record.status_known &&
            (record.status == Transaction::Conflicted || record.status == Transaction::Abandoned || record.status == Transaction::NotAccepted));
        QVariantList actions;
        QVariantList preview_actions;
        QVariantList requests;
        QSet<QString> request_ids;
        QStringList search{tx.txid};
        for (size_t i = 0; i < tx.actions.size(); ++i) {
            const auto& action = tx.actions[i];
            const bool receive = action.direction == Direction::Receive;
            // Associate requests with owned outputs, never an external send or
            // the aggregate wallet-input contribution of a mixed transaction.
            const QVariantList matches = action.output_index >= 0 && action.direction != Direction::Send && action.amount > 0
                ? requests_by_address.value(action.address) : QVariantList{};
            // A request's public Name is not a private activity note. An
            // associated request owns the note, including an intentionally
            // empty one; when no request exists, fall back to the address label.
            const QString label = !matches.isEmpty() ? matches.first().toMap().value("noteSelf").toString()
                : record.labels.at(i);
            for (const auto& match : matches) {
                const auto request = match.toMap();
                const QString id = request.value("requestId").toString();
                if (!request_ids.contains(id)) {
                    request_ids.insert(id);
                    requests.append(match);
                    search << request.value("label").toString() << request.value("message").toString()
                           << request.value("noteSelf").toString();
                }
                if (record.status_known && !inactive) fulfilled.insert(id);
            }
            QVariantList inputs;
            for (const auto& input : action.inputs) {
                inputs.append(QVariantMap{{"txid", QString::fromStdString(input.hash.ToString())}, {"outputIndex", input.n}});
            }
            QVariantMap action_map{
                {"actionId", action.id}, {"direction", static_cast<int>(action.direction)},
                {"source", static_cast<int>(action.source)}, {"outputIndex", action.output_index},
                {"inputs", inputs}, {"address", action.address}, {"label", label},
                {"amountKnown", true}, {"amountSat", qint64(action.amount)},
                {"amount", formatAmount(action.amount, receive)},
                {"paymentRequests", matches}, {"hasPaymentRequest", !matches.isEmpty()},
            };
            if (preview_actions.size() < kMaxInlineActions) {
                preview_actions.append(action_map);
            }
            actions.append(action_map);
            search << action.address << label << record.labels.at(i);
        }
        const bool single = actions.size() == 1;
        const QVariantMap first = single ? actions.first().toMap() : QVariantMap{};
        const QString label = single ? first.value("label").toString() : QString{};
        search << label;
        // UI policy: hide rebroadcast for any unconfirmed transaction marked as
        // replaced (replaced_by_txid set and depth <= 0), matching the existing
        // replaced/inactive UI state. Depth-0 NotAccepted transactions without
        // replacement metadata remain eligible even though they are inactive.
        const bool can_rebroadcast = record.status_known && record.can_rebroadcast && !replaced;
        const QString id = QStringLiteral("tx:") + tx.txid;
        rows.insert(id, {
            {IdRole, id}, {TxidRole, tx.txid}, {LabelRole, label},
            {AddressRole, single ? first.value("address") : QVariant{QString{}}},
            {TimestampRole, tx.timestamp},
            {DateTimeRole, QDateTime::fromSecsSinceEpoch(tx.timestamp)},
            {NetAmountSatRole, qint64(tx.walletImpact())},
            {AmountRole, formatAmount(tx.walletImpact(), tx.walletImpact() > 0)},
            {TypeRole, LegacyType(tx.type)}, {ActivityTypeRole, static_cast<int>(tx.type)},
            {DepthRole, record.depth}, {StatusRole, record.status},
            {StatusKnownRole, record.status_known}, {BlocksToMaturityRole, record.blocks_to_maturity},
            {CanBumpRole, false}, {CanRebroadcastRole, can_rebroadcast}, {IsInactiveRole, inactive},
            {ReplacesTxidRole, tx.replaces_txid}, {ReplacedByTxidRole, tx.replaced_by_txid},
            {IsPendingRole, record.status_known && !inactive && record.depth == 0},
            {IsPendingRequestRole, false}, {RequestIdRole, QString{}},
            {WalletDebitSatRole, qint64(tx.wallet_debit)}, {WalletCreditSatRole, qint64(tx.wallet_credit)},
            {FeeKnownRole, tx.fee.has_value()}, {FeeSatRole, tx.fee ? QVariant{qint64(*tx.fee)} : QVariant{}},
            {ActionsRole, actions}, {PreviewActionsRole, preview_actions}, {ActionCountRole, actions.size()},
            {PaymentRequestsRole, requests}, {HasPaymentRequestRole, !requests.isEmpty()},
            {SearchTextRole, search.join(QLatin1Char('\n'))},
        });
    }
    for (const auto& matches : requests_by_address) {
        for (const auto& match : matches) {
            const auto request = match.toMap();
            const QString request_id = request.value("requestId").toString();
            if (fulfilled.contains(request_id)) continue;
            const QString id = QStringLiteral("request:") + request_id;
            const QString address = request.value("address").toString();
            const QString label = request.value("noteSelf").toString();
            const auto date = QDateTime::fromString(request.value("dateIso").toString(), Qt::ISODate);
            const qint64 amount = request.value("amountSat").toLongLong();
            rows.insert(id, {
                {IdRole, id}, {TxidRole, QString{}}, {RequestIdRole, request_id},
                {AddressRole, address}, {LabelRole, label},
                {TimestampRole, date.toSecsSinceEpoch()}, {DateTimeRole, date.toLocalTime()},
                {AmountRole, formatAmount(amount, false)}, {NetAmountSatRole, amount},
                {IsPendingRequestRole, true}, {IsPendingRole, true}, {IsInactiveRole, false},
                {TypeRole, int(Transaction::RecvWithAddress)}, {ActivityTypeRole, int(Receive)},
                {DepthRole, 0}, {StatusRole, int(Transaction::Unconfirmed)}, {StatusKnownRole, false},
                {CanBumpRole, false}, {CanRebroadcastRole, false}, {FeeKnownRole, false},
                {BlocksToMaturityRole, 0},
                {ReplacesTxidRole, QString{}}, {ReplacedByTxidRole, QString{}},
                {ActionsRole, QVariantList{}}, {PreviewActionsRole, QVariantList{}}, {ActionCountRole, 0},
                {PaymentRequestsRole, QVariantList{match}}, {HasPaymentRequestRole, true},
                {SearchTextRole, QStringList{address, label, request.value("label").toString(), request.value("message").toString()}.join(QLatin1Char('\n'))},
            });
        }
    }

    // Reconcile stable IDs without resetting the view on each confirmation or
    // request edit. Source order is stable; the proxy owns chronology/sections.
    const int old_count = m_rows.size();
    int old_requests{0};
    for (const auto& row : m_rows) old_requests += row.value(IsPendingRequestRole).toBool();
    int first_changed{-1}, last_changed{-1};
    QList<int> changed_roles;
    const auto flush_changes = [&] {
        if (first_changed < 0) return;
        Q_EMIT dataChanged(index(first_changed), index(last_changed), changed_roles);
        first_changed = last_changed = -1;
        changed_roles.clear();
    };
    int i{0};
    for (auto it = rows.cbegin(); it != rows.cend();) {
        int remove_end = i;
        while (remove_end < m_rows.size() && m_rows[remove_end].value(IdRole).toString() < it.key()) ++remove_end;
        if (remove_end > i) {
            flush_changes();
            beginRemoveRows({}, i, remove_end - 1);
            m_rows.erase(m_rows.begin() + i, m_rows.begin() + remove_end);
            endRemoveRows();
        }
        if (i == m_rows.size() || m_rows[i].value(IdRole).toString() != it.key()) {
            flush_changes();
            auto end = it;
            while (end != rows.cend() && (i == m_rows.size() || end.key() < m_rows[i].value(IdRole).toString())) ++end;
            const int added = std::distance(it, end);
            beginInsertRows({}, i, i + added - 1);
            m_rows.insert(i, added, Row{});
            while (it != end) m_rows[i++] = (it++).value();
            endInsertRows();
            continue;
        }
        if (m_rows[i] != it.value()) {
            for (auto role = it->cbegin(); role != it->cend(); ++role) {
                if (m_rows[i].value(role.key()) != role.value() && !changed_roles.contains(role.key())) changed_roles.append(role.key());
            }
            for (auto role = m_rows[i].cbegin(); role != m_rows[i].cend(); ++role) {
                if (!it->contains(role.key()) && !changed_roles.contains(role.key())) changed_roles.append(role.key());
            }
            m_rows[i] = it.value();
            if (first_changed < 0) first_changed = i;
            last_changed = i;
        }
        ++i;
        ++it;
    }
    flush_changes();
    if (i < m_rows.size()) {
        beginRemoveRows({}, i, m_rows.size() - 1);
        m_rows.erase(m_rows.begin() + i, m_rows.end());
        endRemoveRows();
    }
    if (old_count != rowCount() || old_requests != requestCount()) Q_EMIT countChanged();
}

QVariantMap TransactionActivityModel::decorateFlow(
    const QVariantMap& base_flow,
    const QMap<QString, QString>& labels) const
{
    if (base_flow.isEmpty()) return {};
    QVariantMap flow = base_flow;
    for (const QString& side : {QStringLiteral("inputs"), QStringLiteral("outputs")}) {
        QVariantList entries;
        for (const auto& value : flow.value(side).toList()) {
            QVariantMap entry = value.toMap();
            const QString address = entry.value("address").toString();
            const bool output = side == "outputs";
            const bool mine = entry.value("ownership") == "wallet";
            const auto requests = output && mine && entry.value("amountSat").toLongLong() > 0
                ? m_wallet_model->receiveRequests()->matchingEntriesForAddress(address) : QVariantList{};
            entry.insert("paymentRequests", requests);
            entry.insert("label", !requests.isEmpty() ? requests.first().toMap().value("noteSelf").toString()
                : labels.value(address));
            entry.insert("amount", entry.value("amountKnown").toBool()
                ? formatAmount(entry.value("amountSat").toLongLong(), false) : QString{});
            entries.append(entry);
        }
        flow.insert(side, entries);
    }
    const bool fee_known = flow.value("feeKnown").toBool();
    flow.insert("feeAmount", fee_known ? formatAmount(flow.value("feeSat").toLongLong(), false) : QString{});
    return flow;
}

QVariantMap TransactionActivityModel::buildDetailFlow() const
{
    return decorateFlow(m_detail_flow, m_detail_labels);
}

bool TransactionActivityModel::populateDetailPreview(
    const QString& txid,
    bool& has_row,
    QVariantMap& preview_flow,
    QVariantMap& row_data) const
{
    has_row = false;
    preview_flow.clear();
    row_data.clear();
    const auto names = roleNames();
    for (const auto& row : m_rows) {
        if (row.value(TxidRole).toString() != txid || row.value(IsPendingRequestRole).toBool()) continue;
        has_row = true;
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            row_data.insert(QString::fromUtf8(it.value()), row.value(it.key()));
        }
        const auto record = m_transactions.constFind(txid);
        if (record != m_transactions.cend()) {
            row_data.insert("blockHeight", record->status_known && record->depth > 0
                ? QVariant{record->block_height} : QVariant{});
            interfaces::WalletTx cached{};
            cached.tx = record->transaction;
            cached.debit = record->activity.wallet_debit;
            cached.txin_is_mine = record->inputs_mine;
            cached.txout_is_mine = record->outputs_mine;
            cached.txout_is_change = record->outputs_change;
            // Wallet outputs and request notes can show immediately before input
            // lookups or fee-bump checks finish.
            preview_flow = BuildTransactionFlow(cached, {}, true);
        }
        return true;
    }
    return false;
}

TransactionActivityDetails::Data TransactionActivityModel::buildDetailData(
    const QString& txid,
    const QVariantMap& row_data,
    const QVariantMap& base_flow,
    const QMap<QString, QString>& labels,
    bool flow_resolved,
    const QString& raw_transaction,
    bool can_bump) const
{
    TransactionActivityDetails::Data data;
    data.txid = txid;
    if (row_data.isEmpty()) return data;
    data.has_details = true;
    data.amount = row_data.value("amount").toString();
    const QVariant timestamp_value = row_data.value("timestamp");
    data.timestamp_known = timestamp_value.isValid() && !timestamp_value.isNull();
    data.timestamp = data.timestamp_known ? timestamp_value.toLongLong() : 0;
    data.activity_type = row_data.value("activityType").toInt();
    data.status = row_data.value("status").toInt();
    data.depth = row_data.value("depth").toInt();
    data.blocks_to_maturity = row_data.value("blocksToMaturity").toInt();
    data.status_known = row_data.value("statusKnown").toBool();
    const QVariant block_height_value = row_data.value("blockHeight");
    data.block_height_known = data.status_known && data.depth > 0
        && block_height_value.isValid() && !block_height_value.isNull();
    data.block_height = data.block_height_known ? block_height_value.toInt() : 0;
    data.is_inactive = row_data.value("isInactive").toBool();
    data.net_amount_sat = row_data.value("netAmountSat").toLongLong();
    data.replaced_by_txid = row_data.value("replacedByTxid").toString();
    data.can_bump = can_bump && data.status_known && data.depth == 0
        && !data.is_inactive && data.replaced_by_txid.isEmpty();
    data.can_rebroadcast = row_data.value("canRebroadcast").toBool();
    data.fee_known = row_data.value("feeKnown").toBool();
    data.fee_sat = data.fee_known ? row_data.value("feeSat").toLongLong() : 0;
    if (!base_flow.isEmpty()) {
        data.flow = decorateFlow(base_flow, labels);
        data.coinbase = data.flow.value("coinbase").toBool();
        if (flow_resolved) data.raw_transaction = raw_transaction;
        data.virtual_size = data.flow.value("virtualSize").toLongLong();
        data.size = data.flow.value("size").toLongLong();
        data.weight = data.flow.value("weight").toLongLong();
        const QVariant version_value = data.flow.value("version");
        data.version_known = version_value.isValid() && !version_value.isNull();
        data.version = data.version_known ? version_value.toLongLong() : 0;
        const QVariant lock_time_value = data.flow.value("lockTime");
        data.lock_time_known = lock_time_value.isValid() && !lock_time_value.isNull();
        data.lock_time = data.lock_time_known ? lock_time_value.toLongLong() : 0;
        const QVariant signals_rbf_value = data.flow.value("signalsRbf");
        data.signals_rbf_known = signals_rbf_value.isValid() && !signals_rbf_value.isNull();
        data.signals_rbf = data.signals_rbf_known && signals_rbf_value.toBool();
        data.fee_known = data.flow.value("feeKnown").toBool();
        data.fee_sat = data.fee_known ? data.flow.value("feeSat").toLongLong() : 0;
        data.fee_rate_known = data.fee_known && data.virtual_size > 0;
        data.fee_rate_sat_per_vb = data.fee_rate_known ? double(data.fee_sat) / data.virtual_size : 0.0;
    }
    return data;
}

void TransactionActivityModel::resolveDetail(
    const QString& txid,
    std::shared_ptr<std::atomic_bool> cancelled,
    QPointer<TransactionActivityDetails> target,
    quint64 request_id)
{
    const auto session = m_wallet_model->walletSession();
    if (m_stopped || !session || txid.isEmpty()) {
        if (target && !cancelled->load()) {
            TransactionActivityDetailsSource::ResolvedDetail failed;
            failed.failed = true;
            failed.error = tr("Wallet activity could not be loaded. Please try again.");
            target->applyResolved(request_id, failed);
        }
        return;
    }
    const QPointer<TransactionActivityModel> self{this};
    const bool has_cached = m_transactions.contains(txid);
    const Record cached_record = has_cached ? m_transactions.value(txid) : Record{};
    const int display_unit = m_display_unit;
    const bool posted = session->post(
        [self, target, cancelled, request_id, txid, has_cached, cached_record, display_unit](interfaces::Wallet& wallet) mutable {
            if (cancelled->load()) return;
            TransactionActivityDetailsSource::ResolvedDetail resolved;
            try {
                const auto hash = uint256::FromHex(txid.toStdString());
                if (!hash) {
                    resolved.missing = true;
                } else {
                    const auto wtx = wallet.getWalletTx(Txid::FromUint256(*hash));
                    if (!wtx.tx) {
                        resolved.missing = true;
                    } else {
                        std::map<Txid, CTransactionRef> parents;
                        std::vector<std::optional<CTxOut>> prevouts;
                        if (!wtx.tx->IsCoinBase()) {
                            for (const auto& input : wtx.tx->vin) {
                                if (cancelled->load()) return;
                                auto [it, inserted] = parents.try_emplace(input.prevout.hash);
                                if (inserted) it->second = wallet.getTx(input.prevout.hash);
                                prevouts.push_back(it->second && input.prevout.n < it->second->vout.size()
                                    ? std::optional{it->second->vout[input.prevout.n]} : std::nullopt);
                            }
                        }
                        if (cancelled->load()) return;
                        resolved.flow = BuildTransactionFlow(wtx, prevouts);
                        resolved.flow_resolved = true;
                        resolved.raw_transaction = QString::fromStdString(EncodeHexTx(*wtx.tx));
                        for (const QString& side : {QStringLiteral("inputs"), QStringLiteral("outputs")}) {
                            for (const auto& value : resolved.flow.value(side).toList()) {
                                if (cancelled->load()) return;
                                const auto address = value.toMap().value("address").toString();
                                if (!resolved.labels.contains(address)) {
                                    resolved.labels.insert(address, AddressLabel(wallet, address));
                                }
                            }
                        }
                        Record status_record = has_cached ? cached_record : Record{};
                        bool discovered_row = false;
                        if (!has_cached) {
                            if (auto activity = TransactionActivity::fromWalletTx(wtx)) {
                                status_record.activity = std::move(*activity);
                                updateStatus(wallet, status_record);
                                discovered_row = true;
                            }
                        }
                        if (status_record.status_known && status_record.status == Transaction::Unconfirmed
                            && status_record.activity.replaced_by_txid.isEmpty()) {
                            resolved.can_bump = wallet.transactionCanBeBumped(Txid::FromUint256(*hash));
                        }
                        if (discovered_row) {
                            const auto& tx = status_record.activity;
                            const bool replaced = !tx.replaced_by_txid.isEmpty() && (!status_record.status_known || status_record.depth <= 0);
                            const bool inactive = replaced || (status_record.status_known &&
                                (status_record.status == Transaction::Conflicted
                                    || status_record.status == Transaction::Abandoned
                                    || status_record.status == Transaction::NotAccepted));
                            const auto unit = QmlBitcoinUnits::fromDisplayUnit(display_unit);
                            const CAmount impact = tx.walletImpact();
                            const QString amount_text = QmlBitcoinUnits::formatForDisplay(unit, qAbs(impact), impact > 0)
                                + QLatin1Char(' ') + QmlBitcoinUnits::label(unit, impact);
                            resolved.row_preview = {
                                {"txid", tx.txid},
                                {"timestamp", tx.timestamp},
                                {"netAmountSat", qint64(impact)},
                                {"amount", amount_text},
                                {"activityType", static_cast<int>(tx.type)},
                                {"depth", status_record.depth},
                                {"status", status_record.status},
                                {"statusKnown", status_record.status_known},
                                {"blocksToMaturity", status_record.blocks_to_maturity},
                                {"blockHeight", status_record.status_known && status_record.depth > 0 ? QVariant{status_record.block_height} : QVariant{}},
                                {"isInactive", inactive},
                                {"replacedByTxid", tx.replaced_by_txid},
                                {"canRebroadcast", status_record.status_known && status_record.can_rebroadcast && !replaced},
                                {"feeKnown", tx.fee.has_value()},
                                {"feeSat", tx.fee ? QVariant{qint64(*tx.fee)} : QVariant{}},
                            };
                        }
                    }
                }
            } catch (const std::exception&) {
                resolved.failed = true;
                resolved.error = tr("Wallet activity could not be loaded. Please try again.");
            }
            if (cancelled->load()) return;
            guithread::PostToGui([self, target, cancelled, request_id, resolved = std::move(resolved)]() mutable {
                if (!self || !target || cancelled->load() || target->requestId() != request_id) return;
                target->applyResolved(request_id, resolved);
            });
        });
    if (!posted && target && !cancelled->load()) {
        TransactionActivityDetailsSource::ResolvedDetail failed;
        failed.failed = true;
        failed.error = tr("Wallet activity could not be loaded. Please try again.");
        target->applyResolved(request_id, failed);
    }
}

QMetaObject::Connection TransactionActivityModel::observeDetailSource(
    TransactionActivityDetails* observer,
    std::function<void(const QSet<QString>& changed_txids, bool reload_all)> on_changed)
{
    return connect(this, &TransactionActivityModel::detailSourceUpdated, observer, std::move(on_changed));
}

QVariantMap TransactionActivityModel::transactionDetails(const QString& txid, bool include_flow) const
{
    const auto names = roleNames();
    for (const auto& row : m_rows) {
        if (row.value(TxidRole).toString() != txid || row.value(IsPendingRequestRole).toBool()) continue;
        QVariantMap result;
        for (auto it = names.cbegin(); it != names.cend(); ++it) result.insert(QString::fromUtf8(it.value()), row.value(it.key()));
        const auto& record = m_transactions[txid];
        result.insert("blockHeight", record.status_known && record.depth > 0 ? QVariant{record.block_height} : QVariant{});
        if (!include_flow) return result;
        if (m_detail_txid != txid) return result;
        result.insert("detailsLoading", m_details_loading);
        result.insert("detailsError", m_detail_missing ? tr("This transaction is no longer available.") : m_load_error);
        result.insert("canBump", m_detail_can_bump && !result.value("isInactive").toBool());
        if (m_detail_flow.isEmpty()) return result;
        QVariantMap flow = buildDetailFlow();
        const bool fee_known = flow.value("feeKnown").toBool();
        const qint64 vsize = flow.value("virtualSize").toLongLong();
        result.insert("flow", flow);
        if (m_detail_flow_resolved) result.insert("rawTransaction", m_detail_raw_transaction);
        result.insert("virtualSize", vsize);
        result.insert("size", flow.value("size"));
        result.insert("weight", flow.value("weight"));
        result.insert("version", flow.value("version"));
        result.insert("lockTime", flow.value("lockTime"));
        result.insert("feeKnown", fee_known);
        result.insert("feeSat", flow.value("feeSat"));
        result.insert("feeRateSatPerVb", fee_known && vsize > 0
            ? QVariant{double(flow.value("feeSat").toLongLong()) / vsize} : QVariant{});
        result.insert("signalsRbf", flow.value("signalsRbf"));
        return result;
    }
    if (!txid.isEmpty() && include_flow && txid == m_detail_txid) return {
        {"txid", txid}, {"detailsLoading", m_details_loading},
        {"detailsError", m_detail_missing ? tr("This transaction is no longer available.") : m_load_error},
    };
    return {};
}

QString TransactionActivityModel::rawTransaction(const QString& txid) const
{
    const auto it = m_transactions.constFind(txid);
    return it != m_transactions.cend() && it->transaction
        ? QString::fromStdString(EncodeHexTx(*it->transaction)) : QString{};
}

bool TransactionActivityModel::hasTransaction(const QString& txid) const
{
    return m_transactions.contains(txid);
}

bool TransactionActivityModel::canRebroadcastTransaction(const QString& txid) const
{
    const auto it = m_transactions.constFind(txid);
    if (it == m_transactions.cend()) return false;
    const auto& record = it.value();
    const bool replaced = !record.activity.replaced_by_txid.isEmpty() && (!record.status_known || record.depth <= 0);
    return record.status_known && record.can_rebroadcast && !replaced;
}

QString TransactionActivityModel::paymentRequestUri(const QString& request_id) const
{
    if (m_wallet_model->receiveRequestReconciliationPending()) return {};
    const auto entry = m_wallet_model->receiveRequests()->entryById(request_id);
    if (!entry || entry->payment_received) return {};
    return ReceiveRequestHistoryModel::BuildBitcoinUri(QString::fromStdString(entry->recipient.address),
        entry->recipient.amount, QString::fromStdString(entry->recipient.label), QString::fromStdString(entry->recipient.message));
}
