// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/models/bumptransactionmodel.h>
#include <qml/threadpool.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>

#include <QCoreApplication>
#include <QSignalSpy>
#include <QThread>

#include <atomic>
#include <memory>

namespace {
const auto TEST_TXID = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");

struct BumpHarness {
    execution::ThreadPool pool;
    MockWallet* wallet{nullptr};
    std::shared_ptr<WalletSession> session;
    BumpTransactionModel model;

    explicit BumpHarness(std::unique_ptr<MockWallet> w)
        : wallet(w.get())
        , session(WalletSession::Create(pool, std::move(w)))
        , model(session)
    {
    }
    ~BumpHarness()
    {
        model.detachWallet();
        if (session) session->close();
    }
};

struct ManualBumpHarness {
    ManualExecutor executor;
    MockWallet* wallet{nullptr};
    std::shared_ptr<WalletSession> session;
    BumpTransactionModel model;

    explicit ManualBumpHarness(std::unique_ptr<MockWallet> w)
        : wallet(w.get())
        , session(WalletSession::Create(executor, std::move(w)))
        , model(session)
    {
    }
    ~ManualBumpHarness()
    {
        model.detachWallet();
        if (session) session->close();
        executor.drainWithGui();
    }
};

std::unique_ptr<MockWallet> MakeBumpableWallet()
{
    auto wallet = std::make_unique<MockWallet>();
    wallet->transaction_can_be_bumped_fn = [](const Txid&) { return true; };
    return wallet;
}
} // namespace

class BumpTransactionModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stateIsIdleByDefault()
    {
        BumpHarness h(MakeBumpableWallet());
        QCOMPARE(h.model.state(), BumpTransactionModel::Idle);
    }

    void prepareFeeBump_transitionsToNeedsConfirmation()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };

        BumpHarness h(std::move(wallet));
        QSignalSpy stateSpy(&h.model, &BumpTransactionModel::stateChanged);

        h.model.prepareFeeBump(TEST_TXID, 1);

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QVERIFY(stateSpy.count() >= 2); // Idle -> Preparing -> NeedsConfirmation
    }

    void prepareFeeBump_populatesFees()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QVERIFY(!h.model.oldFee().isEmpty());
        QVERIFY(!h.model.newFee().isEmpty());
        QVERIFY(!h.model.feeIncrease().isEmpty());
    }

    void prepareFeeBump_failureSetsErrorState()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>& errors,
                                                CAmount&, CAmount&, CMutableTransaction&) {
            errors.emplace_back(Untranslated("insufficient fee"));
            return false;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::Failed);
        QVERIFY(!h.model.errorText().isEmpty());
    }

    void prepareFeeBump_invalidTxidFails()
    {
        BumpHarness h(MakeBumpableWallet());
        h.model.prepareFeeBump(QStringLiteral("not-a-txid"), 1);
        QCOMPARE(h.model.state(), BumpTransactionModel::Failed);
    }

    void prepareFeeBump_nullWalletFails()
    {
        BumpTransactionModel model(nullptr);
        model.prepareFeeBump(TEST_TXID, 1);
        QCOMPARE(model.state(), BumpTransactionModel::Failed);
    }

    void confirmFeeBump_signsAndCommits()
    {
        std::atomic<bool> saw_gui_thread{false};
        const auto check_off_gui = [&saw_gui_thread] {
            if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
                saw_gui_thread.store(true);
            }
        };
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [check_off_gui](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            check_off_gui();
            old_fee = 500;
            new_fee = 1000;
            return true;
        };
        wallet->sign_bump_transaction_fn = [check_off_gui](CMutableTransaction&) { check_off_gui(); return true; };
        wallet->commit_bump_transaction_fn = [check_off_gui](const Txid&, CMutableTransaction&&, std::vector<bilingual_str>&, Txid& bumped_txid) {
            check_off_gui();
            bumped_txid = Txid::FromUint256(*uint256::FromHex("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
            return true;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);

        h.model.confirmFeeBump();

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::Succeeded);
        QVERIFY(!h.model.newTxid().isEmpty());
        QVERIFY(!saw_gui_thread.load());
    }

    void confirmFeeBump_signFailureDoesNotCommit()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };
        wallet->sign_bump_transaction_fn = [](CMutableTransaction&) { return false; };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);

        h.model.confirmFeeBump();

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::Failed);
        QCOMPARE(h.wallet->calls.commitBumpTransaction.load(), 0);
    }

    void confirmFeeBump_rejectsWhenNotReady()
    {
        BumpHarness h(MakeBumpableWallet());
        h.model.confirmFeeBump();
        QCOMPARE(h.model.state(), BumpTransactionModel::Idle);
    }

    void confirmFeeBump_rechecksEligibility()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);

        h.wallet->transaction_can_be_bumped_fn = [](const Txid&) { return false; };
        h.model.confirmFeeBump();

        QTRY_COMPARE(h.model.state(), BumpTransactionModel::Failed);
    }

    void reset_clearsState()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);

        h.model.reset();

        QCOMPARE(h.model.state(), BumpTransactionModel::Idle);
        QVERIFY(h.model.newTxid().isEmpty());
        QVERIFY(h.model.errorText().isEmpty());
    }

    void feesFollowDisplayUnit()
    {
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1'500;
            return true;
        };

        BumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QTRY_COMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QVERIFY(h.model.oldFee().contains(QStringLiteral("BTC")));

        h.model.setDisplayUnit(3); // SAT
        QVERIFY(h.model.oldFee().contains(QStringLiteral("500")));
        QVERIFY(h.model.oldFee().contains(QStringLiteral("sats")));
        QVERIFY(h.model.feeIncrease().contains(QStringLiteral("sats")));

        // Out-of-range display unit must fall back cleanly instead of casting out of range.
        h.model.setDisplayUnit(999);
        QVERIFY(!h.model.oldFee().isEmpty());
    }

    void prepareFeeBump_whileBusyDoesNotClobberState()
    {
        int create_calls{0};
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [&](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                 CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            ++create_calls;
            old_fee = 500;
            new_fee = 1000;
            return true;
        };

        ManualBumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        QVERIFY(h.executor.pending() > 0);
        QCOMPARE(h.model.state(), BumpTransactionModel::Preparing);

        // Neither an invalid txid nor a second valid request may clobber Preparing.
        h.model.prepareFeeBump(QStringLiteral("not-a-txid"), 1);
        h.model.prepareFeeBump(TEST_TXID, 2);
        QCOMPARE(h.model.state(), BumpTransactionModel::Preparing);
        QVERIFY(h.model.errorText().isEmpty());

        h.executor.drainWithGui();
        QCOMPARE(create_calls, 1);
        QCOMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
    }

    void reset_andPrepareIgnoredWhileCommitting()
    {
        int commit_calls{0};
        auto wallet = MakeBumpableWallet();
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction&) {
            old_fee = 500;
            new_fee = 1000;
            return true;
        };
        wallet->sign_bump_transaction_fn = [](CMutableTransaction&) { return true; };
        wallet->commit_bump_transaction_fn = [&](const Txid&, CMutableTransaction&&, std::vector<bilingual_str>&, Txid& bumped_txid) {
            ++commit_calls;
            bumped_txid = Txid::FromUint256(*uint256::FromHex("cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"));
            return true;
        };

        ManualBumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        h.executor.drainWithGui();
        QCOMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QVERIFY(h.model.confirmFeeBump());
        QVERIFY(h.executor.pending() > 0);
        QCOMPARE(h.model.state(), BumpTransactionModel::Committing);

        h.model.reset();
        h.model.prepareFeeBump(QStringLiteral("not-a-txid"), 1);
        QCOMPARE(h.model.state(), BumpTransactionModel::Committing);
        QVERIFY(h.model.errorText().isEmpty());

        h.executor.drainWithGui();
        QCOMPARE(commit_calls, 1);
        QCOMPARE(h.model.state(), BumpTransactionModel::Succeeded);
        QVERIFY(!h.model.newTxid().isEmpty());
        h.model.reset();
        QCOMPARE(h.model.state(), BumpTransactionModel::Idle);
    }

    void watchOnlyWalletPreparesAndSavesBumpPsbt()
    {
        QTemporaryDir temp_dir;
        QVERIFY(temp_dir.isValid());
        const QString psbt_path = temp_dir.filePath("bump.psbt");

        struct WatchOnlyBumpWallet final : public MockWallet {
            bool private_keys_disabled{true};
            bool external_signer{false};
            std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_fn;
            bool privateKeysDisabled() override { return private_keys_disabled; }
            bool hasExternalSigner() override { return external_signer; }
            std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& opts, size_t* n_signed,
                                                      PartiallySignedTransaction& psbtx, bool& complete) override
            {
                return fill_fn ? fill_fn(opts, n_signed, psbtx, complete) : std::nullopt;
            }
        };

        auto wallet = std::make_unique<WatchOnlyBumpWallet>();
        wallet->transaction_can_be_bumped_fn = [](const Txid&) { return true; };
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction& mtx) {
            old_fee = 500;
            new_fee = 1200;
            mtx.version = 2;
            mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), 0});
            mtx.vout.emplace_back(10000, CScript{} << OP_TRUE);
            return true;
        };
        bool fill_called{false};
        wallet->fill_fn = [&](const common::PSBTFillOptions& opts, size_t*, PartiallySignedTransaction&, bool& complete) {
            fill_called = true;
            Q_ASSERT(!opts.sign);
            Q_ASSERT(opts.bip32_derivs);
            complete = false;
            return std::nullopt;
        };

        ManualBumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        h.executor.drainWithGui();

        QCOMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QVERIFY(fill_called);
        QVERIFY(h.model.psbtMode());
        QVERIFY(!h.model.canSignWithExternalSigner());
        QVERIFY(!h.model.psbtBase64().isEmpty());

        QSignalSpy save_spy(&h.model, &BumpTransactionModel::psbtSaveFinished);
        QVERIFY(h.model.saveBumpPsbt(psbt_path));
        h.executor.drainWithGui();
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toString(), QString{});

        QFile saved(psbt_path);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const QByteArray bytes = saved.readAll();
        QVERIFY(bytes.startsWith(QByteArrayLiteral("psbt\xff")));
        QCOMPARE(QString::fromLatin1(bytes.toBase64()), h.model.psbtBase64());

        // Direct confirm on a watch-only wallet fails cleanly with guidance.
        QVERIFY(h.model.confirmFeeBump());
        h.executor.drainWithGui();
        QCOMPARE(h.model.state(), BumpTransactionModel::Failed);
        QVERIFY(h.model.errorText().contains(QStringLiteral("PSBT")));
    }

    void externalSignerWalletPreparesPsbtAndConfirmsViaSignBumpTransaction()
    {
        QTemporaryDir temp_dir;
        QVERIFY(temp_dir.isValid());
        const QString psbt_path = temp_dir.filePath("external-bump.psbt");

        struct ExternalSignerBumpWallet final : public MockWallet {
            std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_fn;
            bool privateKeysDisabled() override { return true; }
            bool hasExternalSigner() override { return true; }
            std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& opts, size_t* n_signed,
                                                      PartiallySignedTransaction& psbtx, bool& complete) override
            {
                return fill_fn ? fill_fn(opts, n_signed, psbtx, complete) : std::nullopt;
            }
        };

        auto wallet = std::make_unique<ExternalSignerBumpWallet>();
        wallet->transaction_can_be_bumped_fn = [](const Txid&) { return true; };
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction& mtx) {
            old_fee = 500;
            new_fee = 1200;
            mtx.version = 2;
            mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), 0});
            mtx.vout.emplace_back(10000, CScript{} << OP_TRUE);
            return true;
        };
        int unsigned_fill_calls{0};
        int sign_fill_calls{0};
        wallet->fill_fn = [&](const common::PSBTFillOptions& opts, size_t*, PartiallySignedTransaction&, bool& complete) -> std::optional<common::PSBTError> {
            if (opts.sign) {
                // Core's ExternalSignerScriptPubKeyMan::FillPSBT expects BIP32
                // derivation paths to already be populated before signing;
                // confirmFeeBump must delegate to wallet.signBumpTransaction().
                ++sign_fill_calls;
                return common::PSBTError::EXTERNAL_SIGNER_FAILED;
            }
            Q_ASSERT(opts.bip32_derivs);
            ++unsigned_fill_calls;
            complete = false;
            return std::nullopt;
        };
        const auto bumped_hex = QStringLiteral("dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd");
        wallet->sign_bump_transaction_fn = [](CMutableTransaction&) { return true; };
        wallet->commit_bump_transaction_fn = [bumped_hex](const Txid&, CMutableTransaction&&, std::vector<bilingual_str>&, Txid& bumped_txid) {
            bumped_txid = Txid::FromUint256(*uint256::FromHex(bumped_hex.toStdString()));
            return true;
        };

        ManualBumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        h.executor.drainWithGui();

        QCOMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);
        QCOMPARE(unsigned_fill_calls, 1);
        QCOMPARE(sign_fill_calls, 0);
        QVERIFY(h.model.psbtMode());
        QVERIFY(h.model.canSignWithExternalSigner());
        QVERIFY(!h.model.psbtBase64().isEmpty());

        // PSBT export remains available for external-signer wallets.
        QSignalSpy save_spy(&h.model, &BumpTransactionModel::psbtSaveFinished);
        QVERIFY(h.model.saveBumpPsbt(psbt_path));
        h.executor.drainWithGui();
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toString(), QString{});

        // Direct confirmation uses signBumpTransaction() instead of calling fillPSBT({.sign = true}).
        QVERIFY(h.model.confirmFeeBump());
        h.executor.drainWithGui();
        QCOMPARE(h.model.state(), BumpTransactionModel::Succeeded);
        QCOMPARE(sign_fill_calls, 0);
        QCOMPARE(h.wallet->calls.signBumpTransaction.load(), 1);
        QCOMPARE(h.wallet->calls.commitBumpTransaction.load(), 1);
        QCOMPARE(h.model.newTxid(), bumped_hex);
    }

    void externalSignerWalletSignFailureDoesNotCommit()
    {
        struct ExternalSignerBumpWallet final : public MockWallet {
            bool privateKeysDisabled() override { return true; }
            bool hasExternalSigner() override { return true; }
        };

        auto wallet = std::make_unique<ExternalSignerBumpWallet>();
        wallet->transaction_can_be_bumped_fn = [](const Txid&) { return true; };
        wallet->create_bump_transaction_fn = [](const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&,
                                                CAmount& old_fee, CAmount& new_fee, CMutableTransaction& mtx) {
            old_fee = 500;
            new_fee = 1200;
            mtx.version = 2;
            mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), 0});
            mtx.vout.emplace_back(10000, CScript{} << OP_TRUE);
            return true;
        };
        wallet->sign_bump_transaction_fn = [](CMutableTransaction&) { return false; };

        ManualBumpHarness h(std::move(wallet));
        h.model.prepareFeeBump(TEST_TXID, 1);
        h.executor.drainWithGui();
        QCOMPARE(h.model.state(), BumpTransactionModel::NeedsConfirmation);

        QVERIFY(h.model.confirmFeeBump());
        h.executor.drainWithGui();
        QCOMPARE(h.model.state(), BumpTransactionModel::Failed);
        QCOMPARE(h.wallet->calls.signBumpTransaction.load(), 1);
        QCOMPARE(h.wallet->calls.commitBumpTransaction.load(), 0);
        QVERIFY(!h.model.errorText().isEmpty());
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(BumpTransactionModelTests)
#else
QTEST_MAIN(BumpTransactionModelTests)
#endif
#include "test_bumptransactionmodel.moc"
