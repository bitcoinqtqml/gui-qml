// Copyright (c) 2025-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#include <qml/models/coinslistmodel.h>
#include <qml/applocale.h>
#include <qml/bitcoinamount.h>
#include <qml/datelocale.h>
#include <qml/localeformat.h>
#include <qml/models/listdiff.h>
#include <qml/models/walletqmlmodel.h>
#include <algorithm>
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QLocale>
#include <QPointer>

CoinsListModel::CoinsListModel(WalletQmlModel* parent)
    : QAbstractListModel(parent)
    , m_wallet_model(parent)
    , m_coins(parent->coins())
{
    connect(m_coins, &WalletCoins::changed, this, &CoinsListModel::coinsChanged);
    connect(parent->history(), &WalletHistory::changed, this, [this](const WalletHistory::Change& change) {
        if (change.labels) rebuildView();
    });
    // Translator changes send LanguageChange to the application object only.
    if (QCoreApplication::instance()) QCoreApplication::instance()->installEventFilter(this);
    connect(&LocaleFormat::instance(), &LocaleFormat::localeChanged, this, [this] {
        if (rowCount() > 0 && m_group != "address") Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0), {GroupRole});
    });
    rebuildView();
}

int CoinsListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : static_cast<int>(m_visible.size()); }
QString CoinsListModel::groupTitle(const WalletCoin& coin) const
{
    if (m_group == "address") return coin.address;
    const QLocale names = LocaleFormat::instance().hasLanguage()
        ? LocaleFormat::locale()
        : QmlUtil::GregorianLocale(QmlNamesLocale());
    const QLocale regional = QmlUtil::GregorianLocale();
    return LocaleFormat::latinDigits(
        names.toString(
            QDateTime::fromSecsSinceEpoch(coin.time).date(),
            QmlWordDateFormat(m_group == "month" ? QmlWordDate::MonthYear : QmlWordDate::Long, names, regional)),
        names);
}
bool CoinsListModel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == QCoreApplication::instance() && event->type() == QEvent::LanguageChange && rowCount() > 0 && m_group != "address") {
        Q_EMIT dataChanged(index(0), index(rowCount() - 1), {GroupRole});
    }
    return QAbstractListModel::eventFilter(watched, event);
}
QVariant CoinsListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
    const auto& coin = *m_visible[index.row()].coin;
    switch (role) {
    case AddressRole: return coin.address;
    case AmountRole: return BitcoinAmount::satsToBtcString(coin.amount);
    case AmountSatoshiRole: return static_cast<qint64>(coin.amount);
    case DateTimeRole: return QDateTime::fromSecsSinceEpoch(coin.time);
    case LabelRole: return m_visible[index.row()].note;
    case LockedRole: return coin.locked;
    case SelectedRole: return m_wallet_model->isSelectedCoin(coin.outpoint);
    case CoinIdRole: return coin.id();
    case GroupRole: return groupTitle(coin);
    case GroupFirstRole:
        return index.row() == 0 || groupTitle(*m_visible[index.row() - 1].coin) != groupTitle(coin);
    case GroupLastRole:
        return index.row() == rowCount() - 1 || groupTitle(*m_visible[index.row() + 1].coin) != groupTitle(coin);
    default: return {};
    }
}
QHash<int, QByteArray> CoinsListModel::roleNames() const
{
    return {{AddressRole,"address"}, {AmountRole,"amount"}, {DateTimeRole,"date"},
            {LabelRole,"label"}, {LockedRole,"locked"}, {SelectedRole,"selected"},
            {AmountSatoshiRole,"amountSatoshi"}, {CoinIdRole,"coinId"}, {GroupRole,"groupTitle"},
            {GroupFirstRole,"groupFirst"}, {GroupLastRole,"groupLast"}};
}
void CoinsListModel::coinsChanged()
{
    bool selection_changed = false;
    // Remove spent inputs without changing surviving manual selections. Locked
    // coins remain valid when the user explicitly selects them.
    for (const auto& selected : m_wallet_model->listSelectedCoins()) {
        if (m_coins->find(selected)) continue;
        m_wallet_model->unselectCoin(selected);
        selection_changed = true;
    }
    rebuildView();
    Q_EMIT coinCountChanged();
    Q_EMIT lockedCoinsCountChanged();
    if (selection_changed) Q_EMIT selectedCoinsCountChanged();
}
void CoinsListModel::rebuildView()
{
    // Coins sorted by date are in the order of their days and months already.
    const bool needs_group = m_sort != "date" && m_group != "address";
    std::vector<Row> next;
    next.reserve(m_coins->coins().size());
    for (const auto& coin : m_coins->coins()) {
        if (m_filter == "locked" && !coin->locked) continue;
        if (m_filter == "spendable" && coin->locked) continue;
        if (m_min_amount >= 0 && coin->amount < m_min_amount) continue;
        if (m_max_amount >= 0 && coin->amount > m_max_amount) continue;
        Row row{coin, m_wallet_model->history()->label(coin->address)};
        if (!m_search.isEmpty() &&
            !row.note.contains(m_search, Qt::CaseInsensitive) &&
            !coin->address.contains(m_search, Qt::CaseInsensitive) &&
            !coin->id().contains(m_search, Qt::CaseInsensitive)) continue;
        if (needs_group) {
            const QDate date = QDateTime::fromSecsSinceEpoch(coin->time).date();
            row.group = m_group == "month" ? date.year() * 12 + date.month() : date.toJulianDay();
        }
        next.push_back(std::move(row));
    }
    std::sort(next.begin(), next.end(), [&](const Row& a, const Row& b) {
        const WalletCoin &x = *a.coin, &y = *b.coin;
        if (m_group == "address" && x.address != y.address) return x.address < y.address;
        if (a.group != b.group) return m_descending ? a.group > b.group : a.group < b.group;
        int cmp = 0;
        if (m_sort == "amount") cmp = x.amount < y.amount ? -1 : x.amount > y.amount ? 1 : 0;
        else if (m_sort == "label") cmp = QString::localeAwareCompare(a.note.toCaseFolded(), b.note.toCaseFolded());
        else cmp = x.time < y.time ? -1 : x.time > y.time ? 1 : 0;
        return cmp == 0 ? x.outpoint < y.outpoint : m_descending ? cmp > 0 : cmp < 0;
    });

    listdiff::SyncRows(
        *this, m_visible, std::move(next),
        [](const Row& row) { return row.coin->outpoint; },
        [](const Row& a, const Row& b) { return a == b; });
    if (!m_visible.empty()) {
        Q_EMIT dataChanged(index(0), index(rowCount() - 1), {GroupRole, GroupFirstRole, GroupLastRole});
    }
    Q_EMIT viewChanged();
}
void CoinsListModel::setSearchText(const QString& v) { if (m_search != v) { m_search = v; rebuildView(); } }
void CoinsListModel::setSortBy(const QString& v) { if ((v == "date" || v == "amount" || v == "label") && m_sort != v) { m_sort = v; rebuildView(); } }
void CoinsListModel::setSortDescending(bool v) { if (m_descending != v) { m_descending = v; rebuildView(); } }
void CoinsListModel::setFilter(const QString& v) { if ((v == "all" || v == "spendable" || v == "locked") && m_filter != v) { m_filter = v; rebuildView(); } }
void CoinsListModel::setGroupBy(const QString& v) { if ((v == "date" || v == "month" || v == "address") && m_group != v) { m_group = v; rebuildView(); } }
void CoinsListModel::setMinAmount(qint64 v) { v = v < 0 ? -1 : v; if (m_min_amount != v) { m_min_amount = v; rebuildView(); } }
void CoinsListModel::setMaxAmount(qint64 v) { v = v < 0 ? -1 : v; if (m_max_amount != v) { m_max_amount = v; rebuildView(); } }
void CoinsListModel::toggleCoinSelection(int row)
{
    if (row >= 0 && row < rowCount()) toggleCoinSelectionById(m_visible[row].coin->id());
}

