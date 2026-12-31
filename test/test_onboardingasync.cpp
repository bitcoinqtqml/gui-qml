// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>
#include <qml/threadpool.h>

#include <chainparams.h>
#include <common/args.h>
#include <init.h>
#include <qml/guiargs.h>
#include <qml/models/onboardingoptionsmodel.h>
#include <qml/onboarding_settings.h>
#include <test/mocks/manualexecutor.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <stdexcept>
#include <thread>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
bool WriteFile(const QString& path, const QByteArray& contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

std::vector<std::string> Arguments(const QString& path)
{
    return {"bitcoin-qt", "-regtest", "-datadir=" + path.toStdString()};
}
} // namespace

class OnboardingAsyncTests : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void prepareAfterShutdownReportsFailure_data();
    void prepareAfterShutdownReportsFailure();
    void shutdownDuringPreparationPreservesCompletion_data();
    void shutdownDuringPreparationPreservesCompletion();
    void shutdownObserverCanDestroyPreparedModel();
    void previewReadsOwnNetworkWithoutChangingGlobalParams();
    void startupStatusReadsOwnNetworkWithoutChangingGlobalParams();
    void reselectCustomDataDirAfterRepair_data();
    void reselectCustomDataDirAfterRepair();
    void reselectCustomDataDirReloadsConfig();
    void reselectDefaultDataDirRefreshesPreview();
    void changingDirectoryResetsNetworkChoices();
    void blockedConfigReadKeepsGuiResponsiveAndRejectsStaleSelection();
    void lockCheckNonExistentAndCleanDirsDoNotCreateFiles();
    void lockCheckDetectsLockedBlocksDir();
    void storageSubmissionChecksLockAndRetries();
    void midOnboardingLockBlocksFinishAndPreservesSelections();
    void cancelSubmissionPreventsLateApproval_data();
    void cancelSubmissionPreventsLateApproval();
    void lockCheckFollowsConfigRedirectedDataDir();
    void rejectedAsyncTasksFailCleanlyWithoutHanging();
};

void OnboardingAsyncTests::prepareAfterShutdownReportsFailure_data()
{
    QTest::addColumn<bool>("wait_for_preview");
    QTest::newRow("preview-pending") << false;
    QTest::newRow("preview-finished") << true;
}

void OnboardingAsyncTests::prepareAfterShutdownReportsFailure()
{
    QFETCH(bool, wait_for_preview);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ArgsManager args;
    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false);
    if (wait_for_preview) QTRY_VERIFY(!model.validationPending());
    QSignalSpy prepared(&model, &OnboardingOptionsModel::nodePrepared);
    QSignalSpy shutdown(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    model.beginShutdown();
    bool called{false};
    model.prepareNode(args, [&](const QmlOnboardingSettings::PendingApply&) { called = true; return true; });
    QVERIFY(prepared.empty());
    QTRY_COMPARE(prepared.size(), 1);
    QVERIFY(!prepared.first().at(0).toBool());
    QCOMPARE(prepared.first().at(1).toString(), QStringLiteral("The application is shutting down."));
    QTRY_COMPARE(shutdown.size(), 1);
    QVERIFY(!called);
    model.beginShutdown();
    QCoreApplication::processEvents();
    QCOMPARE(prepared.size(), 1);
    QCOMPARE(shutdown.size(), 1);
}

void OnboardingAsyncTests::shutdownDuringPreparationPreservesCompletion_data()
{
    QTest::addColumn<QString>("outcome");
    for (const auto* outcome : {"success", "failure", "exception", "unknown"}) {
        QTest::newRow(outcome) << QString::fromLatin1(outcome);
    }
}

