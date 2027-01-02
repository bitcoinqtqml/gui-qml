// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_ASYNCTASK_H
#define BITCOIN_QML_ASYNCTASK_H

#include <qml/executor.h>
#include <qml/guithread.h>

#include <atomic>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace execution {

enum class TaskPolicy {
    // One-shot user action (send, encrypt, backup, load): reject while busy;
    // once accepted, work() always runs to completion even after cancel/stop.
    RejectIfBusy,
    // Latest-wins query/preview (filters, fee/send preview): cancel and discard
    // any in-flight run, keeping only the latest queued input to run next.
    CancelPrevious,
    // Backend notification refresh: let the in-flight run publish so the UI
    // stays live, and coalesce bursts to at most one follow-up run.
    Coalesce,
    // Ordered persistence writes (e.g. settings): submit every accepted run
    // directly to the underlying FIFO strand without maintaining a second queue
    // in AsyncTask. Requires a serial executor (Strand) for FIFO execution and
    // completion ordering. Once accepted, work() always runs to completion even
    // after cancel/stop, while GUI callbacks are suppressed and discarded
    // results are destroyed off-GUI.
    QueueAll,
};

// GUI-thread-only async task controller.
// All coordination state lives strictly on the GUI thread (zero mutexes, zero
// per-task QObjects). Inputs and outputs cross threads by value.
class AsyncTask final
{
public:
    AsyncTask(Executor& executor,
              TaskPolicy policy,
              std::function<void()> on_busy_changed = {},
              guithread::Post post_gui = {})
        : m_executor(executor),
          m_policy(policy),
          m_on_busy_changed(std::move(on_busy_changed)),
          m_post_gui(post_gui ? std::move(post_gui) : guithread::DefaultPost()),
          m_queue_discard(policy == TaskPolicy::QueueAll ? std::make_shared<std::atomic_bool>(false) : nullptr)
    {
    }

    ~AsyncTask()
    {
        m_on_busy_changed = {};
        stop();
    }

    AsyncTask(const AsyncTask&) = delete;
    AsyncTask& operator=(const AsyncTask&) = delete;

    bool busy() const noexcept
    {
        if (m_stopped) return false;
        if (m_policy == TaskPolicy::QueueAll) return m_inflight > 0;
        return (m_running && !m_discarded) || bool(m_next);
    }
    const execution::Executor& executor() const noexcept { return m_executor; }
    TaskPolicy policy() const noexcept { return m_policy; }

    // Admission and rejection contract (all state is GUI-thread only):
    // 1. Executor rejects initial submission -> returns false (no callback).
    // 2. Busy RejectIfBusy task -> returns false (active run is untouched).
    // 3. Stopped task -> returns false (no callback).
    // 4. QueueAll submits every run directly to the executor; a rejected run
    //    returns false without disturbing earlier accepted runs.
    // 5. Accepted trailing single-flight task later rejected by executor -> calls on_failed.
    template <typename Work, typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    [[nodiscard]] bool run(Work work, Done on_done, Failed on_failed = {})
    {
        if (m_stopped) return false;
        if (m_policy == TaskPolicy::QueueAll) {
            return launchQueued(makeRun(std::move(work), std::move(on_done), std::move(on_failed)));
        }
        if (m_policy == TaskPolicy::RejectIfBusy && m_running) return false;

        auto item = makeRun(std::move(work), std::move(on_done), std::move(on_failed));
        // During completion delivery m_running is already clear, but a
        // coalesced follow-up can still be pending. Replace it in place.
        if (m_running || m_next) {
            const bool was_busy = busy();
            if (m_policy == TaskPolicy::CancelPrevious) {
                m_discarded = true;
                if (auto active = m_active.lock()) {
                    active->cancel.store(true, std::memory_order_release);
                    active->discard_result.store(true, std::memory_order_release);
                }
            }
            m_next = std::move(item);
            if (was_busy != busy()) notifyBusy();
            return true;
        }
        return launch(std::move(item), /*report_rejection=*/false, /*notify_busy=*/true);
    }

