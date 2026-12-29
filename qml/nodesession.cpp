// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/nodesession.h>

#include <interfaces/handler.h>
#include <qml/guithread.h>
#include <qml/models/preferencesstore.h>
#include <univalue.h>

#include <QMetaObject>
#include <QScopeGuard>

#include <utility>

NodeSession::State::State(execution::Executor& pool_in, interfaces::Node& node_in, NodeSession* owner)
    : pool(pool_in),
      m_node(node_in),
      normal_strand(pool_in),
      console_strand(pool_in),
      wallet_lifecycle_strand(pool_in),
      signer_strand(pool_in),
      stop_strand(pool_in),
      receiver(owner)
{
}

bool NodeSession::State::ownsExecutor(const execution::Executor& executor) const noexcept
{
    return &executor == &normal_strand ||
           &executor == &console_strand ||
           &executor == &wallet_lifecycle_strand ||
           &executor == &signer_strand;
}

bool NodeSession::State::canSubmitOn(const execution::Executor& executor) const noexcept
{
    if (!ownsExecutor(executor)) return false;
    if (closing.load(std::memory_order_acquire)) return false;
    if (&executor == &wallet_lifecycle_strand &&
        wallet_lifecycle_closing.load(std::memory_order_acquire)) {
        return false;
    }
    return true;
}

void NodeSession::State::scheduleNotificationsDelivery()
{
    // Called with notifications_mutex held.
    if (delivery_pending) return;
    NodeSession* target{nullptr};
    {
        std::lock_guard lock{receiver_mutex};
        target = receiver;
    }
    if (!target) return;
    delivery_pending = true;
    auto self = shared_from_this();
    QMetaObject::invokeMethod(target, [self] {
        NodeSession* gui_target{nullptr};
        {
            std::lock_guard lock{self->receiver_mutex};
            gui_target = self->receiver;
        }
        if (gui_target) {
            gui_target->deliverNotifications();
        } else {
            std::lock_guard lock{self->notifications_mutex};
            self->delivery_pending = false;
        }
    }, Qt::QueuedConnection);
}

NodeSession::NotificationBatch NodeSession::State::takeNotifications()
{
    std::lock_guard lock{notifications_mutex};
    delivery_pending = false;
    return std::exchange(pending, {});
}

void NodeSession::State::registerHandlersOnNormalStrand()
{
    auto self = shared_from_this();
    normal_strand.post([self] {
        if (self->closing.load(std::memory_order_acquire)) return;
        interfaces::Node& node = self->m_node;
        const std::weak_ptr<State> weak = self;
        self->handlers.push_back(node.handleNotifyBlockTip(
            [weak](SynchronizationState sync, interfaces::BlockTip tip, double progress) {
                auto state = weak.lock();
                if (!state) return;
                std::lock_guard lock{state->notifications_mutex};
                state->pending.block = BlockTipEvent{sync, std::move(tip), progress};
                state->scheduleNotificationsDelivery();
            }));
        self->handlers.push_back(node.handleNotifyHeaderTip(
            [weak](SynchronizationState, interfaces::BlockTip tip, bool presync) {
                auto state = weak.lock();
                if (!state) return;
                std::lock_guard lock{state->notifications_mutex};
                state->pending.header = HeaderTipEvent{std::move(tip), presync};
                state->scheduleNotificationsDelivery();
            }));
        self->handlers.push_back(node.handleNotifyNumConnectionsChanged(
            [weak](int total) {
                auto state = weak.lock();
                if (!state) return;
                std::lock_guard lock{state->notifications_mutex};
                state->pending.peers = total;
                state->last_peer_total = total;
                ++state->status_generation;
                state->scheduleNotificationsDelivery();
            }));
        self->handlers.push_back(node.handleNotifyNetworkActiveChanged(
            [weak](bool active) {
                auto state = weak.lock();
                if (!state) return;
                std::lock_guard lock{state->notifications_mutex};
                state->pending.network_active = active;
                ++state->network_generation;
                ++state->status_generation;
                state->scheduleNotificationsDelivery();
            }));
        self->handlers.push_back(node.handleNotifyAlertChanged([weak] {
            auto state = weak.lock();
            if (!state) return;
            std::lock_guard lock{state->notifications_mutex};
            state->pending.warnings = true;
            ++state->status_generation;
            state->scheduleNotificationsDelivery();
        }));
        self->handlers.push_back(node.handleMessageBox(
            [weak](const bilingual_str& message, unsigned int style) {
                auto state = weak.lock();
                if (!state) return;
                std::function<void(const QString&, unsigned int)> cb;
                {
                    std::lock_guard lock{state->dialog_mutex};
                    cb = state->message_box_handler;
                }
                if (cb) cb(QString::fromStdString(message.translated), style);
            }));
        self->handlers.push_back(node.handleQuestion(
            [weak](const bilingual_str& message, [[maybe_unused]] const std::string& non_interactive_message, unsigned int style) {
                auto state = weak.lock();
                if (!state) return false;
                std::function<bool(const QString&, unsigned int)> cb;
                {
                    std::lock_guard lock{state->dialog_mutex};
                    cb = state->question_handler;
                }
                return cb ? cb(QString::fromStdString(message.translated), style) : false;
            }));
        self->handlers.push_back(node.handleBannedListChanged([weak] {
            auto state = weak.lock();
            if (!state) return;
            std::lock_guard lock{state->notifications_mutex};
            state->pending.bans = true;
            state->scheduleNotificationsDelivery();
        }));
    });
}

