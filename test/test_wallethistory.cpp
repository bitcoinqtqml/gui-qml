// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/wallethistory.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>

#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <key_io.h>
#include <script/script.h>

#include <QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace {
using Place = HistoryRecord::Place;

CTxDestination Destination(unsigned char marker) { return PKHash{uint160{std::vector<unsigned char>(20, marker)}}; }
QString Address(unsigned char marker) { return QString::fromStdString(EncodeDestination(Destination(marker))); }
QString Id(const interfaces::WalletTx& tx) { return QString::fromStdString(tx.tx->GetHash().ToString()); }

//! Someone pays this wallet, with a coin of their own.
interfaces::WalletTx Payment(unsigned char to, CAmount amount, int64_t time, bool coinbase = false, uint32_t input = 0)
{
    CMutableTransaction tx;
    if (coinbase) tx.vin.emplace_back(COutPoint{}, CScript{} << time << OP_0);
    else tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), input ? input : uint32_t(1000 + time)});
    tx.vout.emplace_back(amount, GetScriptForDestination(Destination(to)));
    interfaces::WalletTx result{};
    result.tx = MakeTransactionRef(tx);
    result.txin_is_mine = {false};
    result.txout_is_mine = {true};
    result.txout_is_change = {false};
    result.txout_address = {Destination(to)};
    result.txout_address_is_mine = {true};
    result.credit = amount;
    result.time = time;
    result.is_coinbase = coinbase;
    return result;
}

//! Core's wallet, reduced to transactions in blocks and an address book.
class ChainWallet final : public StubWallet
{
public:
    struct Entry { interfaces::WalletTx tx; Place place; int height; bool in_mempool; bool abandoned{false}; };
    std::map<Txid, Entry> entries;
    std::map<std::string, std::string> names;
    int tip{100};
    int full_reads{0}, quick_reads{0}, whole_histories{0};
    std::set<Txid> read; // in full
    bool fail{false}, busy{false}, can_broadcast{false}, can_abandon{false};
    std::function<void(const Txid&, bool full)> before_read;
    TransactionChangedFn announce;
    AddressBookChangedFn announce_name;

    interfaces::WalletTxStatus status(const Entry& entry) const
    {
        interfaces::WalletTxStatus status{};
        const int blocks = tip - entry.height + 1;
        status.block_height = entry.place == Place::Unconfirmed ? std::numeric_limits<int>::max() : entry.height;
        status.depth_in_main_chain = entry.place == Place::Confirmed ? blocks : entry.place == Place::Conflicted ? -blocks : 0;
        status.is_in_main_chain = entry.place == Place::Confirmed;
        status.is_abandoned = entry.abandoned;
        status.is_coinbase = entry.tx.is_coinbase;
        return status;
    }
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        ++whole_histories;
        if (fail) throw std::runtime_error{"wallet read failed"};
        std::set<interfaces::WalletTx> result;
        for (const auto& [id, entry] : entries) result.insert(entry.tx);
        return result;
    }
    bool tryGetTxStatus(const Txid& id, interfaces::WalletTxStatus& result, int& blocks, int64_t& time) override
    {
        if (before_read) before_read(id, /*full=*/false);
        ++quick_reads;
        const auto found = entries.find(id);
        if (busy || found == entries.end()) return false;
        result = status(found->second);
        blocks = tip;
        time = tip * 600;
        return true;
    }
    interfaces::WalletTx getWalletTxDetails(const Txid& id, interfaces::WalletTxStatus& result, std::vector<std::string>&,
                                            std::vector<std::string>&, bool& in_mempool, int& blocks) override
    {
        if (before_read) before_read(id, /*full=*/true);
        ++full_reads;
        read.insert(id);
        if (fail) throw std::runtime_error{"wallet read failed"};
        const auto found = entries.find(id);
        if (found == entries.end()) return {};
        result = status(found->second);
        in_mempool = found->second.in_mempool;
        blocks = tip;
        return found->second.tx;
    }
    bool transactionCanBeBroadcast(const Txid&) override { return can_broadcast; }
    bool transactionCanBeAbandoned(const Txid&) override { return can_abandon; }
    std::vector<interfaces::WalletAddress> getAddresses() override
    {
        std::vector<interfaces::WalletAddress> result;
        for (const auto& [address, name] : names) result.emplace_back(DecodeDestination(address), true, wallet::AddressPurpose::RECEIVE, name);
        return result;
    }
    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn fn) override { announce = std::move(fn); return {}; }
    std::unique_ptr<interfaces::Handler> handleAddressBookChanged(AddressBookChangedFn fn) override { announce_name = std::move(fn); return {}; }
};

