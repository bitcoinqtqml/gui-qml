// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletbackupmodel.h>
#include <qml/walletsession.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>
#include <test/qt_test_registry.h>
#include <util/fs.h>

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest/QtTest>

namespace {

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file{path};
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray ReadBytes(const QString& path)
{
    QFile file{path};
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

class FakeBackupWallet : public MockWallet
{
public:
    std::string wallet_name{"mywallet"};
    QByteArray payload{"fresh-backup-bytes"};
    QByteArray watch_only_payload{"fresh-watch-only-bytes"};
    int backup_calls{0};
    int watch_only_calls{0};
    bool fail_backup{false};
    bool fail_watch_only{false};
    bool private_keys_disabled{false};

    std::string getWalletName() override { return wallet_name; }
    bool privateKeysDisabled() override { return private_keys_disabled; }
    bool backupWallet(const std::string& path) override
    {
        ++backup_calls;
        if (fail_backup) return false;
        return WriteBytes(QString::fromStdString(path), payload);
    }
    util::Result<std::string> exportWatchOnlyWallet(const fs::path& destination) override
    {
        ++watch_only_calls;
        if (fail_watch_only) return util::Error{Untranslated("Wallet has no descriptors to export")};
        const std::string path = fs::PathToString(destination);
        if (!WriteBytes(QString::fromStdString(path), watch_only_payload)) {
            return util::Error{Untranslated("Could not write export")};
        }
        return path;
    }
};

} // namespace

class WalletBackupModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void appendedSuffixCollisionRequiresOverwriteConfirmation()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString existing = dir.filePath("archive.bak");
        QVERIFY(WriteBytes(existing, "original-backup"));

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session};
        QSignalSpy finished_spy{&model, &WalletBackupModel::backupFinished};

        // User chooses "archive" without extension -> Inspect appends ".bak"
        // and detects an existing file (#1082). Must pause for confirmation.
        QVERIFY(model.backupWallet(dir.filePath("archive")));
        executor.drain();
        QTRY_VERIFY(model.overwriteConfirmationPending());
        QCOMPARE(model.pendingOverwritePath(), existing);
        QCOMPARE(model.pendingOverwriteFileName(), QStringLiteral("archive.bak"));
        QVERIFY(!model.pendingKeepBothFileName().isEmpty());
        QCOMPARE(fake_ptr->backup_calls, 0);
        QCOMPARE(finished_spy.count(), 0);
        QCOMPARE(ReadBytes(existing), QByteArray("original-backup"));

        // Cancelling leaves the existing file untouched.
        model.cancelOverwrite();
        QVERIFY(!model.overwriteConfirmationPending());
        QCOMPARE(ReadBytes(existing), QByteArray("original-backup"));

        // Re-trigger and explicitly confirm overwrite.
        QVERIFY(model.backupWallet(dir.filePath("archive")));
        executor.drain();
        QTRY_VERIFY(model.overwriteConfirmationPending());
        QVERIFY(model.confirmOverwrite());
        QVERIFY(!model.overwriteConfirmationPending());
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), true);
        QCOMPARE(fake_ptr->backup_calls, 1);
        QCOMPARE(ReadBytes(existing), QByteArray("fresh-backup-bytes"));
    }

    void liveWalletDatabaseDestinationIsRefused()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString live_db = dir.filePath("wallet.dat");
        QVERIFY(WriteBytes(live_db, "live-wallet-db"));

        auto guard = std::make_shared<backup::FileGuard>();
        guard->wallet_files = [live_db] { return std::vector<QString>{live_db}; };

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session, nullptr, guard};
        QSignalSpy finished_spy{&model, &WalletBackupModel::backupFinished};

        QVERIFY(model.backupWallet(live_db));
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), false);
        QVERIFY(!model.error().isEmpty());
        QVERIFY(!model.overwriteConfirmationPending());
        QCOMPARE(fake_ptr->backup_calls, 0);
        QCOMPARE(ReadBytes(live_db), QByteArray("live-wallet-db"));
    }

    void rejectsConcurrentBackupWhileBusy()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session};

        QVERIFY(model.backupWallet(dir.filePath("first.bak")));
        QVERIFY(model.busy());
        QVERIFY(!model.exportingWatchOnly());
        QVERIFY(!model.backupWallet(dir.filePath("second.bak")));
        QVERIFY(!model.exportWatchOnlyWallet(dir.filePath("second.dat")));

        executor.drain();
        QTRY_VERIFY(!model.busy());
        QCOMPARE(fake_ptr->backup_calls, 1);
        QVERIFY(QFileInfo::exists(dir.filePath("first.bak")));
        QVERIFY(!QFileInfo::exists(dir.filePath("second.bak")));
    }

    void exportWatchOnlyWalletWritesFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("watch-only.dat");

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session};
        QSignalSpy finished_spy{&model, &WalletBackupModel::saveFinished};

        QVERIFY(model.canExportWatchOnly());
        QVERIFY(model.exportWatchOnlyWallet(QUrl::fromLocalFile(path).toString()));
        QVERIFY(model.busy());
        QVERIFY(model.exportingWatchOnly());
        QVERIFY(!model.exportWatchOnlyWallet(path));
        QVERIFY(model.busy());
        QVERIFY(model.exportingWatchOnly());
        QVERIFY(!model.backupWallet(path));
        QVERIFY(model.busy());
        QVERIFY(model.exportingWatchOnly());

        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), true);
        QCOMPARE(finished_spy.at(0).at(1).toBool(), true);
        QCOMPARE(finished_spy.at(0).at(2).toString(), QDir::toNativeSeparators(path));
        QVERIFY(!model.busy());
        QVERIFY(!model.exportingWatchOnly());
        QCOMPARE(fake_ptr->watch_only_calls, 1);
        QCOMPARE(ReadBytes(path), QByteArray("fresh-watch-only-bytes"));
    }

    void exportWatchOnlyWalletNeedsPrivateKeys()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        fake->private_keys_disabled = true;
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session};

        QVERIFY(!model.canExportWatchOnly());
        QVERIFY(!model.exportWatchOnlyWallet(dir.filePath("copy.dat")));
        QVERIFY(!model.error().isEmpty());
    }

    void exportWatchOnlyWalletReplacesOnlyAfterSuccessAndSupportsKeepBoth()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString existing = dir.filePath("wallet-2026-11-10.bak");
        QVERIFY(WriteBytes(existing, "original-backup"));

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        fake_ptr->fail_watch_only = true;
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session};
        QSignalSpy finished_spy{&model, &WalletBackupModel::saveFinished};

        // Saving over an existing file pauses for confirmation.
        QVERIFY(model.exportWatchOnlyWallet(existing));
        executor.drain();
        QTRY_VERIFY(model.overwriteConfirmationPending());
        QVERIFY(model.pendingOverwriteWatchOnly());
        const QString keep_both_path = model.pendingKeepBothPath();
        QVERIFY(keep_both_path.endsWith(QStringLiteral(".dat")));

        // Replacing when the producer fails preserves the original file and surfaces Core's error.
        QVERIFY(model.confirmOverwrite());
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), false);
        QCOMPARE(finished_spy.at(0).at(3).toString(), QStringLiteral("Wallet has no descriptors to export"));
        QCOMPARE(ReadBytes(existing), QByteArray("original-backup"));

        // Keep both saves beside the existing file without touching it.
        fake_ptr->fail_watch_only = false;
        QVERIFY(model.exportWatchOnlyWallet(existing));
        executor.drain();
        QTRY_VERIFY(model.overwriteConfirmationPending());
        QVERIFY(model.confirmKeepBoth());
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 2);
        QCOMPARE(finished_spy.at(1).at(0).toBool(), true);
        QCOMPARE(finished_spy.at(1).at(1).toBool(), true);
        const QString written_keep_both = finished_spy.at(1).at(2).toString();
        QVERIFY(written_keep_both != existing);
        QCOMPARE(ReadBytes(existing), QByteArray("original-backup"));
        QCOMPARE(ReadBytes(written_keep_both), QByteArray("fresh-watch-only-bytes"));

        // Confirming replace when producer succeeds atomically replaces existing.
        QVERIFY(model.exportWatchOnlyWallet(existing));
        executor.drain();
        QTRY_VERIFY(model.overwriteConfirmationPending());
        QVERIFY(model.confirmOverwrite());
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 3);
        QCOMPARE(finished_spy.at(2).at(0).toBool(), true);
        QCOMPARE(ReadBytes(existing), QByteArray("fresh-watch-only-bytes"));
    }

    void protectedDirectoryIsRejected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString wallets = dir.filePath("wallets");
        QVERIFY(QDir{}.mkpath(wallets));

        auto guard = std::make_shared<backup::FileGuard>();
        guard->protected_dirs = [wallets] { return std::vector<QString>{wallets}; };

        ManualExecutor executor;
        auto fake = std::make_unique<FakeBackupWallet>();
        auto* fake_ptr = fake.get();
        auto session = WalletSession::Create(executor, std::move(fake));
        WalletBackupModel model{session, nullptr, guard};
        QSignalSpy finished_spy{&model, &WalletBackupModel::saveFinished};

        QVERIFY(model.backupWallet(QDir{wallets}.filePath("copy.bak")));
        executor.drain();
        QTRY_COMPARE(finished_spy.count(), 1);
        QCOMPARE(finished_spy.at(0).at(0).toBool(), false);
        QVERIFY(model.error().contains(QStringLiteral("wallets folder")));
        QCOMPARE(fake_ptr->backup_calls, 0);
    }
};

BITCOINQML_REGISTER_QT_TEST(WalletBackupModelTests)
#include <test_walletbackupmodel.moc>
