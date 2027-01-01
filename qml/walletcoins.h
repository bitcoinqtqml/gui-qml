// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WALLETCOINS_H
#define BITCOIN_QML_WALLETCOINS_H

#include <qml/wallethistory.h>

#include <consensus/amount.h>
#include <primitives/transaction.h>

#include <QObject>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace execution {
class AsyncTask;
} // namespace execution
namespace interfaces {
class Wallet;
} // namespace interfaces
class WalletSession;

template <>
struct std::hash<COutPoint> {
    size_t operator()(const COutPoint& outpoint) const noexcept;
};

//! One output the wallet can spend, or could if it were not locked.
struct WalletCoin
{
    COutPoint outpoint;
    QString address;
    CAmount amount{0};
    int64_t time{0};
    bool locked{false};

    //! "txid:index"
    QString id() const;
    bool operator==(const WalletCoin&) const = default;
};

/** A wallet's coins and balances, read together and shared by everything that
 * shows or adds them up.
 *
 * It lives on the GUI thread and is plain data there. Wallet reads run on the
 * wallet strand, one at a time, and come back as finished values.
 *
 * Every announced transaction changes the history, and so does what the
 * history finds by itself, such as a payment that left the mempool. The coins
 * are read again when that happens. Two things can change them without a
 * change to any transaction: a block can mature a mining reward, which the
 * height of its block tells, and the console or another program can lock a
 * coin, which Core does not announce. checkLocks() looks for that once a
 * second. It only compares the list of locked coins.
 */
class WalletCoins final : public QObject
{
    Q_OBJECT

public:
    using CoinPtr = std::shared_ptr<const WalletCoin>;

    WalletCoins(std::shared_ptr<WalletSession> session, WalletHistory& history, QObject* parent = nullptr);
    ~WalletCoins() override;

    //! Every coin, ordered by outpoint. Coins do not change once they are
    //! here, so a copy can go to another thread.
    const std::vector<CoinPtr>& coins() const { return m_state->coins; }
    CoinPtr find(const COutPoint& outpoint) const;
    //! The trusted balance, as Core reports it. Includes locked coins.
    CAmount balance() const { return m_state->balance; }
    //! What a payment can use when no coins are chosen for it.
    CAmount available() const { return m_state->available; }
    CAmount total() const { return m_state->total; }
    CAmount lockedTotal() const { return m_state->locked_total; }
    int lockedCount() const { return m_state->locked_count; }

    //! Begins reading. The owner starts the history first, so that no block is
    //! missed between the two.
    void start();
    void refresh();
    void checkLocks();
    //! Locks or unlocks \p outpoints for good, also after a restart. \p done
    //! gets those it worked for. False if the wallet is closed.
    using Locked = std::function<void(const std::vector<COutPoint>& changed)>;
    bool setLocked(std::vector<COutPoint> outpoints, bool locked, Locked done = {});
    void stop();

Q_SIGNALS:
    void changed();

private:
    struct State {
        std::vector<CoinPtr> coins;
        std::set<COutPoint> locks;
        CAmount balance{0}, available{0}, total{0}, locked_total{0};
        int locked_count{0};

        bool operator==(const State&) const = default;
    };
    using StatePtr = std::shared_ptr<const State>;

    static StatePtr read(interfaces::Wallet& wallet, const StatePtr& known, bool refresh, bool avoid_reuse);
    void next();
    void historyChanged(const WalletHistory::Change& change);
    void apply(StatePtr state);

    const std::shared_ptr<WalletSession> m_session;
    WalletHistory& m_history;
    std::unique_ptr<execution::AsyncTask> m_read_task;
    QTimer m_locks_timer;
    StatePtr m_state;
    std::multiset<int> m_maturity_heights; // of the mining rewards in the active chain
    int m_tip{-1};
    bool m_refresh{false}, m_check_locks{false};
    bool m_loaded{false}, m_started{false}, m_stopped{false};
};

#endif // BITCOIN_QML_WALLETCOINS_H
