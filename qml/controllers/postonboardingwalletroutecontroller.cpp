// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/postonboardingwalletroutecontroller.h>

#include <QMetaObject>
#include <QPointer>

PostOnboardingWalletRouteController::PostOnboardingWalletRouteController(QObject* parent)
    : QObject(parent)
{
}

void PostOnboardingWalletRouteController::setEnabled(const bool enabled)
{
    if (m_enabled == enabled) return;
    const bool was_pending = pending();
    m_enabled = enabled;
    Q_EMIT inputsChanged();
    if (pending() != was_pending) Q_EMIT pendingChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setShellReady(const bool ready)
{
    if (m_shell_ready == ready) return;
    m_shell_ready = ready;
    Q_EMIT inputsChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setShutdownInProgress(const bool shutting_down)
{
    if (m_shutdown_in_progress == shutting_down) return;
    m_shutdown_in_progress = shutting_down;
    const bool cleared_handoff = shutting_down && m_pending_wallet_creation;
    if (cleared_handoff) m_pending_wallet_creation = false;
    Q_EMIT inputsChanged();
    if (cleared_handoff) Q_EMIT pendingWalletCreationChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setWalletManagerInitialized(const bool initialized)
{
    if (m_wallet_manager_initialized == initialized) return;
    m_wallet_manager_initialized = initialized;
    Q_EMIT inputsChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setWalletDirLoaded(const bool loaded)
{
    if (m_wallet_dir_loaded == loaded) return;
    m_wallet_dir_loaded = loaded;
    Q_EMIT inputsChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setNoWalletsFound(const bool no_wallets)
{
    if (m_no_wallets_found == no_wallets) return;
    m_no_wallets_found = no_wallets;
    Q_EMIT inputsChanged();
    schedule();
}

void PostOnboardingWalletRouteController::setWalletCreationModalVisible(const bool visible)
{
    if (m_wallet_creation_modal_visible == visible) return;
    m_wallet_creation_modal_visible = visible;
    const bool cleared_handoff = visible && m_pending_wallet_creation;
    if (cleared_handoff) m_pending_wallet_creation = false;
    Q_EMIT inputsChanged();
    if (cleared_handoff) Q_EMIT pendingWalletCreationChanged();
}

void PostOnboardingWalletRouteController::schedule()
{
    if (m_scheduled || m_outcome != Outcome::Pending) return;
    m_scheduled = true;
    QMetaObject::invokeMethod(this, &PostOnboardingWalletRouteController::evaluate, Qt::QueuedConnection);
}

void PostOnboardingWalletRouteController::evaluate()
{
    m_scheduled = false;
    if (m_outcome != Outcome::Pending) return;
    if (!m_enabled || m_shutdown_in_progress || !m_shell_ready) return;
    if (!m_wallet_manager_initialized || !m_wallet_dir_loaded) return;

    const bool open_creation = m_no_wallets_found;
    m_outcome = open_creation ? Outcome::OpenWalletCreation : Outcome::KeepWalletShell;
    const bool pending_handoff = open_creation && !m_wallet_creation_modal_visible;
    const bool handoff_changed = m_pending_wallet_creation != pending_handoff;
    m_pending_wallet_creation = pending_handoff;

    const QPointer<PostOnboardingWalletRouteController> self(this);
    if (handoff_changed) Q_EMIT pendingWalletCreationChanged();
    if (!self) return;
    Q_EMIT outcomeChanged();
    if (!self) return;
    Q_EMIT pendingChanged();
    if (!self) return;

    if (open_creation && !m_shutdown_in_progress) Q_EMIT openWalletCreation();
}