void OnboardingAsyncTests::shutdownDuringPreparationPreservesCompletion()
{
    QFETCH(QString, outcome);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto argv = Arguments(directory.path());
    ArgsManager args;
    SetupServerArgs(args, false);
    SetupQmlGuiArgs(args);
    std::vector<const char*> raw;
    raw.reserve(argv.size());
    for (const auto& arg : argv) raw.push_back(arg.c_str());
    std::string error;
    QVERIFY2(args.ParseParameters(static_cast<int>(raw.size()), raw.data(), error), error.c_str());
    int calls{0};
    ManualExecutor executor;
    OnboardingOptionsModel model(executor, argv, false);
    QSignalSpy prepared(&model, &OnboardingOptionsModel::nodePrepared);
    QSignalSpy shutdown(&model, &OnboardingOptionsModel::shutdownFinished);
    QStringList signals;
    connect(&model, &OnboardingOptionsModel::nodePrepared, this, [&] { signals.append(QStringLiteral("prepared")); });
    connect(&model, &OnboardingOptionsModel::shutdownFinished, this, [&] { signals.append(QStringLiteral("shutdown")); });
    model.prepareNode(args, [&](const QmlOnboardingSettings::PendingApply&) {
        ++calls;
        if (outcome == QStringLiteral("exception")) throw std::runtime_error{"preparation failed"};
        if (outcome == QStringLiteral("unknown")) throw 42;
        return outcome == QStringLiteral("success");
    });
    QVERIFY(executor.pending() > 0);
    model.beginShutdown();
    model.beginShutdown();
    model.prepareNode(args, [&](const QmlOnboardingSettings::PendingApply&) { ++calls; return true; });
    QCoreApplication::sendPostedEvents();
    QCOMPARE(calls, 0);
    QVERIFY(prepared.empty());
    QVERIFY(shutdown.empty());
    executor.drainWithGui();
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(shutdown.size(), 1, 5000);
    QCOMPARE(calls, 1);
    QCOMPARE(prepared.first().at(0).toBool(), outcome == QStringLiteral("success"));
    const QString failure = prepared.first().at(1).toString();
    if (outcome == QStringLiteral("exception")) QCOMPARE(failure, QStringLiteral("preparation failed"));
    else if (outcome == QStringLiteral("unknown")) QCOMPARE(failure, QStringLiteral("Unknown exception preparing the node."));
    else QVERIFY(failure.isEmpty());
    QCOMPARE(signals, QStringList({QStringLiteral("prepared"), QStringLiteral("shutdown")}));
    model.beginShutdown();
    QCoreApplication::processEvents();
    QCOMPARE(prepared.size(), 1);
    QCOMPARE(shutdown.size(), 1);
}

void OnboardingAsyncTests::shutdownObserverCanDestroyPreparedModel()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ArgsManager args;
    SetupServerArgs(args, false);
    SetupQmlGuiArgs(args);
    args.ForceSetArg("-regtest", "1");
    args.ForceSetArg("-datadir", directory.path().toStdString());
    ManualExecutor executor;
    QPointer<OnboardingOptionsModel> model = new OnboardingOptionsModel(executor, Arguments(directory.path()), false);
    const auto cleanup = qScopeGuard([&] { delete model.data(); });
    int prepared{0};
    int shutdown{0};
    int prepared_at_shutdown{-1};
    connect(model, &OnboardingOptionsModel::nodePrepared, this, [&] { ++prepared; });
    connect(model, &OnboardingOptionsModel::shutdownFinished, this, [&] {
        ++shutdown;
        prepared_at_shutdown = prepared;
        delete model.data();
    });
    model->prepareNode(args, [](const QmlOnboardingSettings::PendingApply&) { return true; });
    QVERIFY(executor.pending() > 0);
    model->beginShutdown();
    executor.drainWithGui();
    QTRY_VERIFY(model.isNull());
    QCOMPARE(prepared, 1);
    QCOMPARE(shutdown, 1);
    QCOMPARE(prepared_at_shutdown, 1);
}

