// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/walletcoins.h>

#include <qml/asynctask.h>
#include <qml/guithread.h>
#include <qml/walletsession.h>

#include <addresstype.h>
#include <consensus/consensus.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <util/hasher.h>
#include <wallet/coincontrol.h>

#include <QPointer>

#include <algorithm>
#include <exception>
#include <utility>

namespace {
constexpr int CHECK_LOCKS_INTERVAL_MS{1000};

std::set<COutPoint> ReadLocks(interfaces::Wallet& wallet)
{
    std::vector<COutPoint> locks;
    wallet.listLockedCoins(locks);
    return {locks.begin(), locks.end()};
}

CAmount ReadAvailable(interfaces::Wallet& wallet, bool avoid_reuse)
{
    wallet::CCoinControl coin_control;
    coin_control.m_avoid_address_reuse = avoid_reuse;
    return wallet.getAvailableBalance(coin_control);
}

bool Before(const WalletCoins::CoinPtr& coin, const COutPoint& outpoint) { return coin->outpoint < outpoint; }

WalletCoins::CoinPtr Find(const std::vector<WalletCoins::CoinPtr>& coins, const COutPoint& outpoint)
{
    const auto at = std::lower_bound(coins.begin(), coins.end(), outpoint, Before);
    return at != coins.end() && (*at)->outpoint == outpoint ? *at : nullptr;
}
} // namespace

size_t std::hash<COutPoint>::operator()(const COutPoint& outpoint) const noexcept
{
    static const SaltedOutpointHasher hasher;
    return hasher(outpoint);
}

QString WalletCoin::id() const
{
    return QString::fromStdString(outpoint.hash.GetHex()) + QLatin1Char(':') + QString::number(outpoint.n);
}

WalletCoins::WalletCoins(std::shared_ptr<WalletSession> session, WalletHistory& history, QObject* parent)
    : QObject{parent}, m_session{std::move(session)}, m_history{history}
{
    auto state = std::make_shared<State>();
    if (m_session) {
        state->balance = m_session->initialBalance();
        state->available = m_session->initialAvailableBalance();
        m_read_task = std::make_unique<execution::AsyncTask>(m_session->strand(), execution::SingleFlightPolicy::RejectIfBusy);
        connect(&m_history, &WalletHistory::changed, this, &WalletCoins::historyChanged);
        connect(m_session.get(), &WalletSession::statusChanged, this, &WalletCoins::refresh);
        connect(m_session.get(), &WalletSession::unloaded, this, &WalletCoins::stop);
        connect(&m_locks_timer, &QTimer::timeout, this, &WalletCoins::checkLocks);
    }
    m_state = std::move(state);
}

WalletCoins::~WalletCoins() = default;

WalletCoins::CoinPtr WalletCoins::find(const COutPoint& outpoint) const { return Find(m_state->coins, outpoint); }

void WalletCoins::start()
{
    if (!m_session || m_stopped) return;
    m_started = true;
    m_locks_timer.start(CHECK_LOCKS_INTERVAL_MS);
    refresh();
}

void WalletCoins::stop()
{
    if (m_stopped) return;
    m_stopped = true;
    m_locks_timer.stop();
    if (m_read_task) m_read_task->stop();
}

void WalletCoins::refresh()
{
    m_refresh = true;
    next();
}

void WalletCoins::checkLocks()
{
    m_check_locks = true;
    next();
}

void WalletCoins::historyChanged(const WalletHistory::Change& change)
{
    const auto is_reward = [](const WalletHistory::RecordPtr& record) {
        return record && record->activity.type == TransactionActivity::Type::Mined && record->place == HistoryRecord::Place::Confirmed;
    };
    if (change.reset) {
        m_maturity_heights.clear();
        for (const auto& record : m_history.records()) {
            if (is_reward(record)) m_maturity_heights.insert(record->height + COINBASE_MATURITY);
        }
    }
    // A same-height reorg can deliver a replacement reward and the removal of
    // the replaced reward in separate batches, so track one maturity entry per
    // confirmed reward.
    for (const auto& update : change.updates) {
        if (is_reward(update.before)) {
            if (const auto it = m_maturity_heights.find(update.before->height + COINBASE_MATURITY);
                it != m_maturity_heights.end()) {
                m_maturity_heights.erase(it);
            }
        }
    }
    for (const auto& update : change.updates) {
        if (is_reward(update.after)) m_maturity_heights.insert(update.after->height + COINBASE_MATURITY);
    }

    // A reorganization can also take a matured reward back.
    const int before = std::exchange(m_tip, m_history.tip());
    const auto [low, high] = std::minmax({before, m_tip});
    const auto next_maturity = m_maturity_heights.upper_bound(low);
    const bool matured = next_maturity != m_maturity_heights.end() && *next_maturity <= high;
    // The history is read before the coins. If it was not, because reading it
    // failed at first, blocks may have been missed.
    if (!change.updates.empty() || (change.reset ? m_loaded : matured)) refresh();
}