bool NodeSession::State::installWalletLoadHandler(std::unique_ptr<interfaces::Handler> handler)
{
    const auto still_open = [this] {
        return !wallet_lifecycle_closing.load(std::memory_order_acquire) &&
               !closing.load(std::memory_order_acquire);
    };
    if (!handler) return still_open();
    {
        std::lock_guard lock{wallet_handler_mutex};
        if (still_open()) {
            if (load_wallet_handler) {
                auto old = std::exchange(load_wallet_handler, std::move(handler));
                // Release old handler outside mutex below.
                handler = std::move(old);
            } else {
                load_wallet_handler = std::move(handler);
                return true;
            }
        }
    }
    if (handler) handler->disconnect();
    return still_open();
}

void NodeSession::State::disconnectWalletLoadHandler()
{
    std::unique_ptr<interfaces::Handler> handler;
    {
        std::lock_guard lock{wallet_handler_mutex};
        handler = std::move(load_wallet_handler);
    }
    if (handler) {
        handler->disconnect();
    }
}

void NodeSession::State::closeWalletLifecycle(std::function<void()> on_drained)
{
    wallet_lifecycle_closing.store(true, std::memory_order_release);
    wallet_lifecycle_strand.close();
    if (on_drained) {
        wallet_lifecycle_strand.whenDrained(std::move(on_drained));
    }
}

