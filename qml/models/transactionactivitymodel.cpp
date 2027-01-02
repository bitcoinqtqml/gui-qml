// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/transactionactivitymodel.h>

#include <qml/asynctask.h>
#include <qml/bitcoinunits.h>
#include <qml/models/transactionflow.h>
#include <qml/models/walletqmlmodel.h>

#include <core_io.h>

#include <QDateTime>

#include <algorithm>
#include <exception>
#include <utility>

namespace {
using Type = TransactionActivity::Type;
using Direction = TransactionAction::Direction;

//! Past this many changes at once, the list starts over.
constexpr size_t MAX_ROW_CHANGES{100};
//! Rows kept built. A window shows far fewer.
constexpr qsizetype MAX_BUILT_ROWS{500};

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

//! What is known of \p record before its inputs are looked up.
QVariantMap PreviewFlow(const HistoryRecord& record)
{
    interfaces::WalletTx cached{};
    cached.tx = record.transaction;
    cached.debit = record.activity.wallet_debit;
    cached.txin_is_mine = record.inputs_mine;
    cached.txout_is_mine = record.outputs_mine;
    cached.txout_is_change = record.outputs_change;
    return BuildTransactionFlow(cached, {}, true);
}

QVariant BlockHeight(const HistoryRecord& record)
{
    return record.place == HistoryRecord::Place::Confirmed ? QVariant{record.height} : QVariant{};
}

bool MayBump(const HistoryRecord& record)
{
    return record.pending() && record.activity.type != Type::Mined;
}
} // namespace

struct TransactionActivityModel::Request {
    qint64 id{0};
    QString address;
    qint64 time{0};
    CAmount amount{0};
    QVariantMap details; // as ReceiveRequestHistoryModel presents it

    QString text(const char* key) const { return details.value(QLatin1String(key)).toString(); }
};

bool TransactionActivityModel::Row::onTop() const { return request || transaction->pending(); }
qint64 TransactionActivityModel::Row::time() const { return request ? request->time : transaction->activity.timestamp; }

bool TransactionActivityModel::Before(const Row& a, const Row& b)
{
    if (a.onTop() != b.onTop()) return a.onTop();
    if (a.time() != b.time()) return a.time() > b.time();
    if (a.request && b.request) return a.request->id > b.request->id;
    if (a.request || b.request) return !a.request;
    return a.transaction->activity.txid > b.transaction->activity.txid;
}

TransactionActivityModel::TransactionActivityModel(WalletQmlModel* wallet_model)
    : QAbstractListModel(wallet_model)
    , m_wallet_model(wallet_model)
    , m_history(wallet_model->history())
    , m_display_unit(wallet_model->displayUnit())
    , m_built(MAX_BUILT_ROWS)
{
    connect(m_history, &WalletHistory::changed, this, &TransactionActivityModel::historyChanged);
    connect(m_history, &WalletHistory::stateChanged, this, &TransactionActivityModel::updateState);
    connect(wallet_model->receiveRequests(), &ReceiveRequestHistoryModel::entriesChanged, this, &TransactionActivityModel::requestsChanged);
    connect(wallet_model, &WalletQmlModel::displayUnitChanged, this, &TransactionActivityModel::setDisplayUnit);
    connect(wallet_model, &WalletQmlModel::walletUnloaded, this, &TransactionActivityModel::stop);
    readRequests();
    showRows();
    updateState();
}

TransactionActivityModel::~TransactionActivityModel()
{
    stop();
}

void TransactionActivityModel::stop()
{
    if (m_stopped) return;
    m_stopped = true;
    Q_EMIT detailSourceUpdated({}, true, false);
    updateState();
}

void TransactionActivityModel::reload()
{
    if (!m_stopped) m_history->reload();
}

void TransactionActivityModel::updateState()
{
    const bool loading = !m_stopped && m_history->loading();
    const QString error = m_history->failed() ? tr("Wallet activity could not be loaded. Please try again.") : QString{};
    const bool error_changed = error != m_load_error;
    if (loading == m_loading && !error_changed) return;
    m_loading = loading;
    m_load_error = error;
    Q_EMIT loadingChanged();
    if (error_changed) Q_EMIT detailSourceUpdated({}, true, error.isEmpty());
}

