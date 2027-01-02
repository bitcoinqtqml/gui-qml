// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletsecuritymodel.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>
#include <test/qt_test_registry.h>

#include <QSignalSpy>
#include <QtTest/QtTest>

namespace {

class FakeSecurityWallet : public MockWallet
{
public:
    bool crypted{false};
    bool locked{false};
    bool private_keys_disabled{false};
    bool fail_encrypt{false};
    bool fail_lock{false};
    std::string current_passphrase{"secret"};
    int encrypt_calls{0};
    int change_calls{0};
    int lock_calls{0};

    bool isCrypted() override { return crypted; }
    bool isLocked() override { return locked; }
    bool privateKeysDisabled() override { return private_keys_disabled; }
    bool lock() override
    {
        ++lock_calls;
        if (fail_lock || !crypted) return false;
        locked = true;
        return true;
    }
    bool encryptWallet(const SecureString& passphrase) override
    {
        ++encrypt_calls;
        if (fail_encrypt || crypted || passphrase.empty()) return false;
        crypted = true;
        locked = true;
        current_passphrase.assign(passphrase.begin(), passphrase.end());
        return true;
    }
    util::Expected<void, wallet::WalletError> changeWalletPassphrase(
        const SecureString& old_passphrase,
        const SecureString& new_passphrase) override
    {
        ++change_calls;
        const std::string old_str(old_passphrase.begin(), old_passphrase.end());
        if (!crypted || old_str != current_passphrase || new_passphrase.empty()) {
            return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("wrong passphrase")}};
        }
        current_passphrase.assign(new_passphrase.begin(), new_passphrase.end());
        return {};
    }
};

} // namespace

class WalletSecurityModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void encryptWalletUpdatesStateAndRejectsConcurrentCalls()
    {
        ManualExecutor executor;
        auto fake = std::make_unique<FakeSecurityWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletSecurityModel model{session};
        QSignalSpy finished_spy{&model, &WalletSecurityModel::encryptFinished};
        QSignalSpy busy_spy{&model, &WalletSecurityModel::busyChanged};

        QVERIFY(!model.isEncrypted());
        QVERIFY(model.encryptWallet(QStringLiteral("strong-pass")));
        QVERIFY(model.busy());
        QCOMPARE(busy_spy.count(), 1);
        // Busy rejection returns false without mutating error or emitting a terminal signal.
        QVERIFY(!model.encryptWallet(QStringLiteral("second-pass")));
        QCOMPARE(finished_spy.count(), 0);
        QVERIFY(model.error().isEmpty());
        QVERIFY(model.busy());

        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), true);
        QVERIFY(!model.busy());
        QCOMPARE(busy_spy.count(), 2);
        QVERIFY(model.isEncrypted());
        QVERIFY(model.isLocked());
        QVERIFY(model.error().isEmpty());
        QCOMPARE(fake_ptr->encrypt_calls, 1);
        QCOMPARE(fake_ptr->current_passphrase, std::string("strong-pass"));
    }

    void encryptWalletValidationFailureEmitsEachTimeAndRetrySucceeds()
    {
        ManualExecutor executor;
        auto fake = std::make_unique<FakeSecurityWallet>();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletSecurityModel model{session};
        QSignalSpy finished_spy{&model, &WalletSecurityModel::encryptFinished};

        QVERIFY(!model.encryptWallet(QString{}));
        QVERIFY(!model.encryptWallet(QString{}));
        QCOMPARE(finished_spy.count(), 2);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), false);
        QCOMPARE(finished_spy.at(1).at(0).toBool(), false);
        QVERIFY(!model.error().isEmpty());

        QVERIFY(model.encryptWallet(QStringLiteral("retry-pass")));
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 3);
        QCOMPARE(finished_spy.at(2).at(0).toBool(), true);
        QVERIFY(model.error().isEmpty());
        QVERIFY(model.isEncrypted());
    }

    void changeWalletPassphraseBusyRejectionDoesNotDisturbActiveCall()
    {
        ManualExecutor executor;
        auto fake = std::make_unique<FakeSecurityWallet>();
        fake->crypted = true;
        fake->locked = true;
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletSecurityModel model{session};
        executor.drain();
        QTRY_VERIFY(model.isEncrypted());

        QSignalSpy finished_spy{&model, &WalletSecurityModel::passphraseChangeFinished};
        QVERIFY(model.changeWalletPassphrase(QStringLiteral("secret"), QStringLiteral("next-pass")));
        QVERIFY(model.busy());
        QVERIFY(!model.changeWalletPassphrase(QStringLiteral("other"), QStringLiteral("other-next")));
        QCOMPARE(finished_spy.count(), 0);
        QVERIFY(model.error().isEmpty());
        QVERIFY(model.busy());

        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), true);
        QCOMPARE(fake_ptr->change_calls, 1);
        QCOMPARE(fake_ptr->current_passphrase, std::string("next-pass"));
    }

    void changeWalletPassphraseSurfacesIncorrectPasswordAndSucceedsOnRetry()
    {
        ManualExecutor executor;
        auto fake = std::make_unique<FakeSecurityWallet>();
        fake->crypted = true;
        fake->locked = true;
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletSecurityModel model{session};
        executor.drain();
        QTRY_VERIFY(model.isEncrypted());

        QSignalSpy finished_spy{&model, &WalletSecurityModel::passphraseChangeFinished};
        QVERIFY(model.changeWalletPassphrase(QStringLiteral("wrong"), QStringLiteral("next-pass")));
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), false);
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(fake_ptr->current_passphrase, std::string("secret"));

        QVERIFY(model.changeWalletPassphrase(QStringLiteral("secret"), QStringLiteral("next-pass")));
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 2);
        QCOMPARE(finished_spy.at(1).at(0).toBool(), true);
        QVERIFY(model.error().isEmpty());
        QCOMPARE(fake_ptr->current_passphrase, std::string("next-pass"));
    }

    void lockWalletUpdatesStateAndHandlesUnencryptedAndFailure()
    {
        ManualExecutor executor;
        auto fake = std::make_unique<FakeSecurityWallet>();
        fake->crypted = true;
        fake->locked = false;
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletSecurityModel model{session};
        QVERIFY(model.isEncrypted());
        QVERIFY(!model.isLocked());

        QSignalSpy lock_spy{&model, &WalletSecurityModel::lockFinished};
        QSignalSpy state_spy{&model, &WalletSecurityModel::securityStateChanged};

        QVERIFY(model.lockWallet());
        QVERIFY(model.busy());
        QVERIFY(!model.lockWallet());
        executor.drain();
        QTRY_COMPARE(lock_spy.count(), 1);
        QCOMPARE(lock_spy.at(0).at(0).toBool(), true);
        QVERIFY(model.isLocked());
        QCOMPARE(state_spy.count(), 1);
        QCOMPARE(fake_ptr->lock_calls, 1);

        // External unlock reflected via refreshState().
        fake_ptr->locked = false;
        model.refreshState();
        executor.drain();
        QTRY_VERIFY(!model.isLocked());
        QCOMPARE(state_spy.count(), 2);

        // Failing lock surfaces an error and leaves wallet unlocked.
        fake_ptr->fail_lock = true;
        QVERIFY(model.lockWallet());
        executor.drain();
        QTRY_COMPARE(lock_spy.count(), 2);
        QCOMPARE(lock_spy.at(1).at(0).toBool(), false);
        QVERIFY(!model.isLocked());
        QVERIFY(!model.error().isEmpty());
    }
};

BITCOINQML_REGISTER_QT_TEST(WalletSecurityModelTests)
#include <test_walletsecuritymodel.moc>
