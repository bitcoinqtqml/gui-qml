// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/asynctask.h>
#include <qml/threadpool.h>
#include <qml/walletsession.h>
#include <test/mocks/mockwallet.h>
#include <test/qt_test_registry.h>

#include <QtTest/QtTest>
#include <QSemaphore>
#include <QSignalSpy>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {
class TrackingHandler final : public interfaces::Handler
{
public:
    explicit TrackingHandler(std::atomic<bool>& disconnected, std::atomic<bool>& wallet_destroyed)
        : m_disconnected(disconnected), m_wallet_destroyed(wallet_destroyed) {}

    void disconnect() override
    {
        // Handler disconnect must always happen BEFORE wallet destruction.
        if (!m_wallet_destroyed.load(std::memory_order_acquire)) {
            m_disconnected.store(true, std::memory_order_release);
        }
    }

private:
    std::atomic<bool>& m_disconnected;
    std::atomic<bool>& m_wallet_destroyed;
};

class LifecycleWallet final : public MockWallet
{
public:
    LifecycleWallet(std::string name, std::atomic<bool>& destroyed, std::atomic<std::thread::id>& destroyed_thread, std::atomic<bool>& removed)
        : m_name(std::move(name)), m_destroyed(destroyed), m_destroyed_thread(destroyed_thread), m_removed(removed) {}

    ~LifecycleWallet() override
    {
        m_destroyed_thread.store(std::this_thread::get_id(), std::memory_order_release);
        m_destroyed.store(true, std::memory_order_release);
    }

    std::string getWalletName() override { return m_name; }

    void remove() override
    {
        m_removed.store(true, std::memory_order_release);
    }

    std::unique_ptr<interfaces::Handler> handleStatusChanged(StatusChangedFn fn) override
    {
        std::lock_guard lock{m_mutex};
        status_fn = std::move(fn);
        if (m_disconnected_flag && m_destroyed_flag) {
            return std::make_unique<TrackingHandler>(*m_disconnected_flag, *m_destroyed_flag);
        }
        return interfaces::MakeCleanupHandler([] {});
    }

    std::unique_ptr<interfaces::Handler> handleShowProgress(ShowProgressFn fn) override
    {
        std::lock_guard lock{m_mutex};
        progress_fn = std::move(fn);
        return interfaces::MakeCleanupHandler([] {});
    }

    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn fn) override
    {
        std::lock_guard lock{m_mutex};
        tx_fn = std::move(fn);
        return interfaces::MakeCleanupHandler([] {});
    }

    std::unique_ptr<interfaces::Handler> handleUnload(UnloadFn fn) override
    {
        std::lock_guard lock{m_mutex};
        unload_fn = std::move(fn);
        return interfaces::MakeCleanupHandler([] {});
    }

    void trackStatusHandler(std::atomic<bool>& disconnected, std::atomic<bool>& destroyed)
    {
        m_disconnected_flag = &disconnected;
        m_destroyed_flag = &destroyed;
    }

    std::mutex m_mutex;
    StatusChangedFn status_fn;
    ShowProgressFn progress_fn;
    TransactionChangedFn tx_fn;
    UnloadFn unload_fn;

private:
    std::string m_name;
    std::atomic<bool>& m_destroyed;
    std::atomic<std::thread::id>& m_destroyed_thread;
    std::atomic<bool>& m_removed;
    std::atomic<bool>* m_disconnected_flag{nullptr};
    std::atomic<bool>* m_destroyed_flag{nullptr};
};
} // namespace

class WalletSessionTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void serializesWorkAndCleansUpOffGuiOnClose()
    {
        const auto gui_thread = std::this_thread::get_id();
        std::atomic<bool> handler_disconnected{false};
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        std::vector<int> order;
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};

        auto wallet = std::make_unique<LifecycleWallet>("test-wallet", wallet_destroyed, destroyed_thread, wallet_removed);
        wallet->trackStatusHandler(handler_disconnected, wallet_destroyed);
        auto* wallet_ptr = wallet.get();
        auto session = WalletSession::Create(pool, std::move(wallet));
        QVERIFY(session != nullptr);
        QCOMPARE(session->walletName(), QStringLiteral("test-wallet"));
        QVERIFY(!session->onStrand());

        QTRY_VERIFY_WITH_TIMEOUT([&] {
            std::lock_guard lock{wallet_ptr->m_mutex};
            return static_cast<bool>(wallet_ptr->status_fn);
        }(), 2000);

        for (int i = 1; i <= 5; ++i) {
            QVERIFY(session->post([&, i](interfaces::Wallet&) {
                QVERIFY(session->onStrand());
                order.push_back(i);
            }));
        }

        bool closed_on_gui{false};
        session->close(/*remove_wallet=*/true, [&] {
            closed_on_gui = guithread::IsOnGuiThread();
        });
        QVERIFY(session->isClosing());
        QVERIFY(!session->post([](interfaces::Wallet&) {}));

        QTRY_VERIFY_WITH_TIMEOUT(closed_on_gui, 2000);
        QCOMPARE(order, (std::vector<int>{1, 2, 3, 4, 5}));
        QVERIFY(handler_disconnected.load());
        QVERIFY(wallet_removed.load());
        QVERIFY(wallet_destroyed.load());
        QVERIFY(destroyed_thread.load() != gui_thread);
    }

    void guiObjectDestroysOnGuiThreadWhileWorkerReleasesWallet()
    {
        const auto gui_thread = std::this_thread::get_id();
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> wallet_destroyed_thread{};
        std::atomic<std::thread::id> session_destroyed_thread{};
        QSemaphore entered, release;
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        const auto unblock = qScopeGuard([&] { release.release(); });

        struct TrackedSessionDestroy : QObject {
            std::atomic<std::thread::id>& out;
            explicit TrackedSessionDestroy(std::atomic<std::thread::id>& t) : out(t) {}
            ~TrackedSessionDestroy() override { out.store(std::this_thread::get_id(), std::memory_order_release); }
        };

        auto wallet = std::make_unique<LifecycleWallet>("gui-destroy", wallet_destroyed, wallet_destroyed_thread, wallet_removed);
        auto session = WalletSession::Create(pool, std::move(wallet));
        // Attach a child QObject to verify QObject destruction happens on GUI thread.
        auto* child = new TrackedSessionDestroy(session_destroyed_thread);
        child->setParent(session.get());

        QVERIFY(session->post([&](interfaces::Wallet&) {
            entered.release();
            release.acquire();
        }));
        QVERIFY(entered.tryAcquire(1, 5000));

        session.reset();
        QCOMPARE(session_destroyed_thread.load(), gui_thread);
        QVERIFY(!wallet_destroyed.load());

        release.release();
        QTRY_VERIFY_WITH_TIMEOUT(wallet_destroyed.load(), 5000);
        QVERIFY(wallet_destroyed_thread.load() != gui_thread);
    }

    void rejectsUnownedExecutorAndSubmissionsAfterClose()
    {
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        execution::Strand foreign_strand{pool};
        auto session = WalletSession::Create(
            pool,
            std::make_unique<LifecycleWallet>("reject-test", wallet_destroyed, destroyed_thread, wallet_removed));

        execution::AsyncTask foreign_task{foreign_strand, execution::SingleFlightPolicy::RejectIfBusy};
        QVERIFY(!session->ownsExecutor(foreign_strand));
        QVERIFY(!session->run(foreign_task, [](interfaces::Wallet&) {}, [] {}));

        execution::AsyncTask owned_task{session->strand(), execution::SingleFlightPolicy::RejectIfBusy};
        QVERIFY(session->ownsExecutor(session->strand()));
        bool closed{false};
        session->close(/*remove_wallet=*/false, [&] { closed = true; });
        QVERIFY(!session->post([](interfaces::Wallet&) {}));
        QVERIFY(!session->run(owned_task, [](interfaces::Wallet&) {}, [] {}));
        QVERIFY(!session->runBackground([](interfaces::Wallet&) {}));
        QTRY_VERIFY_WITH_TIMEOUT(closed, 5000);
    }

    void backgroundRescanAbortsAndDrainsBeforeWalletRemoval()
    {
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        QSemaphore started, allow_exit;
        std::atomic_bool aborted{false};
        std::atomic_bool bg_finished{false};
        std::atomic_bool removed_after_bg{false};
        std::atomic_bool strand_query_ran_during_bg{false};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        auto session = WalletSession::Create(
            pool,
            std::make_unique<LifecycleWallet>("bg-rescan", wallet_destroyed, destroyed_thread, wallet_removed));

        const auto unblock = qScopeGuard([&] { allow_exit.release(); });
        QVERIFY(session->runBackground(
            [&](interfaces::Wallet&) {
                started.release();
                allow_exit.acquire();
                bg_finished.store(true, std::memory_order_release);
            },
            [&] { aborted.store(true, std::memory_order_release); }));

        QVERIFY(started.tryAcquire(1, 5000));
        QVERIFY(session->backgroundActive());

        // Normal wallet strand work remains responsive while background rescan runs.
        QVERIFY(session->post([&](interfaces::Wallet&) {
            strand_query_ran_during_bg.store(true, std::memory_order_release);
        }));
        QTRY_VERIFY_WITH_TIMEOUT(strand_query_ran_during_bg.load(), 5000);

        bool closed{false};
        session->close(/*remove_wallet=*/true, [&] {
            removed_after_bg.store(bg_finished.load() && wallet_removed.load(), std::memory_order_release);
            closed = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(aborted.load(), 5000);
        QVERIFY(!wallet_removed.load());
        QVERIFY(!wallet_destroyed.load());

        allow_exit.release();
        QTRY_VERIFY_WITH_TIMEOUT(closed, 5000);
        QVERIFY(removed_after_bg.load());
        QVERIFY(!session->backgroundActive());
    }

    void closeWaitsForDelayedCancelAfterBackgroundScanFinishes()
    {
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        QSemaphore bg_started, allow_bg_exit, cancel_started, allow_cancel_exit, closed_sem;
        std::atomic_bool bg_finished{false};
        std::atomic_bool cancel_finished{false};
        std::atomic_bool closed_after_both{false};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 3}};
        auto session = WalletSession::Create(
            pool,
            std::make_unique<LifecycleWallet>("bg-delayed-cancel", wallet_destroyed, destroyed_thread, wallet_removed));

        const auto cleanup = qScopeGuard([&] {
            allow_bg_exit.release();
            allow_cancel_exit.release();
            pool.stopAndJoin();
        });

        QVERIFY(session->runBackground(
            [&](interfaces::Wallet&) {
                bg_started.release();
                allow_bg_exit.acquire();
                bg_finished.store(true, std::memory_order_release);
            },
            [&] {
                cancel_started.release();
                allow_cancel_exit.acquire();
                cancel_finished.store(true, std::memory_order_release);
            }));

        QVERIFY(bg_started.tryAcquire(1, 5000));
        session->close(/*remove_wallet=*/true, [&] {
            closed_after_both.store(
                bg_finished.load(std::memory_order_acquire) &&
                    cancel_finished.load(std::memory_order_acquire) &&
                    wallet_removed.load(std::memory_order_acquire),
                std::memory_order_release);
            closed_sem.release();
        });
        QVERIFY(cancel_started.tryAcquire(1, 5000));

        // Let the background scan finish first while on_cancel is still running:
        // m_wallet must remain alive until on_cancel finishes too.
        allow_bg_exit.release();
        QTRY_VERIFY_WITH_TIMEOUT(!session->backgroundActive(), 5000);
        QVERIFY(bg_finished.load(std::memory_order_acquire));
        QVERIFY(!wallet_removed.load(std::memory_order_acquire));
        QVERIFY(!wallet_destroyed.load(std::memory_order_acquire));
        QCOMPARE(closed_sem.available(), 0);

        allow_cancel_exit.release();
        QTRY_VERIFY_WITH_TIMEOUT(closed_sem.available() == 1, 5000);
        QVERIFY(closed_after_both.load(std::memory_order_acquire));
        QVERIFY(wallet_removed.load(std::memory_order_acquire));
        QVERIFY(wallet_destroyed.load(std::memory_order_acquire));
    }

    void closeRunsCancelFallbackInlineWhenPoolRejectsCancel()
    {
        struct RejectNextPostExecutor final : execution::Executor {
            execution::Executor& inner;
            std::atomic_int reject_next{0};
            explicit RejectNextPostExecutor(execution::Executor& in) : inner(in) {}
            bool post(std::function<void()> task) override
            {
                int expected = reject_next.load(std::memory_order_acquire);
                while (expected > 0) {
                    if (reject_next.compare_exchange_weak(expected, expected - 1, std::memory_order_acq_rel)) {
                        return false;
                    }
                }
                return inner.post(std::move(task));
            }
        };

        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        QSemaphore bg_started, allow_bg_exit;
        std::atomic_bool cancel_ran{false};
        std::thread::id cancel_thread{};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        RejectNextPostExecutor gated_pool{pool};
        auto session = WalletSession::Create(
            gated_pool,
            std::make_unique<LifecycleWallet>("bg-reject-cancel", wallet_destroyed, destroyed_thread, wallet_removed));

        const auto cleanup = qScopeGuard([&] {
            allow_bg_exit.release();
            pool.stopAndJoin();
        });

        QVERIFY(session->runBackground(
            [&](interfaces::Wallet&) {
                bg_started.release();
                allow_bg_exit.acquire();
            },
            [&] {
                cancel_thread = std::this_thread::get_id();
                cancel_ran.store(true, std::memory_order_release);
            }));

        QVERIFY(bg_started.tryAcquire(1, 5000));
        // Reject only the on_cancel post; strand release still executes on pool.
        gated_pool.reject_next.store(1, std::memory_order_release);
        bool closed{false};
        session->close(/*remove_wallet=*/true, [&] { closed = true; });
        QVERIFY(cancel_ran.load(std::memory_order_acquire));
        QCOMPARE(cancel_thread, std::this_thread::get_id());
        QVERIFY(!wallet_removed.load(std::memory_order_acquire));
        QVERIFY(!wallet_destroyed.load(std::memory_order_acquire));

        allow_bg_exit.release();
        QTRY_VERIFY_WITH_TIMEOUT(closed, 5000);
        QVERIFY(wallet_removed.load(std::memory_order_acquire));
        QVERIFY(wallet_destroyed.load(std::memory_order_acquire));
    }

    void emitsTypedSignalsAndCapturesScanState()
    {
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        auto wallet = std::make_unique<LifecycleWallet>("signals", wallet_destroyed, destroyed_thread, wallet_removed);
        auto* wallet_ptr = wallet.get();
        auto session = WalletSession::Create(pool, std::move(wallet));

        QTRY_VERIFY_WITH_TIMEOUT([&] {
            std::lock_guard lock{wallet_ptr->m_mutex};
            return wallet_ptr->progress_fn && wallet_ptr->tx_fn && wallet_ptr->status_fn;
        }(), 5000);

        QSignalSpy status_spy{session.get(), &WalletSession::statusChanged};
        QSignalSpy tx_spy{session.get(), &WalletSession::transactionChanged};
        QSignalSpy progress_spy{session.get(), &WalletSession::rescanProgressChanged};
        wallet_ptr->status_fn();
        wallet_ptr->progress_fn("Rescan", 10);
        wallet_ptr->progress_fn("Rescan", 10); // duplicate percent throttled
        wallet_ptr->tx_fn(Txid{}, CT_NEW);
        wallet_ptr->progress_fn("Rescan", 100);
        wallet_ptr->tx_fn(Txid{}, CT_NEW);

        QTRY_COMPARE_WITH_TIMEOUT(status_spy.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(tx_spy.count(), 2, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(progress_spy.count(), 2, 5000);
        QCOMPARE(progress_spy.at(0).at(0).toString(), QStringLiteral("Rescan"));
        QCOMPARE(progress_spy.at(0).at(1).toInt(), 10);
        QCOMPARE(progress_spy.at(0).at(2).toBool(), true);
        QCOMPARE(progress_spy.at(1).at(1).toInt(), 100);
        QCOMPARE(progress_spy.at(1).at(2).toBool(), false);
        QCOMPARE(tx_spy.at(0).at(2).toBool(), true);
        QCOMPARE(tx_spy.at(1).at(2).toBool(), false);
        QVERIFY(tx_spy.at(1).at(3).toULongLong() > tx_spy.at(0).at(3).toULongLong());

        // abortRescan() is safe both while open and after closing.
        session->abortRescan();
        session->close();
        session->abortRescan();

        session.reset();
        pool.stopAndJoin();
        QVERIFY(wallet_destroyed.load());
    }

    void pendingStateRetiresWithoutCreatingQObject()
    {
        std::atomic<bool> wallet_destroyed{false};
        std::atomic<bool> wallet_removed{false};
        std::atomic<std::thread::id> destroyed_thread{};
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
        auto wallet = std::make_unique<LifecycleWallet>("pending-unload", wallet_destroyed, destroyed_thread, wallet_removed);
        auto* wallet_ptr = wallet.get();
        auto pending = WalletSession::CreatePending(pool, std::move(wallet));
        QVERIFY(static_cast<bool>(pending));
        QVERIFY(!pending.isClosing());
        QVERIFY(!pending.isUnloaded());

        wallet_ptr->unload_fn();
        QVERIFY(pending.isUnloaded());
        QTRY_VERIFY_WITH_TIMEOUT(wallet_destroyed.load(), 5000);
        QVERIFY(destroyed_thread.load() != std::this_thread::get_id());
    }
};

BITCOINQML_REGISTER_QT_TEST(WalletSessionTests)

#include "test_walletsession.moc"
