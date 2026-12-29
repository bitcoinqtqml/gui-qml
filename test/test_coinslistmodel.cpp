// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#include <QtTest/QtTest>
#include <test/mocks/mockwallet.h>
#include <test/mocks/testsession.h>
#include <test/qt_test_registry.h>
#include <qml/applocale.h>
#include <qml/datelocale.h>
#include <qml/models/walletqmlmodel.h>
#include <key_io.h>
#include <addresstype.h>
#include <QLocale>
#include <QScopeGuard>
#include <set>

namespace {
CTxDestination CoinDestination(uint8_t seed) { return WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, seed)}}; }
class CoinWallet final : public StubWallet {
public:
    CoinsList coins;
    std::set<COutPoint> locked;
    std::map<CTxDestination, std::string> labels;
    CoinsList listCoins() override { return coins; }
    bool isLockedCoin(const COutPoint& p) override { return locked.contains(p); }
    bool lockCoin(const COutPoint& p, bool) override { locked.insert(p); return true; }
    bool unlockCoin(const COutPoint& p) override { locked.erase(p); return true; }
    bool getAddress(const CTxDestination& d, std::string* name, wallet::AddressPurpose*) override {
        if (!labels.contains(d)) return false;
        if (name) *name = labels[d];
        return true;
    }
    void add(int n, CAmount amount, int64_t date, uint8_t address, std::string label) {
        const auto dest = CoinDestination(address);
        labels[dest] = label;
        // Deliberately group change under a different ancestor address.
        coins[CoinDestination(99)].emplace_back(COutPoint{Txid{}, static_cast<uint32_t>(n)}, interfaces::WalletTxOut{CTxOut{amount, GetScriptForDestination(dest)}, date, 6, false});
    }
};
}
class CoinsListModelTests : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void stableIdentitySurvivesReorderAndRejectsRemovedCoin() {
        auto wallet = std::make_unique<CoinWallet>();
        auto* source = wallet.get();
        wallet->add(0, 1000, 1700000000, 1, "First");
        wallet->add(1, 2000, 1700000010, 2, "Second");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 2);
        coins->setSortBy("amount");
        coins->setSortDescending(false);
        const QString coin_id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();

        coins->setSortDescending(true);
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::AmountSatoshiRole).toLongLong(), 2000);
        QVERIFY(coins->toggleCoinSelectionById(coin_id));
        QCOMPARE(coins->totalSelectedSatoshi(), 1000);

        source->coins.clear();
        coins->update();
        QTRY_COMPARE(coins->rowCount(), 0);
        QVERIFY(!coins->toggleCoinSelectionById(coin_id));
        QCOMPARE(coins->selectedCoinsCount(), 0);
    }

    void filteringKeepsHiddenSelectionAndCancelRestoresInputs() {
        auto wallet = std::make_unique<CoinWallet>();
        wallet->add(0, 1000, 1700000000, 1, "Rent");
        wallet->add(1, 2000, 1700000010, 2, "Savings");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 2);
        coins->setSortDescending(false);
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::AddressRole).toString(), QString::fromStdString(EncodeDestination(CoinDestination(1))));
        coins->toggleCoinSelection(0);
        QCOMPARE(coins->totalSelectedSatoshi(), 1000);
        coins->beginSelection();
        coins->setSearchText("SAV");
        QCOMPARE(coins->rowCount(), 1);
        QCOMPARE(coins->totalSelectedSatoshi(), 1000);
        coins->toggleCoinSelection(0);
        QCOMPARE(coins->totalSelectedSatoshi(), 3000);

        coins->setSearchText(QString::fromStdString(EncodeDestination(CoinDestination(1))));
        QCOMPARE(coins->rowCount(), 1);
        const QString coin_id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();
        coins->setSearchText(coin_id.left(12));
        QCOMPARE(coins->rowCount(), 2); // The mock outputs share the same transaction id.
        coins->cancelSelection();
        QCOMPARE(coins->totalSelectedSatoshi(), 1000);
        coins->setSearchText("SAV");
        coins->beginSelection();
        coins->toggleCoinSelection(0);
        coins->applySelection();
        coins->cancelSelection();
        QCOMPARE(coins->totalSelectedSatoshi(), 3000);
    }
    void sortingGroupingAndLocksUseStableCoinIdentity() {
        auto wallet = std::make_unique<CoinWallet>();
        auto* source = wallet.get();
        wallet->add(0, 3000, 1700000000, 1, "Zulu");
        wallet->add(1, 1000, 1700000010, 1, "Zulu");
        wallet->add(2, 2000, 1700000020, 2, "Alpha");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 3);
        coins->setGroupBy("date");
        coins->setSortBy("amount"); coins->setSortDescending(false);
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::AmountSatoshiRole).toLongLong(), 1000);
        coins->setSortDescending(true);
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::AmountSatoshiRole).toLongLong(), 3000);
        coins->setSortDescending(false);
        coins->setSortBy("label");
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::LabelRole).toString(), QString("Alpha"));
        coins->setGroupBy("address");
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::GroupRole), coins->data(coins->index(0), CoinsListModel::AddressRole));
        QVERIFY(coins->data(coins->index(0), CoinsListModel::GroupFirstRole).toBool());
        QVERIFY(coins->data(coins->index(0), CoinsListModel::GroupLastRole).toBool());
        QVERIFY(coins->data(coins->index(1), CoinsListModel::GroupFirstRole).toBool());
        QVERIFY(!coins->data(coins->index(1), CoinsListModel::GroupLastRole).toBool());
        QVERIFY(coins->data(coins->index(2), CoinsListModel::GroupLastRole).toBool());
        coins->toggleCoinSelection(0);
        const auto id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();
        QVERIFY(coins->setCoinsLocked({id}, true));
        QTRY_COMPARE(coins->selectedCoinsCount(), 0);
        coins->setFilter("locked"); QTRY_COMPARE(coins->rowCount(), 1);
        coins->toggleCoinSelection(0); QCOMPARE(coins->selectedCoinsCount(), 1);
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString(), id);
        QVERIFY(coins->setCoinsLocked({id}, false));
        QTRY_COMPARE(coins->rowCount(), 0);
        coins->setFilter("spendable"); QCOMPARE(coins->rowCount(), 3);
        coins->setMinAmount(1500); QCOMPARE(coins->rowCount(), 2);
        coins->setMaxAmount(2500); QCOMPARE(coins->rowCount(), 1);
        coins->setMinAmount(-1); coins->setMaxAmount(-1); QCOMPARE(coins->rowCount(), 3);
        coins->setGroupBy("date");
        QVERIFY(!coins->data(coins->index(0), CoinsListModel::GroupRole).toString().isEmpty());
        coins->toggleCoinSelection(0);
        source->coins.clear(); coins->update();
        QTRY_COMPARE(coins->totalSatoshi(), 0);
        QCOMPARE(coins->selectedCoinsCount(), 0);
    }

    void incrementalUpdateAvoidsModelReset() {
        auto wallet = std::make_unique<CoinWallet>();
        auto* source = wallet.get();
        wallet->add(0, 1000, 1700000000, 1, "First");
        wallet->add(1, 2000, 1700000010, 2, "Second");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 2);

        QSignalSpy reset_spy{coins, &QAbstractItemModel::modelReset};
        QPersistentModelIndex kept_idx{coins->index(0)};
        const QString kept_id = coins->data(kept_idx, CoinsListModel::CoinIdRole).toString();

        // Back-to-back updates adding and updating coins must preserve persistent indexes without modelReset.
        source->add(2, 3000, 1700000020, 3, "Third");
        coins->update();
        QTRY_COMPARE(coins->rowCount(), 3);
        QCOMPARE(reset_spy.count(), 0);
        QVERIFY(kept_idx.isValid());
        QCOMPARE(coins->data(kept_idx, CoinsListModel::CoinIdRole).toString(), kept_id);

        source->labels[CoinDestination(2)] = "Second-Updated";
        coins->update();
        QTRY_COMPARE(coins->data(kept_idx, CoinsListModel::LabelRole).toString(), QStringLiteral("Second-Updated"));
        QCOMPARE(reset_spy.count(), 0);
    }

    void dateAndMonthSectionHeadersUseQmlWordDateFormatAndRefreshOnLanguageChange() {
        const QLocale previous_default;
        QmlTranslations translations;
        const auto restore = qScopeGuard([&] {
            translations.install(QString{});
            QLocale::setDefault(previous_default);
        });
        const QLocale swiss{QStringLiteral("de_CH")};
        QLocale::setDefault(swiss);
        translations.install(QStringLiteral("es"), swiss);

        const QDateTime date(QDate(2026, 1, 15), QTime(14, 30));
        auto wallet = std::make_unique<CoinWallet>();
        wallet->add(0, 1000, date.toSecsSinceEpoch(), 1, "Coin");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 1);

        coins->setGroupBy(QStringLiteral("month"));
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::GroupRole).toString(), QStringLiteral("enero 2026"));

        QSignalSpy data_spy{coins, &QAbstractItemModel::dataChanged};
        translations.install(QStringLiteral("en"), swiss);
        QVERIFY(data_spy.count() > 0);
        QVERIFY(data_spy.last().at(2).value<QList<int>>().contains(CoinsListModel::GroupRole));
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::GroupRole).toString(), QStringLiteral("January 2026"));

        coins->setGroupBy(QStringLiteral("date"));
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::GroupRole).toString(), QStringLiteral("Thursday, 15. January 2026"));

        QLocale::setDefault(QLocale{QStringLiteral("ja_JP")});
        QCOMPARE(coins->data(coins->index(0), CoinsListModel::GroupRole).toString(), QStringLiteral("2026 January 15 Thursday"));
    }

    void updateOnlyEmitsSelectionChangedWhenSelectionChanges() {
        auto wallet = std::make_unique<CoinWallet>();
        auto* source = wallet.get();
        wallet->add(0, 1000, 1700000000, 1, "First");
        wallet->add(1, 2000, 1700000010, 2, "Second");
        TestWalletSession ws{std::move(wallet)};
        WalletQmlModel model{ws.session};
        auto* coins = model.coinsListModel();
        QTRY_COMPARE(coins->rowCount(), 2);

        QSignalSpy count_spy{coins, &CoinsListModel::coinCountChanged};
        QSignalSpy selected_spy{coins, &CoinsListModel::selectedCoinsCountChanged};

        // Background refresh with no selected coins must not emit selectedCoinsCountChanged.
        coins->update();
        QTRY_COMPARE(count_spy.count(), 1);
        QCOMPARE(selected_spy.count(), 0);

        // Select coin 0, then replace unselected coin 1 with coin 2 (same coinCount, different coins).
        coins->setSortBy(QStringLiteral("amount"));
        coins->setSortDescending(false);
        const QString first_id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();
        const QString second_id = coins->data(coins->index(1), CoinsListModel::CoinIdRole).toString();
        QVERIFY(coins->toggleCoinSelectionById(first_id));
        QCOMPARE(selected_spy.count(), 1);
        selected_spy.clear();
        count_spy.clear();

        source->coins.clear();
        source->add(0, 1000, 1700000000, 1, "First");
        source->add(2, 5000, 1700000020, 3, "Third");
        coins->update();
        QTRY_COMPARE(count_spy.count(), 1);
        QCOMPARE(coins->coinCount(), 2);
        QCOMPARE(coins->totalSatoshi(), 6000);
        QCOMPARE(coins->selectedCoinsCount(), 1);
        QCOMPARE(coins->totalSelectedSatoshi(), 1000);
        QCOMPARE(selected_spy.count(), 0);

        // Locking and unlocking an unselected coin do not change selection; wait for
        // the follow-up update() to finish before mutating source->coins.
        const QString third_id = coins->data(coins->index(1), CoinsListModel::CoinIdRole).toString();
        QVERIFY(third_id != second_id);
        count_spy.clear();
        QVERIFY(coins->setCoinsLocked({third_id}, true));
        QTRY_COMPARE(count_spy.count(), 2);
        QCOMPARE(coins->lockedCoinsCount(), 1);
        QCOMPARE(selected_spy.count(), 0);
        QCOMPARE(coins->selectedCoinsCount(), 1);

        count_spy.clear();
        QVERIFY(coins->setCoinsLocked({third_id}, false));
        QTRY_COMPARE(count_spy.count(), 2);
        QCOMPARE(coins->lockedCoinsCount(), 0);
        QCOMPARE(selected_spy.count(), 0);
        QCOMPARE(coins->selectedCoinsCount(), 1);

        // Replacing the selected coin with a different coin (same coinCount) prunes and emits.
        count_spy.clear();
        source->coins.clear();
        source->add(3, 4000, 1700000030, 4, "Replacement");
        source->add(2, 5000, 1700000020, 3, "Third");
        coins->update();
        QTRY_COMPARE(count_spy.count(), 1);
        QCOMPARE(coins->coinCount(), 2);
        QCOMPARE(coins->selectedCoinsCount(), 0);
        QCOMPARE(coins->totalSelectedSatoshi(), 0);
        QCOMPARE(selected_spy.count(), 1);

        // Locking a selected coin unselects it and emits selectedCoinsCountChanged once.
        const QString replacement_id = coins->data(coins->index(0), CoinsListModel::CoinIdRole).toString();
        QVERIFY(coins->toggleCoinSelectionById(replacement_id));
        selected_spy.clear();
        count_spy.clear();
        QVERIFY(coins->setCoinsLocked({replacement_id}, true));
        QTRY_COMPARE(count_spy.count(), 2);
        QCOMPARE(coins->selectedCoinsCount(), 0);
        QCOMPARE(selected_spy.count(), 1);

        // Refreshing an empty wallet with no selection must not emit selectedCoinsCountChanged.
        selected_spy.clear();
        count_spy.clear();
        source->coins.clear();
        coins->update();
        QTRY_COMPARE(count_spy.count(), 1);
        QCOMPARE(coins->coinCount(), 0);
        QCOMPARE(selected_spy.count(), 0);

        count_spy.clear();
        coins->update();
        QTRY_COMPARE(count_spy.count(), 1);
        QCOMPARE(selected_spy.count(), 0);
    }
};
BITCOINQML_REGISTER_QT_TEST(CoinsListModelTests)
#include "test_coinslistmodel.moc"
