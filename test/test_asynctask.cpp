// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/asynctask.h>
#include <qml/strand.h>
#include <qml/threadpool.h>
#include <test/mocks/manualexecutor.h>
#include <test/qt_test_registry.h>

#include <QtTest/QtTest>

#include <atomic>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
guithread::Post QueueTo(ManualExecutor& gui)
{
    return [&gui](std::function<void()> fn) { gui.post(std::move(fn)); };
}
} // namespace

class AsyncTaskTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void rejectIfBusyIgnoresOverlapAndFinishesCommittedWork()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::RejectIfBusy,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        int ran{0};
        int delivered{0};
        QVERIFY(task.run([&] { ++ran; return 42; }, [&](int v) { delivered = v; }));
        QVERIFY(task.busy());
        QCOMPARE(busy_changes, 1);

        // Second submission is rejected while busy.
        QVERIFY(!task.run([&] { ++ran; return 99; }, [&](int v) { delivered = v; }));

        // Even if cancelled before worker executes, committed work still finishes on Core,
        // while callback delivery is suppressed.
        task.cancel();
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);

        worker.drain();
        gui.drain();
        QCOMPARE(ran, 1);
        QCOMPARE(delivered, 0);
    }

    void cancelPreviousDiscardsStaleResultAndRunsLatest()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::CancelPrevious,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        bool first_ran{false};
        std::vector<int> results;

        QVERIFY(task.run(
            [&](const std::atomic_bool&) {
                first_ran = true;
                return 1;
            },
            [&](int v) { results.push_back(v); }));
        QVERIFY(task.run([&] { return 2; }, [&](int v) { results.push_back(v); }));
        QVERIFY(task.run([&] { return 3; }, [&](int v) { results.push_back(v); }));

        // Pump first run (skipped because already cancelled) + GUI finish (launches latest = 3).
        worker.drain();
        gui.drain();
        worker.drain();
        gui.drain();

        QVERIFY(!first_ran);
        QCOMPARE(results, (std::vector<int>{3}));
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2); // false->true once, true->false once
    }

    void coalescePublishesInFlightAndRunsOneFollowUp()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::Coalesce,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        std::vector<int> results;
        QVERIFY(task.run([] { return 1; }, [&](int v) { results.push_back(v); }));
        QVERIFY(task.run([] { return 2; }, [&](int v) { results.push_back(v); }));
        QVERIFY(task.run([] { return 3; }, [&](int v) { results.push_back(v); }));

        // First run publishes immediately (no starvation), then only latest follow-up (3) runs.
        worker.drain();
        gui.drain();
        QCOMPARE(results, (std::vector<int>{1}));
        QVERIFY(task.busy());

        worker.drain();
        gui.drain();
        QCOMPARE(results, (std::vector<int>{1, 3}));
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);
    }

    void coalesceReentrantCompletionKeepsLatest()
    {
        for (bool fail : {false, true}) {
            ManualExecutor worker;
            ManualExecutor gui;
            int changes{0};
            execution::AsyncTask task{worker, execution::TaskPolicy::Coalesce,
                                      [&] { ++changes; }, QueueTo(gui)};
            std::vector<int> ran;
            std::vector<int> delivered;
            auto complete = [&] {
                QVERIFY(task.busy());
                QVERIFY(task.run([&] { ran.push_back(3); return 3; },
                                 [&](int v) { delivered.push_back(v); }));
            };
            QVERIFY(task.run([&] {
                ran.push_back(1);
                if (fail) throw std::runtime_error("first");
            }, [&] { QVERIFY(!fail); complete(); },
               [&](std::exception_ptr) { QVERIFY(fail); complete(); }));
            QVERIFY(task.run([&] { ran.push_back(2); }, [] {}));

            worker.drain();
            gui.drain();
            QCOMPARE(changes, 1);
            worker.drain();
            gui.drain();
            QCOMPARE(worker.pending(), size_t{0});
            QCOMPARE(ran, (std::vector<int>{1, 3}));
            QCOMPARE(delivered, (std::vector<int>{3}));
            QVERIFY(!task.busy());
            QCOMPARE(changes, 2);
        }
    }

    void propagatesExceptionsAndSurvivesDestruction()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        QString error_message;

        {
            execution::AsyncTask task{worker, execution::TaskPolicy::RejectIfBusy, {}, QueueTo(gui)};
            QVERIFY(task.run(
                [] [[noreturn]] () -> int { throw std::runtime_error("boom"); },
                [](int) { QFAIL("should not succeed"); },
                [&](std::exception_ptr err) {
                    try {
                        std::rethrow_exception(err);
                    } catch (const std::exception& e) {
                        error_message = QString::fromUtf8(e.what());
                    }
                }));
            worker.drain();
            gui.drain();
            QCOMPARE(error_message, QStringLiteral("boom"));
        }

        // Destroyed task never delivers queued GUI callback.
        bool called{false};
        {
            execution::AsyncTask task{worker, execution::TaskPolicy::Coalesce, {}, QueueTo(gui)};
            QVERIFY(task.run([] { return 7; }, [&](int) { called = true; }));
            worker.drain();
        }
        gui.drain();
        QVERIFY(!called);
    }

    void realThreadPoolPostsToGuiEventLoop()
    {
        execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 1}};
        execution::Strand strand{pool};
        execution::AsyncTask task{strand, execution::TaskPolicy::RejectIfBusy};

        int delivered{0};
        bool worker_off_gui{false};
        bool on_gui{false};
        QVERIFY(task.run(
            [&] {
                worker_off_gui = !guithread::IsOnGuiThread();
                return 123;
            },
            [&](int value) {
                on_gui = guithread::IsOnGuiThread();
                delivered = value;
            }));

        QTRY_COMPARE_WITH_TIMEOUT(delivered, 123, 2000);
        QVERIFY(worker_off_gui);
        QVERIFY(on_gui);
        QVERIFY(!task.busy());
    }

    void queueAllRunsEveryWriteFifoAndTracksBusy()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::QueueAll,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        std::vector<int> ran;
        std::vector<int> delivered;
        std::vector<bool> busy_during_delivery;
        QString failure_message;

        QVERIFY(task.run(
            [&] {
                ran.push_back(1);
                return 1;
            },
            [&](int v) {
                delivered.push_back(v);
                busy_during_delivery.push_back(task.busy());
            }));
        QVERIFY(task.busy());
        QCOMPARE(busy_changes, 1);

        QVERIFY(task.run(
            [&]() -> int {
                ran.push_back(2);
                throw std::runtime_error("second failed");
            },
            [&](int) { QFAIL("throwing write must not call on_done"); },
            [&](std::exception_ptr err) {
                try {
                    std::rethrow_exception(err);
                } catch (const std::exception& e) {
                    failure_message = QString::fromUtf8(e.what());
                }
                delivered.push_back(-2);
                busy_during_delivery.push_back(task.busy());
            }));

        QVERIFY(task.run(
            [&] {
                ran.push_back(3);
                return 3;
            },
            [&](int v) {
                delivered.push_back(v);
                busy_during_delivery.push_back(task.busy());
            }));

        // All three operations are queued directly on the underlying executor.
        QCOMPARE(worker.pending(), size_t{3});
        QCOMPARE(busy_changes, 1);

        worker.drain();
        QCOMPARE(ran, (std::vector<int>{1, 2, 3}));
        QVERIFY(task.busy());

        gui.drain();
        QCOMPARE(delivered, (std::vector<int>{1, -2, 3}));
        QCOMPARE(failure_message, QStringLiteral("second failed"));
        QCOMPARE(busy_during_delivery, (std::vector<bool>{true, true, false}));
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);
    }

    void queueAllRejectionDoesNotDisturbAcceptedRuns()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::QueueAll,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        std::vector<int> delivered;
        QVERIFY(task.run([] { return 10; }, [&](int v) { delivered.push_back(v); }));
        QVERIFY(task.busy());
        QCOMPARE(busy_changes, 1);

        worker.close();
        QVERIFY(!task.run([] { return 20; }, [&](int v) { delivered.push_back(v); }));
        QVERIFY(task.busy());
        QCOMPARE(busy_changes, 1);

        worker.drain();
        gui.drain();
        QCOMPARE(delivered, (std::vector<int>{10}));
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);
    }

    void queueAllStopPreservesCommittedWorkAndDropsResultsOffGui()
    {
        struct Probe {
            std::shared_ptr<int> destroyed;
            ~Probe()
            {
                if (destroyed) ++(*destroyed);
            }
        };

        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::QueueAll,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        auto destroyed = std::make_shared<int>(0);
        int ran{0};
        int delivered{0};
        QVERIFY(task.run(
            [&] {
                ++ran;
                return Probe{destroyed};
            },
            [&](Probe) { ++delivered; }));
        QVERIFY(task.run(
            [&] {
                ++ran;
                return Probe{destroyed};
            },
            [&](Probe) { ++delivered; }));
        QCOMPARE(worker.pending(), size_t{2});

        task.stop();
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);
        QVERIFY(!task.run([&] {
            ++ran;
            return Probe{destroyed};
        }, [&](Probe) { ++delivered; }));

        worker.drain();
        QCOMPARE(ran, 2);
        // Results are destroyed on the worker thread before GUI callbacks run.
        QVERIFY(*destroyed >= 2);
        const int destroyed_after_worker = *destroyed;

        gui.drain();
        QCOMPARE(delivered, 0);
        QCOMPARE(*destroyed, destroyed_after_worker);
    }

    void queueAllCancelSuppressesInFlightCallbacksWhileAllowingNewRuns()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        int busy_changes{0};
        execution::AsyncTask task{
            worker,
            execution::TaskPolicy::QueueAll,
            [&] { ++busy_changes; },
            QueueTo(gui),
        };

        std::vector<int> ran;
        std::vector<int> delivered;
        QVERIFY(task.run([&] { ran.push_back(1); return 1; }, [&](int v) { delivered.push_back(v); }));
        QVERIFY(task.run([&] { ran.push_back(2); return 2; }, [&](int v) { delivered.push_back(v); }));
        task.cancel();
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 2);

        QVERIFY(task.run([&] { ran.push_back(3); return 3; }, [&](int v) { delivered.push_back(v); }));
        QVERIFY(task.busy());
        QCOMPARE(busy_changes, 3);

        worker.drain();
        gui.drain();
        QCOMPARE(ran, (std::vector<int>{1, 2, 3}));
        QCOMPARE(delivered, (std::vector<int>{3}));
        QVERIFY(!task.busy());
        QCOMPARE(busy_changes, 4);
    }

    void queueAllDestructionDuringCallbackIsSafe()
    {
        ManualExecutor worker;
        ManualExecutor gui;
        auto task = std::make_unique<execution::AsyncTask>(
            worker, execution::TaskPolicy::QueueAll, std::function<void()>{}, QueueTo(gui));

        std::vector<int> ran;
        std::vector<int> delivered;
        QVERIFY(task->run(
            [&] { ran.push_back(1); return 1; },
            [&](int v) {
                delivered.push_back(v);
                task.reset();
            }));
        QVERIFY(task->run(
            [&] { ran.push_back(2); return 2; },
            [&](int v) { delivered.push_back(v); }));

        worker.drain();
        gui.drain();
        QCOMPARE(ran, (std::vector<int>{1, 2}));
        QCOMPARE(delivered, (std::vector<int>{1}));
    }
};

BITCOINQML_REGISTER_QT_TEST(AsyncTaskTests)

#include "test_asynctask.moc"
