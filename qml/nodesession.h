// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_NODESESSION_H
#define BITCOIN_QML_NODESESSION_H

#include <interfaces/node.h>
#include <qml/asynctask.h>
#include <qml/executor.h>
#include <qml/strand.h>

#include <QObject>
#include <QString>

#include <atomic>
#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

class PreferencesStore;
class WalletSession;

namespace interfaces {
class Handler;
} // namespace interfaces

// GUI-thread QObject gateway for interfaces::Node calls from QML models.
// Worker tasks capture a private std::shared_ptr<State> so releasing the last
// worker reference never destroys this QObject. The session owns the fixed
// domain strands (normal, console, wallet lifecycle and signer) and exposes
// them as Executor& so only NodeSession closes them.
class NodeSession final : public QObject
{
    Q_OBJECT

public:
    struct BlockTipEvent {
        SynchronizationState state{};
        interfaces::BlockTip tip{};
        double progress{0.0};
    };

    struct HeaderTipEvent {
        interfaces::BlockTip tip{};
        bool presync{false};
    };

    struct NotificationBatch {
        std::optional<BlockTipEvent> block;
        std::optional<HeaderTipEvent> header;
        std::optional<int> peers;
        std::optional<bool> network_active;
        bool warnings{false};
        bool bans{false};

        bool hasAny() const noexcept
        {
            return block || header || peers || network_active || warnings || bans;
        }
    };

    NodeSession(execution::Executor& pool, interfaces::Node& node, QObject* parent = nullptr);
    ~NodeSession() override;

    NodeSession(const NodeSession&) = delete;
    NodeSession& operator=(const NodeSession&) = delete;

    // Schedule work on the serialized normal node strand.
    [[nodiscard]] bool post(std::function<void(interfaces::Node&)> work);

    // Schedule work on the serialized wallet lifecycle strand.
    [[nodiscard]] bool postWalletLifecycle(std::function<void(interfaces::Node&)> work);

    // Schedule work on PreferencesStore's FIFO strand while tracking completion
    // in this session's close barrier. Rejects new submissions once closing.
    [[nodiscard]] bool postOnPreferences(PreferencesStore& preferences, std::function<void(interfaces::Node&)> work);

    // Run an AsyncTask bound to PreferencesStore's FIFO strand with tracked
    // off-GUI interfaces::Node& access. Rejects tasks bound to any other
    // executor and rejects submissions once this session begins closing.
    template <typename Work, typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    [[nodiscard]] bool runOnPreferences(PreferencesStore& preferences,
                                        execution::AsyncTask& task,
                                        Work work,
                                        Done on_done,
                                        Failed on_failed = {})
    {
        if (!isPreferencesExecutor(preferences, task.executor())) return false;
        auto inflight = acquireExternalInflight();
        if (!inflight) return false;
        auto state = m_state;
        return task.run(
            [state = std::move(state), inflight = std::move(inflight), work = std::move(work)](
                const std::atomic_bool& cancelled) mutable {
                const auto release = std::move(inflight);
                if constexpr (std::invocable<Work&, interfaces::Node&, const std::atomic_bool&>) {
                    return work(state->m_node, cancelled);
                } else {
                    return work(state->m_node);
                }
            },
            std::move(on_done),
            std::move(on_failed));
    }

    // True iff `executor` is one of this session's owned domain executors.
    bool ownsExecutor(const execution::Executor& executor) const noexcept;

    // Run a single-flight AsyncTask bound to one of this session's executors
    // with off-GUI interfaces::Node& access. Rejects unowned executors and
    // rejects submissions after the owning domain or session has begun closing.
    template <typename Work, typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    [[nodiscard]] bool run(execution::AsyncTask& task, Work work, Done on_done, Failed on_failed = {})
    {
        if (!canSubmitOn(task.executor())) return false;
        auto state = m_state;
        return task.run(
            [state = std::move(state), work = std::move(work)](const std::atomic_bool& cancelled) mutable {
                if constexpr (std::invocable<Work&, interfaces::Node&, const std::atomic_bool&>) {
                    return work(state->m_node, cancelled);
                } else {
                    return work(state->m_node);
                }
            },
            std::move(on_done),
            std::move(on_failed));
    }

    // Lazily register Core node notification handlers on the normal strand.
    // Idempotent. Disconnected off-GUI during close().
    void startNodeNotifications();