void NodeSession::State::close(std::function<void()> on_closed)
{
    bool first_close{false};
    bool has_receiver{false};
    {
        std::lock_guard lock{receiver_mutex};
        has_receiver = receiver != nullptr;
        if (!close_initiated) {
            close_initiated = true;
            first_close = true;
        }
    }

    if (first_close) {
        closing.store(true, std::memory_order_release);
        wallet_lifecycle_closing.store(true, std::memory_order_release);
        auto self = shared_from_this();
        normal_strand.post([self] {
            for (const auto& h : self->handlers) {
                if (h) h->disconnect();
            }
            self->handlers.clear();
            self->disconnectWalletLoadHandler();
        });
        normal_strand.close();
        console_strand.close();
        wallet_lifecycle_strand.close();
        signer_strand.close();
        stop_strand.close();
    }

    if (!has_receiver && !on_closed) return;

    auto self = shared_from_this();
    auto callback = std::make_shared<std::function<void()>>(std::move(on_closed));
    auto remaining = std::make_shared<std::atomic<int>>(6);
    auto step_drained = [self, remaining, callback] {
        if (remaining->fetch_sub(1, std::memory_order_acq_rel) != 1) return;
        guithread::PostToGui([self, callback] {
            NodeSession* target{nullptr};
            bool emit_closed{false};
            {
                std::lock_guard lock{self->receiver_mutex};
                target = self->receiver;
                if (target && !self->closed_emitted) {
                    self->closed_emitted = true;
                    emit_closed = true;
                }
            }
            if (emit_closed) {
                Q_EMIT target->closed();
            }
            if (*callback) {
                auto fn = std::exchange(*callback, {});
                fn();
            }
        });
    };

    normal_strand.whenDrained(step_drained);
    console_strand.whenDrained(step_drained);
    wallet_lifecycle_strand.whenDrained(step_drained);
    signer_strand.whenDrained(step_drained);
    stop_strand.whenDrained(step_drained);

    bool external_idle{false};
    {
        std::lock_guard lock{external_mutex};
        if (external_inflight == 0) {
            external_idle = true;
        } else {
            external_drain_waiters.emplace_back(step_drained);
        }
    }
    if (external_idle) {
        step_drained();
    }
}

void NodeSession::State::detachReceiver()
{
    {
        std::lock_guard lock{dialog_mutex};
        message_box_handler = {};
        question_handler = {};
    }
    std::lock_guard lock{receiver_mutex};
    receiver = nullptr;
}

NodeSession::NodeSession(execution::Executor& pool, interfaces::Node& node, QObject* parent)
    : QObject(parent),
      m_state(std::make_shared<State>(pool, node, this))
{
}

NodeSession::~NodeSession()
{
    m_state->detachReceiver();
    m_state->close({});
}

bool NodeSession::post(std::function<void(interfaces::Node&)> work)
{
    if (!work || m_state->closing.load(std::memory_order_acquire)) return false;
    auto state = m_state;
    return state->normal_strand.post([state, work = std::move(work)] { work(state->m_node); });
}

bool NodeSession::postWalletLifecycle(std::function<void(interfaces::Node&)> work)
{
    if (!work || m_state->closing.load(std::memory_order_acquire) ||
        m_state->wallet_lifecycle_closing.load(std::memory_order_acquire)) {
        return false;
    }
    auto state = m_state;
    return state->wallet_lifecycle_strand.post([state, work = std::move(work)] { work(state->m_node); });
}

bool NodeSession::postOnPreferences(PreferencesStore& preferences, std::function<void(interfaces::Node&)> work)
{
    if (!work) return false;
    auto state = m_state;
    {
        std::lock_guard lock{state->external_mutex};
        if (state->closing.load(std::memory_order_acquire)) return false;
        ++state->external_inflight;
    }
    const bool posted = preferences.strand().post([state, work = std::move(work)]() mutable {
        const auto release = qScopeGuard([state] {
            std::vector<std::function<void()>> waiters;
            {
                std::lock_guard lock{state->external_mutex};
                if (--state->external_inflight == 0 && state->closing.load(std::memory_order_acquire)) {
                    waiters.swap(state->external_drain_waiters);
                }
            }
            for (const auto& waiter : waiters) {
                waiter();
            }
        });
        work(state->m_node);
    });
    if (!posted) {
        std::vector<std::function<void()>> waiters;
        {
            std::lock_guard lock{state->external_mutex};
            if (--state->external_inflight == 0 && state->closing.load(std::memory_order_acquire)) {
                waiters.swap(state->external_drain_waiters);
            }
        }
        for (const auto& waiter : waiters) {
            waiter();
        }
    }
    return posted;
}

