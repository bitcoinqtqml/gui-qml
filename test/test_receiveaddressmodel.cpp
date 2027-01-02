// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/paymentrequest.h>
#include <qml/models/preferencesstore.h>
#include <qml/models/receiveaddressmodel.h>
#include <qml/models/walletpreferences.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>
#include <test/qt_test_registry.h>

#include <common/args.h>
#include <key.h>
#include <key_io.h>
#include <outputtype.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <util/fs.h>
#include <util/translation.h>

#include <QCoreApplication>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

CTxDestination MakeDestination(OutputType type)
{
    CKey key;
    key.MakeNewKey(true);
    const CPubKey pubkey = key.GetPubKey();
    if (type == OutputType::LEGACY) return PKHash(pubkey);
    if (type == OutputType::P2SH_SEGWIT) return ScriptHash(GetScriptForDestination(WitnessV0KeyHash(pubkey)));
    if (type == OutputType::BECH32) return WitnessV0KeyHash(pubkey);
    return WitnessV1Taproot(XOnlyPubKey(pubkey));
}

interfaces::WalletTx MakePaymentTo(const CTxDestination& dest)
{
    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(10'000, GetScriptForDestination(dest));
    interfaces::WalletTx tx{};
    tx.tx = MakeTransactionRef(std::move(mtx));
    tx.txout_is_mine = {true};
    tx.txout_address = {dest};
    tx.txout_address_is_mine = {true};
    tx.txout_is_change = {false};
    tx.txin_is_mine = {false};
    tx.credit = 10'000;
    return tx;
}

class FakeReceiveWallet : public MockWallet
{
public:
    bool crypted{false};
    bool locked{false};
    bool fail_generation{false};
    bool throw_on_generation{false};
    bool has_saved_address{false};
    bool fail_history{false};
    bool external_signer{false};
    bool fail_display_address{false};
    bool throw_on_display_address{false};
    std::string display_address_error{"Signer echoed unexpected address wrong_address"};
    std::atomic_int display_address_calls{0};
    std::string last_displayed_address;
    std::string expected_passphrase{"correct-pass"};
    std::atomic_int get_new_destination_calls{0};
    std::atomic_int unlock_calls{0};
    std::atomic_int lock_calls{0};
    std::vector<OutputType> generated_types;
    std::set<interfaces::WalletTx> txs;

    std::string getWalletName() override { return "receive-test"; }
    bool isCrypted() override { return crypted; }
    bool isLocked() override { return locked; }
    bool lock() override
    {
        ++lock_calls;
        locked = true;
        return true;
    }
    util::Expected<void, wallet::WalletError> unlock(const SecureString& passphrase) override
    {
        ++unlock_calls;
        if (std::string(passphrase.begin(), passphrase.end()) != expected_passphrase) {
            return util::Unexpected{wallet::WalletError{
                wallet::WalletErrorCode::PassphraseIncorrect,
                Untranslated("Incorrect passphrase"),
            }};
        }
        locked = false;
        return {};
    }
    bool canGetAddresses() override { return true; }
    bool hasExternalSigner() override { return external_signer; }
    util::Result<void> displayAddress(const CTxDestination& dest) override
    {
        ++display_address_calls;
        last_displayed_address = EncodeDestination(dest);
        if (throw_on_display_address) {
            throw std::runtime_error("External signer process failed");
        }
        if (fail_display_address) {
            return util::Error{Untranslated(display_address_error)};
        }
        return {};
    }
    bool getAddress(const CTxDestination&, std::string*, wallet::AddressPurpose* purpose) override
    {
        if (!has_saved_address) return false;
        if (purpose) *purpose = wallet::AddressPurpose::RECEIVE;
        return true;
    }
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        if (fail_history) throw std::runtime_error("wallet read failed");
        return txs;
    }
    interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus&, std::vector<std::string>&,
                                            std::vector<std::string>&, bool&, int&) override
    {
        for (const auto& tx : txs) {
            if (tx.tx->GetHash() == txid) return tx;
        }
        return {};
    }
    util::Result<CTxDestination> getNewDestination(const OutputType type, const std::string&) override
    {
        ++get_new_destination_calls;
        if (throw_on_generation) {
            throw std::runtime_error("simulated wallet backend failure");
        }
        if (locked || fail_generation) {
            return util::Error{Untranslated("keypool empty")};
        }
        generated_types.push_back(type);
        return MakeDestination(type);
    }
};