void OnboardingAsyncTests::previewReadsOwnNetworkWithoutChangingGlobalParams()
{
    SelectParams(ChainType::MAIN);
    const auto* live_params = &Params();
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkpath("regtest"));
    QVERIFY(WriteFile(directory.filePath("settings.json"), R"({"listen":true})"));
    QVERIFY(WriteFile(directory.filePath("regtest/settings.json"), R"({"listen":false})"));
    const auto preview = QmlOnboardingSettings::Preview(Arguments(directory.path()), false, directory.path());
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QVERIFY(!preview.values.listen);
    QVERIFY(preview.profile.has_settings_file);
    QCOMPARE(&Params(), live_params);
    QCOMPARE(Params().GetChainType(), ChainType::MAIN);
}

void OnboardingAsyncTests::startupStatusReadsOwnNetworkWithoutChangingGlobalParams()
{
    SelectParams(ChainType::MAIN);
    const auto* live_params = &Params();
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkpath("regtest"));
    QVERIFY(WriteFile(directory.filePath("settings.json"), R"({"qml_onboarded":false})"));
    QVERIFY(WriteFile(directory.filePath("regtest/settings.json"), R"({"qml_onboarded":true})"));
    const auto status = QmlOnboardingSettings::ResolveOnboardingStartupStatus(Arguments(directory.path()), false);
    QVERIFY2(status.ok, qPrintable(status.error));
    QVERIFY(status.qml_onboarded);
    QCOMPARE(&Params(), live_params);
    QCOMPARE(Params().GetChainType(), ChainType::MAIN);
}

void OnboardingAsyncTests::reselectCustomDataDirAfterRepair_data()
{
    QTest::addColumn<QString>("failure");
    QTest::newRow("permissions") << QStringLiteral("permissions");
    QTest::newRow("file-instead-of-directory") << QStringLiteral("file");
}

