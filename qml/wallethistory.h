// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WALLETHISTORY_H
#define BITCOIN_QML_WALLETHISTORY_H

#include <qml/models/transaction.h>
#include <qml/models/transactionactivity.h>

#include <primitives/transaction.h>

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace execution {
class AsyncTask;
} // namespace execution
namespace interfaces {
class Wallet;
} // namespace interfaces
class WalletSession;

/** One wallet transaction as Core reported it.
 *
 * Nothing here depends on the chain tip. A record keeps the height of its
 * block, and confirmations are worked out when they are shown, so a new block
 * changes no record.
 */
struct HistoryRecord
{
    enum class Place {
        Unconfirmed, // in no block
        Confirmed,   // in the active chain at `height`
        Conflicted,  // a block at `height` confirmed a conflicting transaction
    };

    TransactionActivity activity;
    CTransactionRef transaction;
    std::vector<bool> inputs_mine, outputs_mine, outputs_change;
    Place place{Place::Unconfirmed};
    int height{0};
    bool abandoned{false};
    bool in_mempool{false};
    //! Core would send it again. Says nothing about a replaced transaction.
    bool can_broadcast{false};
    //! Core would allow abandoning this transaction.
    bool can_abandon{false};

    //! Confirmations at \p tip, negative once a conflicting block is found.
    int depth(int tip) const;
    int blocksToMaturity(int tip) const;
    Transaction::Status status(int tip) const;
    //! A replacement marker is history: an original that confirms is active.
    bool replaced() const { return place != Place::Confirmed && !activity.replaced_by_txid.isEmpty(); }
    //! Replaced, conflicted, abandoned, or in neither a block nor the mempool.
    bool inactive() const;
    bool pending() const { return place == Place::Unconfirmed && !inactive(); }
    bool canRebroadcast() const { return can_broadcast && !replaced(); }
    bool canAbandon() const { return can_abandon && !replaced() && !abandoned; }
    //! Whether \p action pays an address of this wallet.
    static bool paysWallet(const TransactionAction& action);

    bool operator==(const HistoryRecord& other) const;
};

/** A wallet's transactions and address names, read once and shared by
 * everything that shows them.
 *
 * It lives on the GUI thread and is plain data there. Wallet reads run on the
 * wallet strand, one at a time, and come back as finished values.
 *
 * Core announces every transaction that enters or leaves a block
 * (CWallet::AddToWallet), so a confirmed transaction is never read again
 * unless it is announced. What Core does not announce only affects
 * transactions that are not confirmed: refresh() looks at those again that can
 * leave the mempool or become able to be sent, and at the conflicted and
 * abandoned ones too when the tip moved. A payment that another one replaces
 * isn't announced either, so it is read with its replacement.
 *
 * However many there are, one turn on the strand reads a limited number.
 */
class WalletHistory final : public QObject
{
    Q_OBJECT

public:
    using RecordPtr = std::shared_ptr<const HistoryRecord>;
    //! One transaction before and after. Added has no before, removed no after.
    struct Update { RecordPtr before, after; };
    //! What one read changed. A reset is the first load. `labels` is any name
    //! in the address book.
    struct Change {
        bool reset{false}, labels{false}, tip{false};
        std::vector<Update> updates;
        bool records() const { return reset || !updates.empty(); }
    };

    explicit WalletHistory(std::shared_ptr<WalletSession> session, QObject* parent = nullptr);
    ~WalletHistory() override;

    //! Every transaction, newest first.
    const std::vector<RecordPtr>& records() const { return m_index.newest_first; }
    RecordPtr find(const QString& txid) const { return m_index.by_id.value(txid); }
    //! The transactions by ID, and by the wallet addresses they pay. Copies
    //! share their data, so a copy can go to another thread.
    const QHash<QString, RecordPtr>& byId() const { return m_index.by_id; }
    const QHash<QString, QStringList>& byAddress() const { return m_index.paying; }
    //! Whether \p address was ever paid, even by a payment that was later
    //! replaced or conflicted.
    bool paid(const QString& address) const { return m_index.paying.contains(address); }
    //! What \p address has received in payments that still stand.
    CAmount received(const QString& address) const;
    //! The order of records().
    static bool Newer(const HistoryRecord& a, const HistoryRecord& b);
    //! Reads one transaction, on the wallet strand. Null if there is none.
    static RecordPtr readTransaction(interfaces::Wallet& wallet, const Txid& txid);
    QString label(const QString& address) const { return m_labels.value(address); }
    int tip() const { return m_tip.height; }

    //! False until the whole history has been read once.
    bool loaded() const { return m_loaded; }
    //! Something asked for or announced has not been read yet.
    bool loading() const { return m_loading; }
    //! The last such read failed. It is repeated until it works.
    bool failed() const { return m_failed; }
    //! Everything the wallet announced so far has been read.
    bool settled() const { return m_loaded && !m_loading && !m_failed; }

    //! Reads everything again, names included. Try again asks for it.
    void reload();
    //! Begins reading. The owner first queues what should not wait for it.
    void start();
    void transactionChanged(const QString& txid);
    void labelsChanged();
    //! Picks up what Core does not announce, and retries a failed read.
    void refresh();
    void stop();

Q_SIGNALS:
    void changed(const WalletHistory::Change& change);
    void stateChanged();

private:
    struct Tip {
        int height{-1};
        int64_t time{0};
        bool operator==(const Tip&) const = default;
    };
    //! The records and the lookups derived from them. A full read builds a new
    //! one on the wallet strand, so the GUI thread only swaps it in.
    struct Index {
        std::vector<RecordPtr> newest_first;
        QHash<QString, RecordPtr> by_id;
        QHash<QString, QStringList> paying;
        QSet<QString> unsettled; // in no block of the active chain
        QSet<QString> watched;   // can change without an announcement

        void insert(const RecordPtr& record);
        void remove(const RecordPtr& record);
        void link(const RecordPtr& record); // everything but newest_first
    };
    struct Request;
    struct Result;

    static Result read(interfaces::Wallet& wallet, const Request& request);
    void next();
    void apply(Result result);
    bool waiting() const { return m_reload || m_read_labels || !m_changed.isEmpty(); }
    void keep(const Request& request);
    void setState(bool loading, bool failed);

    const std::shared_ptr<WalletSession> m_session;
    std::unique_ptr<execution::AsyncTask> m_read_task;
    //! Calls refresh() once a second, because Core has no notification for two
    //! things. One is what happens to the watched transactions. The other is
    //! the block the wallet has reached: a block with none of its transactions
    //! still confirms the others and matures rewards. So this is also needed
    //! when nothing is watched.
    QTimer m_refresh_timer;
    Index m_index;
    QHash<QString, QString> m_labels;
    QSet<QString> m_changed; // announced and not read yet
    QSet<QString> m_recheck; // not announced, but may have changed
    Tip m_tip;
    bool m_reload{true}, m_read_labels{true}, m_probe{false};
    bool m_loaded{false}, m_loading{false}, m_failed{false}, m_started{false}, m_stopped{false};
};

#endif // BITCOIN_QML_WALLETHISTORY_H