    // Cancel/discard in-flight work and drop any single-flight follow-up.
    // RejectIfBusy and QueueAll still run accepted work to completion on the
    // worker while suppressing GUI callback delivery. The task remains usable
    // for future run() calls.
    void cancel()
    {
        if (m_stopped) return;
        const bool was_busy = busy();
        if (m_policy == TaskPolicy::QueueAll) {
            m_queue_discard->store(true, std::memory_order_release);
            m_queue_discard = std::make_shared<std::atomic_bool>(false);
            m_inflight = 0;
            if (was_busy != busy()) notifyBusy();
            return;
        }
        if (m_running) {
            m_discarded = true;
            if (auto active = m_active.lock()) {
                active->discard_result.store(true, std::memory_order_release);
                if (m_policy != TaskPolicy::RejectIfBusy) {
                    active->cancel.store(true, std::memory_order_release);
                }
            }
        }
        m_next.reset();
        if (was_busy != busy()) notifyBusy();
    }

    // Permanently stop accepting work or delivering callbacks (used on teardown).
    // Accepted RejectIfBusy and QueueAll work still runs to completion on the
    // worker while results are discarded off-GUI.
    void stop()
    {
        if (m_stopped) return;
        const bool was_busy = busy();
        m_stopped = true;
        m_discarded = true;
        if (m_policy == TaskPolicy::QueueAll) {
            m_queue_discard->store(true, std::memory_order_release);
            m_inflight = 0;
        } else if (auto active = m_active.lock()) {
            active->discard_result.store(true, std::memory_order_release);
            if (m_policy != TaskPolicy::RejectIfBusy) {
                active->cancel.store(true, std::memory_order_release);
            }
        }
        m_active.reset();
        m_next.reset();
        if (was_busy != busy()) notifyBusy();
    }

private:
    struct Run {
        bool committed{false};
        bool skipped{false};
        std::atomic_bool cancel{false};
        std::atomic_bool discard_result{false};
        std::shared_ptr<std::atomic_bool> batch_discard;
        std::exception_ptr error;
        virtual ~Run() = default;
        bool isDiscarded() const noexcept
        {
            return discard_result.load(std::memory_order_acquire) ||
                (batch_discard && batch_discard->load(std::memory_order_acquire));
        }
        virtual void execute() = 0;
        virtual void deliver() = 0;
        virtual void fail(std::exception_ptr) = 0;
    };

    template <typename Work, typename Done, typename Failed>
    std::shared_ptr<Run> makeRun(Work work, Done on_done, Failed on_failed) const
    {
        constexpr bool takes_cancel = std::is_invocable_v<Work&, const std::atomic_bool&>;
        using Result = typename std::conditional_t<
            takes_cancel,
            std::invoke_result<Work&, const std::atomic_bool&>,
            std::invoke_result<Work&>>::type;
        using Stored = std::conditional_t<std::is_void_v<Result>, std::monostate, Result>;

        struct Concrete final : Run {
            std::optional<std::decay_t<Work>> work;
            std::decay_t<Done> done;
            std::decay_t<Failed> failed;
            std::optional<Stored> value;

            Concrete(Work w, Done d, Failed f, bool is_committed, std::shared_ptr<std::atomic_bool> shared_discard)
                : work(std::move(w)), done(std::move(d)), failed(std::move(f))
            {
                committed = is_committed;
                batch_discard = std::move(shared_discard);
            }

            void execute() override
            {
                if (!committed && cancel.load(std::memory_order_acquire)) {
                    skipped = true;
                    work.reset();
                    return;
                }
                try {
                    if constexpr (std::is_void_v<Result>) {
                        if constexpr (takes_cancel) (*work)(cancel);
                        else (*work)();
                        value.emplace();
                    } else if constexpr (takes_cancel) {
                        value.emplace((*work)(cancel));
                    } else {
                        value.emplace((*work)());
                    }
                } catch (...) {
                    error = std::current_exception();
                }
                work.reset();
                // Destroy discarded results on the worker thread so heavy or
                // Core-owning values (e.g. unique_ptr<interfaces::Wallet>) are
                // never torn down on the GUI thread during cancel/shutdown.
                if (isDiscarded()) {
                    value.reset();
                    error = nullptr;
                }
            }

            void deliver() override
            {
                if (error) {
                    fail(error);
                } else if constexpr (std::is_void_v<Result>) {
                    if constexpr (requires(const Done& f) { static_cast<bool>(f); }) {
                        if (done) done();
                    } else {
                        done();
                    }
                } else if (value) {
                    if constexpr (requires(const Done& f) { static_cast<bool>(f); }) {
                        if (done) done(std::move(*value));
                    } else {
                        done(std::move(*value));
                    }
                }
            }

            void fail(std::exception_ptr err) override
            {
                if constexpr (requires(const Failed& f) { static_cast<bool>(f); }) {
                    if (failed) failed(std::move(err));
                } else {
                    failed(std::move(err));
                }
            }
        };

        const bool is_committed = m_policy == TaskPolicy::RejectIfBusy || m_policy == TaskPolicy::QueueAll;
        return std::make_shared<Concrete>(
            std::move(work), std::move(on_done), std::move(on_failed),
            is_committed, m_queue_discard);
    }