void OnboardingAsyncTests::reselectCustomDataDirAfterRepair()
{
    QFETCH(QString, failure);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString selected = directory.filePath("selected");
    const auto writable_permissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    const auto restore_permissions = qScopeGuard([&] {
        if (failure == "permissions") QFile::setPermissions(selected, writable_permissions);
    });
    if (failure == "file") {
        QVERIFY(WriteFile(selected, {}));
    } else {
        QVERIFY(QDir().mkpath(selected));
        if (failure == "permissions") {
#ifdef Q_OS_UNIX
            QVERIFY(QFile::setPermissions(selected, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            if (QFileInfo(selected).isWritable()) QSKIP("The current user can write to read-only directories.");
#else
            QSKIP("The permission fixture requires POSIX directory permissions.");
#endif
        }
    }

    execution::ThreadPool test_pool;

    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false);
    QTRY_VERIFY(model.canFinish());
    QSignalSpy finished(&model, &OnboardingOptionsModel::dataDirSelectionFinished);
    QSignalSpy directory_changed(&model, &OnboardingOptionsModel::dataDirChanged);
    QSignalSpy custom_changed(&model, &OnboardingOptionsModel::customDataDirStringChanged);
    QVERIFY(model.selectCustomDataDir(selected));
    QVERIFY(model.validationPending());
    QVERIFY(!model.canFinish());
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!finished.at(0).at(0).toBool());
    QVERIFY(!model.previewError().isEmpty());
    QCOMPARE(model.validateCustomDataDir(selected), model.previewError());
    QCOMPARE(model.dataDir(), selected);
    QVERIFY(!model.canFinish());

    if (failure == "permissions") {
        QVERIFY(QFile::setPermissions(selected, writable_permissions));
    } else {
        QVERIFY(QFile::remove(selected));
        QVERIFY(QDir().mkpath(selected));
    }

    // The folder picker supplies a file URL for the same normalized path.
    QVERIFY(model.selectCustomDataDir(QUrl::fromLocalFile(selected).toString()));
    QVERIFY(model.validationPending());
    QVERIFY(!model.canFinish());
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY2(finished.at(1).at(0).toBool(), qPrintable(model.previewError()));
    QVERIFY(model.previewError().isEmpty());
    QVERIFY(model.validateCustomDataDir(selected).isEmpty());
    QTRY_VERIFY(model.canFinish());
    QCOMPARE(directory_changed.count(), 1);
    QCOMPARE(custom_changed.count(), 1);
    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::reselectCustomDataDirReloadsConfig()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString config = directory.filePath("bitcoin.conf");
    QVERIFY(WriteFile(config, "listen=0\n"));
    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false);
    QTRY_VERIFY(model.canFinish());
    QVERIFY(model.selectCustomDataDir(directory.path()));
    QTRY_VERIFY(model.canFinish());
    QVERIFY(!model.listen());
    model.setServer(true);

    QVERIFY(WriteFile(config, "listen=1\n"));
    QSignalSpy finished(&model, &OnboardingOptionsModel::dataDirSelectionFinished);
    QSignalSpy directory_changed(&model, &OnboardingOptionsModel::dataDirChanged);
    QVERIFY(model.selectCustomDataDir(directory.path()));
    QVERIFY(model.validationPending());
    QTRY_COMPARE(finished.count(), 1);
    QTRY_VERIFY(model.canFinish());
    QVERIFY(model.listen());
    QVERIFY(model.server()); // Refreshes preserve settings edited during onboarding.
    QCOMPARE(directory_changed.count(), 0);
    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::reselectDefaultDataDirRefreshesPreview()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false);
    QTRY_VERIFY(model.canFinish());
    model.useDefaultDataDir();
    QTRY_VERIFY(!model.validationPending());

    QSignalSpy finished(&model, &OnboardingOptionsModel::dataDirSelectionFinished);
    QSignalSpy directory_changed(&model, &OnboardingOptionsModel::dataDirChanged);
    model.useDefaultDataDir();
    QVERIFY(model.validationPending());
    QVERIFY(!model.canFinish());
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(model.dataDir(), model.getDefaultDataDirString());
    QCOMPARE(directory_changed.count(), 0);
    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::changingDirectoryResetsNetworkChoices()
{
    QTemporaryDir first;
    QTemporaryDir second;
    QVERIFY(first.isValid());
    QVERIFY(second.isValid());
    QVERIFY(QDir().mkpath(second.filePath("regtest")));
    QVERIFY(WriteFile(second.filePath("regtest/settings.json"),
        R"({"proxy":"127.0.0.1:9050","onion":"127.0.0.1:9150","listen":false,"natpmp":false,"server":true})"));
    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, {"bitcoin-qt", "-regtest"}, false);
    QTRY_VERIFY(!model.validationPending());
    QVERIFY(model.selectCustomDataDir(first.path()));
    QTRY_VERIFY(model.canFinish());
    model.setProxyEnabled(true);
    model.setProxyEnabled(false);
    model.setTorEnabled(true);
    model.setTorEnabled(false);
    model.setListen(false);
    model.setListen(true);
    model.setNatpmp(true);
    model.setServer(true);
    model.setServer(false);
    QVERIFY(model.applyRequest().touched_settings.contains(QStringLiteral("proxy")));
    QVERIFY(model.selectCustomDataDir(second.path()));
    QTRY_VERIFY(model.canFinish());
    QVERIFY(model.applyRequest().touched_settings.isEmpty());
    QVERIFY(model.proxyEnabled());
    QCOMPARE(model.proxyAddress(), QStringLiteral("127.0.0.1:9050"));
    QVERIFY(model.torEnabled());
    QCOMPARE(model.torAddress(), QStringLiteral("127.0.0.1:9150"));
    QVERIFY(!model.listen());
    QVERIFY(!model.natpmp());
    QVERIFY(model.server());
    QVERIFY(model.selectCustomDataDir(first.path()));
    QTRY_VERIFY(model.canFinish());
    QVERIFY(!model.proxyEnabled());
    QVERIFY(!model.torEnabled());
    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::blockedConfigReadKeepsGuiResponsiveAndRejectsStaleSelection()
{
#ifndef Q_OS_UNIX
    QSKIP("The gated filesystem fixture uses a POSIX FIFO.");
#else
    SelectParams(ChainType::MAIN);
    QTemporaryDir first;
    QTemporaryDir latest;
    QVERIFY(first.isValid());
    QVERIFY(latest.isValid());
    const QByteArray pipe = QFile::encodeName(first.filePath("bitcoin.conf"));
    const QByteArray replacement = QFile::encodeName(first.filePath("bitcoin.conf.next"));
    QVERIFY(WriteFile(QString::fromLocal8Bit(replacement), "regtest=1\n"));
    QVERIFY(::mkfifo(pipe.constData(), 0600) == 0);

    QSemaphore entered;
    QSemaphore release;
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        int fd{-1};
        while (!stop && fd < 0) {
            fd = ::open(pipe.constData(), O_WRONLY | O_NONBLOCK);
            if (fd < 0) QThread::msleep(1);
        }
        if (fd < 0) return;
        entered.release();
        // A finite watchdog also releases a regressed synchronous constructor.
        release.tryAcquire(1, 10000);
        ::rename(replacement.constData(), pipe.constData());
        constexpr char config[]{"regtest=1\n"};
        const auto written = ::write(fd, config, sizeof(config) - 1);
        Q_UNUSED(written);
        ::close(fd);
    });
    const auto finish_writer = qScopeGuard([&] {
        stop = true;
        release.release();
        writer.join();
    });
    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(first.path()), false);
    QVERIFY(model.validationPending());
    QTRY_VERIFY(entered.available() > 0);
    entered.acquire();
    bool heartbeat{false};
    QTimer::singleShot(0, &model, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(!model.canFinish());
    QVERIFY(model.selectCustomDataDir(latest.path()));
    release.release();
    QTRY_VERIFY_WITH_TIMEOUT(!model.validationPending(), 10000);
    QCOMPARE(model.dataDir(), latest.path());
    QCOMPARE(Params().GetChainType(), ChainType::MAIN);
    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
#endif
}