execution::Executor* TransactionActivityModel::exportExecutor() const
{
    const auto session = m_wallet_model->walletSession();
    return session ? &session->pool() : nullptr;
}

int TransactionActivityModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant TransactionActivityModel::data(const QModelIndex& index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid)) return {};
    const Row& row = m_rows[index.row()];
    const HistoryRecord* const record = row.transaction.get();
    // The filter asks these of every row, so they are answered without
    // building it.
    switch (role) {
    case TimestampRole: return row.time();
    case IsPendingRole: return row.onTop();
    case IsPendingRequestRole: return !record;
    case NetAmountSatRole: return qint64(record ? record->activity.walletImpact() : row.request->amount);
    case ActivityTypeRole: return record ? int(record->activity.type) : int(Receive);
    case TxidRole: return record ? record->activity.txid : QString{};
    case HasPaymentRequestRole:
        return !record || std::any_of(record->activity.actions.begin(), record->activity.actions.end(),
                                      [this](const auto& action) { return !requestsFor(action).isEmpty(); });
    case ActionDirectionsRole: {
        int directions{0};
        if (record) for (const auto& action : record->activity.actions) directions |= 1 << int(action.direction);
        return directions;
    }
    case SearchTextRole: return searchText(row);
    default: return built(row).value(role);
    }
}

const TransactionActivityModel::RowData& TransactionActivityModel::built(const Row& row) const
{
    const void* const key = row.request ? static_cast<const void*>(row.request.get()) : row.transaction.get();
    if (!m_built.contains(key)) m_built.insert(key, new RowData{row.request ? buildRequest(*row.request) : buildTransaction(*row.transaction)});
    return *m_built.object(key);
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
        {ActionDirectionsRole, "actionDirections"},
        {BlocksToMaturityRole, "blocksToMaturity"},
    };
}

QList<TransactionActivityModel::RequestPtr> TransactionActivityModel::requestsFor(const TransactionAction& action) const
{
    // Associate requests with owned outputs, never an external send or the
    // aggregate wallet-input contribution of a mixed transaction.
    return HistoryRecord::paysWallet(action) ? m_requests.value(action.address) : QList<RequestPtr>{};
}

QString TransactionActivityModel::searchText(const Row& row) const
{
    if (row.request) {
        const auto& request = *row.request;
        return QStringList{request.address, request.text("noteSelf"), request.text("label"), request.text("message")}.join(QLatin1Char('\n'));
    }
    const auto& activity = row.transaction->activity;
    QString text{activity.txid};
    const auto add = [&text](const QString& value) { if (!value.isEmpty()) text += QLatin1Char('\n') + value; };
    for (const auto& action : activity.actions) {
        add(action.address);
        add(m_history->label(action.address));
        for (const auto& request : requestsFor(action)) {
            add(request->text("noteSelf"));
            add(request->text("label"));
            add(request->text("message"));
        }
    }
    return text;
}