    void notifyBusy()
    {
        if (m_on_busy_changed) m_on_busy_changed();
    }

    bool launch(std::shared_ptr<Run> item, bool report_rejection, bool notify_busy)
    {
        const bool was_busy = busy();
        m_running = true;
        m_active = item;
        m_discarded = false;

        const std::weak_ptr<int> alive = m_alive;
        auto post_gui = m_post_gui;
        const bool accepted = m_executor.post([this, alive, item, post_gui = std::move(post_gui)]() mutable {
            item->execute();
            post_gui([this, alive, item = std::move(item)]() mutable {
                if (alive.expired()) return;
                onFinished(std::move(item));
            });
        });

        if (!accepted) {
            m_running = false;
            m_active.reset();
            m_discarded = false;
            if (report_rejection && !m_stopped) {
                item->fail(std::make_exception_ptr(std::runtime_error("Executor closed")));
            }
        }
        if (notify_busy && !alive.expired() && was_busy != busy()) notifyBusy();
        return accepted;
    }

    void onFinished(std::shared_ptr<Run> item)
    {
        if (m_stopped || !m_running || m_active.lock() != item) return;
        const std::weak_ptr<int> alive = m_alive;
        const bool was_busy = busy();
        const bool should_deliver = !item->skipped && !m_discarded;

        m_running = false;
        m_active.reset();
        m_discarded = false;

        if (should_deliver) {
            item->deliver();
            if (alive.expired()) return;
        }
        item.reset();

        if (!m_stopped && !m_running && m_next) {
            auto next = std::move(m_next);
            launch(std::move(next), /*report_rejection=*/true, /*notify_busy=*/false);
            if (alive.expired()) return;
        }
        if (was_busy != busy()) notifyBusy();
    }

    bool launchQueued(std::shared_ptr<Run> item)
    {
        const bool was_busy = busy();
        ++m_inflight;

        const std::weak_ptr<int> alive = m_alive;
        auto post_gui = m_post_gui;
        const bool accepted = m_executor.post([this, alive, item, post_gui = std::move(post_gui)]() mutable {
            item->execute();
            post_gui([this, alive, item = std::move(item)]() mutable {
                if (alive.expired()) return;
                onQueuedFinished(std::move(item));
            });
        });

        if (!accepted) {
            --m_inflight;
            return false;
        }
        if (!alive.expired() && was_busy != busy()) notifyBusy();
        return true;
    }

    void onQueuedFinished(std::shared_ptr<Run> item)
    {
        const bool was_busy = busy();
        const std::weak_ptr<int> alive = m_alive;
        const bool discarded = m_stopped || item->isDiscarded();
        if (!discarded && m_inflight > 0) {
            --m_inflight;
        }

        if (!discarded) {
            item->deliver();
            if (alive.expired()) return;
        }
        item.reset();

        if (was_busy != busy()) notifyBusy();
    }

    Executor& m_executor;
    const TaskPolicy m_policy;
    std::function<void()> m_on_busy_changed;
    guithread::Post m_post_gui;
    std::shared_ptr<int> m_alive{std::make_shared<int>(0)};
    std::shared_ptr<std::atomic_bool> m_queue_discard;
    std::weak_ptr<Run> m_active;
    std::shared_ptr<Run> m_next;
    size_t m_inflight{0};
    bool m_running{false};
    bool m_discarded{false};
    bool m_stopped{false};
};

} // namespace execution

#endif // BITCOIN_QML_ASYNCTASK_H
