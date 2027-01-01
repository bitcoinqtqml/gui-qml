// Copyright (c) 2014-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/initexecutor.h>

#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <qml/guithread.h>
#include <util/exception.h>

#include <QPointer>
#include <QString>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <utility>

using namespace std::chrono_literals;

namespace {
constexpr auto SHUTDOWN_POLL_INTERVAL{200ms};
} // namespace

struct QmlInitExecutor::WorkerState {
    SubscriptionFactory pending_subscription_factory;
    std::unique_ptr<interfaces::Handler> subscription;
    std::atomic_bool stopping{false};
    bool initialization_threw{false};

    explicit WorkerState(SubscriptionFactory subscribe) : pending_subscription_factory(std::move(subscribe)) {}
    void retireSubscription()
    {
        subscription.reset();
        pending_subscription_factory = {};
    }
};

QmlInitExecutor::QmlInitExecutor(NodeSession& session, interfaces::Node& node, SubscriptionFactory subscribe)
    : QObject(),
      m_session(session),
      m_node(node),
      m_worker_state(std::make_shared<WorkerState>(std::move(subscribe))),
      m_lifecycle_strand(session.pool()),
      m_init_task(m_lifecycle_strand, execution::SingleFlightPolicy::RejectIfBusy),
      m_shutdown_task(m_lifecycle_strand, execution::SingleFlightPolicy::RejectIfBusy),
      m_interrupt_task(session.pool(), execution::SingleFlightPolicy::RejectIfBusy)
{
    m_shutdown_poll_timer.setInterval(SHUTDOWN_POLL_INTERVAL);
    connect(&m_shutdown_poll_timer, &QTimer::timeout, this, &QmlInitExecutor::pollShutdownRequested);
}

QmlInitExecutor::~QmlInitExecutor()
{
    stopShutdownPolling();
    m_worker_state->stopping = true;
    m_init_task.stop();
    m_shutdown_task.stop();
    m_interrupt_task.stop();
    m_lifecycle_strand.post([state = std::move(m_worker_state)] { state->retireSubscription(); });
    m_lifecycle_strand.close();
}

void QmlInitExecutor::startShutdownPolling()
{
    if (m_shutdown_requested || m_interrupt_requested || m_runaway_exception) return;
    if (!m_shutdown_poll_timer.isActive()) {
        m_shutdown_poll_timer.start();
    }
}

void QmlInitExecutor::stopShutdownPolling()
{
    m_shutdown_poll_timer.stop();
}

void QmlInitExecutor::pollShutdownRequested()
{
    if (m_shutdown_requested || m_interrupt_requested || m_runaway_exception) {
        stopShutdownPolling();
        return;
    }
    // Temporary exception for the pinned in-process backend (Core 0956e86333):
    // interfaces::Node::shutdownRequested() reads a single atomic flag without
    // locking or IPC. Recheck this call path on every Core submodule update, and
    // replace the timer once Core exposes a shutdown notification. See
    // doc/architecture.md.
    if (m_node.shutdownRequested()) {
        stopShutdownPolling();
        Q_EMIT backendShutdownRequested();
    }
}

void QmlInitExecutor::handleRunawayException(std::exception_ptr error)
{
    stopShutdownPolling();
    m_runaway_exception = true;
    QString message{tr("Unknown exception")};
    try {
        std::rethrow_exception(error);
    } catch (const std::exception& e) {
        PrintExceptionContinue(&e, "Runaway exception");
        message = QString::fromUtf8(e.what());
    } catch (...) {
        PrintExceptionContinue(nullptr, "Runaway exception");
    }
    Q_EMIT runawayException(message);
}

void QmlInitExecutor::initialize()
{
    if (m_initialize_requested || m_shutdown_requested || m_runaway_exception) return;
    m_initialize_requested = true;
    struct Result {
        bool success{false};
        interfaces::BlockAndHeaderTipInfo tip{};
        bool initial_block_download{false};
        bool shutdown_requested{false};
    };
    if (!m_init_task.run(
        [node = &m_node, state = m_worker_state](const std::atomic_bool&) {
            try {
                Result result{};
                result.success = node->appInitMain(&result.tip);
                if (result.success && state->pending_subscription_factory && !state->stopping && !node->shutdownRequested()) {
                    auto subscribe_once{std::exchange(state->pending_subscription_factory, {})};
                    state->subscription = subscribe_once();
                }
                result.initial_block_download = result.success && node->isInitialBlockDownload();
                result.shutdown_requested = node->shutdownRequested();
                return result;
            } catch (...) {
                // Shutdown may already be queued behind this task before the GUI
                // receives runawayException. Never clean up a fatally failed node.
                state->initialization_threw = true;
                throw;
            }
        },
        [this](Result result) {
            if (!m_runaway_exception) {
                Q_EMIT initializeResult(result.success, result.tip, result.initial_block_download, result.shutdown_requested);
            }
        },
        [this](std::exception_ptr error) { handleRunawayException(error); })) {
        if (!m_runaway_exception) {
            Q_EMIT initializeResult(false, {}, false, m_worker_state->stopping);
        }
    }
}

void QmlInitExecutor::interrupt()
{
    if (m_interrupt_requested || m_runaway_exception) return;
    stopShutdownPolling();
    m_interrupt_requested = true;
    m_worker_state->stopping = true;
    if (!m_interrupt_task.run(
        [node = &m_node](const std::atomic_bool&) {
            node->startShutdown();
        },
        [this] {
            if (!m_runaway_exception) Q_EMIT interruptResult();
            finishShutdown();
        },
        [this](std::exception_ptr error) {
            handleRunawayException(error);
        })) {
        handleRunawayException(std::make_exception_ptr(std::runtime_error{"Failed to schedule node interrupt"}));
    }
}

void QmlInitExecutor::shutdown()
{
    if (m_shutdown_requested || m_runaway_exception) return;
    stopShutdownPolling();
    m_shutdown_requested = true;
    m_worker_state->stopping = true;
    m_session.close([guard = QPointer<QmlInitExecutor>{this}] {
        guithread::PostToGui([guard] {
            if (guard && !guard->m_runaway_exception) guard->shutdownAfterDrain();
        });
    });
}

void QmlInitExecutor::shutdownAfterDrain()
{
    // Direct lifecycle access is intentional: m_session is already closed and
    // rejects ordinary model submissions before appShutdown() runs.
    if (!m_shutdown_task.run(
        [node = &m_node, state = m_worker_state](const std::atomic_bool&) {
            if (state->initialization_threw) return false;
            state->retireSubscription();
            node->appShutdown();
            return true;
        },
        [this](bool completed) {
            if (!completed) return;
            m_app_shutdown_complete = true;
            finishShutdown();
        },
        [this](std::exception_ptr error) { handleRunawayException(error); })) {
        handleRunawayException(std::make_exception_ptr(std::runtime_error{"Failed to schedule node shutdown"}));
    }
}

void QmlInitExecutor::finishShutdown()
{
    if (m_runaway_exception || !m_app_shutdown_complete || m_shutdown_result_emitted) return;
    if (m_interrupt_task.busy()) return;
    m_shutdown_result_emitted = true;
    Q_EMIT shutdownResult();
}