TransactionActivityModel::RowData TransactionActivityModel::buildTransaction(const HistoryRecord& record) const
{
    const auto& tx = record.activity;
    const int tip = m_history->tip();
    QVariantList actions;
    QVariantList requests;
    QSet<qint64> request_ids;
    for (const auto& action : tx.actions) {
        QVariantList matches;
        for (const auto& request : requestsFor(action)) {
            matches.append(request->details);
            if (request_ids.contains(request->id)) continue;
            request_ids.insert(request->id);
            requests.append(request->details);
        }
        // A request's public Name is not a private activity note. An
        // associated request owns the note, including an intentionally
        // empty one; when no request exists, fall back to the address label.
        const QString label = !matches.isEmpty() ? matches.first().toMap().value("noteSelf").toString()
            : m_history->label(action.address);
        QVariantList inputs;
        for (const auto& input : action.inputs) {
            inputs.append(QVariantMap{{"txid", QString::fromStdString(input.hash.ToString())}, {"outputIndex", input.n}});
        }
        actions.append(QVariantMap{
            {"actionId", action.id}, {"direction", static_cast<int>(action.direction)},
            {"source", static_cast<int>(action.source)}, {"outputIndex", action.output_index},
            {"inputs", inputs}, {"address", action.address}, {"label", label},
            {"amountKnown", true}, {"amountSat", qint64(action.amount)},
            {"amount", formatAmount(action.amount, action.direction == Direction::Receive)},
            {"paymentRequests", matches}, {"hasPaymentRequest", !matches.isEmpty()},
        });
    }
    const bool single = actions.size() == 1;
    const QVariantMap first = single ? actions.first().toMap() : QVariantMap{};
    return {
        {IdRole, QString{QStringLiteral("tx:") + tx.txid}}, {TxidRole, tx.txid}, {RequestIdRole, QString{}},
        {LabelRole, first.value("label").toString()}, {AddressRole, first.value("address").toString()},
        {TimestampRole, tx.timestamp},
        {DateTimeRole, QDateTime::fromSecsSinceEpoch(tx.timestamp)},
        {NetAmountSatRole, qint64(tx.walletImpact())},
        {AmountRole, formatAmount(tx.walletImpact(), tx.walletImpact() > 0)},
        {TypeRole, LegacyType(tx.type)}, {ActivityTypeRole, static_cast<int>(tx.type)},
        {DepthRole, record.depth(tip)}, {StatusRole, int(record.status(tip))},
        {StatusKnownRole, true}, {BlocksToMaturityRole, record.blocksToMaturity(tip)},
        // UI policy: hide rebroadcast for any unconfirmed transaction marked as
        // replaced. One that merely left the mempool remains eligible even
        // though it is inactive.
        {CanBumpRole, false}, {CanRebroadcastRole, record.canRebroadcast()}, {IsInactiveRole, record.inactive()},
        {ReplacesTxidRole, tx.replaces_txid}, {ReplacedByTxidRole, tx.replaced_by_txid},
        {IsPendingRole, record.pending()}, {IsPendingRequestRole, false},
        {WalletDebitSatRole, qint64(tx.wallet_debit)}, {WalletCreditSatRole, qint64(tx.wallet_credit)},
        {FeeKnownRole, tx.fee.has_value()}, {FeeSatRole, tx.fee ? QVariant{qint64(*tx.fee)} : QVariant{}},
        {ActionsRole, actions}, {PreviewActionsRole, actions.mid(0, kMaxInlineActions)}, {ActionCountRole, actions.size()},
        {PaymentRequestsRole, requests}, {HasPaymentRequestRole, !requests.isEmpty()},
    };
}

TransactionActivityModel::RowData TransactionActivityModel::buildRequest(const Request& request) const
{
    const QString id = QString::number(request.id);
    return {
        {IdRole, QString{QStringLiteral("request:") + id}}, {TxidRole, QString{}}, {RequestIdRole, id},
        {AddressRole, request.address}, {LabelRole, request.text("noteSelf")},
        {TimestampRole, request.time}, {DateTimeRole, QDateTime::fromSecsSinceEpoch(request.time)},
        {AmountRole, formatAmount(request.amount, false)}, {NetAmountSatRole, qint64(request.amount)},
        {IsPendingRequestRole, true}, {IsPendingRole, true}, {IsInactiveRole, false},
        {TypeRole, int(Transaction::RecvWithAddress)}, {ActivityTypeRole, int(Receive)},
        {DepthRole, 0}, {StatusRole, int(Transaction::Unconfirmed)}, {StatusKnownRole, false},
        {CanBumpRole, false}, {CanRebroadcastRole, false}, {FeeKnownRole, false},
        {BlocksToMaturityRole, 0},
        {ReplacesTxidRole, QString{}}, {ReplacedByTxidRole, QString{}},
        {ActionsRole, QVariantList{}}, {PreviewActionsRole, QVariantList{}}, {ActionCountRole, 0},
        {PaymentRequestsRole, QVariantList{request.details}}, {HasPaymentRequestRole, true},
    };
}

