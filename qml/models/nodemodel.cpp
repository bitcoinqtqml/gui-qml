// Copyright (c) 2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <qml/models/nodemodel.h>

#include <qml/localeformat.h>

#include <common/args.h>
#include <common/system.h>
#include <chainparams.h>
#include <interfaces/node.h>
#include <net.h>
#include <net_processing.h>
#include <netbase.h>
#include <node/interface_ui.h>
#include <qml/guithread.h>
#include <util/fs.h>
#include <util/string.h>
#include <util/time.h>
#include <validation.h>

#include <cassert>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <vector>
#include <mutex>
#include <optional>
#include <utility>

#include <QDateTime>
#include <QEventLoop>
#include <QScopedValueRollback>
#include <QVariantMap>

using namespace std::chrono_literals;

static constexpr int MEMPOOL_INFO_POLLING_INTERVAL_MS{3000};
static constexpr int HEADER_HEIGHT_DELTA_SYNC{24};

namespace {
QStringList SplitWarnings(const QString& warnings)
{
    QString normalized{warnings};
    normalized.replace(QStringLiteral("<hr/>"), QStringLiteral("<hr />"), Qt::CaseInsensitive);
    normalized.replace(QStringLiteral("<hr>"), QStringLiteral("<hr />"), Qt::CaseInsensitive);

    QStringList result;
    for (const QString& warning : normalized.split(QStringLiteral("<hr />"), Qt::SkipEmptyParts)) {
        const QString trimmed{warning.trimmed()};
        if (!trimmed.isEmpty()) {
            result.push_back(trimmed);
        }
    }
    return result;
}

QString RuntimeDialogTitle(unsigned int style)
{
    if (style & CClientUIInterface::ICON_ERROR) {
        return QObject::tr("Error");
    }
    if (style & CClientUIInterface::ICON_WARNING) {
        return QObject::tr("Warning");
    }
    return QObject::tr("Information");
}

NodeModel::RuntimeDialogSeverity RuntimeDialogSeverityForStyle(unsigned int style)
{
    if (style & CClientUIInterface::ICON_ERROR) {
        return NodeModel::RuntimeDialogSeverity::Error;
    }
    if (style & CClientUIInterface::ICON_WARNING) {
        return NodeModel::RuntimeDialogSeverity::Warning;
    }
    return NodeModel::RuntimeDialogSeverity::Info;
}

unsigned int RuntimeDialogButtons(unsigned int style)
{
    const unsigned int buttons{style & CClientUIInterface::BTN_MASK};
    return buttons ? buttons : CClientUIInterface::BTN_OK;
}

bool HasMultipleRuntimeDialogButtons(unsigned int buttons)
{
    return (buttons & (buttons - 1)) != 0;
}

QVariant InformationRow(const QString& label, const QString& value, bool mono = false)
{
    QVariantMap row;
    row.insert(QStringLiteral("label"), label);
    row.insert(QStringLiteral("value"), value);
    row.insert(QStringLiteral("mono"), mono);
    return QVariant::fromValue(row);
}
} // namespace

struct NodeModel::StatusSnapshot {
    int inbound{0};
    int outbound{0};
    QString warnings;
    std::optional<bool> network_active;
    bool mempool_available{true};
    int64_t total_bytes_recv{0};
    int64_t total_bytes_sent{0};
    int node_blocks{0};
    int64_t last_block_time{0};
    int header_height{0};
    int64_t header_time{0};
    QString local_addresses;
};

NodeModel::NodeModel(NodeSession& session, bool backend_ready)
    : m_session{session},
      m_runtime_dialogs{std::make_shared<RuntimeDialogQueue>()},
      m_status_task{session.normalExecutor(), execution::SingleFlightPolicy::Coalesce},
      m_mempool_task{session.normalExecutor(), execution::SingleFlightPolicy::Coalesce},
      m_network_action_task{session.normalExecutor(), execution::SingleFlightPolicy::Coalesce},
      m_peer_action_task{session.normalExecutor(), execution::SingleFlightPolicy::RejectIfBusy},
      m_backend_queries_ready{backend_ready}
{
    m_runtime_dialogs->receiver = this;
    m_sync_progress_clock.start();
    m_mempool_info_timer.setInterval(MEMPOOL_INFO_POLLING_INTERVAL_MS);
    connect(&m_mempool_info_timer, &QTimer::timeout, this, &NodeModel::refreshMempoolInfo);
    connect(&m_session, &NodeSession::notificationsReceived, this, &NodeModel::applyNotifications);

    const auto dialogs = m_runtime_dialogs;
    m_session.setMessageBoxHandler([dialogs](const QString& message, unsigned int style) {
        dispatchRuntimeMessageBox(dialogs, message, style);
    });
    m_session.setQuestionHandler([dialogs](const QString& message, unsigned int style) {
        return dispatchRuntimeQuestion(dialogs, message, style);
    });
    m_session.startNodeNotifications();
    refreshStatus();
    refreshMempoolInfo();
}