WalletCoins::CoinPtr CoinsListModel::find(const QString& coin_id) const
{
    const auto separator = coin_id.indexOf(QLatin1Char(':'));
    const auto hash = Txid::FromHex(coin_id.left(separator).toStdString());
    bool valid{false};
    const uint32_t index = coin_id.mid(separator + 1).toUInt(&valid);
    return hash && valid ? m_coins->find({*hash, index}) : nullptr;
}

bool CoinsListModel::toggleCoinSelectionById(const QString& coin_id)
{
    const auto coin = find(coin_id);
    if (!coin) return false;
    if (m_wallet_model->isSelectedCoin(coin->outpoint)) m_wallet_model->unselectCoin(coin->outpoint);
    else m_wallet_model->selectCoin(coin->outpoint);
    refreshSelection();
    return true;
}
void CoinsListModel::refreshSelection()
{
    if (rowCount()) Q_EMIT dataChanged(index(0), index(rowCount() - 1), {SelectedRole});
    Q_EMIT selectedCoinsCountChanged();
}
void CoinsListModel::beginSelection()
{
    if (!m_previous_selection) m_previous_selection = m_wallet_model->listSelectedCoins();
}
void CoinsListModel::applySelection() { m_previous_selection.reset(); }
void CoinsListModel::cancelSelection()
{
    if (!m_previous_selection) return;
    const auto previous = *m_previous_selection;
    m_previous_selection.reset();
    std::vector<COutPoint> restored;
    for (const auto& outpoint : previous) {
        if (m_coins->find(outpoint)) restored.push_back(outpoint);
    }
    m_wallet_model->setSelectedCoins(restored);
}
bool CoinsListModel::setCoinsLocked(const QStringList& ids, bool locked)
{
    std::vector<COutPoint> targets;
    for (const auto& id : ids) {
        const auto coin = find(id);
        if (coin && coin->locked != locked) targets.push_back(coin->outpoint);
    }
    if (targets.empty()) return true;

    return m_coins->setLocked(std::move(targets), locked, [guard = QPointer<CoinsListModel>{this}, locked](const std::vector<COutPoint>& changed) {
        if (!guard) return;
        bool selection_changed = false;
        for (const auto& outpoint : changed) {
            if (!locked || !guard->m_wallet_model->isSelectedCoin(outpoint)) continue;
            guard->m_wallet_model->unselectCoin(outpoint);
            selection_changed = true;
        }
        if (selection_changed) Q_EMIT guard->selectedCoinsCountChanged();
        guard->m_wallet_model->scheduleFeeEstimates();
    });
}
int CoinsListModel::lockedCoinsCount() const { return m_coins->lockedCount(); }
int CoinsListModel::selectedCoinsCount() const { return static_cast<int>(m_wallet_model->listSelectedCoins().size()); }
qint64 CoinsListModel::totalSelectedSatoshi() const { return m_wallet_model->selectedCoinsTotal(); }
qint64 CoinsListModel::totalSatoshi() const { return m_coins->total(); }
qint64 CoinsListModel::lockedSatoshi() const { return m_coins->lockedTotal(); }
qint64 CoinsListModel::availableMinAmount() const
{
    const auto& coins = m_coins->coins();
    const auto least = std::min_element(coins.begin(), coins.end(), [](const auto& a, const auto& b) { return a->amount < b->amount; });
    return least == coins.end() ? 0 : (*least)->amount;
}
qint64 CoinsListModel::availableMaxAmount() const
{
    const auto& coins = m_coins->coins();
    const auto most = std::max_element(coins.begin(), coins.end(), [](const auto& a, const auto& b) { return a->amount < b->amount; });
    return most == coins.end() ? 0 : (*most)->amount;
}
QString CoinsListModel::totalSelected() const { return BitcoinAmount::satsToBtcString(totalSelectedSatoshi()); }
QString CoinsListModel::changeAmount() const { return BitcoinAmount::satsToBtcString(std::abs(totalSelectedSatoshi() - m_wallet_model->sendTotalSatoshi())); }
bool CoinsListModel::overRequiredAmount() const { return totalSelectedSatoshi() >= m_wallet_model->sendTotalSatoshi(); }
