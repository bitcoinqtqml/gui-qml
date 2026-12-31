// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/coinslistmodel.h>
#include <qml/walletmanager.h>
#include <rpc/util.h>
#include <test/integration/fixture/test_wallet.h>
#include <test/integration/runner/test_cases.h>

class CoinsIntegrationTests : public QObject
{
    Q_OBJECT
    BitcoinQmlApplication& m_app;

    void mine(int blocks, const QString& address)
    {
        UniValue params{UniValue::VARR};
        params.push_back(blocks);
        params.push_back(address.toStdString());
        qmltest::Rpc(m_app, "generatetoaddress", params);
    }
    CAmount coreBalance(const QString& wallet)
    {
        const auto balances = qmltest::Rpc(m_app, "getbalances", {}, wallet);
        return AmountFromValue(balances["mine"]["trusted"]);
    }
    void send(const QString& wallet, const QString& address, const std::string& amount)
    {
        UniValue payment{UniValue::VOBJ};
        payment.pushKV(address.toStdString(), amount);
        UniValue options{UniValue::VOBJ};
        options.pushKV("fee_rate", 10);
        UniValue params{UniValue::VARR};
        params.push_back(payment);
        params.push_back(UniValue{});
        params.push_back("unset");
        params.push_back(UniValue{});
        params.push_back(options);
        qmltest::Rpc(m_app, "send", params, wallet);
    }
    void lockByRpc(const QString& wallet, bool unlock)
    {
        const auto coin = qmltest::Rpc(m_app, unlock ? "listlockunspent" : "listunspent", {}, wallet)[0];
        UniValue outpoint{UniValue::VOBJ};
        outpoint.pushKV("txid", coin["txid"]);
        outpoint.pushKV("vout", coin["vout"]);
        UniValue outpoints{UniValue::VARR};
        outpoints.push_back(outpoint);
        UniValue params{UniValue::VARR};
        params.push_back(unlock);
        params.push_back(outpoints);
        qmltest::Rpc(m_app, "lockunspent", params, wallet);
    }

public:
    explicit CoinsIntegrationTests(BitcoinQmlApplication& app) : m_app{app} {}

private Q_SLOTS:
    // The block that matures a reward holds nothing of this wallet, so Core
    // announces no transaction for it.
    void maturedRewardCanBeSpent()
    {
        auto* other = qmltest::CreateWallet(m_app, "other");
        QVERIFY(other);
        const auto elsewhere = qmltest::NewAddress(m_app, other->name());
        auto* wallet = qmltest::CreateWallet(m_app, "miner");
        QVERIFY(wallet);
        mine(1, qmltest::NewAddress(m_app, wallet->name()));
        mine(99, elsewhere);
        QTRY_VERIFY_WITH_TIMEOUT(wallet->history()->settled() && wallet->history()->records().size() == 1, 30'000);
        QTest::qWait(1'500);
        QCOMPARE(wallet->balanceSatoshi(), CAmount{0});

        mine(1, elsewhere);
        QCOMPARE(coreBalance(wallet->name()), 50 * COIN);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->balanceSatoshi(), 50 * COIN, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), 50 * COIN, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->coinsListModel()->coinCount(), 1, 10'000);
    }

    void reopenedWalletCountsItsUnconfirmedChange()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "reopened");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        send(wallet->name(), qmltest::NewAddress(m_app, wallet->name()), "1");
        const CAmount expected = coreBalance(wallet->name());
        QTRY_COMPARE_WITH_TIMEOUT(wallet->balanceSatoshi(), expected, 10'000);

        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QPointer<WalletQmlModel> closed{wallet};
        manager->closeWallet("reopened");
        QTRY_VERIFY(!manager->isWalletLoaded());
        QTRY_VERIFY(closed.isNull());
        manager->setSelectedWallet("reopened");
        wallet = qmltest::WaitForWallet(m_app, "reopened");
        QVERIFY(wallet);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->balanceSatoshi(), expected, 10'000);
        QCOMPARE(wallet->availableSendBalanceSatoshi(), expected);
        QCOMPARE(coreBalance(wallet->name()), expected);
    }

    void lockedCoinsAreNotAvailable()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "locker");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        const CAmount all = coreBalance(wallet->name());
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), all, 30'000);

        auto* coins = wallet->coinsListModel();
        QTRY_VERIFY(coins->rowCount() > 0);
        const auto id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();
        const auto amount = coins->data(coins->index(0), CoinsListModel::AmountSatoshiRole).toLongLong();
        QVERIFY(coins->setCoinsLocked({id}, true));
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), all - amount, 10'000);
        QCOMPARE(coins->lockedCoinsCount(), 1);
        QCOMPARE(wallet->balanceSatoshi(), all);
        QVERIFY(coins->setCoinsLocked({id}, false));
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), all, 10'000);
    }

    // Such a wallet doesn't spend what comes to an address it spent from.
    void reusedAddressIsNotAvailableIfTheWalletAvoidsIt()
    {
        auto* other = qmltest::CreateWallet(m_app, "other");
        QVERIFY(other);
        QVERIFY(qmltest::FundWallet(m_app, *other));
        const auto payer = other->name();
        const auto elsewhere = qmltest::NewAddress(m_app, payer);

        UniValue options{UniValue::VOBJ};
        options.pushKV("wallet_name", "private");
        options.pushKV("avoid_reuse", true);
        qmltest::Rpc(m_app, "createwallet", options);
        auto* wallet = qmltest::WaitForWallet(m_app, "private");
        QVERIFY(wallet);
        const auto address = qmltest::NewAddress(m_app, wallet->name());
        send(payer, address, "2");
        mine(1, elsewhere);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), 2 * COIN, 30'000);

        send(wallet->name(), elsewhere, "1");
        send(payer, address, "3");
        mine(1, elsewhere);
        const CAmount expected = coreBalance(wallet->name());
        QVERIFY(expected < COIN);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->coinsListModel()->coinCount(), 2, 30'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->balanceSatoshi(), expected, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), expected, 10'000);
    }

    // Core announces no lock, so the console and other programs change them
    // behind the app's back.
    void coinsLockedElsewhereAreNotAvailable()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "remote");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        const CAmount all = coreBalance(wallet->name());
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), all, 30'000);

        lockByRpc(wallet->name(), /*unlock=*/false);
        QTRY_VERIFY_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi() < all, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->coinsListModel()->lockedCoinsCount(), 1, 10'000);
        lockByRpc(wallet->name(), /*unlock=*/true);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->availableSendBalanceSatoshi(), all, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(wallet->coinsListModel()->lockedCoinsCount(), 0, 10'000);
    }
};

std::unique_ptr<QObject> CreateCoinsTests(BitcoinQmlApplication& app, WalletMode)
{
    return std::make_unique<CoinsIntegrationTests>(app);
}

#include "test_coins.moc"