NodeModel::~NodeModel()
{
    closeRuntimeDialogs();
    m_session.clearDialogHandlers();
    disconnect(&m_session, nullptr, this, nullptr);
    m_mempool_info_timer.stop();
    m_status_task.stop();
    m_mempool_task.stop();
    m_network_action_task.stop();
    m_peer_action_task.stop();
}

void NodeModel::beginShutdown()
{
    if (m_workers_stopping) return;
    closeRuntimeDialogs();
    m_session.clearDialogHandlers();
    disconnect(&m_session, nullptr, this, nullptr);
    setMempoolInfoPollingActive(false);
    m_workers_stopping = true;
    Q_EMIT networkActionReadyChanged();
    setNodeReady(false);
    m_status_task.stop();
    m_mempool_task.stop();
    m_network_action_task.stop();
    m_peer_action_task.stop();
    Q_EMIT shutdownStarted();
}

void NodeModel::applyNotifications(const NodeSession::NotificationBatch& batch)
{
    if (m_workers_stopping || m_shutdown_requested || !batch.hasAny()) return;
    {
        // Decide sync completion only after both heights belong to this snapshot.
        const QScopedValueRollback applying{m_applying_sync_snapshot, true};
        if (batch.header) {
            m_seen_header_tip = true;
            setHeaderSyncState(batch.header->tip.block_height, batch.header->tip.block_time, batch.header->presync);
        }
        if (batch.block) {
            m_seen_block_tip = true;
            m_block_tip_time = batch.block->tip.block_time;
            setBlockTipHeight(batch.block->tip.block_height);
            setVerificationProgress(batch.block->progress);
            setBlockSyncActive(batch.block->state != SynchronizationState::POST_INIT);
            Q_EMIT blockTipTimeChanged(m_block_tip_time);
        }
    }
    updateSyncCompletion();
    if (batch.peers || batch.warnings) refreshStatus();
    if (batch.network_active) {
        m_network_known = true;
        if (m_pause != !*batch.network_active) {
            m_pause = !*batch.network_active;
            Q_EMIT pauseChanged(m_pause);
        }
    }
    if (batch.bans) Q_EMIT bannedListChanged();
    if (batch.block || batch.header || batch.peers || batch.warnings || batch.network_active) {
        Q_EMIT nodeInformationChanged();
    }
}

void NodeModel::refreshStatus()
{
    if (!m_backend_queries_ready || m_shutdown_requested || m_workers_stopping) return;
    const uint64_t generation = m_session.statusGeneration();
    const uint64_t network_generation = m_session.networkGeneration();
    const bool ready = m_node_ready;
    // Coalesced best-effort status refresh; rejected only while closing.
    (void)m_session.run(m_status_task,
        [ready](interfaces::Node& node) {
            StatusSnapshot snapshot;
            snapshot.inbound = static_cast<int>(node.getNodeCount(ConnectionDirection::In));
            snapshot.outbound = static_cast<int>(node.getNodeCount(ConnectionDirection::Out));
            snapshot.warnings = QString::fromStdString(node.getWarnings().translated);
            snapshot.mempool_available = !gArgs.GetBoolArg("-blocksonly", DEFAULT_BLOCKSONLY);
            snapshot.total_bytes_recv = node.getTotalBytesRecv();
            snapshot.total_bytes_sent = node.getTotalBytesSent();
            if (ready) {
                snapshot.network_active = node.getNetworkActive();
                snapshot.node_blocks = node.getNumBlocks();
                snapshot.last_block_time = node.getLastBlockTime();
                node.getHeaderTip(snapshot.header_height, snapshot.header_time);
                QString local_addresses;
                for (const auto& [addr, info] : node.getNetLocalAddresses()) {
                    local_addresses += QString::fromStdString(addr.ToStringAddr());
                    if (!addr.IsI2P()) {
                        local_addresses += QStringLiteral(":") + QString::number(info.nPort);
                    }
                    local_addresses += QStringLiteral(", ");
                }
                if (!local_addresses.isEmpty()) local_addresses.chop(2);
                snapshot.local_addresses = std::move(local_addresses);
            }
            return snapshot;
        },
        [this, generation, network_generation](StatusSnapshot snapshot) {
            if (m_shutdown_requested || m_workers_stopping) return;
            const bool current = generation == m_session.statusGeneration();
            const bool network_current = network_generation == m_session.networkGeneration();
            const std::optional<int> total = m_session.lastPeerTotal();
            m_status_ready = true;
            m_cached_bytes_recv = snapshot.total_bytes_recv;
            m_cached_bytes_sent = snapshot.total_bytes_sent;
            if (snapshot.network_active) {
                m_cached_node_blocks = snapshot.node_blocks;
                m_cached_last_block_time = snapshot.last_block_time;
                m_cached_header_height = snapshot.header_height;
                m_cached_header_time = snapshot.header_time;
                m_cached_local_addresses = std::move(snapshot.local_addresses);
            }
            setNumInboundPeers(snapshot.inbound);
            setNumOutboundPeers(snapshot.outbound);
            setNumPeers(total.value_or(snapshot.inbound + snapshot.outbound));
            setWarnings(snapshot.warnings);
            if (snapshot.network_active && network_current) {
                m_network_known = true;
                if (m_pause != !*snapshot.network_active) {
                    m_pause = !*snapshot.network_active;
                    Q_EMIT pauseChanged(m_pause);
                }
            }
            if (m_mempool_information_available != snapshot.mempool_available) {
                m_mempool_information_available = snapshot.mempool_available;
                Q_EMIT mempoolInfoChanged();
            }
            Q_EMIT nodeInformationChanged();
            if (!current && !m_status_task.busy()) refreshStatus();
        });
}

