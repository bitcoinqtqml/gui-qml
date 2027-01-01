// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>
#include <test/mocks/testsession.h>

#include <QSignalSpy>
#include <QVariantMap>

#include <addresstype.h>
#include <chainparams.h>
#include <key_io.h>
#include <outputtype.h>
#include <primitives/transaction.h>
#include <qml/models/addresslistmodel.h>
#include <qml/models/receiverequesthistorymodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/wallethistory.h>
#include <uint256.h>
#include <wallet/coincontrol.h>
#include <wallet/types.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {
CTxDestination TestDestination(uint8_t seed)
{
    std::vector<unsigned char> bytes(20, seed);
    return WitnessV0KeyHash{uint160{bytes}};
}

CTransactionRef TransactionWithOutputs(const std::vector<CTxDestination>& destinations, const std::vector<CAmount>& amounts)
{
    CMutableTransaction tx;
    tx.version = 2;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    for (size_t i{0}; i < destinations.size(); ++i) {
        tx.vout.emplace_back(amounts.at(i), GetScriptForDestination(destinations.at(i)));
    }
    return MakeTransactionRef(tx);
}

class TestAddressWallet final : public StubWallet
{
public:
    std::string m_name{"test_wallet"};
    std::vector<interfaces::WalletAddress> m_addresses;
    std::map<CTxDestination, std::string> m_labels;
    interfaces::Wallet::CoinsList m_coins;
    std::set<interfaces::WalletTx> m_txs;
    CTxDestination m_next_destination{TestDestination(100)};

    std::string getWalletName() override { return m_name; }
    util::Result<CTxDestination> getNewDestination(const OutputType, const std::string& label) override
    {
        m_labels[m_next_destination] = label;
        m_addresses.emplace_back(m_next_destination, true, wallet::AddressPurpose::RECEIVE, label);
        return m_next_destination;
    }
    bool m_fail_set_address_book{false};
    bool isSpendable(const CTxDestination&) override { return true; }
    bool setAddressBook(const CTxDestination& dest, const std::string& name, const std::optional<wallet::AddressPurpose>&) override
    {
        if (m_fail_set_address_book) return false;
        m_labels[dest] = name;
        for (auto& address : m_addresses) {
            if (address.dest == dest) {
                address.name = name;
            }
        }
        return true;
    }
    bool delAddressBook(const CTxDestination&) override { return false; }
    bool getAddress(const CTxDestination& dest, std::string* name, wallet::AddressPurpose* purpose) override
    {
        for (const auto& address : m_addresses) {
            if (address.dest != dest) continue;
            if (name) *name = address.name;
            if (purpose) *purpose = address.purpose;
            return true;
        }
        return false;
    }
    std::vector<interfaces::WalletAddress> getAddresses() override { return m_addresses; }
    bool setAddressReceiveRequest(const CTxDestination&, const std::string&, const std::string&) override { return true; }
    int m_wallet_txs_calls{0};
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        ++m_wallet_txs_calls;
        return m_txs;
    }
    interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus&, std::vector<std::string>&, std::vector<std::string>&, bool&, int&) override
    {
        for (const auto& tx : m_txs) {
            if (tx.tx->GetHash() == txid) return tx;
        }
        return {};
    }
    interfaces::Wallet::CoinsList listCoins() override { return m_coins; }
    bool hdEnabled() override { return true; }
    bool canGetAddresses() override { return true; }
    bool taprootEnabled() override { return true; }
};

interfaces::WalletTx WalletTxFor(const std::vector<CTxDestination>& destinations, const std::vector<CAmount>& amounts, const std::vector<bool>& is_change)
{
    interfaces::WalletTx wallet_tx{};
    wallet_tx.tx = TransactionWithOutputs(destinations, amounts);
    wallet_tx.txin_is_mine = {false};
    wallet_tx.txout_address = destinations;
    wallet_tx.txout_address_is_mine.assign(destinations.size(), true);
    wallet_tx.txout_is_mine.assign(destinations.size(), true);
    wallet_tx.txout_is_change = is_change;
    return wallet_tx;
}
} // namespace

class AddressListModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void receiveAddressesHideUsedUntilEnabled();
    void entryForAddressIncludesHiddenUsedAddress();
    void labelsCanBeEdited();
    void changeAddressesComeFromUnspentChangeOutputs();
    void incrementalRefreshAvoidsModelReset();
    void selectionReconcilesAcrossRefreshAndPaidHide();
    void selectedHasPaymentRequestTracksReceiveRequests();
    void pendingNotesSurviveRefreshAndHandleSaveCompletionAndFailure();
    void revertedNoteWhileSaveInFlightSubmitsBehindFirstSave();
    void reconcilingCommitAgainstInFlightWriteUpdatesDraftRevision();
};

