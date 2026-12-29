// Copyright (c) 2014-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_INITEXECUTOR_H
#define BITCOIN_QML_INITEXECUTOR_H

#include <interfaces/node.h>
#include <qml/asynctask.h>
#include <qml/nodesession.h>

#include <exception>
#include <functional>
#include <memory>

#include <QObject>
#include <QTimer>

QT_BEGIN_NAMESPACE
class QString;
QT_END_NAMESPACE

namespace interfaces {
class Handler;
}

/** Runs app initialization and shutdown work off the GUI thread. */
class QmlInitExecutor : public QObject
{
    Q_OBJECT
public:
    using SubscriptionFactory = std::function<std::unique_ptr<interfaces::Handler>()>;

    explicit QmlInitExecutor(NodeSession& session, interfaces::Node& node, SubscriptionFactory subscribe = {});
    ~QmlInitExecutor() override;

    // Temporary in-process backend exception: polls node.shutdownRequested()
    // every 200 ms on the GUI thread. See doc/architecture.md.
    void startShutdownPolling();
    void stopShutdownPolling();

public Q_SLOTS: // NOLINT(readability-redundant-access-specifiers)
    void initialize();
    void interrupt();
    void shutdown();

Q_SIGNALS:
    void initializeResult(bool success, interfaces::BlockAndHeaderTipInfo tip_info,
                          bool initial_block_download, bool shutdown_requested);
    void backendShutdownRequested();
    void interruptResult();
    void shutdownResult();
    void runawayException(const QString& message);

private:
    void handleRunawayException(std::exception_ptr error);
    void pollShutdownRequested();
    void shutdownAfterDrain();
    void finishShutdown();

    struct WorkerState;
    NodeSession& m_session;
    interfaces::Node& m_node;
    std::shared_ptr<WorkerState> m_worker_state;
    execution::Strand m_lifecycle_strand;
    execution::AsyncTask m_init_task;
    execution::AsyncTask m_shutdown_task;
    execution::AsyncTask m_interrupt_task;
    QTimer m_shutdown_poll_timer;
    bool m_initialize_requested{false};
    bool m_interrupt_requested{false};
    bool m_shutdown_requested{false};
    bool m_app_shutdown_complete{false};
    bool m_shutdown_result_emitted{false};
    bool m_runaway_exception{false};
};

#endif // BITCOIN_QML_INITEXECUTOR_H