    // Atomically drain any coalesced notifications queued for GUI delivery.
    NotificationBatch flushNotifications();

    uint64_t statusGeneration() const;
    uint64_t networkGeneration() const;
    std::function<uint64_t()> networkGenerationReader() const;
    std::optional<int> lastPeerTotal() const;

    // Synchronous runtime UI callbacks invoked by Core notification handlers.
    void setMessageBoxHandler(std::function<void(const QString&, unsigned int)> handler);
    void setQuestionHandler(std::function<bool(const QString&, unsigned int)> handler);
    void clearDialogHandlers();

    // Wallet loader subscription owned by this session so Shutdown Sweep 1/2
    // can disconnect it off-GUI even if wallet lifecycle work is blocked.
    bool installWalletLoadHandler(std::unique_ptr<interfaces::Handler> handler);
    void disconnectWalletLoadHandler();

    // Close the wallet lifecycle strand before waiting for open wallets so
    // late wallet creation/load work is rejected while accepted jobs finish.
    void closeWalletLifecycle(std::function<void()> on_drained = {});

    // Disconnect handlers, reject new submissions, close all session-owned
    // strands, wait for tracked PreferencesStore node work, and signal closed()
    // (and invoke on_closed) on the GUI thread once everything has drained.
    void close(std::function<void()> on_closed = {});

    bool isClosing() const noexcept;
    bool isWalletLifecycleClosing() const noexcept;

    execution::Executor& pool() noexcept;
    execution::Executor& normalExecutor() noexcept;
    execution::Executor& strand() noexcept { return normalExecutor(); }
    execution::Executor& consoleExecutor() noexcept;
    execution::Executor& walletLifecycleExecutor() noexcept;
    execution::Executor& signerExecutor() noexcept;

Q_SIGNALS:
    void notificationsReceived(const NodeSession::NotificationBatch& batch);
    void bannedListChanged();
    void closed();

private:
    friend class WalletSession;

    struct State : std::enable_shared_from_this<State> {
        State(execution::Executor& pool_in, interfaces::Node& node_in, NodeSession* owner);

        bool canSubmitOn(const execution::Executor& executor) const noexcept;
        bool ownsExecutor(const execution::Executor& executor) const noexcept;
        void registerHandlersOnNormalStrand();
        void scheduleNotificationsDelivery();
        NotificationBatch takeNotifications();
        bool installWalletLoadHandler(std::unique_ptr<interfaces::Handler> handler);
        void disconnectWalletLoadHandler();
        void closeWalletLifecycle(std::function<void()> on_drained);
        void close(std::function<void()> on_closed);
        void detachReceiver();

        execution::Executor& pool;
        interfaces::Node& m_node;
        execution::Strand normal_strand;
        execution::Strand console_strand;
        execution::Strand wallet_lifecycle_strand;
        execution::Strand signer_strand;

        std::atomic_bool closing{false};
        std::atomic_bool wallet_lifecycle_closing{false};
        std::atomic_bool notifications_started{false};

        // Owned and mutated exclusively on normal_strand.
        std::vector<std::unique_ptr<interfaces::Handler>> handlers;

        std::mutex wallet_handler_mutex;
        std::unique_ptr<interfaces::Handler> load_wallet_handler;

        std::mutex notifications_mutex;
        bool delivery_pending{false};
        NotificationBatch pending;
        std::optional<int> last_peer_total;
        uint64_t status_generation{0};
        uint64_t network_generation{0};

        std::mutex dialog_mutex;
        std::function<void(const QString&, unsigned int)> message_box_handler;
        std::function<bool(const QString&, unsigned int)> question_handler;

        std::mutex external_mutex;
        size_t external_inflight{0};
        std::vector<std::function<void()>> external_drain_waiters;

        std::mutex receiver_mutex;
        NodeSession* receiver{nullptr};
        bool closed_emitted{false};
        bool close_initiated{false};
    };

    bool canSubmitOn(const execution::Executor& executor) const noexcept;
    bool isPreferencesExecutor(const PreferencesStore& preferences, const execution::Executor& executor) const noexcept;
    std::shared_ptr<void> acquireExternalInflight();
    void deliverNotifications();
    std::shared_ptr<State> state() const noexcept { return m_state; }

    std::shared_ptr<State> m_state;
};

Q_DECLARE_METATYPE(NodeSession::NotificationBatch)

#endif // BITCOIN_QML_NODESESSION_H