void AddressListModelTests::initTestCase()
{
    SelectParams(ChainType::REGTEST);
}

void AddressListModelTests::receiveAddressesHideUsedUntilEnabled()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination unused{TestDestination(1)};
    const CTxDestination used{TestDestination(2)};
    wallet->m_addresses = {
        {unused, true, wallet::AddressPurpose::RECEIVE, "unused"},
        {used, true, wallet::AddressPurpose::RECEIVE, "used"},
        {TestDestination(3), true, wallet::AddressPurpose::SEND, "send"},
    };

    TestAddressWallet* wallet_ptr{wallet.get()};
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel wallet_model{ws.session};
    AddressListModel* model{wallet_model.addressListModel()};
    QTRY_COMPARE(model->rowCount(), 2);
    wallet_ptr->m_txs.insert(WalletTxFor({used}, {COIN}, {false}));
    wallet_model.history()->reload();

    QTRY_COMPARE(model->rowCount(), 1);
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("unused"));
    QCOMPARE(model->data(model->index(0), AddressListModel::DisplayAmountRole).toString(), QStringLiteral("₿ 0"));
    QCOMPARE(model->data(model->index(0), AddressListModel::HasAmountRole).toBool(), false);

    model->setShowUsed(true);
    QCOMPARE(model->rowCount(), 2);
}

void AddressListModelTests::entryForAddressIncludesHiddenUsedAddress()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(1)};
    const CAmount amount{COIN / 500};
    const interfaces::WalletTx payment{WalletTxFor({dest}, {amount}, {false})};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "open in details"},
    };

    TestAddressWallet* wallet_ptr{wallet.get()};
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel wallet_model{ws.session};
    AddressListModel* model{wallet_model.addressListModel()};
    model->refresh();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QTRY_COMPARE(model->rowCount(), 1);
    QVariantMap entry{model->entryForAddress(address)};
    QCOMPARE(entry.value(QStringLiteral("address")).toString(), address);
    QCOMPARE(entry.value(QStringLiteral("isUsed")).toBool(), false);
    QCOMPARE(entry.value(QStringLiteral("hasAmount")).toBool(), false);
    QCOMPARE(entry.value(QStringLiteral("displayAmount")).toString(), QStringLiteral("₿ 0"));

    // Once paid, the address leaves the unused list but can still be looked up.
    interfaces::WalletTxOut coin{};
    coin.txout = CTxOut{amount, GetScriptForDestination(dest)};
    wallet_ptr->m_txs.insert(payment);
    wallet_ptr->m_coins[dest].emplace_back(COutPoint{payment.tx->GetHash(), 0}, coin);
    wallet_model.history()->reload();
    QTRY_COMPARE(model->rowCount(), 0);

    // The details refresh after every rebuild, so the lookup reuses the
    // rebuild's scan instead of reading the wallet history again.
    const int wallet_txs_calls{wallet_ptr->m_wallet_txs_calls};
    entry = model->entryForAddress(address);
    QCOMPARE(wallet_ptr->m_wallet_txs_calls, wallet_txs_calls);
    QCOMPARE(entry.value(QStringLiteral("address")).toString(), address);
    QCOMPARE(entry.value(QStringLiteral("isUsed")).toBool(), true);
    QCOMPARE(entry.value(QStringLiteral("hasAmount")).toBool(), true);
    QCOMPARE(entry.value(QStringLiteral("displayAmount")).toString(), QStringLiteral("₿ 0.002"));

    QVERIFY(model->entryForAddress(QString::fromStdString(EncodeDestination(TestDestination(2)))).isEmpty());
    QVERIFY(model->entryForAddress(QString{}).isEmpty());
}

void AddressListModelTests::labelsCanBeEdited()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(1)};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "first label"},
    };
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel wallet_model{ws.session};
    AddressListModel* model{wallet_model.addressListModel()};
    model->refresh();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QTRY_COMPARE(model->rowCount(), 1);
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("first label"));

    QVERIFY(model->setAddressLabel(address, QStringLiteral("updated label")));
    QTRY_COMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("updated label"));
}