struct TempReceiveSettings {
    QTemporaryDir dir;
    ArgsManager args;
    QString reservation_key;

    TempReceiveSettings()
        : reservation_key(QStringLiteral("receiveAddressReservations/w_%1")
                              .arg(QString::fromLatin1(QByteArray("receive-test").toHex())))
    {
        QSettings s;
        s.remove(reservation_key);
        args.ForceSetArg("-datadir", dir.path().toStdString());
        args.ForceSetArg("-settings", QString{dir.path() + QStringLiteral("/settings.json")}.toStdString());
    }

    ~TempReceiveSettings()
    {
        QSettings s;
        s.remove(reservation_key);
    }
};

} // namespace

class ReceiveAddressModelTests : public QObject
{
    Q_OBJECT

    std::unique_ptr<ECC_Context> m_ecc_context;

private Q_SLOTS:
    void initTestCase()
    {
        m_ecc_context = std::make_unique<ECC_Context>();
    }

    void cleanupTestCase()
    {
        m_ecc_context.reset();
    }

    void lazyActivationHandlesVisibilityBeforeAndAfterPreferences()
    {
        TempReceiveSettings settings;
        const CTxDestination saved_dest = MakeDestination(OutputType::BECH32);
        const QString saved_addr = QString::fromStdString(EncodeDestination(saved_dest));

        // 1) Visibility BEFORE preferences: stays lazy while hidden, waits for prefs when active,
        // restores persisted address once with 0 new destinations generated.
        {
            QSettings s;
            s.setValue(settings.reservation_key, saved_addr);
            ManualExecutor wallet_exec;
            ManualExecutor prefs_exec;
            PreferencesStore store{prefs_exec};
            auto fake = std::make_unique<FakeReceiveWallet>();
            auto* wallet = fake.get();
            wallet->has_saved_address = true;
            auto session = WalletSession::Create(wallet_exec, std::move(fake));
            PaymentRequest receiving;
            PaymentRequest draft;
            WalletHistory history{session};
            history.start();
            ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
            wallet_exec.drain();
            QCoreApplication::processEvents();

            // Hidden wallet must not reserve or generate even before preferences load.
            QVERIFY(!model.active());
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);
            QVERIFY(prefs_exec.pending() > 0);

            // Activate before preferences are ready: enters Pending without touching wallet strand yet.
            QSignalSpy finished{&model, &ReceiveAddressModel::finished};
            model.setActive(true);
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
            QVERIFY(model.busy());
            wallet_exec.drain();
            QCoreApplication::processEvents();
            QCOMPARE(finished.size(), 0);
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);