void TransactionActivityModel::readRequests()
{
    QHash<qint64, RequestPtr> known;
    for (const auto& requests : std::as_const(m_requests)) for (const auto& request : requests) known.insert(request->id, request);
    m_requests.clear();
    const auto* const source = m_wallet_model->receiveRequests();
    const auto addresses = source->requestAddresses();
    for (const QString& address : addresses) {
        QList<RequestPtr> requests;
        for (const auto& entry : source->matchingEntriesForAddress(address)) {
            const auto details = entry.toMap();
            Request request{
                .id = details.value("requestId").toLongLong(), .address = address,
                .time = QDateTime::fromString(details.value("dateIso").toString(), Qt::ISODate).toSecsSinceEpoch(),
                .amount = details.value("amountSat").toLongLong(), .details = details,
            };
            const auto before = known.value(request.id);
            requests.append(before && before->details == details ? before : std::make_shared<const Request>(std::move(request)));
        }
        m_requests.insert(address, requests);
    }
}

std::vector<TransactionActivityModel::RequestPtr> TransactionActivityModel::unpaidRequests() const
{
    std::vector<RequestPtr> result;
    for (auto it = m_requests.cbegin(); it != m_requests.cend(); ++it) {
        const auto payments = m_history->byAddress().value(it.key());
        const bool paid = std::any_of(payments.begin(), payments.end(), [this](const QString& txid) {
            const auto record = m_history->find(txid);
            return !record->inactive();
        });
        if (!paid) result.insert(result.end(), it->begin(), it->end());
    }
    return result;
}

void TransactionActivityModel::showRows()
{
    beginResetModel();
    m_built.clear();
    m_unpaid = unpaidRequests();
    m_rows.clear();
    m_rows.reserve(m_unpaid.size() + m_history->records().size());
    for (const auto& request : m_unpaid) m_rows.push_back({{}, request});
    for (const auto& record : m_history->records()) m_rows.push_back({record, {}});
    // The history is in the right order already.
    const auto rest = std::stable_partition(m_rows.begin(), m_rows.end(), [](const Row& row) { return row.onTop(); });
    std::sort(m_rows.begin(), rest, Before);
    endResetModel();
    Q_EMIT countChanged();
}

void TransactionActivityModel::replaceRow(const Row& before, const Row& after)
{
    const auto place = [this](const Row& row) { return int(std::lower_bound(m_rows.begin(), m_rows.end(), row, Before) - m_rows.begin()); };
    int from = before ? place(before) : -1;
    if (from == rowCount() || (from >= 0 && !(m_rows[from] == before))) from = -1;
    if (!after) {
        if (from < 0) return;
        beginRemoveRows({}, from, from);
        m_rows.erase(m_rows.begin() + from);
        endRemoveRows();
        return;
    }
    int to = place(after);
    if (from < 0) {
        beginInsertRows({}, to, to);
        m_rows.insert(m_rows.begin() + to, after);
        endInsertRows();
        return;
    }
    if (to > from) --to; // once it is out of the way
    if (to != from) beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
    m_rows.erase(m_rows.begin() + from);
    m_rows.insert(m_rows.begin() + to, after);
    if (to != from) endMoveRows();
    Q_EMIT dataChanged(index(to), index(to));
}

void TransactionActivityModel::updateRequestRows()
{
    const auto before = std::exchange(m_unpaid, unpaidRequests());
    const auto find = [](const auto& list, qint64 id) {
        const auto it = std::find_if(list.begin(), list.end(), [id](const auto& request) { return request->id == id; });
        return it == list.end() ? RequestPtr{} : *it;
    };
    for (const auto& request : before) {
        const auto after = find(m_unpaid, request->id);
        if (after != request) replaceRow({{}, request}, {{}, after});
    }
    for (const auto& request : std::as_const(m_unpaid)) if (!find(before, request->id)) replaceRow({}, {{}, request});
}

void TransactionActivityModel::requestsChanged()
{
    if (m_stopped) return;
    const int count = rowCount();
    readRequests();
    m_built.clear();
    updateRequestRows();
    // A request also shows on the transactions that paid it.
    repaint({LabelRole, ActionsRole, PreviewActionsRole, PaymentRequestsRole, HasPaymentRequestRole, SearchTextRole});
    if (rowCount() != count) Q_EMIT countChanged();
    Q_EMIT detailSourceUpdated({}, true, false);
}

