// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/wallethistory.h>

#include <qml/asynctask.h>
#include <qml/walletsession.h>

#include <consensus/consensus.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <uint256.h>
#include <util/hasher.h>

#include <QPointer>

#include <algorithm>
#include <exception>
#include <string>
#include <unordered_set>
#include <utility>

namespace {
//! A long run of announcements is read in parts, so the list keeps moving and
//! other work on the wallet gets its turn.
constexpr qsizetype MAX_READS{500};
//! How often what Core does not announce is looked up.
constexpr int REFRESH_INTERVAL_MS{1000};

std::optional<Txid> ParseTxid(const QString& txid)
{
    const auto hash = uint256::FromHex(txid.toStdString());
    return hash ? std::optional{Txid::FromUint256(*hash)} : std::nullopt;
}

void SetStatus(HistoryRecord& record, const interfaces::WalletTxStatus& status, bool in_mempool)
{
    using Place = HistoryRecord::Place;
    record.place = status.depth_in_main_chain > 0 ? Place::Confirmed
                 : status.depth_in_main_chain < 0 ? Place::Conflicted : Place::Unconfirmed;
    record.height = record.place == Place::Unconfirmed ? 0 : status.block_height;
    record.abandoned = status.is_abandoned;
    record.in_mempool = record.place == Place::Unconfirmed && in_mempool;
}

std::optional<HistoryRecord> MakeRecord(const interfaces::WalletTx& tx)
{
    auto activity = TransactionActivity::fromWalletTx(tx);
    if (!activity) return std::nullopt;
    HistoryRecord record;
    record.activity = std::move(*activity);
    record.transaction = tx.tx;
    record.inputs_mine = tx.txin_is_mine;
    record.outputs_mine = tx.txout_is_mine;
    record.outputs_change = tx.txout_is_change;
    return record;
}

//! Whether something Core does not announce can change \p record: leaving the
//! mempool, or becoming able to be sent again.
bool Watched(const HistoryRecord& record)
{
    if (record.in_mempool) return true;
    return record.place == HistoryRecord::Place::Unconfirmed && !record.abandoned && !record.replaced() &&
        record.activity.type != TransactionActivity::Type::Mined;
}

std::optional<HistoryRecord> ReadRecord(interfaces::Wallet& wallet, const Txid& txid)
{
    interfaces::WalletTxStatus status{};
    std::vector<std::string> messages, requests;
    bool in_mempool{false};
    int blocks{0};
    const auto tx = wallet.getWalletTxDetails(txid, status, messages, requests, in_mempool, blocks);
    auto record = tx.tx ? MakeRecord(tx) : std::nullopt;
    if (!record) return std::nullopt;
    SetStatus(*record, status, in_mempool);
    record->can_broadcast = record->place == HistoryRecord::Place::Unconfirmed && !record->abandoned &&
        record->activity.type != TransactionActivity::Type::Mined && wallet.transactionCanBeBroadcast(txid);
    return record;
}
} // namespace

int HistoryRecord::depth(int tip) const
{
    const int blocks = std::max(1, tip - height + 1);
    return place == Place::Confirmed ? blocks : place == Place::Conflicted ? -blocks : 0;
}

int HistoryRecord::blocksToMaturity(int tip) const
{
    if (activity.type != TransactionActivity::Type::Mined) return 0;
    return std::max(0, COINBASE_MATURITY + 1 - depth(tip));
}

Transaction::Status HistoryRecord::status(int tip) const
{
    // A mined transaction outside the active chain is not accepted, whatever
    // else is true of it.
    if (activity.type == TransactionActivity::Type::Mined) {
        return place != Place::Confirmed ? Transaction::NotAccepted
             : blocksToMaturity(tip) > 0 ? Transaction::Immature : Transaction::Confirmed;
    }
    if (place == Place::Conflicted) return Transaction::Conflicted;
    if (abandoned) return Transaction::Abandoned;
    if (place == Place::Unconfirmed) return in_mempool ? Transaction::Unconfirmed : Transaction::NotAccepted;
    return depth(tip) < 6 ? Transaction::Confirming : Transaction::Confirmed;
}

bool HistoryRecord::inactive() const
{
    if (replaced()) return true;
    if (place == Place::Confirmed) return false;
    return place == Place::Conflicted || abandoned || !in_mempool || activity.type == TransactionActivity::Type::Mined;
}

