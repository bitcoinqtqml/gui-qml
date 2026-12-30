// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/addresslistmodel.h>

#include <addresstype.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <qml/bitcoinunits.h>
#include <qml/guithread.h>
#include <qml/models/bitcoinaddress.h>
#include <qml/models/listdiff.h>
#include <qml/models/receiverequesthistorymodel.h>
#include <qml/models/walletqmlmodel.h>
#include <script/solver.h>
#include <wallet/types.h>

#include <QPointer>
#include <QVariantMap>

#include <map>
#include <optional>
#include <set>
#include <utility>

using wallet::AddressPurpose;

namespace {
QString CategoryName(AddressListModel::Category category)
{
    switch (category) {
    case AddressListModel::SingleUse: return QStringLiteral("single-use");
    case AddressListModel::Change: return QStringLiteral("change");
    }
    return {};
}

QString ScriptTypeName(const CTxDestination& destination)
{
    if (std::get_if<PKHash>(&destination)) return QStringLiteral("P2PKH");
    if (std::get_if<ScriptHash>(&destination)) return QStringLiteral("P2SH");
    if (std::get_if<WitnessV0KeyHash>(&destination)) return QStringLiteral("P2WPKH");
    if (std::get_if<WitnessV0ScriptHash>(&destination)) return QStringLiteral("P2WSH");
    if (std::get_if<WitnessV1Taproot>(&destination)) return QStringLiteral("P2TR");
    if (std::get_if<PayToAnchor>(&destination)) return QStringLiteral("P2A");
    if (std::get_if<WitnessUnknown>(&destination)) return QStringLiteral("Witness");
    if (std::get_if<PubKeyDestination>(&destination)) return QStringLiteral("P2PK");
    return {};
}

QString DisplayAmount(CAmount amount, int display_unit)
{
    const QmlBitcoinUnits::Unit unit{QmlBitcoinUnits::fromDisplayUnit(display_unit)};
    QString value{QmlBitcoinUnits::format(unit, amount)};
    if (value.contains(QLatin1Char('.'))) {
        while (value.endsWith(QLatin1Char('0'))) value.chop(1);
        if (value.endsWith(QLatin1Char('.'))) value.chop(1);
    }

    const QString label{QmlBitcoinUnits::displayLabel(unit, amount)};
    if (unit == QmlBitcoinUnits::Unit::BTC) {
        return label + QStringLiteral(" ") + value;
    }
    return value + QStringLiteral(" ") + label;
}
} // namespace

AddressListModel::AddressListModel(WalletQmlModel* parent)
    : QAbstractListModel(parent)
    , m_wallet_model(parent)
    , m_session(parent ? parent->walletSession() : nullptr)
{
    if (m_session) {
        m_refresh_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::Coalesce);
    }
    if (m_wallet_model) {
        connect(m_wallet_model, &WalletQmlModel::addressListChanged, this, &AddressListModel::refresh);
        connect(m_wallet_model, &WalletQmlModel::balanceChanged, this, &AddressListModel::refresh);
        if (auto* requests = m_wallet_model->receiveRequests()) {
            connect(requests, &ReceiveRequestHistoryModel::entriesChanged, this, [this] {
                if (!m_stopped && m_selected.has_selection) reconcileSelection();
            });
        }
    }
    refresh();
}

AddressListModel::~AddressListModel()
{
    stop();
}

void AddressListModel::stop()
{
    m_stopped = true;
    if (m_refresh_task) m_refresh_task->stop();
}

int AddressListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_entries.size());
}

int AddressListModel::count() const
{
    return static_cast<int>(m_entries.size());
}

QVariant AddressListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_entries.size())) {
        return {};
    }

    const AddressEntry& entry{m_entries.at(index.row())};
    switch (role) {
    case AddressRole:
        return entry.address;
    case FormattedAddressRole:
        return BitcoinAddress::formattedAddress(entry.address);
    case EllipsesAddressRole:
        return BitcoinAddress::ellipsesAddress(entry.address);
    case LabelRole:
        return entry.label;
    case PendingLabelRole: {
        const auto it = m_pending_notes.constFind(entry.address);
        return it != m_pending_notes.constEnd() ? it.value().text : submittedOrSavedLabel(entry);
    }
    case CategoryRole:
        return CategoryName(entry.category);
    case UsedRole:
        return entry.used;
    case CurrentBalanceRole:
        return QmlBitcoinUnits::format(QmlBitcoinUnits::fromDisplayUnit(m_display_unit), entry.current_balance);
    case DisplayAmountRole:
        return DisplayAmount(entry.current_balance, m_display_unit);
    case HasAmountRole:
        return entry.current_balance != 0;
    case ScriptTypeRole:
        return entry.script_type;
    case CanEditLabelRole:
        return entry.can_edit_label;
    case CanCreatePaymentRequestRole:
        return entry.can_create_payment_request;
    }
    return {};
}

