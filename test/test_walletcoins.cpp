// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/walletcoins.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>

#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <key_io.h>
#include <script/script.h>
#include <wallet/coincontrol.h>

#include <QtTest/QtTest>

#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace {
CTxDestination Destination(unsigned char marker) { return PKHash{uint160{std::vector<unsigned char>(20, marker)}}; }

//! Core's wallet, reduced to transactions with one output each.
class CoinWallet final : public StubWallet
{
public:
    struct Entry { interfaces::WalletTx tx; int height; bool spent{false}; };
    std::map<Txid, Entry> entries;
    std::set<COutPoint> locks;
    int tip{100};
    int coin_reads{0};
    bool fail{false}, fail_history{false};
    std::function<void()> after_locks;

    COutPoint add(unsigned char to, CAmount amount, int height, bool coinbase = false)
    {
        CMutableTransaction tx;
        if (coinbase) tx.vin.emplace_back(COutPoint{}, CScript{} << height << OP_0);
        else tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), uint32_t(1000 + entries.size())});
        tx.vout.emplace_back(amount, GetScriptForDestination(Destination(to)));
        interfaces::WalletTx result{};
        result.tx = MakeTransactionRef(tx);
        result.txin_is_mine = {false};
        result.txout_is_mine = {true};
        result.txout_is_change = {false};
        result.txout_address = {Destination(to)};
        result.txout_address_is_mine = {true};
        result.credit = amount;
        result.time = height;
        result.is_coinbase = coinbase;
        const COutPoint outpoint{result.tx->GetHash(), 0};
        entries[outpoint.hash] = {result, height};
        return outpoint;
    }
    bool mature(const Entry& entry) const { return !entry.tx.is_coinbase || tip - entry.height >= COINBASE_MATURITY; }

    CoinsList listCoins() override
    {
        ++coin_reads;
        if (fail) throw std::runtime_error{"wallet read failed"};
        CoinsList result;
        for (const auto& [id, entry] : entries) {
            if (entry.spent || !mature(entry)) continue;
            result[Destination(99)].emplace_back(COutPoint{id, 0}, interfaces::WalletTxOut{entry.tx.tx->vout[0], entry.tx.time, tip - entry.height + 1, false});
        }
        return result;
    }
    CAmount getBalance() override
    {
        CAmount total{0};
        for (const auto& [id, entry] : entries) if (!entry.spent && mature(entry)) total += entry.tx.credit;
        return total;
    }
    CAmount getAvailableBalance(const wallet::CCoinControl&) override
    {
        CAmount total{getBalance()};
        for (const auto& lock : locks) if (const auto it = entries.find(lock.hash); it != entries.end() && !it->second.spent && mature(it->second)) total -= it->second.tx.credit;
        return total;
    }
    void listLockedCoins(std::vector<COutPoint>& result) override
    {
        result.assign(locks.begin(), locks.end());
        if (after_locks) after_locks();
    }
    bool lockCoin(const COutPoint& outpoint, bool) override { return entries.contains(outpoint.hash) && locks.insert(outpoint).second; }
    bool unlockCoin(const COutPoint& outpoint) override { return locks.erase(outpoint) > 0; }

    interfaces::WalletTxStatus status(const Entry& entry) const
    {
        interfaces::WalletTxStatus status{};
        status.block_height = entry.height;
        status.depth_in_main_chain = tip - entry.height + 1;
        status.is_in_main_chain = true;
        status.is_coinbase = entry.tx.is_coinbase;
        return status;
    }
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        if (fail_history) throw std::runtime_error{"wallet read failed"};
        std::set<interfaces::WalletTx> result;
        for (const auto& [id, entry] : entries) result.insert(entry.tx);
        return result;
    }
    bool tryGetTxStatus(const Txid& id, interfaces::WalletTxStatus& result, int& blocks, int64_t& time) override
    {
        const auto found = entries.find(id);
        if (found == entries.end()) return false;
        result = status(found->second);
        blocks = tip;
        time = tip * 600;
        return true;
    }
    interfaces::WalletTx getWalletTxDetails(const Txid& id, interfaces::WalletTxStatus& result, std::vector<std::string>&,
                                            std::vector<std::string>&, bool& in_mempool, int& blocks) override
    {
        const auto found = entries.find(id);
        if (found == entries.end()) return {};
        result = status(found->second);
        in_mempool = false;
        blocks = tip;
        return found->second.tx;
    }
};