bool HistoryRecord::paysWallet(const TransactionAction& action)
{
    return action.output_index >= 0 && action.direction != TransactionAction::Direction::Send && action.amount > 0;
}

bool HistoryRecord::operator==(const HistoryRecord& other) const
{
    return activity == other.activity && place == other.place && height == other.height &&
           abandoned == other.abandoned && in_mempool == other.in_mempool && can_broadcast == other.can_broadcast &&
           inputs_mine == other.inputs_mine && outputs_mine == other.outputs_mine &&
           outputs_change == other.outputs_change;
}

bool WalletHistory::Newer(const HistoryRecord& a, const HistoryRecord& b)
{
    if (a.activity.timestamp != b.activity.timestamp) return a.activity.timestamp > b.activity.timestamp;
    return a.activity.txid > b.activity.txid;
}

void WalletHistory::Index::link(const RecordPtr& record)
{
    const QString& txid = record->activity.txid;
    by_id.insert(txid, record);
    if (record->place != HistoryRecord::Place::Confirmed) unsettled.insert(txid);
    if (Watched(*record)) watched.insert(txid);
    for (const auto& action : record->activity.actions) {
        if (!HistoryRecord::paysWallet(action)) continue;
        auto& txids = paying[action.address];
        // One transaction's payments to an address arrive together.
        if (txids.isEmpty() || txids.last() != txid) txids.append(txid);
    }
}

void WalletHistory::Index::remove(const RecordPtr& record)
{
    const QString& txid = record->activity.txid;
    const auto at = std::lower_bound(newest_first.begin(), newest_first.end(), record,
                                     [](const auto& a, const auto& b) { return Newer(*a, *b); });
    if (at != newest_first.end() && (*at)->activity.txid == txid) newest_first.erase(at);
    by_id.remove(txid);
    unsettled.remove(txid);
    watched.remove(txid);
    for (const auto& action : record->activity.actions) {
        const auto found = paying.find(action.address);
        if (found == paying.end()) continue;
        found->removeAll(txid);
        if (found->isEmpty()) paying.erase(found);
    }
}

void WalletHistory::Index::insert(const RecordPtr& record)
{
    newest_first.insert(std::lower_bound(newest_first.begin(), newest_first.end(), record,
                                         [](const auto& a, const auto& b) { return Newer(*a, *b); }), record);
    link(record);
}

WalletHistory::RecordPtr WalletHistory::readTransaction(interfaces::Wallet& wallet, const Txid& txid)
{
    auto record = ReadRecord(wallet, txid);
    return record ? std::make_shared<const HistoryRecord>(std::move(*record)) : nullptr;
}

CAmount WalletHistory::received(const QString& address) const
{
    CAmount total{0};
    for (const auto& txid : m_index.paying.value(address)) {
        const auto record = find(txid);
        if (record->inactive()) continue;
        for (const auto& action : record->activity.actions) {
            if (action.address == address && HistoryRecord::paysWallet(action)) total += action.amount;
        }
    }
    return total;
}

struct WalletHistory::Request {
    bool reload{false}, labels{false}, refresh{false};
    QStringList changed;            // always read
    std::vector<RecordPtr> unsettled; // read if the tip moved
    std::vector<RecordPtr> watched;   // read on a refresh, or if replaced
    QString probe;                  // any known transaction, to learn the tip
    QHash<QString, RecordPtr> known; // reload: a shared copy, to find what changed
    Tip tip;
};

struct WalletHistory::Result {
    bool reload{false}, labels_read{false};
    Index index;                    // a reload, and how it differs
    std::vector<Update> updates;
    std::vector<RecordPtr> records; // anything else
    QStringList missing;
    QHash<QString, QString> labels;
    std::optional<Tip> tip;
};

WalletHistory::WalletHistory(std::shared_ptr<WalletSession> session, QObject* parent)
    : QObject{parent}, m_session{std::move(session)}
{
    m_loading = m_session != nullptr;
    if (!m_session) return;
    m_read_task = std::make_unique<execution::AsyncTask>(m_session->strand(), execution::SingleFlightPolicy::RejectIfBusy);
    connect(m_session.get(), &WalletSession::transactionChanged, this, [this](const Txid& txid) { transactionChanged(QString::fromStdString(txid.ToString())); });
    connect(m_session.get(), &WalletSession::addressBookChanged, this, &WalletHistory::labelsChanged);
    connect(m_session.get(), &WalletSession::unloaded, this, &WalletHistory::stop);
    connect(&m_refresh_timer, &QTimer::timeout, this, &WalletHistory::refresh);
}