QHash<int, QByteArray> AddressListModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles[AddressRole] = "address";
    roles[FormattedAddressRole] = "formattedAddress";
    roles[EllipsesAddressRole] = "ellipsesAddress";
    roles[LabelRole] = "label";
    roles[PendingLabelRole] = "pendingLabel";
    roles[CategoryRole] = "category";
    roles[UsedRole] = "isUsed";
    roles[CurrentBalanceRole] = "currentBalance";
    roles[DisplayAmountRole] = "displayAmount";
    roles[HasAmountRole] = "hasAmount";
    roles[ScriptTypeRole] = "scriptType";
    roles[CanEditLabelRole] = "canEditLabel";
    roles[CanCreatePaymentRequestRole] = "canCreatePaymentRequest";
    return roles;
}

AddressListModel::Category AddressListModel::category() const
{
    return m_category;
}

void AddressListModel::setCategory(Category category)
{
    if (m_category == category) return;
    m_category = category;
    Q_EMIT categoryChanged();
    rebuildVisible();
}

bool AddressListModel::showUsed() const
{
    return m_show_used;
}

void AddressListModel::setShowUsed(bool show_used)
{
    if (m_show_used == show_used) return;
    m_show_used = show_used;
    Q_EMIT showUsedChanged();
    rebuildVisible();
}

void AddressListModel::refresh()
{
    if (m_stopped || !m_session || !m_refresh_task) return;
    m_session->run(*m_refresh_task, [](interfaces::Wallet& wallet) -> Snapshot {
        return CollectSnapshot(wallet);
    }, [this](Snapshot snapshot) {
        if (m_stopped) return;
        m_all_receive = std::move(snapshot.receive_entries);
        m_all_change = std::move(snapshot.change_entries);
        rebuildVisible();
    });
}

void AddressListModel::setDisplayUnit(int unit)
{
    if (unit == m_display_unit) return;
    m_display_unit = unit;
    if (!m_entries.empty()) {
        Q_EMIT dataChanged(index(0), index(rowCount() - 1), {CurrentBalanceRole, DisplayAmountRole});
    }
    reconcileSelection();
}