void NodeModel::setBlockTipHeight(int new_height)
{
    if (new_height != m_block_tip_height) {
        m_block_tip_height = new_height;
        Q_EMIT blockTipHeightChanged();
        updateSyncCompletion();
    }
}

void NodeModel::setNumOutboundPeers(int new_num)
{
    if (new_num != m_num_outbound_peers) {
        m_num_outbound_peers = new_num;
        Q_EMIT numOutboundPeersChanged();
    }
}

void NodeModel::setNumPeers(int new_num)
{
    if (new_num != m_num_peers) {
        m_num_peers = new_num;
        Q_EMIT numPeersChanged();
    }
}

void NodeModel::setNumInboundPeers(int new_num)
{
    if (new_num != m_num_inbound_peers) {
        m_num_inbound_peers = new_num;
        Q_EMIT numInboundPeersChanged();
    }
}

void NodeModel::setMempoolInfoPollingActive(bool active)
{
    if (m_workers_stopping) return;
    if (m_mempool_info_polling_active == active) {
        return;
    }
    m_mempool_info_polling_active = active;
    Q_EMIT mempoolInfoPollingActiveChanged(active);

    if (!m_backend_queries_ready) {
        return;
    }

    if (active) {
        m_mempool_info_timer.start();
        refreshMempoolInfo();
    } else {
        m_mempool_info_timer.stop();
    }
}

void NodeModel::refreshMempoolInfo()
{
    if (!m_backend_queries_ready || m_workers_stopping || m_shutdown_requested) return;
    // Coalesced best-effort mempool refresh; rejected only while closing.
    (void)m_session.run(m_mempool_task,
        [](interfaces::Node& node) {
            return MempoolInfo{
                static_cast<int>(node.getMempoolSize()),
                node.getMempoolDynamicUsage() / 1'000'000.0,
                node.getMempoolMaxUsage() / 1'000'000.0,
            };
        },
        [this](MempoolInfo info) {
            applyMempoolInfo(info);
        });
}

void NodeModel::applyMempoolInfo(const MempoolInfo& info)
{
    if (m_workers_stopping || m_shutdown_requested) return;
    if (info.transaction_count != m_mempool_transaction_count ||
        info.usage_mb != m_mempool_usage_mb ||
        info.max_usage_mb != m_mempool_max_usage_mb) {
        m_mempool_transaction_count = info.transaction_count;
        m_mempool_usage_mb = info.usage_mb;
        m_mempool_max_usage_mb = info.max_usage_mb;
        Q_EMIT mempoolInfoChanged();
    }
}

void NodeModel::setRemainingSyncTime(double new_progress)
{
    if (new_progress >= 1.0) {
        m_sync_progress_tracker.reset();
        if (m_remaining_sync_time != 0) {
            m_remaining_sync_time = 0;
            Q_EMIT remainingSyncTimeChanged();
        }
        return;
    }

    const std::optional<int64_t> estimate{
        m_sync_progress_tracker.addSample(m_sync_progress_clock.elapsed(), new_progress)};
    if (!estimate || *estimate == m_remaining_sync_time) return;

    m_remaining_sync_time = *estimate;
    Q_EMIT remainingSyncTimeChanged();
}
void NodeModel::setVerificationProgress(double new_progress)
{
    if (new_progress != m_verification_progress) {
        setRemainingSyncTime(new_progress);

        m_verification_progress = new_progress;
        Q_EMIT verificationProgressChanged();
    }
}