void OnboardingAsyncTests::lockCheckNonExistentAndCleanDirsDoNotCreateFiles()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString missing_dir = directory.filePath("does_not_exist");
    const std::vector<std::string> argv{"bitcoin-qt", "-regtest"};

    const auto missing_preview = QmlOnboardingSettings::Preview(argv, false, missing_dir);
    QVERIFY2(missing_preview.ok, qPrintable(missing_preview.error));
    QVERIFY(!QFileInfo::exists(missing_dir));

    const auto missing_lock = QmlOnboardingSettings::CheckResolvedDataDirLock(
        missing_preview.resolved_data_dir, missing_preview.resolved_network_dir, missing_preview.resolved_blocks_dir);
    QCOMPARE(missing_lock.state, QmlOnboardingSettings::DirectoryLockState::Available);
    QVERIFY(missing_lock.error.isEmpty());
    QVERIFY(!QFileInfo::exists(missing_dir));

    const QString clean_dir = directory.filePath("clean_existing");
    const QString clean_net_dir = QDir(clean_dir).filePath("regtest");
    QVERIFY(QDir().mkpath(clean_net_dir));

    const auto clean_preview = QmlOnboardingSettings::Preview(Arguments(clean_dir), false, clean_dir);
    QVERIFY2(clean_preview.ok, qPrintable(clean_preview.error));
    const auto clean_lock = QmlOnboardingSettings::CheckResolvedDataDirLock(
        clean_preview.resolved_data_dir, clean_preview.resolved_network_dir, clean_preview.resolved_blocks_dir);
    QCOMPARE(clean_lock.state, QmlOnboardingSettings::DirectoryLockState::Available);
    QVERIFY(clean_lock.error.isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(clean_net_dir).filePath(".lock")));

    // With an existing unlocked .lock file, real util::LockDirectory(..., probe_only=true)
    // succeeds without leaving a persistent lock behind.
    QVERIFY(WriteFile(QDir(clean_net_dir).filePath(".lock"), {}));
    const auto unlocked_lock = QmlOnboardingSettings::CheckResolvedDataDirLock(
        clean_preview.resolved_data_dir, clean_preview.resolved_network_dir, clean_preview.resolved_blocks_dir);
    QCOMPARE(unlocked_lock.state, QmlOnboardingSettings::DirectoryLockState::Available);
    QVERIFY(unlocked_lock.error.isEmpty());
}