void AddressListModelTests::changeAddressesComeFromUnspentChangeOutputs()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination receive{TestDestination(10)};
    const CTxDestination change{TestDestination(11)};
    const CTxDestination spent_change{TestDestination(12)};
    const CAmount change_amount{2 * COIN + COIN / 4};
    const interfaces::WalletTx change_tx{WalletTxFor({receive, change, spent_change}, {COIN, change_amount, 3 * COIN}, {false, true, true})};
    const Txid txid{change_tx.tx->GetHash()};
    wallet->m_addresses = {
        {receive, true, wallet::AddressPurpose::RECEIVE, "receive"},
    };
    interfaces::WalletTxOut change_out{};
    change_out.txout = CTxOut{change_amount, GetScriptForDestination(change)};
    change_out.time = 0;

    TestAddressWallet* wallet_ptr{wallet.get()};
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel wallet_model{ws.session};
    AddressListModel* model{wallet_model.addressListModel()};
    QTRY_COMPARE(model->rowCount(), 1);
    wallet_ptr->m_txs.insert(change_tx);
    wallet_ptr->m_coins[receive].emplace_back(COutPoint{txid, 1}, change_out);
    model->setCategory(AddressListModel::Change);
    wallet_model.history()->reload();

    QTRY_COMPARE(model->rowCount(), 1);
    QCOMPARE(model->data(model->index(0), AddressListModel::AddressRole).toString(), QString::fromStdString(EncodeDestination(change)));
    QCOMPARE(model->data(model->index(0), AddressListModel::CategoryRole).toString(), QStringLiteral("change"));
    QCOMPARE(model->data(model->index(0), AddressListModel::DisplayAmountRole).toString(), QStringLiteral("₿ 2.25"));
    QCOMPARE(model->data(model->index(0), AddressListModel::HasAmountRole).toBool(), true);

    QSignalSpy data_changed{model, &QAbstractItemModel::dataChanged};

    wallet_model.setDisplayUnit(1);
    QCOMPARE(data_changed.count(), 1);
    QCOMPARE(model->data(model->index(0), AddressListModel::CurrentBalanceRole).toString(), QStringLiteral("2250.00000"));
    QCOMPARE(model->data(model->index(0), AddressListModel::DisplayAmountRole).toString(), QStringLiteral("2250 mBTC"));

    wallet_model.setDisplayUnit(2);
    QCOMPARE(data_changed.count(), 2);
    QCOMPARE(model->data(model->index(0), AddressListModel::DisplayAmountRole).toString(), QStringLiteral("2\u2009250\u2009000 bits"));

    wallet_model.setDisplayUnit(3);
    QCOMPARE(data_changed.count(), 3);
    QCOMPARE(model->data(model->index(0), AddressListModel::DisplayAmountRole).toString(), QStringLiteral("225\u2009000\u2009000 sats"));
}

void AddressListModelTests::incrementalRefreshAvoidsModelReset()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination first{TestDestination(21)};
    const CTxDestination second{TestDestination(22)};
    const CTxDestination third{TestDestination(23)};
    wallet->m_addresses = {
        {first, true, wallet::AddressPurpose::RECEIVE, "alpha"},
        {second, true, wallet::AddressPurpose::RECEIVE, "beta"},
    };
    TestAddressWallet* wallet_ptr{wallet.get()};
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel wallet_model{ws.session};
    AddressListModel* model{wallet_model.addressListModel()};
    QTRY_COMPARE(model->rowCount(), 2);

    QSignalSpy reset_spy{model, &QAbstractItemModel::modelReset};
    QPersistentModelIndex second_idx{model->index(1)};

    // Back-to-back refreshes adding, updating, and removing rows must not reset the model.
    wallet_ptr->m_addresses[1].name = "beta-edited";
    wallet_ptr->m_addresses.emplace_back(third, true, wallet::AddressPurpose::RECEIVE, "gamma");
    model->refresh();
    QTRY_COMPARE(model->rowCount(), 3);
    QCOMPARE(reset_spy.count(), 0);
    QVERIFY(second_idx.isValid());
    QCOMPARE(model->data(second_idx, AddressListModel::LabelRole).toString(), QStringLiteral("beta-edited"));

    wallet_ptr->m_addresses.erase(wallet_ptr->m_addresses.begin());
    model->refresh();
    QTRY_COMPARE(model->rowCount(), 2);
    QCOMPARE(reset_spy.count(), 0);
    QVERIFY(second_idx.isValid());
    QCOMPARE(model->data(second_idx, AddressListModel::LabelRole).toString(), QStringLiteral("beta-edited"));
}