void NodeModel::setNodeReady(bool ready)
{
    if (m_node_ready == ready) return;

    m_node_ready = ready;
    updateSyncCompletion();
}

void NodeModel::setBlockSyncActive(bool active)
{
    if (m_block_sync_active == active) {
        return;
    }

    m_block_sync_active = active;
    Q_EMIT blockSyncActiveChanged();
    updateSyncCompletion();
}

void NodeModel::setHeaderSyncState(int height, int64_t block_time, bool presync)
{
    m_header_tip_height = height;
    m_header_tip_time = block_time;

    const int64_t estimate_headers_left{(GetTime() - block_time) / Params().GetConsensus().nPowTargetSpacing};
    const bool active{height > 0 && estimate_headers_left > HEADER_HEIGHT_DELTA_SYNC};
    const double progress{active ? 1.0 * height / (height + estimate_headers_left) : 0.0};

    if (m_header_sync_active != active ||
        m_header_presync != presync ||
        m_header_sync_progress != progress) {
        m_header_sync_active = active;
        m_header_presync = presync;
        m_header_sync_progress = progress;
        Q_EMIT headerSyncChanged();
    }
    updateSyncCompletion();
}

void NodeModel::updateSyncCompletion()
{
    if (m_applying_sync_snapshot) return;
    if (m_initial_sync_complete) {
        // Ignore ordinary header-first block announcements, but resume the
        // sync presentation after falling substantially behind (e.g. sleep).
        if (int64_t{m_header_tip_height} - m_block_tip_height > HEADER_HEIGHT_DELTA_SYNC) {
            m_initial_sync_complete = false;
            Q_EMIT initialSyncCompleteChanged();
        }
        return;
    }

    if (!m_node_ready ||
        m_block_sync_active ||
        m_header_sync_active ||
        m_header_presync ||
        m_block_tip_height < m_header_tip_height) {
        return;
    }

    // After startup or renewed catch-up, stay in the sync presentation until
    // the active chain reaches the best known header, even inside the gap
    // threshold above. This avoids flickering between the two presentations.
    m_initial_sync_complete = true;
    Q_EMIT initialSyncCompleteChanged();
}

void NodeModel::setPause(bool new_pause)
{
    if (!m_backend_queries_ready || m_shutdown_requested || m_workers_stopping) return;
    m_network_desired_pause = new_pause;
    if (m_network_action_pending || m_pause == new_pause) return;
    m_network_action_pending = true;
    m_network_action_error.clear();
    Q_EMIT networkActionErrorChanged();
    Q_EMIT networkActionPendingChanged();
    submitNetworkAction();
}

void NodeModel::submitNetworkAction()
{
    struct Result { bool paused; uint64_t generation; };
    const bool requested{m_network_desired_pause};
    const bool accepted = m_session.run(m_network_action_task,
        [read_generation = m_session.networkGenerationReader(), requested](interfaces::Node& node) {
            node.setNetworkActive(!requested);
            const uint64_t generation = read_generation();
            return Result{!node.getNetworkActive(), generation};
        },
        [this, requested](Result result) {
            if (m_shutdown_requested || m_workers_stopping) return;
            const bool current = result.generation == m_session.networkGeneration();
            if (current) {
                m_network_known = true;
                if (m_pause != result.paused) {
                    m_pause = result.paused;
                    Q_EMIT pauseChanged(m_pause);
                }
            } else {
                applyNotifications(m_session.flushNotifications());
                refreshStatus();
            }
            if (m_network_desired_pause != requested) {
                submitNetworkAction();
                return;
            }
            m_network_action_pending = false;
            if (current && result.paused != requested) m_network_action_error = tr("Unable to change network activity.");
            Q_EMIT networkActionPendingChanged();
            Q_EMIT networkActionErrorChanged();
            Q_EMIT nodeInformationChanged();
        },
        [this](std::exception_ptr) {
            if (m_shutdown_requested || m_workers_stopping) return;
            m_network_action_pending = false;
            m_network_action_error = tr("Unable to change network activity.");
            Q_EMIT networkActionPendingChanged();
            Q_EMIT networkActionErrorChanged();
        });
    if (!accepted) {
        m_network_action_pending = false;
        m_network_action_error = tr("Unable to change network activity.");
        Q_EMIT networkActionPendingChanged();
        Q_EMIT networkActionErrorChanged();
    }
}

void NodeModel::setErrorState(bool faulted)
{
    if (m_faulted != faulted) {
        m_faulted = faulted;
        Q_EMIT errorStateChanged(faulted);
    }
}