void TransactionActivityModel::historyChanged(const WalletHistory::Change& change)
{
    if (m_stopped) return;
    m_built.clear();
    if (change.reset || change.updates.size() > MAX_ROW_CHANGES) {
        showRows();
    } else if (change.records()) {
        const int count = rowCount(), requests = requestCount();
        for (const auto& update : change.updates) replaceRow({update.before, {}}, {update.after, {}});
        // A payment settles a request, and losing one opens it again.
        updateRequestRows();
        if (rowCount() != count || requestCount() != requests) Q_EMIT countChanged();
    }
    // Names and blocks move no row.
    QList<int> roles;
    if (change.labels) roles << LabelRole << ActionsRole << PreviewActionsRole << SearchTextRole;
    if (change.tip) roles << DepthRole << StatusRole << BlocksToMaturityRole;
    if (!roles.isEmpty()) repaint(roles);

    // Only a transaction that changed itself has to be resolved again.
    QSet<QString> txids;
    for (const auto& update : change.updates) txids.insert((update.after ? update.after : update.before)->activity.txid);
    if (change.reset || !txids.isEmpty()) Q_EMIT detailSourceUpdated(txids, change.reset, true);
    if (!change.reset && (change.labels || change.tip)) Q_EMIT detailSourceUpdated({}, true, false);
}

void TransactionActivityModel::repaint(const QList<int>& roles)
{
    if (!m_rows.empty()) Q_EMIT dataChanged(index(0), index(rowCount() - 1), roles);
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
    m_built.clear();
    repaint({AmountRole, ActionsRole, PreviewActionsRole});
    Q_EMIT detailSourceUpdated({}, true, false);
}

QVariantMap TransactionActivityModel::decorateFlow(const QVariantMap& base_flow) const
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
                : m_history->label(address));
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

bool TransactionActivityModel::populateDetailPreview(
    const QString& txid,
    bool& has_row,
    QVariantMap& preview_flow,
    QVariantMap& row_data) const
{
    const auto record = m_history->find(txid);
    has_row = bool(record);
    // Wallet outputs and request notes can show immediately before input
    // lookups or fee-bump checks finish.
    preview_flow = record ? PreviewFlow(*record) : QVariantMap{};
    row_data = record ? rowData(*record) : QVariantMap{};
    return has_row;
}

QVariantMap TransactionActivityModel::rowData(const HistoryRecord& record) const
{
    const auto row = buildTransaction(record);
    const auto names = roleNames();
    QVariantMap result;
    for (auto it = row.cbegin(); it != row.cend(); ++it) result.insert(QString::fromUtf8(names.value(it.key())), it.value());
    result.insert("blockHeight", BlockHeight(record));
    return result;
}

TransactionActivityDetails::Data TransactionActivityModel::buildDetailData(
    const QString& txid,
    const QVariantMap& row_data,
    const QVariantMap& base_flow,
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
        data.flow = decorateFlow(base_flow);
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

bool TransactionActivityModel::resolveFlow(
    interfaces::Wallet& wallet,
    const Txid& txid,
    ResolvedDetail& resolved,
    const std::atomic_bool& cancelled)
{
    const auto wtx = wallet.getWalletTx(txid);
    if (!wtx.tx) return false;
    std::map<Txid, CTransactionRef> parents;
    std::vector<std::optional<CTxOut>> prevouts;
    if (!wtx.tx->IsCoinBase()) {
        for (const auto& input : wtx.tx->vin) {
            if (cancelled.load()) return false;
            auto [it, inserted] = parents.try_emplace(input.prevout.hash);
            if (inserted) it->second = wallet.getTx(input.prevout.hash);
            prevouts.push_back(it->second && input.prevout.n < it->second->vout.size()
                ? std::optional{it->second->vout[input.prevout.n]} : std::nullopt);
        }
    }
    if (cancelled.load()) return false;
    resolved.flow = BuildTransactionFlow(wtx, prevouts);
    resolved.raw_transaction = QString::fromStdString(EncodeHexTx(*wtx.tx));
    return true;
}

TransactionActivityDetailsSource::ResolvedDetail TransactionActivityModel::resolveDetailFromWallet(
    interfaces::Wallet& wallet,
    const QString& txid,
    WalletHistory::RecordPtr record,
    int tip,
    int display_unit,
    const std::atomic_bool& cancelled)
{
    TransactionActivityDetailsSource::ResolvedDetail resolved;
    const auto hash = uint256::FromHex(txid.toStdString());
    if (!hash) {
        resolved.missing = true;
        return resolved;
    }
    const Txid parsed_txid = Txid::FromUint256(*hash);
    if (!resolveFlow(wallet, parsed_txid, resolved, cancelled)) {
        if (!cancelled.load()) resolved.missing = true;
        return resolved;
    }
    resolved.flow_resolved = true;
    const bool discovered = !record;
    if (discovered) record = WalletHistory::readTransaction(wallet, parsed_txid);
    if (!record) return resolved;
    resolved.can_bump = MayBump(*record) && wallet.transactionCanBeBumped(parsed_txid);
    if (!discovered) return resolved;

    const auto& tx = record->activity;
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
        {"depth", record->depth(tip)},
        {"status", int(record->status(tip))},
        {"statusKnown", true},
        {"blocksToMaturity", record->blocksToMaturity(tip)},
        {"blockHeight", BlockHeight(*record)},
        {"isInactive", record->inactive()},
        {"replacedByTxid", tx.replaced_by_txid},
        {"canRebroadcast", record->canRebroadcast()},
        {"feeKnown", tx.fee.has_value()},
        {"feeSat", tx.fee ? QVariant{qint64(*tx.fee)} : QVariant{}},
    };
    return resolved;
}