            // Preferences become ready -> restores saved_addr with 0 new destinations.
            prefs_exec.drain();
            QCoreApplication::processEvents();
            wallet_exec.drain();
            QCoreApplication::processEvents();
            QCOMPARE(finished.size(), 1);
            QVERIFY(finished.first().at(0).toBool());
            QCOMPARE(model.address(), saved_addr);
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);

            model.stop();
            session->close();
            wallet_exec.drain();
            prefs_exec.drain();
            QCoreApplication::processEvents();
        }

        // 2) Visibility AFTER preferences: wallet remains completely idle while hidden,
        // then generates exactly 1 address upon activation.
        {
            QSettings s;
            s.remove(settings.reservation_key);
            ManualExecutor wallet_exec;
            ManualExecutor prefs_exec;
            PreferencesStore store{prefs_exec};
            auto fake = std::make_unique<FakeReceiveWallet>();
            auto* wallet = fake.get();
            auto session = WalletSession::Create(wallet_exec, std::move(fake));
            PaymentRequest receiving;
            PaymentRequest draft;
            WalletHistory history{session};
            history.start();
            ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
            wallet_exec.drain();
            prefs_exec.drain();
            QCoreApplication::processEvents();

            QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
            QVERIFY(model.address().isEmpty());
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);

            QSignalSpy finished{&model, &ReceiveAddressModel::finished};
            model.setActive(true);
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
            wallet_exec.drain();
            QCoreApplication::processEvents();
            QCOMPARE(finished.size(), 1);
            QVERIFY(finished.first().at(0).toBool());
            QCOMPARE(wallet->get_new_destination_calls.load(), 1);
            QVERIFY(model.hasUsableAddress());
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);

            model.stop();
            session->close();
            wallet_exec.drain();
            prefs_exec.drain();
            QCoreApplication::processEvents();
        }

        // 3) Activating then hiding before preferences finish must NOT start an automatic reservation.
        {
            QSettings s;
            s.remove(settings.reservation_key);
            ManualExecutor wallet_exec;
            ManualExecutor prefs_exec;
            PreferencesStore store{prefs_exec};
            auto fake = std::make_unique<FakeReceiveWallet>();
            auto* wallet = fake.get();
            auto session = WalletSession::Create(wallet_exec, std::move(fake));
            PaymentRequest receiving;
            PaymentRequest draft;
            WalletHistory history{session};
            history.start();
            ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
            wallet_exec.drain();
            QCoreApplication::processEvents();

            model.setActive(true);
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
            model.setActive(false);
            QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);

            prefs_exec.drain();
            QCoreApplication::processEvents();
            wallet_exec.drain();
            QCoreApplication::processEvents();
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);
            QVERIFY(model.address().isEmpty());

            model.stop();
            session->close();
            wallet_exec.drain();
            prefs_exec.drain();
            QCoreApplication::processEvents();
        }
    }

    void savedAddressWaitsForTheHistory()
    {
        TempReceiveSettings settings;
        const CTxDestination saved_dest = MakeDestination(OutputType::BECH32);
        const QString saved_addr = QString::fromStdString(EncodeDestination(saved_dest));
        QSettings{}.setValue(settings.reservation_key, saved_addr);
        ManualExecutor wallet_exec, prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        wallet->has_saved_address = true;
        wallet->fail_history = true;
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving, draft;
        WalletHistory history{session};
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        prefs_exec.drainWithGui();
        wallet_exec.drainWithGui();
        history.start();

        // Whether the address was paid is not known yet, so it is not shown.
        model.setActive(true);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        QVERIFY(model.address().isEmpty());
        wallet_exec.drainWithGui();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Error);
        QVERIFY(model.address().isEmpty());

        wallet->fail_history = false;
        QVERIFY(model.retry());
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        wallet_exec.drainWithGui();
        QCOMPARE(model.address(), saved_addr);
        QCOMPARE(wallet->get_new_destination_calls.load(), 0);

        model.stop();
        history.stop();
        session->close();
        wallet_exec.drainWithGui();
        prefs_exec.drainWithGui();
    }

    void paymentWhileTheSavedAddressIsRestored_data()
    {
        QTest::addColumn<bool>("announced_first");
        QTest::addColumn<QString>("meanwhile");
        for (const bool first : {true, false}) {
            for (const char* meanwhile : {"nothing else", "type chosen", "page left", "request opened", "address picked"}) {
                QTest::addRow("announced %s, %s", first ? "before" : "during", meanwhile) << first << QString::fromLatin1(meanwhile);
            }
        }
    }

    void paymentWhileTheSavedAddressIsRestored()
    {
        QFETCH(bool, announced_first);
        QFETCH(QString, meanwhile);
        TempReceiveSettings settings;
        const CTxDestination saved_dest = MakeDestination(OutputType::BECH32);
        const QString saved_addr = QString::fromStdString(EncodeDestination(saved_dest));
        QSettings{}.setValue(settings.reservation_key, saved_addr);
        ManualExecutor wallet_exec, prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        wallet->has_saved_address = true;
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving, draft;
        WalletHistory history{session};
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        // The wallet model does this for the address that Receive holds.
        connect(&history, &WalletHistory::changed, &model, [&] {
            if (history.paid(model.address())) model.markAddressPaid(model.address());
        });
        bool saved_shown{false};
        connect(&model, &ReceiveAddressModel::addressChanged, &model, [&] { saved_shown |= model.address() == saved_addr; });
        history.start();
        prefs_exec.drainWithGui();
        wallet_exec.drainWithGui();
        QVERIFY(history.settled());
        QVERIFY(!history.paid(saved_addr));

        const auto payment = MakePaymentTo(saved_dest);
        const auto announce = [&] {
            wallet->txs.insert(payment);
            history.transactionChanged(QString::fromStdString(payment.tx->GetHash().ToString()));
        };
        if (announced_first) announce();
        if (meanwhile == "type chosen") {
            QVERIFY(model.selectAddressType(QStringLiteral("bech32")));
        } else {
            model.setActive(true);
        }
        if (!announced_first) announce();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        QVERIFY(wallet_exec.step());
        QVERIFY(model.address().isEmpty());

        const CTxDestination picked_dest = MakeDestination(OutputType::BECH32);
        if (meanwhile == "page left") model.setActive(false);
        if (meanwhile == "request opened") draft.setId(1);
        if (meanwhile == "address picked") {
            draft.setDestination(picked_dest);
            model.setPickedAddress(picked_dest);
        }
        wallet_exec.drainWithGui();
        QVERIFY(history.paid(saved_addr));
        QVERIFY(!saved_shown);
        QVERIFY(!model.busy());

        if (meanwhile == "address picked") {
            QCOMPARE(model.address(), QString::fromStdString(EncodeDestination(picked_dest)));
            QCOMPARE(wallet->get_new_destination_calls.load(), 0);
        } else {
            if (meanwhile == "page left" || meanwhile == "request opened") {
                // Nothing needs an address until Receive is back.
                QCOMPARE(wallet->get_new_destination_calls.load(), 0);
                QVERIFY(model.address().isEmpty());
                model.setActive(true);
                draft.clear();
                wallet_exec.drainWithGui();
            }
            QCOMPARE(wallet->get_new_destination_calls.load(), 1);
            QVERIFY(model.hasUsableAddress());
            QVERIFY(!saved_shown);
        }
        if (meanwhile == "type chosen") {
            QCOMPARE(wallet->generated_types, std::vector<OutputType>{OutputType::BECH32});
            QCOMPARE(model.defaultAddressType(), QStringLiteral("bech32"));
        }
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);

        model.stop();
        history.stop();
        session->close();
        wallet_exec.drainWithGui();
        prefs_exec.drainWithGui();
    }

    void repeatedActivationDuringReservationGeneratesOnce()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished{&model, &ReceiveAddressModel::finished};
        model.setActive(true);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);

        // Toggle visibility and invoke duplicate plain ensures while the first reservation is in flight.
        model.setActive(false);
        model.setActive(true);
        model.setActive(false);
        model.setActive(true);
        QVERIFY(model.ensureAddress(/*next=*/false, QString{}));

        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(wallet->get_new_destination_calls.load(), 1);
        const QString first_addr = model.address();
        QVERIFY(!first_addr.isEmpty());
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);

        // Reactivating when a usable address is already held is idempotent (0 new reservations).
        model.setActive(false);
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), 1);
        QCOMPARE(model.address(), first_addr);

        model.stop();
        session->close();
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void paymentDuringPendingReadAndOriginalAddressValidation()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), 1);
        const QString addr_a = model.address();
        const QString type_a = model.addressType().toLower();
        QVERIFY(!addr_a.isEmpty());

        // Start a same-type read; step the worker while addr_a is still unpaid so it returns reuse.
        QSignalSpy finished{&model, &ReceiveAddressModel::finished};
        QVERIFY(model.selectAddressType(type_a));
        QVERIFY(wallet_exec.step());

        // Before GUI delivery, a payment arrives for addr_a.
        model.markAddressPaid(addr_a);
        QVERIFY(model.paymentReceived());
        QCoreApplication::processEvents();

        // First worker finished with reuse of addr_a; completion re-evaluates and queues 1 rotation.
        QCOMPARE(finished.size(), 0);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(wallet->get_new_destination_calls.load(), 2);
        const QString addr_b = model.address();
        QVERIFY(addr_b != addr_a);
        QVERIFY(!model.paymentReceived());
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);

        // Stale markAddressPaid for addr_a must never mark addr_b as paid or rotate it.
        model.markAddressPaid(addr_a);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.address(), addr_b);
        QVERIFY(!model.paymentReceived());
        QCOMPARE(wallet->get_new_destination_calls.load(), 2);

        // Payment arriving while hidden marks addr_b paid without starting a background reservation.
        model.setActive(false);
        model.markAddressPaid(addr_b);
        QVERIFY(model.paymentReceived());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), 2);
        QCOMPARE(model.address(), addr_b);

        // Activating Receive later rotates addr_b cleanly once.
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), 3);
        QVERIFY(model.address() != addr_b);
        QVERIFY(!model.paymentReceived());

        model.stop();
        session->close();
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void pickedAddressIsPreservedAcrossPaymentsAndInFlightReads()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        // Start an automatic reservation, then pick an explicit address before the worker returns.
        model.setActive(true);
        QVERIFY(wallet_exec.step());
        const CTxDestination picked_dest = MakeDestination(OutputType::BECH32);
        const QString picked_addr = QString::fromStdString(EncodeDestination(picked_dest));
        model.setSuppressEvaluation(true);
        draft.clear();
        draft.setDestination(picked_dest);
        model.setPickedAddress(picked_dest);
        model.setSuppressEvaluation(false);
        QCoreApplication::processEvents();

        // Stale in-flight generation must not overwrite the picked address.
        QCOMPARE(model.address(), picked_addr);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        const int count_after_pick = wallet->get_new_destination_calls.load();

        // Payment arriving for the picked address must preserve it without auto-rotation.
        wallet->txs.insert(MakePaymentTo(picked_dest));
        model.markAddressPaid(picked_addr);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.address(), picked_addr);
        QVERIFY(model.paymentReceived());
        QCOMPARE(wallet->get_new_destination_calls.load(), count_after_pick);

        // Explicit nextAddress replaces the picked address and clears draft.address while keeping metadata.
        draft.setMessage(QStringLiteral("Lunch"));
        QVERIFY(model.nextAddress());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), count_after_pick + 1);
        QVERIFY(model.address() != picked_addr);
        QVERIFY(!model.paymentReceived());
        QVERIFY(draft.address().isEmpty());
        QCOMPARE(draft.message(), QStringLiteral("Lunch"));

        // Cancelling a paid picked draft (draft.clear()) lets active Receive rotate once.
        const CTxDestination picked2 = MakeDestination(OutputType::BECH32);
        const QString picked2_addr = QString::fromStdString(EncodeDestination(picked2));
        model.setSuppressEvaluation(true);
        draft.setDestination(picked2);
        model.setPickedAddress(picked2);
        model.setSuppressEvaluation(false);
        model.markAddressPaid(picked2_addr);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.address(), picked2_addr);
        QCOMPARE(wallet->get_new_destination_calls.load(), count_after_pick + 1);

        draft.clear();
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->get_new_destination_calls.load(), count_after_pick + 2);
        QVERIFY(model.address() != picked2_addr);
        QVERIFY(!model.paymentReceived());

        model.stop();
        session->close();
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void unlockCancellationDoesNotRepromptAndHiddenPageNeverPrompts()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        wallet->crypted = true;
        wallet->locked = true;
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        // Hidden locked wallet never prompts for unlock.
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(!model.needsUnlock());
        QCOMPARE(wallet->get_new_destination_calls.load(), 0);

        // Activating hits exhausted keypool -> NeedsUnlock.
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);
        QVERIFY(model.needsUnlock());
        QCOMPARE(wallet->get_new_destination_calls.load(), 1);

        // Cancelling unlock settles in Idle and must NOT immediately reprompt while active.
        model.cancelUnlock();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(!model.needsUnlock());
        QCOMPARE(wallet_exec.pending(), size_t{0});
        draft.setLabel(QStringLiteral("Alice"));
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
        QCOMPARE(wallet->get_new_destination_calls.load(), 1);

        // Hiding and reactivating retries once and enters NeedsUnlock again.
        model.setActive(false);
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);
        QCOMPARE(wallet->get_new_destination_calls.load(), 2);

        // Hiding while Pending suppresses opening NeedsUnlock on a hidden page.
        model.cancelUnlock();
        model.setActive(false);
        model.setActive(true);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        model.setActive(false);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(!model.needsUnlock());
        QCOMPARE(wallet->get_new_destination_calls.load(), 3);

        // Re-activating, wrong password keeps NeedsUnlock with error; correct password unlocks & relocks.
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);

        QVERIFY(model.unlock(QStringLiteral("wrong")));
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Unlocking);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);
        QVERIFY(model.unlockError().contains(QStringLiteral("incorrect")));
        QVERIFY(wallet->locked);

        QVERIFY(model.unlock(QStringLiteral("correct-pass")));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QVERIFY(!model.needsUnlock());
        QVERIFY(model.hasUsableAddress());
        QVERIFY(wallet->locked);
        QCOMPARE(wallet->lock_calls.load(), 1);

        // Cancelling unlock on nextAddress restores Ready and preserves the existing usable address.
        const QString kept_addr = model.address();
        QVERIFY(model.nextAddress(QStringLiteral("legacy")));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);
        model.cancelUnlock();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QCOMPARE(model.address(), kept_addr);

        model.stop();
        session->close();
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void exceptionRejectionAndFollowUpMergeUseUnifiedFailurePath()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        // 1) Worker exception enters Error, waits for user action (no auto-retry), and retry() preserves intent.
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);

        wallet->throw_on_generation = true;
        QSignalSpy finished{&model, &ReceiveAddressModel::finished};
        QVERIFY(model.nextAddress(QStringLiteral("legacy")));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Error);
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().at(0).toBool());
        QVERIFY(!finished.first().at(1).toBool());
        QCOMPARE(wallet_exec.pending(), size_t{0});

        wallet->throw_on_generation = false;
        QVERIFY(model.retry());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QVERIFY(model.error().isEmpty());
        QCOMPARE(model.addressType().toLower(), QStringLiteral("legacy"));
        QCOMPARE(wallet->generated_types.back(), OutputType::LEGACY);

        // 2) Unsupported type rejection uses the same Error path without touching wallet strand.
        const int calls_before = wallet->get_new_destination_calls.load();
        finished.clear();
        QVERIFY(!model.selectAddressType(QStringLiteral("unsupported-type")));
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Error);
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().at(0).toBool());
        QCOMPARE(wallet->get_new_destination_calls.load(), calls_before);

        // 3) Overlapping explicit next + type while busy merge into at most one follow-up.
        finished.clear();
        QVERIFY(model.nextAddress());
        QVERIFY(model.selectAddressType(QStringLiteral("p2sh-segwit")));
        QVERIFY(model.nextAddress());
        QVERIFY(model.selectAddressType(QStringLiteral("bech32")));
        QVERIFY(wallet_exec.step());
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 0);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(wallet->get_new_destination_calls.load(), calls_before + 2);
        QCOMPARE(model.addressType().toLower(), QStringLiteral("bech32"));

        // 4) Executor rejection while available routes through the same Error path.
        wallet_exec.close();
        finished.clear();
        QVERIFY(!model.nextAddress());
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Error);
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().at(0).toBool());

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void staleErrorClearsWhenReturningToReceiveWithUsableAddress()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        const QString usable = model.address();
        QVERIFY(!usable.isEmpty());
        const int calls_ready = wallet->get_new_destination_calls.load();

        wallet->fail_generation = true;
        QVERIFY(model.nextAddress());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Error);
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(model.address(), usable);
        QVERIFY(model.hasUsableAddress());

        wallet->fail_generation = false;
        const int calls_after_error = wallet->get_new_destination_calls.load();
        model.setActive(false);
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QVERIFY(model.error().isEmpty());
        QCOMPARE(model.address(), usable);
        QCOMPARE(wallet->get_new_destination_calls.load(), calls_after_error);
        QCOMPARE(calls_after_error, calls_ready + 1);

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void templateRepeatDoesNotOverwritePreferredTypeAcrossUnlock()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        wallet->crypted = true;
        wallet->locked = true;
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        model.setDefaultAddressType(QStringLiteral("bech32"));
        prefs_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.defaultAddressType(), QStringLiteral("bech32"));

        model.setSuppressEvaluation(true);
        model.resetForTemplate();
        draft.setAddressType(QStringLiteral("legacy"));
        model.setSuppressEvaluation(false);
        model.setActive(true);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::NeedsUnlock);

        QVERIFY(model.unlock(QStringLiteral("correct-pass")));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QCOMPARE(model.addressType().toLower(), QStringLiteral("legacy"));
        QCOMPARE(model.defaultAddressType(), QStringLiteral("bech32"));

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void explicitSameTypeSelectionDuringTemplateRepeatReusesAddressAndPersistsDefault()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        model.setDefaultAddressType(QStringLiteral("bech32"));
        prefs_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.defaultAddressType(), QStringLiteral("bech32"));

        // Start a Repeat reservation for legacy (persist_preferred_type == false) and pause it in flight.
        model.setSuppressEvaluation(true);
        model.resetForTemplate();
        draft.setAddressType(QStringLiteral("legacy"));
        model.setSuppressEvaluation(false);
        model.setActive(true);
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Pending);
        QCOMPARE(wallet_exec.pending(), size_t{1});

        // Explicitly selecting the same type before completion must preserve the preference intent.
        QVERIFY(model.selectAddressType(QStringLiteral("legacy")));

        // Run the Repeat reservation and its queued explicit follow-up to completion.
        wallet_exec.drain();
        QCoreApplication::processEvents();
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        QCOMPARE(wallet->get_new_destination_calls.load(), 1);
        QCOMPARE(wallet->generated_types, std::vector<OutputType>{OutputType::LEGACY});
        QCOMPARE(model.status(), ReceiveAddressModel::Status::Ready);
        QCOMPARE(model.addressType().toLower(), QStringLiteral("legacy"));
        QCOMPARE(model.defaultAddressType(), QStringLiteral("legacy"));

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void verifyAddressOnDeviceSuccessFailureBusyAndStop()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        fake->external_signer = true;
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        QVERIFY(model.canVerifyOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);

        const QString addr = QString::fromStdString(EncodeDestination(MakeDestination(OutputType::BECH32)));
        QSignalSpy verify_spy{&model, &ReceiveAddressModel::deviceVerificationChanged};

        // Start verification and confirm busy rejection while in flight.
        QVERIFY(model.verifyAddressOnDevice(addr));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerifying);
        QVERIFY(model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationAddress(), addr);
        QVERIFY(!model.verifyAddressOnDevice(addr));
        QCOMPARE(wallet->display_address_calls.load(), 0);

        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->display_address_calls.load(), 1);
        QCOMPARE(QString::fromStdString(wallet->last_displayed_address), addr);
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerified);
        QVERIFY(!model.verifyingOnDevice());
        QVERIFY(model.deviceVerificationError().isEmpty());
        QVERIFY(verify_spy.count() >= 2);

        // Signer error result surfaces cleanly.
        wallet->fail_display_address = true;
        QVERIFY(model.verifyAddressOnDevice(addr));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationFailed);
        QVERIFY(model.deviceVerificationError().contains(QStringLiteral("wrong_address")));

        // Runtime exception from signer subprocess is caught cleanly.
        wallet->throw_on_display_address = true;
        QVERIFY(model.verifyAddressOnDevice(addr));
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationFailed);
        QVERIFY(model.deviceVerificationError().contains(QStringLiteral("External signer process failed")));

        // Invalid address fails immediately without touching wallet strand.
        wallet->throw_on_display_address = false;
        wallet->fail_display_address = false;
        const int calls_before_invalid = wallet->display_address_calls.load();
        QVERIFY(!model.verifyAddressOnDevice(QStringLiteral("not-an-address")));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationFailed);
        QCOMPARE(wallet->display_address_calls.load(), calls_before_invalid);

        // Clear resets non-verifying state to Idle.
        model.clearDeviceVerification();
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.deviceVerificationAddress().isEmpty());

        // Stopping while verification is pending discards the late completion safely.
        QVERIFY(model.verifyAddressOnDevice(addr));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerifying);
        model.stop();
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);

        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void verifyAddressOnDeviceRejectsNonExternalSignerWallet()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        fake->external_signer = false;
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        QVERIFY(!model.canVerifyOnDevice());
        const QString addr = QString::fromStdString(EncodeDestination(MakeDestination(OutputType::BECH32)));
        QVERIFY(!model.verifyAddressOnDevice(addr));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationFailed);
        QCOMPARE(wallet->display_address_calls.load(), 0);

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }

    void clearDeviceVerificationDuringInFlightSuppressesStaleResultAndResetsBusy()
    {
        TempReceiveSettings settings;
        ManualExecutor wallet_exec;
        ManualExecutor prefs_exec;
        PreferencesStore store{prefs_exec};
        auto fake = std::make_unique<FakeReceiveWallet>();
        fake->external_signer = true;
        auto* wallet = fake.get();
        auto session = WalletSession::Create(wallet_exec, std::move(fake));
        PaymentRequest receiving;
        PaymentRequest draft;
        WalletHistory history{session};
        history.start();
        ReceiveAddressModel model{session, WalletPreferences{session->walletName(), store, &settings.args}, &history, &receiving, &draft};
        wallet_exec.drain();
        prefs_exec.drain();
        QCoreApplication::processEvents();

        const QString addr1 = QString::fromStdString(EncodeDestination(MakeDestination(OutputType::BECH32)));
        const QString addr2 = QString::fromStdString(EncodeDestination(MakeDestination(OutputType::BECH32)));

        // 1) Clearing during an in-flight verification suppresses a late failure while keeping
        // single-flight protection active until the worker finishes.
        wallet->fail_display_address = true;
        QVERIFY(model.verifyAddressOnDevice(addr1));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerifying);
        QVERIFY(model.verifyingOnDevice());

        QSignalSpy verify_spy{&model, &ReceiveAddressModel::deviceVerificationChanged};
        model.clearDeviceVerification();
        QCOMPARE(verify_spy.count(), 1);
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.deviceVerificationAddress().isEmpty());
        QVERIFY(model.deviceVerificationError().isEmpty());
        QVERIFY(model.verifyingOnDevice());

        // Single-flight protection prevents starting a concurrent displayAddress() call.
        QVERIFY(!model.verifyAddressOnDevice(addr1));
        QVERIFY(!model.verifyAddressOnDevice(addr2));
        QCOMPARE(wallet->display_address_calls.load(), 0);

        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->display_address_calls.load(), 1);
        QCOMPARE(verify_spy.count(), 2);
        QVERIFY(!model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.deviceVerificationAddress().isEmpty());
        QVERIFY(model.deviceVerificationError().isEmpty());

        // 2) Clearing during an in-flight verification also suppresses a late success.
        wallet->fail_display_address = false;
        QVERIFY(model.verifyAddressOnDevice(addr1));
        model.clearDeviceVerification();
        QVERIFY(model.verifyingOnDevice());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->display_address_calls.load(), 2);
        QVERIFY(!model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.deviceVerificationAddress().isEmpty());

        // 3) Clearing during an in-flight verification that throws suppresses the late exception error.
        wallet->throw_on_display_address = true;
        QVERIFY(model.verifyAddressOnDevice(addr1));
        model.clearDeviceVerification();
        QVERIFY(model.verifyingOnDevice());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->display_address_calls.load(), 3);
        QVERIFY(!model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.deviceVerificationError().isEmpty());

        // 4) Subsequent verification works cleanly after the dismissed worker completes.
        wallet->throw_on_display_address = false;
        QVERIFY(model.verifyAddressOnDevice(addr2));
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerifying);
        QVERIFY(model.verifyingOnDevice());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QCOMPARE(wallet->display_address_calls.load(), 4);
        QVERIFY(!model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationVerified);
        QCOMPARE(model.deviceVerificationAddress(), addr2);
        QVERIFY(model.deviceVerificationError().isEmpty());

        // 5) Wallet becoming unavailable mid-verification clears state and resets busy on completion.
        QVERIFY(model.verifyAddressOnDevice(addr1));
        model.setAvailable(false);
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);
        QVERIFY(model.verifyingOnDevice());
        wallet_exec.drain();
        QCoreApplication::processEvents();
        QVERIFY(!model.verifyingOnDevice());
        QCOMPARE(model.deviceVerificationStatus(), ReceiveAddressModel::DeviceVerificationStatus::DeviceVerificationIdle);

        model.stop();
        session->close();
        prefs_exec.drain();
        QCoreApplication::processEvents();
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
BITCOINQML_REGISTER_QT_TEST(ReceiveAddressModelTests)
#else
QTEST_MAIN(ReceiveAddressModelTests)
#endif
#include "test_receiveaddressmodel.moc"