bool AddressListModel::setAddressLabel(const QString& address, const QString& label)
{
    if (m_stopped || !m_wallet_model || !m_session || address.isEmpty()) {
        if (!m_stopped && !address.isEmpty()) Q_EMIT labelSaveFailed(address);
        return false;
    }

    // The model owns edit/submission policy: skip redundant commits that match
    // the in-flight save or (when nothing is in flight) the saved label.
    if (const AddressEntry* existing = findEntry(address)) {
        const auto flight_it = m_in_flight_labels.find(address);
        if (flight_it != m_in_flight_labels.end()) {
            if (flight_it.value().label == label) {
                // Reconcile the newer draft revision with the outstanding write
                // so success clears it (and failure preserves it for retry)
                // without queuing a redundant write.
                flight_it.value().pending_revision = ensurePendingNoteForCommit(address, label);
                if (m_selected_address == address) reconcileSelection();
                return true;
            }
        } else if (existing->label == label) {
            clearPendingNote(address);
            return true;
        }
    }

    const CTxDestination dest = DecodeDestination(address.toStdString());
    if (!IsValidDestination(dest)) {
        Q_EMIT labelSaveFailed(address);
        return false;
    }

    const uint64_t submitted_revision = ensurePendingNoteForCommit(address, label);
    const uint64_t request_id = m_next_label_save_id++;
    const auto previous_in_flight = m_in_flight_labels.constFind(address);
    const std::optional<InFlightLabelSave> prev_save =
        previous_in_flight != m_in_flight_labels.constEnd() ? std::optional<InFlightLabelSave>{previous_in_flight.value()} : std::nullopt;
    m_in_flight_labels.insert(address, InFlightLabelSave{.label = label, .request_id = request_id, .pending_revision = submitted_revision});
    notifyLabelRolesChanged(address, {PendingLabelRole});
    if (m_selected_address == address) reconcileSelection();

    const QPointer<AddressListModel> guard{this};
    const QPointer<WalletQmlModel> wallet_guard{m_wallet_model};
    const bool accepted = m_session->post([dest, address, label, request_id, guard, wallet_guard](interfaces::Wallet& wallet) {
        wallet::AddressPurpose purpose{wallet::AddressPurpose::RECEIVE};
        wallet.getAddress(dest, nullptr, &purpose);
        if (!wallet.setAddressBook(dest, label.toStdString(), purpose)) {
            guithread::PostToGui([guard, address, request_id] {
                if (!guard || guard->m_stopped) return;
                bool superseded{false};
                if (const auto flight_it = guard->m_in_flight_labels.constFind(address);
                    flight_it != guard->m_in_flight_labels.constEnd()) {
                    if (flight_it.value().request_id == request_id) {
                        guard->m_in_flight_labels.erase(flight_it);
                        guard->notifyLabelRolesChanged(address, {PendingLabelRole});
                        if (guard->m_selected_address == address) guard->reconcileSelection();
                    } else {
                        superseded = true;
                    }
                }
                if (!superseded) Q_EMIT guard->labelSaveFailed(address);
            });
            return;
        }
        guithread::PostToGui([guard, wallet_guard, address, label, request_id] {
            if (wallet_guard) wallet_guard->syncPaymentRequestNoteToAddress(address, label);
            if (!guard || guard->m_stopped) return;
            for (auto& entry : guard->m_all_receive) {
                if (entry.address == address) entry.label = label;
            }
            if (const auto flight_it = guard->m_in_flight_labels.constFind(address);
                flight_it != guard->m_in_flight_labels.constEnd() && flight_it.value().request_id == request_id) {
                const uint64_t matched_revision = flight_it.value().pending_revision;
                guard->m_in_flight_labels.erase(flight_it);
                guard->notifyLabelRolesChanged(address, {PendingLabelRole});
                if (const auto it = guard->m_pending_notes.constFind(address);
                    it != guard->m_pending_notes.constEnd() && it.value().revision == matched_revision) {
                    guard->m_pending_notes.erase(it);
                    guard->notifyLabelRolesChanged(address, {PendingLabelRole});
                    Q_EMIT guard->pendingNotesChanged();
                }
            }
            guard->rebuildVisible();
            guard->refresh();
        });
    });
    if (!accepted) {
        if (prev_save.has_value()) {
            m_in_flight_labels.insert(address, *prev_save);
        } else {
            m_in_flight_labels.remove(address);
        }
        notifyLabelRolesChanged(address, {PendingLabelRole});
        if (m_selected_address == address) reconcileSelection();
        Q_EMIT labelSaveFailed(address);
    }
    return accepted;
}

bool AddressListModel::selectAddress(const QString& address)
{
    if (m_stopped || address.isEmpty() || !findEntry(address)) {
        clearSelection();
        return false;
    }
    m_selected_address = address;
    reconcileSelection();
    return true;
}

void AddressListModel::clearSelection()
{
    if (m_selected_address.isEmpty() && !m_selected.has_selection) return;
    m_selected_address.clear();
    reconcileSelection();
}

QString AddressListModel::pendingNote(const QString& address, const QString& fallback) const
{
    const auto it = m_pending_notes.constFind(address);
    return it != m_pending_notes.constEnd() ? it.value().text : fallback;
}

void AddressListModel::setPendingNote(const QString& address, const QString& note)
{
    if (m_stopped || address.isEmpty()) return;
    if (!m_in_flight_labels.contains(address)) {
        if (const AddressEntry* entry = findEntry(address); entry && entry->label == note) {
            clearPendingNote(address);
            return;
        }
    }
    const auto it = m_pending_notes.constFind(address);
    if (it != m_pending_notes.constEnd() && it.value().text == note) return;
    m_pending_notes.insert(address, PendingNote{.text = note, .revision = m_next_note_revision++});
    notifyLabelRolesChanged(address, {PendingLabelRole});
    Q_EMIT pendingNotesChanged();
    if (m_selected_address == address) reconcileSelection();
}

void AddressListModel::clearPendingNote(const QString& address)
{
    if (m_pending_notes.remove(address) == 0) return;
    notifyLabelRolesChanged(address, {PendingLabelRole});
    Q_EMIT pendingNotesChanged();
    if (m_selected_address == address) reconcileSelection();
}