void WalletHistory::start()
{
    if (!m_session || m_stopped) return;
    m_started = true;
    m_refresh_timer.start(REFRESH_INTERVAL_MS);
    next();
}

WalletHistory::~WalletHistory() = default;

void WalletHistory::stop()
{
    if (m_stopped) return;
    m_stopped = true;
    m_refresh_timer.stop();
    if (m_read_task) m_read_task->stop();
    setState(false, m_failed);
}

void WalletHistory::reload()
{
    m_reload = m_read_labels = true;
    m_failed = false;
    next();
}

void WalletHistory::transactionChanged(const QString& txid)
{
    m_changed.insert(txid);
    next();
}

void WalletHistory::labelsChanged()
{
    m_read_labels = true;
    next();
}

void WalletHistory::refresh()
{
    m_refresh = true;
    next();
}

WalletHistory::Result WalletHistory::read(interfaces::Wallet& wallet, const Request& request)
{
    Result result;
    result.reload = request.reload;

    // Core reports the height of the wallet's tip with any status it returns.
    // The first one counts: a block that comes in while this reads then moves
    // the tip for the next read, which sees what this one read too early.
    const auto quick_status = [&](const Txid& txid, interfaces::WalletTxStatus& status) {
        Tip tip;
        if (!wallet.tryGetTxStatus(txid, status, tip.height, tip.time)) return false;
        if (!result.tip) result.tip = tip;
        return true;
    };

    if (request.labels) {
        for (const auto& entry : wallet.getAddresses()) {
            if (!entry.name.empty()) result.labels.insert(QString::fromStdString(EncodeDestination(entry.dest)), QString::fromStdString(entry.name));
        }
        result.labels_read = true;
    }

    if (request.reload) {
        const auto add = [&](std::optional<HistoryRecord> record) {
            if (!record) return;
            const auto before = request.known.value(record->activity.txid);
            const bool same = before && *before == *record;
            const auto after = same ? before : std::make_shared<const HistoryRecord>(std::move(*record));
            if (!same) result.updates.push_back({before, after});
            result.index.newest_first.push_back(after);
            result.index.link(after);
        };
        for (const auto& tx : wallet.getWalletTxs()) {
            if (!tx.tx) continue;
            interfaces::WalletTxStatus status{};
            const bool known = quick_status(tx.tx->GetHash(), status);
            // The quick status leaves out mempool membership, which only
            // matters for a transaction in no block.
            if (!known || status.depth_in_main_chain == 0) {
                add(ReadRecord(wallet, tx.tx->GetHash()));
                continue;
            }
            auto record = MakeRecord(tx);
            if (record) SetStatus(*record, status, false);
            add(std::move(record));
        }
        std::sort(result.index.newest_first.begin(), result.index.newest_first.end(),
                  [](const auto& a, const auto& b) { return Newer(*a, *b); });
        for (const auto& before : request.known) {
            if (!result.index.by_id.contains(before->activity.txid)) result.updates.push_back({before, {}});
        }
        return result;
    }

    const auto read_all = [&](const QStringList& txids) {
        for (const auto& id : txids) {
            const auto txid = ParseTxid(id);
            if (!txid) continue;
            if (auto record = readTransaction(wallet, *txid)) result.records.push_back(std::move(record));
            else result.missing.append(id);
        }
    };
    if (const auto probe = ParseTxid(request.probe.isEmpty() ? request.changed.value(0) : request.probe)) {
        interfaces::WalletTxStatus status{};
        quick_status(*probe, status);
    }
    read_all(request.changed);
    // Whatever moved the tip may have moved any of these. So did a block above
    // the tip, which came and went between two reads.
    const bool moved = result.tip && *result.tip != request.tip;
    QStringList stale;
    for (const auto& record : request.unsettled) {
        if (moved || (result.tip && record->height > result.tip->height)) stale.append(record->activity.txid);
    }
    read_all(stale);
    if (moved) return result;
    // A transaction that spends the same coin as one just read was replaced.
    std::unordered_set<COutPoint, SaltedOutpointHasher> spent;
    for (const auto& record : result.records) {
        if (record->inactive()) continue;
        for (const auto& input : record->transaction->vin) spent.insert(input.prevout);
    }
    QSet<QString> already_read{request.changed.begin(), request.changed.end()};
    already_read.unite({stale.begin(), stale.end()});
    QStringList unsure;
    for (const auto& record : request.watched) {
        const auto& inputs = record->transaction->vin;
        const bool replaced = std::any_of(inputs.begin(), inputs.end(), [&](const auto& input) { return spent.contains(input.prevout); });
        if ((request.refresh || replaced) && !already_read.contains(record->activity.txid)) unsure.append(record->activity.txid);
    }
    read_all(unsure);
    return result;
}