bool NodeSession::requestRpcStop()
{
    if (m_state->closing.load(std::memory_order_acquire)) return false;
    auto state = m_state;
    return state->stop_strand.post([state] {
        try {
            state->m_node.executeRpc("stop", UniValue{UniValue::VARR}, "");
        } catch (...) {
            // Preserve the console's best-effort behavior during shutdown.
        }
    });
}

bool NodeSession::ownsExecutor(const execution::Executor& executor) const noexcept
{
    return m_state->ownsExecutor(executor);
}

bool NodeSession::canSubmitOn(const execution::Executor& executor) const noexcept
{
    return m_state->canSubmitOn(executor);
}

void NodeSession::startNodeNotifications()
{
    if (m_state->closing.load(std::memory_order_acquire)) return;
    if (!m_state->notifications_started.exchange(true, std::memory_order_acq_rel)) {
        m_state->registerHandlersOnNormalStrand();
    }
}

NodeSession::NotificationBatch NodeSession::flushNotifications()
{
    return m_state->takeNotifications();
}

void NodeSession::deliverNotifications()
{
    if (m_state->closing.load(std::memory_order_acquire)) return;
    NotificationBatch batch = m_state->takeNotifications();
    if (!batch.hasAny()) return;
    Q_EMIT notificationsReceived(batch);
    if (batch.bans) Q_EMIT bannedListChanged();
}

uint64_t NodeSession::statusGeneration() const
{
    std::lock_guard lock{m_state->notifications_mutex};
    return m_state->status_generation;
}

uint64_t NodeSession::networkGeneration() const
{
    std::lock_guard lock{m_state->notifications_mutex};
    return m_state->network_generation;
}

std::function<uint64_t()> NodeSession::networkGenerationReader() const
{
    auto state = m_state;
    return [state] {
        std::lock_guard lock{state->notifications_mutex};
        return state->network_generation;
    };
}

std::optional<int> NodeSession::lastPeerTotal() const
{
    std::lock_guard lock{m_state->notifications_mutex};
    return m_state->last_peer_total;
}

void NodeSession::setMessageBoxHandler(std::function<void(const QString&, unsigned int)> handler)
{
    std::lock_guard lock{m_state->dialog_mutex};
    m_state->message_box_handler = std::move(handler);
}

void NodeSession::setQuestionHandler(std::function<bool(const QString&, unsigned int)> handler)
{
    std::lock_guard lock{m_state->dialog_mutex};
    m_state->question_handler = std::move(handler);
}

void NodeSession::clearDialogHandlers()
{
    std::lock_guard lock{m_state->dialog_mutex};
    m_state->message_box_handler = {};
    m_state->question_handler = {};
}

bool NodeSession::installWalletLoadHandler(std::unique_ptr<interfaces::Handler> handler)
{
    return m_state->installWalletLoadHandler(std::move(handler));
}

void NodeSession::disconnectWalletLoadHandler()
{
    m_state->disconnectWalletLoadHandler();
}

void NodeSession::closeWalletLifecycle(std::function<void()> on_drained)
{
    m_state->closeWalletLifecycle(std::move(on_drained));
}

void NodeSession::close(std::function<void()> on_closed)
{
    m_state->close(std::move(on_closed));
}

bool NodeSession::isClosing() const noexcept
{
    return m_state->closing.load(std::memory_order_acquire);
}

bool NodeSession::isWalletLifecycleClosing() const noexcept
{
    return m_state->wallet_lifecycle_closing.load(std::memory_order_acquire);
}

execution::Executor& NodeSession::pool() noexcept
{
    return m_state->pool;
}

execution::Executor& NodeSession::normalExecutor() noexcept
{
    return m_state->normal_strand;
}

execution::Executor& NodeSession::consoleExecutor() noexcept
{
    return m_state->console_strand;
}

execution::Executor& NodeSession::walletLifecycleExecutor() noexcept
{
    return m_state->wallet_lifecycle_strand;
}

execution::Executor& NodeSession::signerExecutor() noexcept
{
    return m_state->signer_strand;
}