QString AddressListModel::addressAt(int row) const
{
    if (row < 0 || row >= static_cast<int>(m_entries.size())) return {};
    return m_entries.at(row).address;
}

QVariantMap AddressListModel::entryForAddress(const QString& address) const
{
    const AddressEntry* entry = findEntry(address);
    if (!entry) return {};
    return {
        {QStringLiteral("address"), entry->address},
        {QStringLiteral("isUsed"), entry->used},
        {QStringLiteral("displayAmount"), DisplayAmount(entry->current_balance, m_display_unit)},
        {QStringLiteral("hasAmount"), entry->current_balance != 0},
    };
}

const AddressListModel::AddressEntry* AddressListModel::findEntry(const QString& address) const
{
    if (address.isEmpty()) return nullptr;
    for (const AddressEntry& entry : m_all_receive) {
        if (entry.address == address) return &entry;
    }
    for (const AddressEntry& entry : m_all_change) {
        if (entry.address == address) return &entry;
    }
    return nullptr;
}

QString AddressListModel::submittedOrSavedLabel(const AddressEntry& entry) const
{
    const auto flight_it = m_in_flight_labels.constFind(entry.address);
    return flight_it != m_in_flight_labels.constEnd() ? flight_it.value().label : entry.label;
}

uint64_t AddressListModel::ensurePendingNoteForCommit(const QString& address, const QString& label)
{
    const auto existing_pending = m_pending_notes.constFind(address);
    if (existing_pending != m_pending_notes.constEnd() && existing_pending.value().text == label) {
        return existing_pending.value().revision;
    }
    const uint64_t revision = m_next_note_revision++;
    m_pending_notes.insert(address, PendingNote{.text = label, .revision = revision});
    notifyLabelRolesChanged(address, {PendingLabelRole});
    Q_EMIT pendingNotesChanged();
    return revision;
}

bool AddressListModel::hasPaymentRequestForAddress(const QString& address) const
{
    if (address.isEmpty() || !m_wallet_model || !m_wallet_model->receiveRequests()) return false;
    return !m_wallet_model->receiveRequests()->entriesForAddress(address).empty();
}

void AddressListModel::notifyLabelRolesChanged(const QString& address, const QList<int>& roles)
{
    for (int row = 0; row < static_cast<int>(m_entries.size()); ++row) {
        if (m_entries[static_cast<size_t>(row)].address != address) continue;
        const QModelIndex idx = index(row);
        Q_EMIT dataChanged(idx, idx, roles);
        return;
    }
}

void AddressListModel::reconcileSelection()
{
    SelectedState next;
    if (const AddressEntry* entry = findEntry(m_selected_address)) {
        next.has_selection = true;
        next.address = entry->address;
        const auto pending_it = m_pending_notes.constFind(entry->address);
        next.label = pending_it != m_pending_notes.constEnd() ? pending_it.value().text : submittedOrSavedLabel(*entry);
        next.amount = DisplayAmount(entry->current_balance, m_display_unit);
        next.has_amount = entry->current_balance != 0;
        next.category = CategoryName(entry->category);
        next.script_type = entry->script_type;
        next.used = entry->used;
        next.can_edit_label = entry->can_edit_label;
        next.can_create_payment_request = entry->can_create_payment_request;
        next.has_payment_request = hasPaymentRequestForAddress(entry->address);
    } else if (!m_selected_address.isEmpty()) {
        m_selected_address.clear();
    }
    if (m_selected == next) return;
    m_selected = std::move(next);
    Q_EMIT selectionChanged();
}

void AddressListModel::rebuildVisible()
{
    std::vector<AddressEntry> next;
    if (m_category == Change) {
        next = m_all_change;
    } else {
        next.reserve(m_all_receive.size());
        for (const auto& entry : m_all_receive) {
            if (entry.used && !m_show_used) continue;
            next.push_back(entry);
        }
    }

    const int previous_count = static_cast<int>(m_entries.size());
    listdiff::SyncRows(
        *this, m_entries, std::move(next),
        [](const AddressEntry& entry) -> const QString& { return entry.address; },
        [](const AddressEntry& a, const AddressEntry& b) { return a == b; });
    if (previous_count != static_cast<int>(m_entries.size())) {
        Q_EMIT countChanged();
    }
    reconcileSelection();
}