void NodeModel::setStartupError(const QString& error)
{
    if (m_startup_error != error) {
        m_startup_error = error;
        Q_EMIT startupErrorChanged();
    }
}

void NodeModel::addStartupWarnings(const QStringList& warnings)
{
    for (const QString& warning : warnings) {
        recordStartupWarningMessage(warning);
    }
}

void NodeModel::setWarnings(const QString& warnings)
{
    const QStringList warning_list{SplitWarnings(warnings)};
    if (m_warnings == warnings && m_warning_list == warning_list) {
        return;
    }
    m_warnings = warnings;
    m_warning_list = warning_list;
    Q_EMIT warningsChanged();
}

void NodeModel::showStartupWarnings()
{
    if (m_startup_warning_messages.isEmpty()) {
        return;
    }

    const QString warnings{m_startup_warning_messages.join(QStringLiteral("\n\n"))};
    m_startup_warning_messages.clear();
    // MSG_WARNING is modal; startup notices should be shown once without blocking initialization.
    auto request = std::make_shared<RuntimeDialogRequest>();
    request->message = warnings;
    request->style = CClientUIInterface::ICON_WARNING;
    request->question = false;
    request->blocking = false;
    {
        std::lock_guard lock{m_runtime_dialogs->mutex};
        if (m_runtime_dialogs->closed) return;
        m_runtime_dialogs->queued.push_back(request);
    }
    presentNextRuntimeDialog();
}

void NodeModel::recordStartupErrorMessage(const QString& message)
{
    const QString error{message.trimmed()};
    if (error.isEmpty() || m_startup_error_messages.contains(error)) {
        return;
    }
    m_startup_error_messages.push_back(error);
}

void NodeModel::recordStartupWarningMessage(const QString& message)
{
    const QString warning{message.trimmed()};
    if (warning.isEmpty() || m_startup_warning_messages.contains(warning)) {
        return;
    }
    m_startup_warning_messages.push_back(warning);
}

void NodeModel::startNodeInitializionThread()
{
    if (m_initialization_requested) {
        return;
    }
    m_initialization_requested = true;
    Q_EMIT requestedInitialize();
}

void NodeModel::requestShutdown()
{
    if (m_fatal_exception) {
        Q_EMIT fatalExitRequested(EXIT_FAILURE);
        return;
    }
    if (m_shutdown_requested) {
        return;
    }
    m_shutdown_requested = true;
    Q_EMIT networkActionReadyChanged();
    auto has_active_dialog = [this] {
        std::lock_guard lock{m_runtime_dialogs->mutex};
        return m_runtime_dialogs->active != nullptr;
    };
    while (has_active_dialog()) answerRuntimeDialog(CClientUIInterface::BTN_CANCEL);
    Q_EMIT requestedShutdown();
}

void NodeModel::initializeResult(bool success, interfaces::BlockAndHeaderTipInfo tip_info, bool initial_block_download, bool shutdown_requested)
{
    if (m_workers_stopping || m_fatal_exception) return;
    if (success && (m_shutdown_requested || shutdown_requested)) {
        requestShutdown();
        return;
    }

    if (!success) {
        if (m_startup_failure_dialog_shown) {
            requestShutdown();
            Q_EMIT nodeInitialized();
            return;
        }
        setErrorState(true);
        refreshStatus();
        QString startup_error{m_startup_error_messages.isEmpty() ? tr("Node initialization failed.") : m_startup_error_messages.join(QStringLiteral("\n\n"))};
        if (!m_startup_warning_messages.isEmpty()) {
            startup_error = tr("Startup warnings:") + QStringLiteral("\n") + m_startup_warning_messages.join(QStringLiteral("\n\n")) + QStringLiteral("\n\n") + startup_error;
        }
        m_startup_warning_messages.clear();
        setStartupError(startup_error);
        if (shutdown_requested) {
            requestShutdown();
        }
    } else {
        m_backend_queries_ready = true;
        Q_EMIT networkActionReadyChanged();
        if (m_mempool_info_polling_active) {
            m_mempool_info_timer.start();
        }
        m_startup_error_messages.clear();
        m_runtime_dialogs_enabled = true;
        showStartupWarnings();
        {
            const QScopedValueRollback applying{m_applying_sync_snapshot, true};
            applyNotifications(m_session.flushNotifications());
            if (!m_seen_block_tip) {
                m_block_tip_time = tip_info.block_time;
                setBlockTipHeight(tip_info.block_height);
                setVerificationProgress(tip_info.verification_progress);
                setBlockSyncActive(initial_block_download);
            }
            // LoadChainTip emits an INIT_DOWNLOAD notification even on a caught-up
            // restart. Core's IBD flag only latches false: preserve a newer POST_INIT
            // notification, but let this final startup result clear the init flag.
            if (!initial_block_download) setBlockSyncActive(false);
            if (!m_seen_header_tip) setHeaderSyncState(tip_info.header_height, tip_info.header_time, /*presync=*/false);
            setNodeReady(true);
        }
        updateSyncCompletion();
        refreshStatus();
        refreshMempoolInfo();
        Q_EMIT chainStateReady();
    }
    Q_EMIT nodeInitialized();
}