void OnboardingAsyncTests::lockCheckDetectsLockedBlocksDir()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString data_dir = directory.filePath("data");
    const QString blocks_root = directory.filePath("blocks_root");
    const QString blocks_net_dir = QDir(blocks_root).filePath("regtest/blocks");
    QVERIFY(QDir().mkpath(blocks_net_dir));
    QVERIFY(WriteFile(QDir(blocks_net_dir).filePath(".lock"), {}));

    const std::vector<std::string> argv{
        "bitcoin-qt", "-regtest", "-blocksdir=" + blocks_root.toStdString()};

    auto probe = [&](const fs::path& dir, const fs::path& lockfile) {
        if (lockfile == ".lock" && fs::PathToString(dir) == blocks_net_dir.toStdString()) {
            return util::LockResult::ErrorLock;
        }
        return util::LockResult::Success;
    };

    // Even when the selected custom datadir does not exist yet, Preview resolves
    // the explicit -blocksdir and CheckResolvedDataDirLock detects its lock.
    const auto preview = QmlOnboardingSettings::Preview(argv, false, data_dir);
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QCOMPARE(preview.resolved_blocks_dir, QDir::cleanPath(blocks_net_dir));
    const auto result = QmlOnboardingSettings::CheckResolvedDataDirLock(
        preview.resolved_data_dir, preview.resolved_network_dir, preview.resolved_blocks_dir, probe);
    QCOMPARE(result.state, QmlOnboardingSettings::DirectoryLockState::Locked);
    QCOMPARE(result.directory, QDir::cleanPath(blocks_net_dir));
    QVERIFY(result.is_blocks_dir);
    QVERIFY(result.error.contains(result.directory));
    QVERIFY(!result.error.isEmpty());
    QVERIFY(!QFileInfo::exists(data_dir));
}