void AddressListModelTests::selectionReconcilesAcrossRefreshAndPaidHide()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(31)};
    const CAmount amount{COIN / 500};
    const interfaces::WalletTx payment{WalletTxFor({dest}, {amount}, {false})};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "initial"},
    };
    TestAddressWallet* wallet_ptr{wallet.get()};
    ManualExecutor executor;
    auto session{WalletSession::Create(executor, std::move(wallet), nullptr)};
    WalletQmlModel wallet_model{session};
    AddressListModel* model{wallet_model.addressListModel()};
    executor.drainWithGui();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QCOMPARE(model->rowCount(), 1);
    QCOMPARE(model->hasSelection(), false);

    QSignalSpy selection_spy{model, &AddressListModel::selectionChanged};
    QVERIFY(model->selectAddress(address));
    QCOMPARE(selection_spy.count(), 1);
    QCOMPARE(model->hasSelection(), true);
    QCOMPARE(model->selectedAddress(), address);
    QCOMPARE(model->selectedLabel(), QStringLiteral("initial"));
    QCOMPARE(model->selectedAmount(), QStringLiteral("₿ 0"));
    QCOMPARE(model->selectedHasAmount(), false);
    QCOMPARE(model->selectedCategory(), QStringLiteral("single-use"));
    QCOMPARE(model->selectedScriptType(), QStringLiteral("P2WPKH"));
    QCOMPARE(model->selectedUsed(), false);
    QCOMPARE(model->selectedCanEditLabel(), true);
    QCOMPARE(model->selectedCanCreatePaymentRequest(), true);
    QCOMPARE(model->selectedHasPaymentRequest(), false);

    // Unchanged refresh must not emit selectionChanged.
    model->refresh();
    executor.drainWithGui();
    QCOMPARE(selection_spy.count(), 1);

    // Incremental refresh updates selected label without resetting selection.
    wallet_ptr->m_addresses[0].name = "renamed externally";
    model->refresh();
    executor.drainWithGui();
    QCOMPARE(selection_spy.count(), 2);
    QCOMPARE(model->selectedLabel(), QStringLiteral("renamed externally"));

    // Receiving a payment hides the row while keeping selection pinned to the paid address.
    interfaces::WalletTxOut coin{};
    coin.txout = CTxOut{amount, GetScriptForDestination(dest)};
    wallet_ptr->m_txs.insert(payment);
    wallet_ptr->m_coins[dest].emplace_back(COutPoint{payment.tx->GetHash(), 0}, coin);
    wallet_model.history()->reload();
    executor.drainWithGui();
    QCOMPARE(model->rowCount(), 0);
    QCOMPARE(model->hasSelection(), true);
    QCOMPARE(model->selectedAddress(), address);
    QCOMPARE(model->selectedUsed(), true);
    QCOMPARE(model->selectedHasAmount(), true);
    QCOMPARE(model->selectedAmount(), QStringLiteral("₿ 0.002"));
    QCOMPARE(model->selectedCanCreatePaymentRequest(), false);

    // Display unit changes update selectedAmount too.
    wallet_model.setDisplayUnit(3);
    QCOMPARE(model->selectedAmount(), QStringLiteral("200\u2009000 sats"));

    // If the address disappears completely from the wallet, selection clears.
    wallet_ptr->m_addresses.clear();
    model->refresh();
    executor.drainWithGui();
    QCOMPARE(model->hasSelection(), false);
    QCOMPARE(model->selectedAddress(), QString{});

    // Selecting an unknown address fails and leaves selection empty.
    QVERIFY(!model->selectAddress(QString::fromStdString(EncodeDestination(TestDestination(32)))));
    QCOMPARE(model->hasSelection(), false);
}

void AddressListModelTests::selectedHasPaymentRequestTracksReceiveRequests()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(41)};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "req"},
    };
    ManualExecutor executor;
    auto session{WalletSession::Create(executor, std::move(wallet), nullptr)};
    WalletQmlModel wallet_model{session};
    AddressListModel* model{wallet_model.addressListModel()};
    executor.drainWithGui();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QVERIFY(model->selectAddress(address));
    QCOMPARE(model->selectedHasPaymentRequest(), false);

    QSignalSpy selection_spy{model, &AddressListModel::selectionChanged};
    QmlRecentRequestEntry req;
    req.id = 7;
    req.date = QDateTime::currentDateTimeUtc();
    req.recipient.address = address.toStdString();
    req.recipient.label = "Alice";
    wallet_model.receiveRequests()->prependOrReplace(req);
    QCOMPARE(selection_spy.count(), 1);
    QCOMPARE(model->selectedHasPaymentRequest(), true);

    QVERIFY(wallet_model.receiveRequests()->removeByRequestId(QStringLiteral("7")));
    QCOMPARE(selection_spy.count(), 2);
    QCOMPARE(model->selectedHasPaymentRequest(), false);
}

