// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/nodesession.h>
#include <qml/threadpool.h>
#include <test/mocks/mocknode.h>
#include <test/qt_test_registry.h>

#include <interfaces/handler.h>

#include <QtTest/QtTest>
#include <QCoreApplication>
#include <QScopeGuard>

#include <atomic>
#include <mutex>
#include <semaphore>
#include <thread>

class NodeSessionTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void concurrentNotificationsDuringDestructionDoNotCrash();
};

void NodeSessionTests::concurrentNotificationsDuringDestructionDoNotCrash()
{
    for (int iteration = 0; iteration < 20; ++iteration) {
        MockNode node;
        std::mutex cb_mutex;
        interfaces::Node::BannedListChangedFn banned_cb;
        interfaces::Node::NotifyNumConnectionsChangedFn peers_cb;
        node.handle_banned_list_changed_fn = [&](interfaces::Node::BannedListChangedFn fn) {
            std::lock_guard lock{cb_mutex};
            banned_cb = std::move(fn);
            return interfaces::MakeCleanupHandler([] {});
        };
        node.handle_notify_num_connections_changed_fn = [&](interfaces::Node::NotifyNumConnectionsChangedFn fn) {
            std::lock_guard lock{cb_mutex};
            peers_cb = std::move(fn);
            return interfaces::MakeCleanupHandler([] {});
        };

        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        auto session = std::make_unique<NodeSession>(pool, node);
        session->startNodeNotifications();

        interfaces::Node::BannedListChangedFn local_banned;
        interfaces::Node::NotifyNumConnectionsChangedFn local_peers;
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            std::lock_guard lock{cb_mutex};
            if (!banned_cb || !peers_cb) return false;
            local_banned = banned_cb;
            local_peers = peers_cb;
            return true;
        }(), 5000);

        std::atomic_bool stop{false};
        std::binary_semaphore started{0};
        std::thread worker([&] {
            local_banned();
            local_peers(1);
            started.release();
            int n = 2;
            while (!stop.load(std::memory_order_acquire)) {
                local_banned();
                local_peers(n++);
            }
        });
        const auto join = qScopeGuard([&] {
            stop.store(true, std::memory_order_release);
            if (worker.joinable()) worker.join();
        });

        started.acquire();
        session.reset();
        stop.store(true, std::memory_order_release);
        worker.join();
        // Post one more notification after NodeSession destruction and flush
        // queued GUI callbacks to verify no dangling NodeSession* is used.
        local_banned();
        QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);
        pool.stopAndJoin();
        QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);
    }
}

BITCOINQML_REGISTER_QT_TEST(NodeSessionTests)

#include "test_nodesession.moc"