AddressListModel::Snapshot AddressListModel::CollectSnapshot(interfaces::Wallet& wallet)
{
    Snapshot snapshot;
    const auto all_addresses = wallet.getAddresses();
    const auto all_txs = wallet.getWalletTxs();
    const auto all_coins = wallet.listCoins();

    std::map<QString, CAmount> balances;
    for (const auto& [ancestor, outputs] : all_coins) {
        Q_UNUSED(ancestor);
        for (const auto& [outpoint, tx_out] : outputs) {
            Q_UNUSED(outpoint);
            CTxDestination destination;
            if (!ExtractDestination(tx_out.txout.scriptPubKey, destination)) continue;
            const QString address{QString::fromStdString(EncodeDestination(destination))};
            if (!address.isEmpty()) balances[address] += tx_out.txout.nValue;
        }
    }

    std::set<QString> receive_address_set;
    for (const auto& wallet_address : all_addresses) {
        if (wallet_address.purpose != AddressPurpose::RECEIVE || !wallet_address.is_mine) continue;
        const QString address{QString::fromStdString(EncodeDestination(wallet_address.dest))};
        if (!address.isEmpty()) receive_address_set.insert(address);
    }

    std::set<QString> used_addresses;
    std::set<COutPoint> change_outpoints;
    for (const auto& wallet_tx : all_txs) {
        for (size_t i{0}; i < wallet_tx.txout_address.size(); ++i) {
            if (i >= wallet_tx.txout_address_is_mine.size() || !wallet_tx.txout_address_is_mine[i]) continue;
            if (i < wallet_tx.txout_is_change.size() && wallet_tx.txout_is_change[i]) continue;
            const QString address{QString::fromStdString(EncodeDestination(wallet_tx.txout_address[i]))};
            if (!address.isEmpty() && receive_address_set.contains(address)) {
                used_addresses.insert(address);
            }
        }
        if (wallet_tx.tx) {
            const Txid txid{wallet_tx.tx->GetHash()};
            for (size_t i{0}; i < wallet_tx.txout_is_change.size(); ++i) {
                if (wallet_tx.txout_is_change[i]) {
                    change_outpoints.insert(COutPoint{txid, static_cast<uint32_t>(i)});
                }
            }
        }
    }

    std::set<QString> change_addresses;
    for (const auto& [ancestor, outputs] : all_coins) {
        Q_UNUSED(ancestor);
        for (const auto& [outpoint, tx_out] : outputs) {
            if (tx_out.txout.nValue <= 0 || !change_outpoints.contains(outpoint)) continue;
            CTxDestination destination;
            if (!ExtractDestination(tx_out.txout.scriptPubKey, destination)) continue;
            const QString address{QString::fromStdString(EncodeDestination(destination))};
            if (!address.isEmpty()) change_addresses.insert(address);
        }
    }

    snapshot.change_entries.reserve(change_addresses.size());
    for (const QString& address : change_addresses) {
        const CTxDestination dest = DecodeDestination(address.toStdString());
        std::string label;
        wallet.getAddress(dest, &label, nullptr);
        AddressEntry entry;
        entry.address = address;
        entry.label = QString::fromStdString(label);
        entry.category = Change;
        entry.used = used_addresses.contains(address);
        entry.script_type = ScriptTypeName(dest);
        const auto balance_it{balances.find(address)};
        entry.current_balance = balance_it == balances.end() ? 0 : balance_it->second;
        entry.can_edit_label = false;
        entry.can_create_payment_request = false;
        snapshot.change_entries.push_back(std::move(entry));
    }

    for (const auto& wallet_address : all_addresses) {
        if (wallet_address.purpose != AddressPurpose::RECEIVE || !wallet_address.is_mine) continue;
        const QString address{QString::fromStdString(EncodeDestination(wallet_address.dest))};
        if (address.isEmpty()) continue;

        const bool used{used_addresses.contains(address)};
        AddressEntry entry;
        entry.address = address;
        entry.label = QString::fromStdString(wallet_address.name);
        entry.category = SingleUse;
        entry.used = used;
        entry.script_type = ScriptTypeName(wallet_address.dest);
        const auto balance_it{balances.find(address)};
        entry.current_balance = balance_it == balances.end() ? 0 : balance_it->second;
        entry.can_edit_label = true;
        entry.can_create_payment_request = !used;
        snapshot.receive_entries.push_back(std::move(entry));
    }

    return snapshot;
}