std::unique_ptr<TransactionActivityDetailsSource::DetailTask> TransactionActivityModel::createDetailTask()
{
    class WalletDetailTask final : public TransactionActivityDetailsSource::DetailTask
    {
    public:
        WalletDetailTask(TransactionActivityModel* model, std::shared_ptr<WalletSession> session)
            : m_model(model)
            , m_session(std::move(session))
            , m_task(std::make_unique<execution::AsyncTask>(
                  m_session->strand(), execution::SingleFlightPolicy::CancelPrevious))
        {
        }

        ~WalletDetailTask() override
        {
            m_task->stop();
        }

        bool resolve(const QString& txid,
                     std::function<void(const TransactionActivityDetailsSource::ResolvedDetail&)> on_done) override
        {
            if (!m_model || m_model->m_stopped || !m_session || txid.isEmpty()) return false;
            const auto record = m_model->m_history->find(txid);
            // A send-result link may arrive before its queued transaction notification.
            if (!record) m_model->m_history->transactionChanged(txid);
            const int tip = m_model->m_history->tip();
            const int display_unit = m_model->m_display_unit;
            return m_session->run(
                *m_task,
                [txid, record, tip, display_unit](interfaces::Wallet& wallet, const std::atomic_bool& cancelled) {
                    return TransactionActivityModel::resolveDetailFromWallet(
                        wallet, txid, record, tip, display_unit, cancelled);
                },
                [on_done](TransactionActivityDetailsSource::ResolvedDetail resolved) {
                    if (on_done) on_done(resolved);
                },
                [on_done](std::exception_ptr) {
                    if (!on_done) return;
                    TransactionActivityDetailsSource::ResolvedDetail failed;
                    failed.failed = true;
                    failed.error = TransactionActivityModel::tr("Wallet activity could not be loaded. Please try again.");
                    on_done(failed);
                });
        }

        bool checkBumpEligibility(const QString& txid,
                                  std::function<void(bool can_bump)> on_done) override
        {
            if (!m_model || m_model->m_stopped || !m_session || txid.isEmpty()) return false;
            const auto hash = uint256::FromHex(txid.toStdString());
            if (!hash) return false;
            const auto record = m_model->m_history->find(txid);
            if (!record) return false;
            if (!MayBump(*record)) {
                if (on_done) on_done(false);
                return true;
            }
            const Txid parsed_txid = Txid::FromUint256(*hash);
            return m_session->run(
                *m_task,
                [parsed_txid](interfaces::Wallet& wallet) {
                    return wallet.transactionCanBeBumped(parsed_txid);
                },
                [on_done](bool can_bump) {
                    if (on_done) on_done(can_bump);
                });
        }

        void cancel() override
        {
            m_task->cancel();
        }

    private:
        QPointer<TransactionActivityModel> m_model;
        std::shared_ptr<WalletSession> m_session;
        std::unique_ptr<execution::AsyncTask> m_task;
    };

    const auto session = m_wallet_model->walletSession();
    if (m_stopped || !session) return nullptr;
    return std::make_unique<WalletDetailTask>(this, session);
}