void WalletHistory::next()
{
    if (!m_started || m_stopped) return;
    // Once a read failed, it says so until one works.
    if (waiting() && !m_failed) setState(true, false);
    if (m_reading) return;
    if (!waiting() && (!m_refresh || m_index.newest_first.empty())) return;

    Request request;
    request.reload = std::exchange(m_reload, false);
    request.labels = std::exchange(m_read_labels, false);
    request.tip = m_tip;
    if (request.reload) {
        m_changed.clear();
        m_refresh = false;
        request.known = m_index.by_id;
    } else {
        for (auto it = m_changed.begin(); it != m_changed.end() && request.changed.size() < MAX_READS;) {
            request.changed.append(*it);
            it = m_changed.erase(it);
        }
        request.refresh = std::exchange(m_refresh, false);
        for (const auto& txid : std::as_const(m_index.watched)) request.watched.push_back(find(txid));
        for (const auto& txid : std::as_const(m_index.unsettled)) request.unsettled.push_back(find(txid));
        if (!m_index.newest_first.empty()) request.probe = m_index.newest_first.back()->activity.txid;
    }

    m_reading = true;
    const auto accepted = m_session->run(*m_read_task,
        [request](interfaces::Wallet& wallet) { return read(wallet, request); },
        [this](Result result) {
            m_reading = false;
            if (result.reload && m_reload) return next(); // asked for again meanwhile
            apply(std::move(result));
        },
        [this, request](std::exception_ptr) {
            m_reading = false;
            // Something announced meanwhile deserves its own attempt right away.
            const bool newer = waiting();
            keep(request);
            if (newer && !m_failed) next();
            else if (waiting()) setState(false, true);
        });
    if (!accepted) {
        m_reading = false;
        keep(request);
        if (waiting()) setState(false, true);
    }
}

//! For the next refresh, or Try again.
void WalletHistory::keep(const Request& request)
{
    m_reload |= request.reload;
    m_read_labels |= request.labels;
    for (const auto& txid : request.changed) m_changed.insert(txid);
}

void WalletHistory::apply(Result result)
{
    Change change;
    if (result.reload) {
        m_index = std::move(result.index);
        change.reset = !std::exchange(m_loaded, true);
        if (!change.reset) change.updates = std::move(result.updates);
    }
    for (const auto& record : result.records) {
        const auto before = find(record->activity.txid);
        if (before && *before == *record) continue;
        if (before) m_index.remove(before);
        m_index.insert(record);
        change.updates.push_back({before, record});
    }
    for (const auto& txid : result.missing) {
        if (const auto before = find(txid)) {
            m_index.remove(before);
            change.updates.push_back({before, {}});
        }
    }
    if (result.labels_read) {
        change.labels = result.labels != m_labels;
        m_labels = std::move(result.labels);
    }
    if (result.tip && *result.tip != m_tip) {
        m_tip = *result.tip;
        change.tip = true;
    }

    const QPointer<WalletHistory> self{this};
    if (change.records() || change.labels || change.tip) Q_EMIT changed(change);
    if (!self || m_stopped) return;
    setState(waiting(), false);
    if (self) next();
}

void WalletHistory::setState(bool loading, bool failed)
{
    if (m_loading == loading && m_failed == failed) return;
    m_loading = loading;
    m_failed = failed;
    Q_EMIT stateChanged();
}