void NodeModel::handleRunawayException(const QString& message)
{
    setMempoolInfoPollingActive(false);
    m_backend_queries_ready = false;
    m_shutdown_requested = true;
    if (!m_fatal_exception) {
        m_fatal_exception = true;
        Q_EMIT fatalExceptionChanged();
    }
    setErrorState(true);
    setStartupError(tr("A fatal error occurred. %1 can no longer continue safely and will quit.").arg(CLIENT_NAME)
                    + (message.isEmpty() ? QString{} : QStringLiteral("\n\n") + message));
}

bool NodeModel::validateProxyAddress(QString address_port)
{
    uint16_t port{0};
    std::string addr_port{address_port.toStdString()};
    std::string hostname;
    if (!SplitHostPort(addr_port, port, hostname) || !port) return false;

    CService serv(LookupNumeric(addr_port, DEFAULT_PROXY_PORT));
    Proxy addrProxy = Proxy(serv, true);
    return addrProxy.IsValid();
}

QString NodeModel::defaultProxyAddress()
{
    return QString::fromStdString(std::string(DEFAULT_PROXY_HOST) + ":" + util::ToString(DEFAULT_PROXY_PORT));
}

bool NodeModel::disconnectPeer(int nodeId)
{
    if (!m_backend_queries_ready || m_shutdown_requested || m_workers_stopping) return false;
    return m_session.run(m_peer_action_task,
        [nodeId](interfaces::Node& node) {
            return node.disconnectById(nodeId);
        },
        [](bool) {});
}

bool NodeModel::banPeer(const QString& rawAddress, int64_t banDuration)
{
    if (!m_backend_queries_ready || m_shutdown_requested || m_workers_stopping) return false;
    if (banDuration <= 0) return false;
    auto addr = LookupHost(rawAddress.toStdString(), /*fAllowLookup=*/false);
    if (!addr) return false;
    const CNetAddr& target_addr = *addr;
    return m_session.run(m_peer_action_task,
        [target_addr, banDuration](interfaces::Node& node) {
            const bool result = node.ban(target_addr, banDuration);
            if (result) {
                node.disconnectByAddress(target_addr);
            }
            return result;
        },
        [this](bool result) {
            if (result && !m_workers_stopping) Q_EMIT bannedListChanged();
        });
}

QVariantList NodeModel::nodeInformationRows()
{
    if (!m_backend_queries_ready || m_shutdown_requested || m_workers_stopping) return {};
    const int header_height{m_header_tip_height > 0 ? m_header_tip_height : m_cached_header_height};
    const int64_t header_time{m_header_tip_height > 0 ? m_header_tip_time : m_cached_header_time};
    const QString local_addresses{m_cached_local_addresses.isEmpty() ? tr("None") : m_cached_local_addresses};
    const int block_height{m_node_ready ? std::max(m_block_tip_height, m_cached_node_blocks) : m_block_tip_height};
    const int64_t last_block_time{m_node_ready ? std::max<int64_t>(m_block_tip_time, m_cached_last_block_time) : 0};
    const QString warning_text{m_warning_list.empty() ? tr("None") : m_warning_list.join(QStringLiteral("\n"))};

    const auto format_dir = [](const auto& getter) {
        try {
            const fs::path dir{getter()};
            return dir.empty() ? tr("Unknown") : QString::fromStdString(fs::PathToString(dir));
        } catch (const fs::filesystem_error&) {
            return tr("Unknown");
        }
    };

    QVariantList rows;
    rows.push_back(InformationRow(tr("Client version"), fullClientVersion(), /*mono=*/true));
    rows.push_back(InformationRow(tr("User agent"), QString::fromStdString(strSubVersion), /*mono=*/true));
    rows.push_back(InformationRow(tr("Datadir"), format_dir([] { return gArgs.GetDataDirNet(); }), /*mono=*/true));
    rows.push_back(InformationRow(tr("Blocks dir"), format_dir([] { return gArgs.GetBlocksDirPath(); }), /*mono=*/true));
    //: Qt date and time format pattern for the node information times
    const QString time_pattern{tr("MMMM d, yyyy h:mm AP")};
    rows.push_back(InformationRow(tr("Startup time"), LocaleFormat::format(QDateTime::currentDateTime().addSecs(-TicksSeconds(GetUptime())), time_pattern)));
    rows.push_back(InformationRow(tr("Network"), QString::fromStdString(Params().GetChainTypeString())));
    rows.push_back(InformationRow(tr("Block height"), QString::number(block_height)));
    rows.push_back(InformationRow(tr("Header height"), QString::number(header_height)));
    rows.push_back(InformationRow(tr("Header time"), header_time > 0 ? LocaleFormat::format(QDateTime::fromSecsSinceEpoch(header_time), time_pattern) : tr("Unknown")));
    rows.push_back(InformationRow(tr("Last block time"), last_block_time > 0 ? LocaleFormat::format(QDateTime::fromSecsSinceEpoch(last_block_time), time_pattern) : tr("Unknown")));
    rows.push_back(InformationRow(tr("Verification progress"), QStringLiteral("%1%").arg(QString::number(m_verification_progress * 100.0, 'f', 2))));
    rows.push_back(InformationRow(tr("Peers"), tr("%1 total (%2 inbound, %3 outbound)").arg(m_num_peers).arg(m_num_inbound_peers).arg(m_num_outbound_peers)));
    rows.push_back(InformationRow(tr("Network active"), m_network_known ? (!m_pause ? tr("Yes") : tr("No")) : tr("Unknown")));
    rows.push_back(InformationRow(tr("Local addresses"), local_addresses));
    rows.push_back(InformationRow(tr("Warnings"), warning_text));
    return rows;
}