QMetaObject::Connection TransactionActivityModel::observeDetailSource(
    TransactionActivityDetails* observer,
    std::function<void(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details)> on_changed)
{
    return connect(this, &TransactionActivityModel::detailSourceUpdated, observer, std::move(on_changed));
}

QString TransactionActivityModel::rawTransaction(const QString& txid) const
{
    const auto record = m_history->find(txid);
    return record ? QString::fromStdString(EncodeHexTx(*record->transaction)) : QString{};
}

QString TransactionActivityModel::transactionAmount(const QString& txid) const
{
    const auto record = m_history->find(txid);
    if (!record) return {};
    const CAmount impact = record->activity.walletImpact();
    return formatAmount(impact, impact > 0);
}

QString TransactionActivityModel::transactionSummary(const QString& txid, bool hide_amounts) const
{
    const auto record = m_history->find(txid);
    if (!record) return {};
    const auto& tx = record->activity;
    const int tip = m_history->tip();
    const int depth = record->depth(tip);

    QString type_label;
    switch (tx.type) {
    case TransactionActivity::Type::Send: type_label = tr("Sent"); break;
    case TransactionActivity::Type::Receive: type_label = tr("Received"); break;
    case TransactionActivity::Type::Multiple: type_label = tr("Multiple actions"); break;
    case TransactionActivity::Type::Consolidation: type_label = tr("Consolidation"); break;
    case TransactionActivity::Type::Split: type_label = tr("Split"); break;
    case TransactionActivity::Type::InternalTransfer: type_label = tr("Sent to yourself"); break;
    case TransactionActivity::Type::Mined: type_label = tr("Mining reward"); break;
    case TransactionActivity::Type::Other: type_label = tr("Transaction"); break;
    }

    QString status_label;
    if (record->replaced()) {
        status_label = tr("Replaced");
    } else if (record->abandoned) {
        status_label = tr("Abandoned");
    } else if (record->place == HistoryRecord::Place::Conflicted) {
        status_label = tr("Conflicted");
    } else if (record->place == HistoryRecord::Place::Unconfirmed) {
        status_label = record->in_mempool ? tr("Unconfirmed") : tr("Not accepted");
    } else {
        status_label = depth == 1 ? tr("1 confirmation") : tr("%1 confirmations").arg(depth);
    }

    QStringList lines;
    lines << tr("Status: %1").arg(status_label);
    lines << tr("Date: %1").arg(QDateTime::fromSecsSinceEpoch(tx.timestamp).toString(Qt::ISODate));
    lines << tr("Type: %1").arg(type_label);
    if (!hide_amounts) {
        const CAmount impact = tx.walletImpact();
        lines << tr("Amount: %1").arg(formatAmount(impact, impact > 0));
        if (tx.fee.has_value()) {
            lines << tr("Fee: %1").arg(formatAmount(*tx.fee, false));
        }
    }
    if (tx.actions.size() == 1) {
        const auto& action = tx.actions.front();
        if (!action.address.isEmpty()) {
            lines << tr("Address: %1").arg(action.address);
            const QString label = m_history->label(action.address);
            if (!label.isEmpty()) {
                lines << tr("Note: %1").arg(label);
            }
        }
    }
    lines << tr("Transaction ID: %1").arg(tx.txid);
    return lines.join(QLatin1Char('\n'));
}

bool TransactionActivityModel::hasTransaction(const QString& txid) const
{
    return m_history->byId().contains(txid);
}

bool TransactionActivityModel::canRebroadcastTransaction(const QString& txid) const
{
    const auto record = m_history->find(txid);
    return record && record->canRebroadcast();
}

QString TransactionActivityModel::paymentRequestUri(const QString& request_id) const
{
    if (m_wallet_model->receiveRequestReconciliationPending()) return {};
    const auto entry = m_wallet_model->receiveRequests()->entryById(request_id);
    if (!entry || entry->payment_received) return {};
    return ReceiveRequestHistoryModel::BuildBitcoinUri(QString::fromStdString(entry->recipient.address),
        entry->recipient.amount, QString::fromStdString(entry->recipient.label), QString::fromStdString(entry->recipient.message));
}