void OnboardingAsyncTests::storageSubmissionChecksLockAndRetries()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString locked_dir = directory.filePath("locked");
    const QString unlocked_dir = directory.filePath("unlocked");
    QVERIFY(QDir().mkpath(QDir(locked_dir).filePath("regtest")));
    QVERIFY(WriteFile(QDir(locked_dir).filePath("regtest/.lock"), {}));
    QVERIFY(QDir().mkpath(unlocked_dir));

    auto probe_result = std::make_shared<std::atomic<util::LockResult>>(util::LockResult::ErrorLock);
    QmlOnboardingSettings::DirectoryLockProbe probe = [probe_result](const fs::path&, const fs::path&) {
        return probe_result->load(std::memory_order_acquire);
    };

    execution::ThreadPool test_pool;
    const std::vector<std::string> argv{"bitcoin-qt", "-regtest"};
    OnboardingOptionsModel model(test_pool, argv, false, nullptr, probe);
    QTRY_VERIFY(!model.validationPending());

    QVERIFY(model.selectCustomDataDir(locked_dir));
    QTRY_VERIFY(!model.validationPending());
    QTRY_VERIFY(!model.storageCheckPending());
    QVERIFY(model.canFinish());
    QVERIFY(model.submissionError().isEmpty());

    QSignalSpy approved(&model, &OnboardingOptionsModel::storageLocationApproved);
    model.requestStorageLocationNext();
    QTRY_VERIFY(!model.submissionPending());
    QCOMPARE(approved.count(), 0);
    QVERIFY(!model.submissionError().isEmpty());
    QVERIFY(model.canFinish());

    QVERIFY(model.selectCustomDataDir(unlocked_dir));
    QVERIFY(model.submissionError().isEmpty());
    QTRY_VERIFY(model.canFinish());
    QVERIFY(model.selectCustomDataDir(locked_dir));
    QTRY_VERIFY(model.canFinish());
    QVERIFY(model.submissionError().isEmpty());

    // A permissions failure is retryable without changing the selection.
    probe_result->store(util::LockResult::ErrorWrite);
    model.requestStorageLocationNext();
    QTRY_VERIFY(!model.submissionPending());
    QVERIFY(!model.submissionError().isEmpty());
    QVERIFY(model.previewError().isEmpty());
    QVERIFY(model.canFinish());
    QCOMPARE(approved.count(), 0);

    probe_result->store(util::LockResult::Success);
    model.requestStorageLocationNext();
    QTRY_COMPARE(approved.count(), 1);
    QVERIFY(model.submissionError().isEmpty());

    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::midOnboardingLockBlocksFinishAndPreservesSelections()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkpath("regtest"));
    QVERIFY(WriteFile(directory.filePath("regtest/.lock"), {}));

    auto probe_result = std::make_shared<std::atomic<util::LockResult>>(util::LockResult::Success);
    QmlOnboardingSettings::DirectoryLockProbe probe = [probe_result](const fs::path&, const fs::path&) {
        return probe_result->load(std::memory_order_acquire);
    };

    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false, nullptr, probe);
    QTRY_VERIFY(model.canFinish());

    // Edit onboarding choices before a parallel node starts mid-onboarding.
    model.setServer(true);
    model.setPruneSizeGB(7);
    QVERIFY(model.server());
    QCOMPARE(model.pruneSizeGB(), 7);

    probe_result->store(util::LockResult::ErrorLock, std::memory_order_release);
    QSignalSpy approved(&model, &OnboardingOptionsModel::finishApproved);
    model.requestFinish();
    QTRY_VERIFY(!model.submissionPending());
    QCOMPARE(approved.count(), 0);
    QVERIFY(!model.submissionError().isEmpty());
    QVERIFY(model.canFinish());
    QVERIFY(model.server());
    QCOMPARE(model.pruneSizeGB(), 7);

    probe_result->store(util::LockResult::Success, std::memory_order_release);
    model.requestFinish();
    QTRY_COMPARE(approved.count(), 1);
    QVERIFY(model.server());
    QCOMPARE(model.pruneSizeGB(), 7);

    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::cancelSubmissionPreventsLateApproval_data()
{
    QTest::addColumn<bool>("change_directory");
    QTest::newRow("back-from-start") << false;
    QTest::newRow("change-directory-during-next") << true;
}