bool NodeModel::RuntimeDialogQueue::enqueueFromWorker(
    const std::shared_ptr<RuntimeDialogRequest>& request,
    std::future<bool>* future)
{
    std::lock_guard lock{mutex};
    if (closed) return false;
    if (future && request->blocking) *future = request->promise.get_future();
    queued.push_back(request);
    return true;
}

NodeModel* NodeModel::RuntimeDialogQueue::enqueueOnGui(
    const std::shared_ptr<RuntimeDialogRequest>& request)
{
    std::lock_guard lock{mutex};
    if (closed || !receiver) return nullptr;
    queued.push_back(request);
    return receiver;
}

void NodeModel::RuntimeDialogQueue::close()
{
    std::shared_ptr<RuntimeDialogRequest> current;
    std::deque<std::shared_ptr<RuntimeDialogRequest>> pending;
    std::deque<std::shared_ptr<RuntimeDialogRequest>> waiting;
    {
        std::lock_guard lock{mutex};
        closed = true;
        receiver = nullptr;
        current = std::move(active);
        pending = std::move(queued);
        waiting = std::move(waiting_dialogs);
    }
    if (current) current->resolve(false);
    for (auto& request : pending) {
        request->resolve(false);
    }
    for (auto& request : waiting) {
        request->resolve(false);
    }
}

bool NodeModel::dispatchRuntimeDialog(
    const std::shared_ptr<RuntimeDialogQueue>& dialogs,
    const QString& message,
    unsigned int style,
    bool question)
{
    auto request = std::make_shared<RuntimeDialogRequest>();
    request->message = message;
    request->style = style;
    request->question = question;
    request->blocking = !guithread::IsOnGuiThread() && (question || (style & CClientUIInterface::MODAL) != 0);

    if (guithread::IsOnGuiThread()) {
        // interfaces::Node::handleQuestion requires a synchronous bool return
        // from Core's callback. Wait on a nested loop until answerRuntimeDialog()
        // resolves a GUI-thread question; remove if Core adds an async callback.
        QEventLoop loop;
        if (question) {
            request->on_gui_resolved = [&loop] { loop.quit(); };
        }
        NodeModel* self = dialogs->enqueueOnGui(request);
        if (!self) return false;
        self->presentNextRuntimeDialog();
        if (question && !request->resolved.load(std::memory_order_acquire)) {
            loop.exec();
        }
        if (question) {
            request->on_gui_resolved = {};
            return request->answer;
        }
        return false;
    }

    std::future<bool> future;
    if (!dialogs->enqueueFromWorker(request, &future)) return false;
    guithread::PostToGui([dialogs] {
        NodeModel* self{nullptr};
        {
            std::lock_guard lock{dialogs->mutex};
            self = dialogs->closed ? nullptr : dialogs->receiver;
        }
        if (self) self->presentNextRuntimeDialog();
    });
    return request->blocking ? future.get() : false;
}

void NodeModel::dispatchRuntimeMessageBox(
    const std::shared_ptr<RuntimeDialogQueue>& dialogs,
    const QString& message,
    unsigned int style)
{
    (void)dispatchRuntimeDialog(dialogs, message, style, /*question=*/false);
}