struct Fixture {
    ManualExecutor pool;
    ChainWallet* wallet;
    std::shared_ptr<WalletSession> session;
    std::unique_ptr<WalletHistory> history;
    std::vector<WalletHistory::Change> changes;

    Fixture()
    {
        auto backend = std::make_unique<ChainWallet>();
        wallet = backend.get();
        session = WalletSession::Create(pool, std::move(backend));
        pool.drainWithGui();
    }
    ~Fixture()
    {
        history.reset();
        session->close();
        pool.drainWithGui();
    }
    void put(const interfaces::WalletTx& tx, Place place, int height = 0, bool in_mempool = false)
    {
        wallet->entries[tx.tx->GetHash()] = {tx, place, height, in_mempool};
    }
    void start()
    {
        history = std::make_unique<WalletHistory>(session);
        QObject::connect(history.get(), &WalletHistory::changed, history.get(), [this](const auto& change) { changes.push_back(change); });
        history->start();
    }
    void open() { start(); settle(); }
    void settle() { pool.drainWithGui(); }
    void changed(const interfaces::WalletTx& tx) { history->transactionChanged(Id(tx)); settle(); }
    void refresh() { history->refresh(); settle(); }
    void forget()
    {
        wallet->read.clear();
        wallet->full_reads = wallet->quick_reads = wallet->whole_histories = 0;
        changes.clear();
    }
    HistoryRecord record(const interfaces::WalletTx& tx) const { return *history->find(Id(tx)); }
};

//! The history must equal what a new one reads from the same wallet.
void CompareWithFreshRead(Fixture& f)
{
    WalletHistory fresh{f.session};
    fresh.start();
    f.settle();
    QVERIFY(fresh.loaded());
    QCOMPARE(f.history->records().size(), fresh.records().size());
    for (size_t i{0}; i < fresh.records().size(); ++i) QVERIFY(*f.history->records()[i] == *fresh.records()[i]);
}
} // namespace

class WalletHistoryTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void loadsOnceNewestFirst()
    {
        Fixture f;
        const auto old_tx = Payment(1, 1000, 10), new_tx = Payment(2, 2000, 20);
        f.put(old_tx, Place::Confirmed, 90);
        f.put(new_tx, Place::Unconfirmed, 0, true);
        f.wallet->names[Address(1).toStdString()] = "Rent";
        f.start();
        QVERIFY(f.history->loading() && !f.history->loaded());
        f.settle();
        QVERIFY(f.history->settled());
        QCOMPARE(f.history->records().size(), size_t{2});
        QCOMPARE(f.history->records()[0]->activity.txid, Id(new_tx));
        QVERIFY(f.record(new_tx).pending());
        QCOMPARE(f.record(old_tx).depth(f.history->tip()), 11);
        QCOMPARE(f.history->byAddress().value(Address(1)), QStringList{Id(old_tx)});
        QCOMPARE(f.history->label(Address(1)), QStringLiteral("Rent"));
        QCOMPARE(f.wallet->whole_histories, 1);
    }

    void listensToTheWallet()
    {
        Fixture f;
        f.open();
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Unconfirmed, 0, true);
        f.wallet->announce(tx.tx->GetHash(), CT_NEW);
        f.settle();
        QVERIFY(f.history->find(Id(tx)));
        f.wallet->names[Address(1).toStdString()] = "Rent";
        f.wallet->announce_name(Destination(1), "Rent", true, wallet::AddressPurpose::RECEIVE, CT_NEW);
        f.settle();
        QCOMPARE(f.history->label(Address(1)), QStringLiteral("Rent"));
        QVERIFY(f.changes.back().labels && !f.changes.back().records());
        QCOMPARE(f.wallet->whole_histories, 1);
    }

    void aNewBlockReadsNoConfirmedTransaction()
    {
        Fixture f;
        for (int i = 1; i <= 50; ++i) f.put(Payment(1, 1000, i), Place::Confirmed, 50 + i);
        const auto pending = Payment(2, 1000, 99);
        f.put(pending, Place::Unconfirmed, 0, true);
        f.open();
        f.forget();
        f.wallet->tip = 103;
        f.refresh();
        QCOMPARE(f.changes.size(), size_t{1});
        QVERIFY(f.changes[0].tip);
        QVERIFY(!f.changes[0].records());
        QCOMPARE(f.history->records().back()->depth(f.history->tip()), 53);
        QCOMPARE(f.wallet->read, std::set<Txid>{pending.tx->GetHash()});
        QCOMPARE(f.wallet->whole_histories, 0);
    }

    void anIdleRefreshChangesNothing()
    {
        Fixture f;
        f.open();
        f.forget();
        f.history->refresh(); // nothing to look up in an empty wallet
        QCOMPARE(f.pool.pending(), size_t{0});
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Confirmed, 90);
        f.changed(tx);
        f.forget();
        QSignalSpy state{f.history.get(), &WalletHistory::stateChanged};
        for (int i = 0; i < 3; ++i) f.refresh();
        QVERIFY(f.changes.empty());
        QCOMPARE(state.count(), 0);
        QCOMPARE(f.wallet->full_reads, 0);
        QCOMPARE(f.wallet->quick_reads, 3);
    }

    void aBusyWalletChangesNothing()
    {
        Fixture f;
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Confirmed, 90);
        f.open();
        f.forget();
        f.wallet->busy = true;
        f.wallet->tip = 101;
        f.refresh();
        QVERIFY(f.changes.empty() && !f.history->failed());
        f.wallet->busy = false;
        f.refresh();
        QCOMPARE(f.record(tx).depth(f.history->tip()), 12);
    }

    // Core announces what enters or leaves a block, but not what leaves the
    // mempool, or what a block conflicts with (#1072).
    void followsReplacementConflictAndReorg()
    {
        Fixture f;
        const auto original = Payment(1, 1000, 10), replacement = Payment(1, 900, 11);
        f.put(original, Place::Unconfirmed, 0, true);
        f.open();

        f.put(original, Place::Unconfirmed, 0, false); // replaced, unannounced
        f.put(replacement, Place::Unconfirmed, 0, true);
        f.changed(replacement);
        QVERIFY(f.record(original).pending());
        f.refresh();
        QVERIFY(!f.record(original).pending());
        QVERIFY(f.record(original).inactive());
        QCOMPARE(f.record(original).status(f.history->tip()), Transaction::NotAccepted);
        CompareWithFreshRead(f);

        f.wallet->tip = 101;
        f.put(replacement, Place::Confirmed, 101);
        f.put(original, Place::Conflicted, 101); // unannounced
        f.changed(replacement);
        QCOMPARE(f.record(original).status(f.history->tip()), Transaction::Conflicted);
        QCOMPARE(f.record(original).depth(f.history->tip()), -1);
        CompareWithFreshRead(f);

        f.wallet->tip = 100; // the block is gone again
        f.put(replacement, Place::Unconfirmed, 0, true);
        f.put(original, Place::Unconfirmed, 0, false);
        f.changed(replacement);
        QVERIFY(f.record(replacement).pending());
        QCOMPARE(f.record(original).place, Place::Unconfirmed);
        CompareWithFreshRead(f);
        // An address stays used even when its only payment is inactive (#1042).
        QCOMPARE(f.history->byAddress().value(Address(1)).size(), 2);
    }

    // A block that conflicts with a payment can come and go while the history
    // reads. Core doesn't announce that the payment is free again.
    void aBlockThatComesAndGoesDuringAReadLeavesNoConflict()
    {
        Fixture f;
        const auto original = Payment(1, 1000, 10), replacement = Payment(1, 900, 11);
        f.put(original, Place::Unconfirmed, 0, false);
        f.put(replacement, Place::Unconfirmed, 0, true);
        f.open();

        bool mined{false}, conflict_read{false}, gone{false};
        const auto disconnect = [&] {
            if (std::exchange(gone, true)) return;
            f.wallet->tip = 100;
            f.put(original, Place::Unconfirmed, 0, true);
            f.put(replacement, Place::Unconfirmed, 0, false);
        };
        f.wallet->before_read = [&](const Txid& id, bool full) {
            if (conflict_read) disconnect();
            if (!full) return;
            if (!std::exchange(mined, true)) {
                f.wallet->tip = 101;
                f.put(original, Place::Confirmed, 101);
                f.put(replacement, Place::Conflicted, 101);
            }
            conflict_read |= id == replacement.tx->GetHash();
        };
        f.history->transactionChanged(Id(replacement));
        f.history->transactionChanged(Id(original));
        f.settle();
        f.wallet->before_read = {};
        disconnect();
        f.changed(original); // all that Core announces
        QVERIFY(f.record(original).pending());
        QCOMPARE(f.record(replacement).place, Place::Unconfirmed);
        CompareWithFreshRead(f);
    }

    // A long first read must not miss what a block did to the transactions it
    // had already read.
    void aBlockDuringTheFirstReadIsNotMissed()
    {
        Fixture f;
        const auto first = Payment(1, 1000, 10), second = Payment(2, 1000, 11);
        f.put(first, Place::Unconfirmed); // and not in the mempool
        f.put(second, Place::Unconfirmed);
        std::optional<Txid> read;
        f.wallet->before_read = [&](const Txid& id, bool) {
            if (!read) read = id;
            if (id == *read || f.wallet->tip == 101) return;
            f.wallet->tip = 101;
            f.put(*read == first.tx->GetHash() ? first : second, Place::Conflicted, 101);
        };
        f.open();
        f.wallet->before_read = {};
        f.refresh(); // the new block
        QCOMPARE(f.history->find(QString::fromStdString(read->ToString()))->place, Place::Conflicted);
        CompareWithFreshRead(f);
    }

    // The wallet is only told about the replacement. Until the original is read
    // again, both would count.
    void aReplacedPaymentIsReadWithItsReplacement()
    {
        Fixture f;
        const auto original = Payment(1, 1000, 10, false, 7), other = Payment(1, 500, 11, false, 8), replacement = Payment(1, 900, 12, false, 7);
        f.put(original, Place::Unconfirmed, 0, true);
        f.put(other, Place::Confirmed, 90);
        f.open();
        QCOMPARE(f.history->received(Address(1)), CAmount{1500});

        std::vector<CAmount> seen;
        connect(f.history.get(), &WalletHistory::changed, this, [&] { seen.push_back(f.history->received(Address(1))); });
        f.put(original, Place::Unconfirmed, 0, false);
        f.put(replacement, Place::Unconfirmed, 0, true);
        f.changed(replacement);
        QCOMPARE(seen, std::vector<CAmount>{1400});

        // Paid elsewhere, the address has nothing left but stays used (#1042).
        const auto elsewhere = Payment(2, 900, 13, false, 7);
        f.put(replacement, Place::Unconfirmed, 0, false);
        f.put(elsewhere, Place::Unconfirmed, 0, true);
        f.changed(elsewhere);
        QCOMPARE(f.history->received(Address(1)), CAmount{500});
        QCOMPARE(f.history->received(Address(2)), CAmount{900});
        QVERIFY(f.history->paid(Address(1)));
        QVERIFY(!f.history->paid(Address(3)));
    }

    void onlyPaymentsThatStandCount()
    {
        Fixture f;
        auto payment = Payment(1, 100, 10);
        CMutableTransaction tx{*payment.tx};
        tx.vout.emplace_back(41, tx.vout[0].scriptPubKey);
        tx.vout.emplace_back(0, CScript{} << OP_RETURN);
        payment.tx = MakeTransactionRef(tx);
        payment.txout_is_mine = payment.txout_address_is_mine = {true, true, false};
        payment.txout_is_change = {false, false, false};
        payment.txout_address = {Destination(1), Destination(1), CNoDestination{}};
        payment.credit = 141;
        f.put(payment, Place::Unconfirmed, 0, true);
        f.open();
        QCOMPARE(f.history->received(Address(1)), CAmount{141});
        QCOMPARE(f.history->byAddress().value(Address(1)), QStringList{Id(payment)});
        auto& entry = f.wallet->entries.begin()->second;
        entry.abandoned = true;
        entry.in_mempool = false;
        f.changed(payment);
        QCOMPARE(f.history->received(Address(1)), CAmount{0});
        QVERIFY(f.history->paid(Address(1)));
    }

    // Core also says nothing when it becomes willing to send one again.
    void followsWhatCanBeSentAgain()
    {
        Fixture f;
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Unconfirmed, 0, false);
        f.open();
        QVERIFY(f.record(tx).inactive() && !f.record(tx).canRebroadcast());
        f.wallet->can_broadcast = true;
        f.refresh();
        QVERIFY(f.record(tx).canRebroadcast());
        f.put(tx, Place::Confirmed, 100);
        f.changed(tx);
        QVERIFY(!f.record(tx).canRebroadcast());
    }

    void minedCoinsMatureAsBlocksArrive()
    {
        Fixture f;
        const auto reward = Payment(1, 50 * COIN, 10, /*coinbase=*/true);
        f.put(reward, Place::Confirmed, 100);
        f.open();
        const auto record = f.history->find(Id(reward));
        QCOMPARE(record->status(f.history->tip()), Transaction::Immature);
        QCOMPARE(record->blocksToMaturity(f.history->tip()), COINBASE_MATURITY);
        f.wallet->tip = 100 + COINBASE_MATURITY;
        f.forget();
        f.refresh();
        QCOMPARE(record->status(f.history->tip()), Transaction::Confirmed);
        QCOMPARE(record->blocksToMaturity(f.history->tip()), 0);
        QCOMPARE(f.wallet->full_reads, 0);
        // Outside the active chain it is not accepted, whatever its age.
        f.put(reward, Place::Unconfirmed);
        f.changed(reward);
        QCOMPARE(f.record(reward).status(f.history->tip()), Transaction::NotAccepted);
        QVERIFY(f.record(reward).inactive());
    }

    void announcedDeletionRemovesTheTransaction()
    {
        Fixture f;
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Unconfirmed, 0, true);
        f.open();
        f.changes.clear();
        f.wallet->entries.clear();
        f.changed(tx);
        QCOMPARE(f.changes.size(), size_t{1});
        QVERIFY(f.changes[0].updates[0].before && !f.changes[0].updates[0].after);
        QVERIFY(f.history->records().empty());
        QVERIFY(!f.history->paid(Address(1)));
    }

    void announcementsDuringTheFirstReadAreNotLost()
    {
        Fixture f;
        f.put(Payment(1, 1000, 10), Place::Confirmed, 90);
        f.start();
        QVERIFY(f.pool.step()); // read, and not delivered yet
        const auto late = Payment(2, 2000, 20);
        f.put(late, Place::Unconfirmed, 0, true);
        f.history->transactionChanged(Id(late));
        QVERIFY(f.history->loading() && !f.history->loaded());
        f.settle();
        QVERIFY(f.history->find(Id(late)));
        QCOMPARE(f.history->records().size(), size_t{2});
    }

    void manyAnnouncementsAreReadInParts()
    {
        Fixture f;
        f.open();
        for (int i = 0; i < 1200; ++i) {
            const auto tx = Payment(1, 1000, i);
            f.put(tx, Place::Confirmed, 100);
            f.history->transactionChanged(Id(tx));
        }
        f.settle();
        QCOMPARE(f.history->records().size(), size_t{1200});
        QCOMPARE(f.wallet->full_reads, 1200);
        QVERIFY(f.changes.size() >= 3);
        QVERIFY(std::is_sorted(f.history->records().begin(), f.history->records().end(),
                               [](const auto& a, const auto& b) { return WalletHistory::Newer(*a, *b); }));
    }

    // A block can touch every transaction that is not confirmed. Reading them
    // must not hold up the rest of the wallet, or a new payment.
    void aLongRoundLeavesRoomForOtherWork()
    {
        Fixture f;
        std::vector<interfaces::WalletTx> pending;
        for (int i = 0; i < 2200; ++i) {
            pending.push_back(Payment(1, 1000, i));
            f.put(pending.back(), Place::Unconfirmed, 0, true);
        }
        f.open();
        f.forget();
        const auto turn = [&] {
            QVERIFY(f.pool.step());
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        };

        for (const auto& tx : pending) f.put(tx, Place::Conflicted, 101); // unannounced
        f.wallet->tip = 101;
        f.history->refresh();
        int read_before{-1};
        QVERIFY(f.session->post([&](interfaces::Wallet&) { read_before = f.wallet->full_reads; }));
        turn();
        turn();
        QCOMPARE(read_before, 500);
        QCOMPARE(f.history->tip(), 101);
        QVERIFY(f.history->settled()); // nothing announced is waiting

        const auto payment = Payment(2, 2000, 5000);
        f.put(payment, Place::Unconfirmed, 0, true);
        f.history->transactionChanged(Id(payment));
        f.history->refresh(); // does not start over
        turn();
        turn();
        QVERIFY(f.history->find(Id(payment)));
        QVERIFY(f.history->settled());
        QCOMPARE(f.wallet->full_reads, 1500);

        // A failure keeps what is left for the next refresh.
        f.wallet->fail = true;
        f.settle();
        QVERIFY(!f.history->failed());
        f.wallet->fail = false;
        f.refresh();
        QCOMPARE(f.wallet->read.size(), size_t{2201});
        for (const auto& tx : pending) QCOMPARE(f.record(tx).place, Place::Conflicted);
        CompareWithFreshRead(f);

        f.forget();
        f.refresh();
        QCOMPARE(f.wallet->full_reads, 1); // the payment
    }

    void manyReplacedPaymentsAreReadInParts()
    {
        Fixture f;
        std::vector<interfaces::WalletTx> originals;
        for (uint32_t i = 1; i <= 700; ++i) {
            originals.push_back(Payment(1, 1000, i, false, i));
            f.put(originals.back(), Place::Unconfirmed, 0, true);
        }
        f.open();
        f.forget();
        int most{0}, before{0};
        connect(f.history.get(), &WalletHistory::changed, this, [&] { most = std::max(most, f.wallet->full_reads - std::exchange(before, f.wallet->full_reads)); });
        for (uint32_t i = 1; i <= 700; ++i) {
            const auto replacement = Payment(2, 900, 1000 + i, false, i);
            f.put(originals[i - 1], Place::Unconfirmed, 0, false);
            f.put(replacement, Place::Unconfirmed, 0, true);
            f.history->transactionChanged(Id(replacement));
        }
        f.settle();
        QVERIFY(most <= 500);
        QCOMPARE(f.history->received(Address(1)), CAmount{0});
        QCOMPARE(f.history->received(Address(2)), CAmount{700 * 900});
        CompareWithFreshRead(f);
    }

    void aReloadReportsOnlyWhatChanged()
    {
        Fixture f;
        const auto kept = Payment(1, 1000, 10), gone = Payment(2, 2000, 20), added = Payment(3, 3000, 30);
        f.put(kept, Place::Confirmed, 90);
        f.put(gone, Place::Confirmed, 91);
        f.open();
        QVERIFY(f.changes.front().reset);
        f.changes.clear();
        f.history->reload();
        f.settle();
        QVERIFY(f.changes.empty());
        const auto record = f.history->find(Id(kept));

        f.wallet->entries.erase(gone.tx->GetHash());
        f.put(added, Place::Confirmed, 92);
        f.history->reload();
        f.settle();
        QCOMPARE(f.changes.size(), size_t{1});
        QVERIFY(!f.changes[0].reset);
        QCOMPARE(f.changes[0].updates.size(), size_t{2});
        QCOMPARE(f.history->find(Id(kept)), record);
        QVERIFY(!f.history->find(Id(gone)));
        QVERIFY(f.history->find(Id(added)));
    }

    void aFailedReadKeepsWhatIsThereAndRetries()
    {
        Fixture f;
        f.put(Payment(1, 1000, 10), Place::Confirmed, 90);
        f.open();
        f.wallet->fail = true;
        f.history->reload();
        f.settle();
        QVERIFY(f.history->failed() && !f.history->loading());
        QCOMPARE(f.history->records().size(), size_t{1});
        f.wallet->fail = false;
        f.refresh();
        QVERIFY(f.history->settled());
        QCOMPARE(f.history->records().size(), size_t{1});
    }

    void stoppingDuringAReadDropsItsResult()
    {
        Fixture f;
        f.put(Payment(1, 1000, 10), Place::Confirmed, 90);
        f.start();
        QVERIFY(f.pool.step());
        f.history->stop();
        f.settle();
        QVERIFY(f.changes.empty());
        QVERIFY(!f.history->loaded());
        QVERIFY(!f.history->loading());
    }

    void tracksAbandonEligibilityForEvictedUnconfirmedTransactions()
    {
        Fixture f;
        const auto tx = Payment(1, 1000, 10);
        f.put(tx, Place::Unconfirmed, 0, true);
        f.wallet->can_abandon = true;
        f.open();
        // In mempool: cannot abandon.
        QVERIFY(!f.record(tx).canAbandon());
        // Evicted from mempool: eligible.
        f.put(tx, Place::Unconfirmed, 0, false);
        f.refresh();
        QVERIFY(f.record(tx).canAbandon());
        // Once abandoned: no longer eligible.
        f.wallet->entries.begin()->second.abandoned = true;
        f.changed(tx);
        QVERIFY(!f.record(tx).canAbandon());
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletHistoryTests)
#else
QTEST_MAIN(WalletHistoryTests)
#endif
#include "test_wallethistory.moc"