void AddressListModelTests::pendingNotesSurviveRefreshAndHandleSaveCompletionAndFailure()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(51)};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "first label"},
    };
    TestAddressWallet* wallet_ptr{wallet.get()};
    ManualExecutor executor;
    auto session{WalletSession::Create(executor, std::move(wallet), nullptr)};
    WalletQmlModel wallet_model{session};
    AddressListModel* model{wallet_model.addressListModel()};
    executor.drainWithGui();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QVERIFY(model->selectAddress(address));

    QSignalSpy pending_spy{model, &AddressListModel::pendingNotesChanged};
    QSignalSpy fail_spy{model, &AddressListModel::labelSaveFailed};

    // Pending note overrides PendingLabelRole and selectedLabel and survives refresh.
    model->setPendingNote(address, QStringLiteral("Draft 1"));
    QCOMPARE(pending_spy.count(), 1);
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("first label"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Draft 1"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Draft 1"));

    model->refresh();
    executor.drainWithGui();
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("Draft 1"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Draft 1"));

    // Submitting "Draft 1" while editing "Draft 2" must NOT clear the newer draft on completion.
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Draft 1")));
    model->setPendingNote(address, QStringLiteral("Draft 2"));
    executor.drainWithGui();
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Draft 1"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Draft 2"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("Draft 2"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Draft 2"));

    // Async save failure preserves the pending draft and emits labelSaveFailed.
    wallet_ptr->m_fail_set_address_book = true;
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Draft 2")));
    executor.drainWithGui();
    QCOMPARE(fail_spy.count(), 1);
    QCOMPARE(fail_spy.takeFirst().at(0).toString(), address);
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("Draft 2"));
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Draft 1"));

    // Async save success updates saved label and clears the matching pending draft.
    wallet_ptr->m_fail_set_address_book = false;
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Draft 2")));
    executor.drainWithGui();
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Draft 2"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Draft 2"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("fallback"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Draft 2"));

    // Sync failure on invalid address emits labelSaveFailed without losing unrelated drafts.
    QVERIFY(!model->setAddressLabel(QStringLiteral("not-an-address"), QStringLiteral("Bad")));
    QCOMPARE(fail_spy.count(), 1);

    // Setting pending note back to the saved label clears the pending entry.
    model->setPendingNote(address, QStringLiteral("Temp"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("Temp"));
    model->setPendingNote(address, QStringLiteral("Draft 2"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("fallback")), QStringLiteral("fallback"));
}

void AddressListModelTests::revertedNoteWhileSaveInFlightSubmitsBehindFirstSave()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(61)};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "Alice"},
    };
    TestAddressWallet* wallet_ptr{wallet.get()};
    ManualExecutor executor;
    auto session{WalletSession::Create(executor, std::move(wallet), nullptr)};
    WalletQmlModel wallet_model{session};
    AddressListModel* model{wallet_model.addressListModel()};
    executor.drainWithGui();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QVERIFY(model->selectAddress(address));
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Alice"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Alice"));

    // Committing the unchanged saved label with nothing in flight is a no-op.
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Alice")));
    QCOMPARE(executor.pending(), size_t{0});

    // Submit "Bob" and hold its worker completion on the manual executor.
    model->setPendingNote(address, QStringLiteral("Bob"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Bob"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Bob"));

    // Committing the exact in-flight label again is a no-op.
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});

    // A refresh returning the stale saved label while "Bob" is in flight must not revert pendingLabel.
    model->refresh();
    // Run only the queued "Bob" task later; first edit back to "Alice" while "Bob" is still pending.
    model->setPendingNote(address, QStringLiteral("Alice"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("Alice"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Alice"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Alice"));

    // Submit "Alice" behind "Bob" on the FIFO strand.
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Alice")));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Alice"));

    // Step through the worker tasks in FIFO order and deliver GUI callbacks between them.
    executor.drainWithGui();
    QCOMPARE(wallet_ptr->m_labels.at(dest), std::string{"Alice"});
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Alice"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Alice"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Alice"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("cleared"));

    // Superseded failure must not emit labelSaveFailed or clear the newer in-flight save.
    QSignalSpy fail_spy{model, &AddressListModel::labelSaveFailed};
    wallet_ptr->m_fail_set_address_book = true;
    model->setPendingNote(address, QStringLiteral("Charlie"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Charlie")));
    model->setPendingNote(address, QStringLiteral("Dave"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Dave")));
    // First worker ("Charlie") fails, second ("Dave") succeeds.
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(fail_spy.count(), 0);
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Dave"));
    wallet_ptr->m_fail_set_address_book = false;
    executor.drainWithGui();
    QCOMPARE(fail_spy.count(), 0);
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Dave"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Dave"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("cleared"));
}

void AddressListModelTests::reconcilingCommitAgainstInFlightWriteUpdatesDraftRevision()
{
    auto wallet{std::make_unique<TestAddressWallet>()};
    const CTxDestination dest{TestDestination(71)};
    wallet->m_addresses = {
        {dest, true, wallet::AddressPurpose::RECEIVE, "Alice"},
    };
    TestAddressWallet* wallet_ptr{wallet.get()};
    ManualExecutor executor;
    auto session{WalletSession::Create(executor, std::move(wallet), nullptr)};
    WalletQmlModel wallet_model{session};
    AddressListModel* model{wallet_model.addressListModel()};
    executor.drainWithGui();

    const QString address{QString::fromStdString(EncodeDestination(dest))};
    QVERIFY(model->selectAddress(address));

    // 1. Alice -> submit Bob -> edit Charlie -> commit Bob before Bob completes:
    //    only one write is queued, success clears the reconciled draft, and a
    //    later external rename shows up in both LabelRole and selectedLabel.
    model->setPendingNote(address, QStringLiteral("Bob"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});
    model->setPendingNote(address, QStringLiteral("Charlie"));
    model->setPendingNote(address, QStringLiteral("Bob"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("Bob"));

    executor.drainWithGui();
    QCOMPARE(wallet_ptr->m_labels.at(dest), std::string{"Bob"});
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("cleared"));

    wallet_ptr->m_addresses[0].name = "External";
    model->refresh();
    executor.drainWithGui();
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("External"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("External"));

    // 2. Failure after reconciling a newer matching draft preserves it for retry.
    QSignalSpy fail_spy{model, &AddressListModel::labelSaveFailed};
    wallet_ptr->m_fail_set_address_book = true;
    model->setPendingNote(address, QStringLiteral("Bob"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});
    model->setPendingNote(address, QStringLiteral("Charlie"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    QCOMPARE(executor.pending(), size_t{1});
    executor.drainWithGui();
    QCOMPARE(fail_spy.count(), 1);
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("Bob"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Bob"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Bob"));
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("External"));

    // 3. A genuinely newer different edit after reconcile stays untouched on success.
    wallet_ptr->m_fail_set_address_book = false;
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    model->setPendingNote(address, QStringLiteral("Charlie"));
    model->setPendingNote(address, QStringLiteral("Bob"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Bob")));
    model->setPendingNote(address, QStringLiteral("Dave"));
    executor.drainWithGui();
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Bob"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("Dave"));
    QCOMPARE(model->data(model->index(0), AddressListModel::PendingLabelRole).toString(), QStringLiteral("Dave"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Dave"));

    // 4. A genuinely newer different edit after reconcile stays untouched on failure too.
    wallet_ptr->m_fail_set_address_book = true;
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Dave")));
    model->setPendingNote(address, QStringLiteral("Eve"));
    model->setPendingNote(address, QStringLiteral("Dave"));
    QVERIFY(model->setAddressLabel(address, QStringLiteral("Dave")));
    model->setPendingNote(address, QStringLiteral("Frank"));
    executor.drainWithGui();
    QCOMPARE(fail_spy.count(), 2);
    QCOMPARE(model->data(model->index(0), AddressListModel::LabelRole).toString(), QStringLiteral("Bob"));
    QCOMPARE(model->pendingNote(address, QStringLiteral("cleared")), QStringLiteral("Frank"));
    QCOMPARE(model->selectedLabel(), QStringLiteral("Frank"));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(AddressListModelTests)
#else
QTEST_MAIN(AddressListModelTests)
#endif
#include "test_addresslistmodel.moc"