struct Fixture {
    ManualExecutor pool;
    CoinWallet* wallet;
    std::shared_ptr<WalletSession> session;
    std::unique_ptr<WalletHistory> history;
    std::unique_ptr<WalletCoins> coins;
    int changes{0};

    Fixture()
    {
        auto backend = std::make_unique<CoinWallet>();
        wallet = backend.get();
        session = WalletSession::Create(pool, std::move(backend));
        settle();
    }
    ~Fixture()
    {
        coins.reset();
        history.reset();
        session->close();
        settle();
    }
    void settle() { pool.drainWithGui(); }
    void open()
    {
        history = std::make_unique<WalletHistory>(session);
        coins = std::make_unique<WalletCoins>(session, *history);
        QObject::connect(coins.get(), &WalletCoins::changed, coins.get(), [this] { ++changes; });
        history->start();
        coins->start();
        settle();
        forget();
    }
    void forget() { changes = wallet->coin_reads = 0; }
    void announce(const COutPoint& outpoint)
    {
        history->transactionChanged(QString::fromStdString(outpoint.hash.ToString()));
        settle();
    }
    void block(int count = 1)
    {
        wallet->tip += count;
        history->refresh();
        settle();
    }
    void check() { coins->checkLocks(); settle(); }
};
} // namespace

class WalletCoinsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void readsCoinsLocksAndBalancesTogether()
    {
        Fixture f;
        const auto first = f.wallet->add(1, 1000, 90), second = f.wallet->add(2, 2000, 91);
        f.wallet->locks = {second};
        f.open();
        QCOMPARE(f.coins->coins().size(), size_t{2});
        const auto coin = f.coins->find(first);
        QVERIFY(coin && !coin->locked);
        // Its own address, not the one Core groups it under.
        QCOMPARE(coin->address, QString::fromStdString(EncodeDestination(Destination(1))));
        QCOMPARE(coin->id(), QString::fromStdString(first.hash.GetHex()) + ":0");
        QVERIFY(f.coins->find(second)->locked);
        QVERIFY(!f.coins->find(COutPoint{first.hash, 1}));
        QCOMPARE(f.coins->balance(), CAmount{3000});
        QCOMPARE(f.coins->available(), CAmount{1000});
        QCOMPARE(f.coins->total(), CAmount{3000});
        QCOMPARE(f.coins->lockedTotal(), CAmount{2000});
        QCOMPARE(f.coins->lockedCount(), 1);
    }

    void transactionsAreReadOnceAndKeepOtherCoins()
    {
        Fixture f;
        const auto kept = f.wallet->add(1, 1000, 90), spent = f.wallet->add(2, 2000, 91);
        f.open();
        const auto before = f.coins->find(kept);
        f.wallet->entries.at(spent.hash).spent = true;
        const auto added = f.wallet->add(3, 4000, 100);
        f.announce(added);
        QCOMPARE(f.wallet->coin_reads, 1);
        QCOMPARE(f.changes, 1);
        QCOMPARE(f.coins->find(kept), before);
        QVERIFY(!f.coins->find(spent) && f.coins->find(added));
        QCOMPARE(f.coins->balance(), CAmount{5000});
        // Announced, but nothing about it is new.
        f.announce(added);
        QCOMPARE(f.wallet->coin_reads, 1);
        QCOMPARE(f.changes, 1);
    }

    void onlyBlocksThatMatureARewardAreRead()
    {
        Fixture f;
        f.wallet->add(1, 1000, 90);
        const auto reward = f.wallet->add(2, 50 * COIN, 5, /*coinbase=*/true);
        f.open();
        QCOMPARE(f.coins->balance(), CAmount{1000});
        f.block(4);
        QCOMPARE(f.wallet->coin_reads, 0);
        f.block();
        QCOMPARE(f.wallet->coin_reads, 1);
        QVERIFY(f.coins->find(reward));
        QCOMPARE(f.coins->balance(), 50 * COIN + 1000);
        f.block(10);
        QCOMPARE(f.wallet->coin_reads, 1);
        // A reorganization takes it back.
        f.block(-11);
        QCOMPARE(f.wallet->coin_reads, 2);
        QVERIFY(!f.coins->find(reward));
        QCOMPARE(f.coins->available(), CAmount{1000});
    }

    void aRewardThatIsGoneIsNotWaitedFor()
    {
        Fixture f;
        f.wallet->add(1, 1000, 90);
        const auto gone = f.wallet->add(2, 50 * COIN, 5, /*coinbase=*/true);
        f.wallet->add(3, 25 * COIN, 8, /*coinbase=*/true);
        f.open();
        f.wallet->entries.erase(gone.hash);
        f.announce(gone);
        f.forget();
        f.block(5); // would have matured it
        QCOMPARE(f.wallet->coin_reads, 0);
        f.block(3);
        QCOMPARE(f.wallet->coin_reads, 1);
        QCOMPARE(f.coins->balance(), 25 * COIN + 1000);
    }

    void sameHeightReorgAcrossSeparateBatchesStillMaturesReplacement_data()
    {
        QTest::addColumn<bool>("replacement_first");
        QTest::newRow("replacement_first") << true;
        QTest::newRow("removal_first") << false;
    }

    void sameHeightReorgAcrossSeparateBatchesStillMaturesReplacement()
    {
        QFETCH(bool, replacement_first);
        Fixture f;
        f.wallet->add(1, 1000, 90);
        const auto replaced = f.wallet->add(2, 50 * COIN, 5, /*coinbase=*/true);
        f.open();
        QCOMPARE(f.coins->balance(), CAmount{1000});

        COutPoint replacement;
        if (replacement_first) {
            replacement = f.wallet->add(3, 25 * COIN, 5, /*coinbase=*/true);
            f.announce(replacement);
            f.wallet->entries.erase(replaced.hash);
            f.announce(replaced);
        } else {
            f.wallet->entries.erase(replaced.hash);
            f.announce(replaced);
            replacement = f.wallet->add(3, 25 * COIN, 5, /*coinbase=*/true);
            f.announce(replacement);
        }
        f.forget();

        f.block(4);
        QCOMPARE(f.wallet->coin_reads, 0);
        f.block(1);
        QCOMPARE(f.wallet->coin_reads, 1);
        QVERIFY(!f.coins->find(replaced));
        QVERIFY(f.coins->find(replacement));
        QCOMPARE(f.coins->balance(), 25 * COIN + 1000);
        QCOMPARE(f.coins->balance(), f.wallet->getBalance());

        // Compare incremental state against a fresh read at the same tip.
        WalletHistory fresh_history{f.session};
        WalletCoins fresh_coins{f.session, fresh_history};
        fresh_history.start();
        fresh_coins.start();
        f.settle();
        QCOMPARE(f.coins->balance(), fresh_coins.balance());
        QCOMPARE(f.coins->available(), fresh_coins.available());
        QCOMPARE(f.coins->coins().size(), fresh_coins.coins().size());
    }

    void rewardThatMaturedBeforeTheHistoryWasReadIsFound()
    {
        Fixture f;
        const auto reward = f.wallet->add(1, 50 * COIN, 5, /*coinbase=*/true);
        f.wallet->fail_history = true;
        f.open();
        QVERIFY(f.history->failed() && !f.coins->find(reward));
        f.wallet->fail_history = false;
        f.block(5);
        QVERIFY(f.coins->find(reward));
        QCOMPARE(f.coins->balance(), 50 * COIN);
    }

    void locksMadeElsewhereAreFound()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90);
        f.wallet->add(2, 2000, 91);
        f.open();
        f.check();
        QCOMPARE(f.wallet->coin_reads, 0);
        f.wallet->locks = {coin};
        f.check();
        QCOMPARE(f.wallet->coin_reads, 1);
        QCOMPARE(f.changes, 1);
        QVERIFY(f.coins->find(coin)->locked);
        QCOMPARE(f.coins->available(), CAmount{2000});
        QCOMPARE(f.coins->balance(), CAmount{3000});
        f.wallet->locks.clear();
        f.check();
        QVERIFY(!f.coins->find(coin)->locked);
        QCOMPARE(f.coins->available(), CAmount{3000});
    }

    void lockMadeDuringAReadIsFoundByTheNextCheck()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90);
        f.open();
        f.wallet->after_locks = [&] { f.wallet->locks = {coin}; };
        f.coins->refresh();
        f.settle();
        f.wallet->after_locks = {};
        f.check();
        QVERIFY(f.coins->find(coin)->locked);
        QCOMPARE(f.coins->available(), CAmount{0});
    }

    void lockingNeedsNoRead()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90), other = f.wallet->add(2, 2000, 91);
        const COutPoint unknown{Txid::FromUint256(uint256{7}), 0};
        f.open();
        std::vector<COutPoint> done;
        QVERIFY(f.coins->setLocked({coin, unknown}, true, [&](const auto& changed) { done = changed; }));
        f.settle();
        QCOMPARE(done, std::vector{coin});
        QVERIFY(f.coins->find(coin)->locked && !f.coins->find(other)->locked);
        QCOMPARE(f.coins->available(), CAmount{2000});
        QCOMPARE(f.coins->lockedTotal(), CAmount{1000});
        QCOMPARE(f.coins->lockedCount(), 1);
        QCOMPARE(f.changes, 1);
        f.check();
        QCOMPARE(f.wallet->coin_reads, 0);

        QVERIFY(f.coins->setLocked({coin}, false));
        f.settle();
        QVERIFY(!f.coins->find(coin)->locked);
        QCOMPARE(f.coins->available(), CAmount{3000});
        QCOMPARE(f.coins->lockedCount(), 0);
        f.check();
        QCOMPARE(f.wallet->coin_reads, 0);
        QCOMPARE(f.changes, 2);
    }

    void locksAreAppliedInOrderWithReads()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90), other = f.wallet->add(2, 2000, 91);
        f.open();
        f.coins->refresh(); // has not seen the first lock
        QVERIFY(f.coins->setLocked({coin}, true));
        QVERIFY(f.coins->setLocked({other}, true));
        QVERIFY(f.coins->setLocked({coin}, false));
        f.settle();
        QVERIFY(!f.coins->find(coin)->locked && f.coins->find(other)->locked);
        QCOMPARE(f.coins->available(), CAmount{1000});
        QCOMPARE(f.coins->lockedTotal(), CAmount{2000});
        f.check();
        QCOMPARE(f.wallet->coin_reads, 1);
    }

    void aLockThatFinishesAfterStopIsKeptInTheWallet()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90);
        f.open();
        bool told{false};
        QVERIFY(f.coins->setLocked({coin}, true, [&](const auto&) { told = true; }));
        f.coins->stop();
        f.settle();
        QCOMPARE(f.wallet->locks, std::set<COutPoint>{coin});
        QVERIFY(!told);
        QCOMPARE(f.changes, 0);
    }

    void requestsDuringAReadShareTheNextOne()
    {
        Fixture f;
        f.wallet->add(1, 1000, 90);
        f.open();
        f.coins->refresh();
        f.wallet->add(2, 2000, 91);
        f.coins->refresh();
        f.coins->checkLocks();
        f.coins->refresh();
        f.settle();
        QCOMPARE(f.wallet->coin_reads, 2);
        QCOMPARE(f.coins->balance(), CAmount{3000});
    }

    void failedReadKeepsTheCoinsAndIsRepeated()
    {
        Fixture f;
        f.wallet->add(1, 1000, 90);
        f.open();
        f.wallet->fail = true;
        f.announce(f.wallet->add(2, 2000, 100));
        QCOMPARE(f.coins->balance(), CAmount{1000});
        f.wallet->fail = false;
        f.check();
        QCOMPARE(f.coins->balance(), CAmount{3000});
    }

    void nothingArrivesAfterStop()
    {
        Fixture f;
        const auto coin = f.wallet->add(1, 1000, 90);
        f.open();
        f.wallet->add(2, 2000, 91);
        f.coins->refresh();
        f.coins->stop();
        f.settle();
        QCOMPARE(f.changes, 0);
        QVERIFY(!f.coins->setLocked({coin}, true));
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletCoinsTests)
#else
QTEST_MAIN(WalletCoinsTests)
#endif
#include "test_walletcoins.moc"
