// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>
#include <test/mocks/testdrain.h>
#include <test/mocks/testsession.h>

#include <chainparams.h>
#include <interfaces/handler.h>
#include <interfaces/wallet.h>
#include <node/interface_ui.h>
#include <qml/initexecutor.h>
#include <qml/models/banlistmodel.h>
#include <qml/models/blockclockmodel.h>
#include <qml/models/blockclockhistory.h>
#include <qml/models/debuglogmodel.h>
#include <qml/models/networktraffictower.h>
#include <qml/models/nodemodel.h>
#include <qml/models/peerlistmodel.h>
#include <qml/models/rpcconsolemodel.h>
#include <qml/models/walletlistmodel.h>
#include <qml/shutdowncoordinator.h>
#include <scheduler.h>
#include <test/mocks/fakeurlopener.h>
#include <test/mocks/mocknode.h>
#include <util/translation.h>

#include <QScopeGuard>
#include <QSemaphore>
#include <QThread>
#include <QTimer>
#include <QTemporaryDir>

#include <atomic>

#ifndef BITCOINQML_NO_TEST_MAIN
const TranslateFn G_TRANSLATION_FUN{nullptr};
#endif

class ShutdownProducersTests : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void producerJoinsIncludeDeferredCleanup_data()
    {
        QTest::addColumn<int>("producer");
        QTest::addColumn<bool>("destroy_owner_before_join_completion");
        for (int producer = 0; producer < 5; ++producer) {
            for (bool destroy_owner_before_join_completion : {false, true}) {
                const QByteArray name = QByteArray::number(producer) + (destroy_owner_before_join_completion ? "-deleted" : "-drained");
                QTest::newRow(name.constData()) << producer << destroy_owner_before_join_completion;
            }
        }
    }

    void producerJoinsIncludeDeferredCleanup()
    {
        QFETCH(int, producer);
        QFETCH(bool, destroy_owner_before_join_completion);
        SelectParams(ChainType::REGTEST);
        MockNode node;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        TestNodeSession ts{node};
        FakeUrlOpener url_opener;
        std::unique_ptr<QObject> model;
        std::function<void()> stop;
        switch (producer) {
        case 0: {
            auto* instance = new NodeModel(ts.session);
            model.reset(instance);
            stop = [instance] { instance->beginShutdown(); };
            break;
        }
        case 1: {
            auto* instance = new NetworkTrafficTower(ts.session);
            model.reset(instance);
            stop = [instance] { instance->beginShutdown(); };
            break;
        }
        case 2: {
            auto* instance = new RpcConsoleModel(ts.session);
            model.reset(instance);
            stop = [instance] { instance->beginShutdown(); };
            break;
        }
        case 3: {
            auto* instance = new DebugLogModel(ts.pool, fs::PathFromString(directory.filePath("debug.log").toStdString()), url_opener);
            model.reset(instance);
            stop = [instance] { instance->stop(); };
            break;
        }
        case 4: {
            auto* instance = new WalletListModel(ts.session, ts.preferences);
            model.reset(instance);
            stop = [instance] { instance->beginShutdown(); };
            break;
        }
        }
        QVERIFY(model);
        QCOMPARE(model->findChild<QThread*>(), nullptr);
        const bool is_debug_log = (producer == 3);
        if (is_debug_log) {
            stop();
            if (destroy_owner_before_join_completion) {
                model.reset();
            }
            ts.pool.stopAndJoin();
            QCoreApplication::processEvents();
            return;
        }
        QSignalSpy drained(&ts.session, &NodeSession::closed);
        QVERIFY(drained.isValid());
        stop();
        ts.session.close();
        if (destroy_owner_before_join_completion) {
            model.reset();
            ts.pool.stopAndJoin();
        } else {
            QTRY_COMPARE(drained.size(), 1);
        }
    }

    void backendQueriesWaitForSuccessfulInitialization()
    {
        SelectParams(ChainType::REGTEST);
        MockNode node;
        const bool backend_ready{false};
        TestNodeSession ts{node};
    NodeModel model(ts.session, backend_ready);
        QVERIFY(model.nodeInformationRows().isEmpty());
        PeerListModel peers(ts.session, nullptr, backend_ready);
        BanListModel bans(ts.session, nullptr, backend_ready);
        connect(&model, &NodeModel::chainStateReady, &peers, &PeerListModel::backendInitialized);
        connect(&model, &NodeModel::chainStateReady, &bans, &BanListModel::backendInitialized);
        model.setMempoolInfoPollingActive(true);
        model.refreshMempoolInfo();
        peers.startAutoRefresh();
        peers.refresh();
        bans.refresh();
        model.setPause(true);
        QVERIFY(!model.disconnectPeer(1));
        model.initializeResult(false, {});
        QVERIFY(model.nodeInformationRows().isEmpty());
        QTest::qWait(30);
        QCOMPARE(node.calls.getMempoolSize.load(), 0);
        QCOMPARE(node.calls.getNodeCount.load(), 0);
        QCOMPARE(node.calls.getNodesStats.load(), 0);
        QCOMPARE(node.calls.getBanned.load(), 0);
        QVERIFY(!peers.findChild<QTimer*>()->isActive());

        model.initializeResult(true, {});
        QTRY_VERIFY(node.calls.getMempoolSize.load() > 0);
        QTRY_VERIFY(node.calls.getNodeCount.load() > 0);
        QTRY_VERIFY(node.calls.getNodesStats.load() >= 1);
        QTRY_COMPARE(node.calls.getBanned.load(), 1);
        QVERIFY(peers.findChild<QTimer*>()->isActive());
        QSignalSpy closed{&ts.session, &NodeSession::closed};
        model.beginShutdown();
        peers.beginShutdown();
        bans.beginShutdown();
        ts.session.close();
        QTRY_COMPARE(closed.size(), 1);
        const int mempool_queries = node.calls.getMempoolSize.load();
        const int peer_queries = node.calls.getNodesStats.load();
        const int ban_queries = node.calls.getBanned.load();
        model.initializeResult(true, {});
        model.refreshMempoolInfo();
        peers.backendInitialized();
        bans.backendInitialized();
        QCOMPARE(node.calls.getMempoolSize.load(), mempool_queries);
        QCOMPARE(node.calls.getNodesStats.load(), peer_queries);
        QCOMPARE(node.calls.getBanned.load(), ban_queries);
    }

    void stoppedViewsDoNotRestartBackendQueries()
    {
        SelectParams(ChainType::REGTEST);
        MockNode node;
        TestNodeSession ts{node};
    PeerListModel peers(ts.session, nullptr);
        BanListModel bans(ts.session);
        auto history = std::make_shared<BlockClockHistory>();
        BlockClockModel clock(history);
        history->initialize({});
        clock.refreshHistory();
        peers.beginShutdown();
        bans.beginShutdown();
        clock.stop();
        QVERIFY(testutil::DrainNodeStrand(ts.session));
        const int peer_queries = node.calls.getNodesStats.load();
        const int ban_queries = node.calls.getBanned.load();
        peers.startAutoRefresh();
        peers.refresh();
        bans.refresh();
        QVERIFY(!bans.unbanAt(0));
        clock.refreshHistory();
        clock.updateCurrentTime(QDateTime::currentDateTime().addDays(1));
        QVERIFY(!clock.timerActive());
        const auto* timer = peers.findChild<QTimer*>();
        QVERIFY(timer);
        QVERIFY(!timer->isActive());
        QCOMPARE(node.calls.getNodesStats.load(), peer_queries);
        QCOMPARE(node.calls.getBanned.load(), ban_queries);
        QVERIFY(history->retentionStart().has_value());
    }

    void nodeHandlersRetireOffGuiBeforeDrain()
    {
        SelectParams(ChainType::REGTEST);
        struct Handler final : interfaces::Handler {
            QSemaphore& entered;
            QSemaphore& release;
            std::atomic<bool>& gui_call;
            QThread* gui;
            Handler(QSemaphore& entered, QSemaphore& release, std::atomic<bool>& gui_call, QThread* gui)
                : entered(entered), release(release), gui_call(gui_call), gui(gui) {}
            void disconnect() override {
                gui_call = QThread::currentThread() == gui;
                entered.release();
                release.acquire();
            }
        };
        QSemaphore entered;
        QSemaphore release;
        std::atomic<bool> gui_call{false};
        MockNode node;
        QThread* const gui_thread = QThread::currentThread();
        std::atomic<bool> registered{false};
        node.handle_notify_alert_changed_fn = [&](interfaces::Node::NotifyAlertChangedFn) {
            registered.store(true, std::memory_order_release);
            return std::make_unique<Handler>(entered, release, gui_call, gui_thread);
        };
        TestNodeSession ts{node};
        NodeModel model(ts.session);
        const auto unblock = qScopeGuard([&] { release.release(); });
        QTRY_VERIFY(registered.load(std::memory_order_acquire));
        QSignalSpy closed(&ts.session, &NodeSession::closed);
        model.beginShutdown();
        ts.session.close();
        QTRY_VERIFY(entered.available() > 0);
        bool heartbeat{false};
        QTimer::singleShot(0, &model, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QCOMPARE(closed.size(), 0);
        QVERIFY(!gui_call.load());
        QVERIFY(model.nodeInformationRows().isEmpty());
        QVERIFY(!model.disconnectPeer(1));
        release.release();
        QTRY_COMPARE(closed.size(), 1);
    }


    void shutdownDismissesBlockingBackendQuestion()
    {
        SelectParams(ChainType::REGTEST);
        MockNode node;
        std::mutex question_mutex;
        interfaces::Node::QuestionFn question;
        node.handle_question_fn = [&](interfaces::Node::QuestionFn callback) {
            std::lock_guard lock(question_mutex);
            question = std::move(callback);
            return interfaces::MakeCleanupHandler([] {});
        };
        TestNodeSession ts{node};
        NodeModel model(ts.session);
        interfaces::Node::QuestionFn question_cb;
        QTRY_VERIFY([&] {
            std::lock_guard lock(question_mutex);
            if (!question) return false;
            question_cb = question;
            return true;
        }());
        QSignalSpy requested(&model, &NodeModel::requestedShutdown);
        QTimer::singleShot(0, &model, &NodeModel::requestShutdown);
        QVERIFY(!question_cb(Untranslated("Continue?"), "Continue?", CClientUIInterface::BTN_OK | CClientUIInterface::BTN_CANCEL));
        QCOMPARE(requested.size(), 1);
        QVERIFY(!model.runtimeDialogVisible());
        QVERIFY(!question_cb(Untranslated("Late question"), "Late question", CClientUIInterface::BTN_OK));
        QVERIFY(!model.runtimeDialogVisible());
        QSignalSpy closed(&ts.session, &NodeSession::closed);
        model.beginShutdown();
        ts.session.close();
        QTRY_COMPARE(closed.size(), 1);
    }

    void walletListScanDelaysCoreShutdown()
    {
        struct BlockingWalletLoader final : interfaces::WalletLoader {
            QSemaphore entered;
            QSemaphore release;
            void registerRpcs() override {}
            bool verify() override { return true; }
            bool load() override { return true; }
            void start(CScheduler&) override {}
            void stop() override {}
            void setMockTime(int64_t) override {}
            void schedulerMockForward(std::chrono::seconds) override {}
            util::Result<std::unique_ptr<interfaces::Wallet>> createWallet(const std::string&, const SecureString&, uint64_t, std::vector<bilingual_str>&) override
            {
                return util::Error{Untranslated("Unexpected createWallet call")};
            }
            util::Result<std::unique_ptr<interfaces::Wallet>> loadWallet(const std::string&, std::vector<bilingual_str>&) override
            {
                return util::Error{Untranslated("Unexpected loadWallet call")};
            }
            std::string getWalletDir() override { return {}; }
            util::Result<std::unique_ptr<interfaces::Wallet>> restoreWallet(const fs::path&, const std::string&, std::vector<bilingual_str>&, bool) override
            {
                return util::Error{Untranslated("Unexpected restoreWallet call")};
            }
            util::Result<interfaces::WalletMigrationResult> migrateWallet(const std::string&, const SecureString&, bool) override
            {
                return util::Error{Untranslated("Unexpected migrateWallet call")};
            }
            bool isEncrypted(const std::string&) override { return false; }
            std::vector<std::pair<std::string, std::string>> listWalletDir() override
            {
                entered.release();
                release.acquire();
                return {{"alpha", "sqlite"}};
            }
            std::vector<std::unique_ptr<interfaces::Wallet>> getWallets() override { return {}; }
            std::unique_ptr<interfaces::Handler> handleLoadWallet(LoadWalletFn) override
            {
                return interfaces::MakeCleanupHandler([] {});
            }
        };

        SelectParams(ChainType::REGTEST);
        BlockingWalletLoader loader;
        const auto unblock = qScopeGuard([&] { loader.release.release(); });
        MockNode node;
        node.wallet_loader_fn = [&loader]() -> interfaces::WalletLoader& { return loader; };
        TestNodeSession ts{node};
        QmlInitExecutor init_executor{ts.session, node};
        QmlShutdownCoordinator coordinator{init_executor};
        WalletListModel wallet_list{ts.session, ts.preferences};
        QObject::connect(&coordinator, &QmlShutdownCoordinator::shutdownStarted,
                         &wallet_list, &WalletListModel::beginShutdown);
        QSignalSpy finished{&coordinator, &QmlShutdownCoordinator::finished};

        wallet_list.listWalletDir();
        QTRY_VERIFY_WITH_TIMEOUT(loader.entered.available() > 0, 5000);

        coordinator.requestShutdown();
        bool heartbeat{false};
        QTimer::singleShot(0, &wallet_list, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(node.calls.appShutdown.load(), 0);

        loader.release.release();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
        QCOMPARE(node.calls.appShutdown.load(), 1);
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(ShutdownProducersTests)
#else
QTEST_MAIN(ShutdownProducersTests)
#endif
#include "test_shutdownproducers.moc"