bool NodeModel::dispatchRuntimeQuestion(
    const std::shared_ptr<RuntimeDialogQueue>& dialogs,
    const QString& message,
    unsigned int style)
{
    return dispatchRuntimeDialog(dialogs, message, style, /*question=*/true);
}

void NodeModel::closeRuntimeDialogs()
{
    m_runtime_dialogs->close();
}

void NodeModel::setRuntimeNotificationHandler(RuntimeNotification handler)
{
    m_runtime_notification = std::move(handler);
}

void NodeModel::presentNextRuntimeDialog()
{
    if (m_shutdown_requested || m_workers_stopping) {
        closeRuntimeDialogs();
        return;
    }
    for (;;) {
        std::shared_ptr<RuntimeDialogRequest> request;
        bool promoted_waiting{false};
        {
            std::lock_guard lock{m_runtime_dialogs->mutex};
            if (m_runtime_dialogs->closed) return;
            if (!m_runtime_dialogs->queued.empty()) {
                request = std::move(m_runtime_dialogs->queued.front());
                m_runtime_dialogs->queued.pop_front();
            } else if (!m_runtime_dialogs->active && !m_runtime_dialogs->waiting_dialogs.empty()) {
                request = std::move(m_runtime_dialogs->waiting_dialogs.front());
                m_runtime_dialogs->waiting_dialogs.pop_front();
                m_runtime_dialogs->active = request;
                promoted_waiting = true;
            } else {
                return;
            }
        }
        if (promoted_waiting) {
            showRuntimeDialogRequest(request);
            continue;
        }
        if (!m_runtime_dialogs_enabled && !request->question) {
            if (request->style & CClientUIInterface::ICON_WARNING) {
                recordStartupWarningMessage(request->message);
                request->resolve(false);
                continue;
            }
            if (!(request->style & CClientUIInterface::MODAL)) {
                if (request->style & CClientUIInterface::ICON_ERROR) {
                    recordStartupErrorMessage(request->message);
                }
                request->resolve(false);
                continue;
            }
        }

        // Never hand modal dialogs or requests for a response to the OS.
        constexpr unsigned int in_app = CClientUIInterface::MODAL | CClientUIInterface::BTN_MASK;
        if (m_runtime_dialogs_enabled && !request->question && !(request->style & in_app) && m_runtime_notification &&
            m_runtime_notification(RuntimeDialogTitle(request->style), request->message, request->style)) {
            request->resolve(false);
            continue;
        }

        if (!m_runtime_dialogs_enabled && (request->question || (request->style & CClientUIInterface::ICON_ERROR))) {
            m_startup_failure_dialog_shown = true;
        }

        bool show_now{false};
        {
            std::lock_guard lock{m_runtime_dialogs->mutex};
            if (m_runtime_dialogs->closed) {
                request->resolve(false);
                return;
            }
            if (!m_runtime_dialogs->active && m_runtime_dialogs->waiting_dialogs.empty()) {
                m_runtime_dialogs->active = request;
                show_now = true;
            } else {
                m_runtime_dialogs->waiting_dialogs.push_back(std::move(request));
            }
        }
        if (show_now) {
            showRuntimeDialogRequest(request);
        }
    }
}

void NodeModel::showRuntimeDialogRequest(const std::shared_ptr<RuntimeDialogRequest>& request)
{
    m_runtime_dialog_title = RuntimeDialogTitle(request->style);
    m_runtime_dialog_message = request->message;
    m_runtime_dialog_severity = RuntimeDialogSeverityForStyle(request->style);
    m_runtime_dialog_buttons = RuntimeDialogButtons(request->style);
    m_runtime_dialog_question = request->question || HasMultipleRuntimeDialogButtons(m_runtime_dialog_buttons);
    m_runtime_dialog_visible = true;
    Q_EMIT runtimeDialogChanged();
}

void NodeModel::answerRuntimeDialog(unsigned int button)
{
    std::shared_ptr<RuntimeDialogRequest> answered_dialog;
    {
        std::lock_guard lock{m_runtime_dialogs->mutex};
        if (!m_runtime_dialogs->active) return;
        answered_dialog = std::move(m_runtime_dialogs->active);
    }
    answered_dialog->resolve(button == CClientUIInterface::BTN_OK);

    presentNextRuntimeDialog();
    bool has_active{false};
    {
        std::lock_guard lock{m_runtime_dialogs->mutex};
        has_active = m_runtime_dialogs->active != nullptr;
    }
    if (!has_active && m_runtime_dialog_visible) {
        m_runtime_dialog_visible = false;
        Q_EMIT runtimeDialogChanged();
    }
}