/** Reads the coins again if \p refresh asks for it or the locks are no longer
 * those of \p known. The locks are read first: one that changes during the rest
 * of the read is then found by the next check. */
WalletCoins::StatePtr WalletCoins::read(interfaces::Wallet& wallet, const StatePtr& known, bool refresh, bool avoid_reuse)
{
    auto locks = ReadLocks(wallet);
    if (!refresh && locks == known->locks) return known;

    auto state = std::make_shared<State>();
    state->locks = std::move(locks);
    for (const auto& [group, outputs] : wallet.listCoins()) {
        for (const auto& [outpoint, output] : outputs) {
            if (output.is_spent) continue;
            // Core lists change under the address it came from. Show its own.
            CTxDestination destination;
            if (!ExtractDestination(output.txout.scriptPubKey, destination)) destination = group;
            WalletCoin coin{outpoint, QString::fromStdString(EncodeDestination(destination)), output.txout.nValue,
                            output.time, state->locks.contains(outpoint)};
            state->total += coin.amount;
            if (coin.locked) {
                state->locked_total += coin.amount;
                ++state->locked_count;
            }
            auto same = Find(known->coins, outpoint);
            state->coins.push_back(same && *same == coin ? std::move(same) : std::make_shared<const WalletCoin>(std::move(coin)));
        }
    }
    std::sort(state->coins.begin(), state->coins.end(), [](const auto& a, const auto& b) { return a->outpoint < b->outpoint; });
    state->balance = wallet.getBalance();
    state->available = ReadAvailable(wallet, avoid_reuse);
    return *state == *known ? known : state;
}

void WalletCoins::next()
{
    if (!m_started || m_stopped || m_read_task->busy() || (!m_refresh && !m_check_locks)) return;
    const bool refresh = std::exchange(m_refresh, false);
    m_check_locks = false;
    // The next check of the locks tries a failed refresh again.
    const auto failed = [this, refresh] { m_refresh |= refresh; };
    const bool accepted = m_session->run(*m_read_task,
        [known = m_state, refresh, avoid_reuse = m_session->avoidReuse()](interfaces::Wallet& wallet) {
            return read(wallet, known, refresh, avoid_reuse);
        },
        [this](StatePtr state) { apply(std::move(state)); },
        [failed](std::exception_ptr) { failed(); });
    if (!accepted) failed();
}

void WalletCoins::apply(StatePtr state)
{
    m_loaded = true;
    const QPointer<WalletCoins> self{this};
    if (std::exchange(m_state, state) != state) Q_EMIT changed();
    if (self) next();
}

/** Every accepted request is carried out, in order, so none may replace another.
 * That is why this is not an AsyncTask. The strand also orders it with the
 * reads, and their results arrive in the same order: a read that began earlier
 * is applied first, and one that began later has seen the new locks. */
bool WalletCoins::setLocked(std::vector<COutPoint> outpoints, bool locked, Locked done)
{
    if (!m_session || m_stopped) return false;
    return m_session->post([self = QPointer<WalletCoins>{this}, outpoints = std::move(outpoints), locked,
                            avoid_reuse = m_session->avoidReuse(), done = std::move(done)](interfaces::Wallet& wallet) mutable {
        std::erase_if(outpoints, [&](const COutPoint& outpoint) {
            return !(locked ? wallet.lockCoin(outpoint, /*write_to_db=*/true) : wallet.unlockCoin(outpoint));
        });
        guithread::PostToGui([self, changed = std::move(outpoints), locked, available = ReadAvailable(wallet, avoid_reuse), done = std::move(done)] {
            if (!self || self->m_stopped) return;
            // Everything else is still as it was, so there is nothing to read.
            auto state = std::make_shared<State>(*self->m_state);
            state->available = available;
            for (const auto& outpoint : changed) {
                if (locked) state->locks.insert(outpoint);
                else state->locks.erase(outpoint);
                const auto at = std::lower_bound(state->coins.begin(), state->coins.end(), outpoint, Before);
                if (at == state->coins.end() || (*at)->outpoint != outpoint || (*at)->locked == locked) continue;
                auto coin = **at;
                coin.locked = locked;
                state->locked_total += locked ? coin.amount : -coin.amount;
                state->locked_count += locked ? 1 : -1;
                *at = std::make_shared<const WalletCoin>(std::move(coin));
            }
            self->m_state = std::move(state);
            if (done) done(changed);
            if (self) Q_EMIT self->changed();
        });
    });
}