void OnboardingAsyncTests::cancelSubmissionPreventsLateApproval()
{
    QFETCH(bool, change_directory);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkpath("regtest"));
    QVERIFY(WriteFile(directory.filePath("regtest/.lock"), {}));

    auto gate_enabled = std::make_shared<std::atomic_bool>(false);
    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    const auto unlock_gate = qScopeGuard([release] { release->release(); });

    QmlOnboardingSettings::DirectoryLockProbe probe = [gate_enabled, entered, release](const fs::path&, const fs::path&) {
        if (gate_enabled->load(std::memory_order_acquire)) {
            entered->release();
            release->tryAcquire(1, 10000);
        }
        return util::LockResult::Success;
    };

    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, Arguments(directory.path()), false, nullptr, probe);
    QTRY_VERIFY(model.canFinish());

    gate_enabled->store(true, std::memory_order_release);
    QSignalSpy approved(&model, &OnboardingOptionsModel::finishApproved);
    QSignalSpy next(&model, &OnboardingOptionsModel::storageLocationApproved);
    if (change_directory) {
        model.requestStorageLocationNext();
    } else {
        model.requestFinish();
    }
    QVERIFY(model.submissionPending());
    QVERIFY(!model.canFinish());
    model.requestFinish();
    model.requestStorageLocationNext();
    QTRY_VERIFY(entered->available() > 0);
    entered->acquire();

    bool heartbeat{false};
    QTimer::singleShot(0, &model, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);

    if (change_directory) {
        QVERIFY(model.selectCustomDataDir(directory.filePath("replacement")));
    } else {
        model.cancelSubmission();
    }
    gate_enabled->store(false);
    release->release();
    QTRY_VERIFY(!model.submissionPending());
    QTRY_VERIFY(model.canFinish());
    QCOMPARE(next.count(), 0);
    // A subsequent submission on the same strand waits for the cancelled probe.
    model.requestStorageLocationNext();
    QTRY_COMPARE(next.count(), 1);
    QCOMPARE(approved.count(), 0);

    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::lockCheckFollowsConfigRedirectedDataDir()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString conf_dir = directory.filePath("conf_source");
    const QString redirected_dir = directory.filePath("redirected_node");
    const QString redirected_net_dir = QDir(redirected_dir).filePath("regtest");
    QVERIFY(QDir().mkpath(conf_dir));
    QVERIFY(QDir().mkpath(redirected_net_dir));
    QVERIFY(WriteFile(QDir(redirected_net_dir).filePath(".lock"), {}));
    const QString conf_path = QDir(conf_dir).filePath("bitcoin.conf");
    QVERIFY(WriteFile(conf_path, QByteArray{"regtest=1\ndatadir="} + redirected_dir.toUtf8() + "\n"));

    const std::vector<std::string> argv{"bitcoin-qt", "-conf=" + conf_path.toStdString()};
    auto probed_dirs = std::make_shared<QStringList>();
    auto probe_result = std::make_shared<std::atomic<util::LockResult>>(util::LockResult::ErrorLock);
    QmlOnboardingSettings::DirectoryLockProbe probe = [probed_dirs, probe_result](const fs::path& dir, const fs::path& lockfile) {
        if (lockfile == ".lock") {
            probed_dirs->append(QDir::cleanPath(QString::fromStdString(fs::PathToString(dir))));
        }
        return probe_result->load(std::memory_order_acquire);
    };

    execution::ThreadPool test_pool;
    OnboardingOptionsModel model(test_pool, argv, false, nullptr, probe);
    QTRY_VERIFY(model.canFinish());

    QSignalSpy approved(&model, &OnboardingOptionsModel::storageLocationApproved);
    model.requestStorageLocationNext();
    QTRY_VERIFY(!model.submissionPending());
    QCOMPARE(approved.count(), 0);
    QVERIFY(!model.submissionError().isEmpty());
    QVERIFY2(probed_dirs->contains(QDir::cleanPath(redirected_net_dir)), qPrintable(probed_dirs->join(", ")));

    probe_result->store(util::LockResult::Success, std::memory_order_release);
    model.requestStorageLocationNext();
    QTRY_COMPARE(approved.count(), 1);
    QVERIFY(model.submissionError().isEmpty());

    QSignalSpy drained(&model, &OnboardingOptionsModel::shutdownFinished);
    model.beginShutdown();
    QTRY_COMPARE(drained.count(), 1);
}

void OnboardingAsyncTests::rejectedAsyncTasksFailCleanlyWithoutHanging()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ArgsManager args;
    ManualExecutor executor;
    executor.close();

    OnboardingOptionsModel model(executor, Arguments(directory.path()), false);
    QVERIFY(!model.validationPending());
    QVERIFY(!model.previewError().isEmpty());

    QSignalSpy prepared(&model, &OnboardingOptionsModel::nodePrepared);
    model.prepareNode(args, [](const QmlOnboardingSettings::PendingApply&) { return true; });
    QTRY_COMPARE(prepared.count(), 1);
    QVERIFY(!prepared.first().at(0).toBool());
    QVERIFY(!prepared.first().at(1).toString().isEmpty());
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(OnboardingAsyncTests)
#else
QTEST_MAIN(OnboardingAsyncTests)
#endif
#include "test_onboardingasync.moc"
