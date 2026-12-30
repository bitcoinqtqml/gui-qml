// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/walletnavigationcontroller.h>

#include <utility>

WalletNavigationController::WalletNavigationController(QObject* parent)
    : QObject(parent)
{
}

void WalletNavigationController::setActiveWallet(QObject* wallet)
{
    if (m_active_wallet.data() == wallet) return;
    disconnect(m_active_wallet_destroyed_conn);
    m_active_wallet = wallet;
    if (wallet) {
        m_active_wallet_destroyed_conn = connect(wallet, &QObject::destroyed, this, [this] {
            m_active_wallet.clear();
            m_active_wallet_destroyed_conn = {};
            clearPendingBackup();
            Q_EMIT activeWalletChanged();
        });
    }
    if (m_pending_backup_wallet && m_pending_backup_wallet.data() != m_active_wallet.data()) {
        clearPendingBackup();
    }
    Q_EMIT activeWalletChanged();
}

void WalletNavigationController::setSettingsTabActive(bool active)
{
    if (m_settings_tab_active == active) return;
    m_settings_tab_active = active;
    Q_EMIT settingsTabActiveChanged();
    if (!m_settings_tab_active) {
        clearPendingSettingsSection();
        clearPendingBackup();
        return;
    }
    tryApplyPendingSettingsSection();
    scheduleBackupEvaluation();
}

void WalletNavigationController::setSettingsViewReady(bool ready)
{
    if (m_settings_view_ready == ready) return;
    m_settings_view_ready = ready;
    Q_EMIT settingsViewReadyChanged();
    if (!m_settings_view_ready) {
        clearPendingBackup();
        return;
    }
    tryApplyPendingSettingsSection();
    scheduleBackupEvaluation();
}

void WalletNavigationController::setWalletSettingsVisible(bool visible)
{
    if (m_wallet_settings_visible == visible) return;
    m_wallet_settings_visible = visible;
    Q_EMIT walletSettingsVisibleChanged();
    if (!m_wallet_settings_visible) {
        clearPendingBackup();
        return;
    }
    scheduleBackupEvaluation();
}

void WalletNavigationController::requestSettingsSection(const QString& section)
{
    m_pending_section_for_backup = false;
    clearPendingBackup();
    setPendingSettingsSection(section);
    if (!m_settings_tab_active) {
        Q_EMIT openSettingsTabRequested();
    }
    tryApplyPendingSettingsSection();
}

void WalletNavigationController::requestWalletBackup(QObject* wallet)
{
    if (!wallet || wallet != m_active_wallet.data()) return;
    setPendingBackupWallet(wallet);
    m_pending_section_for_backup = true;
    setPendingSettingsSection(QStringLiteral("wallet"));
    if (!m_settings_tab_active) {
        Q_EMIT openSettingsTabRequested();
    }
    tryApplyPendingSettingsSection();
    scheduleBackupEvaluation();
}

void WalletNavigationController::cancelPendingBackup(QObject* wallet)
{
    if (!m_pending_backup_wallet) return;
    if (wallet && m_pending_backup_wallet.data() != wallet) return;
    clearPendingBackup();
}

void WalletNavigationController::setPendingSettingsSection(const QString& section)
{
    if (m_pending_settings_section == section) return;
    m_pending_settings_section = section;
    Q_EMIT pendingSettingsSectionChanged();
}

void WalletNavigationController::clearPendingSettingsSection()
{
    m_pending_section_for_backup = false;
    setPendingSettingsSection(QString{});
}

void WalletNavigationController::setPendingBackupWallet(QObject* wallet)
{
    if (m_pending_backup_wallet.data() == wallet) return;
    const bool was_pending = !m_pending_backup_wallet.isNull();
    disconnect(m_pending_backup_destroyed_conn);
    m_pending_backup_wallet = wallet;
    if (wallet) {
        m_pending_backup_destroyed_conn = connect(wallet, &QObject::destroyed, this, [this] {
            m_pending_backup_wallet.clear();
            m_pending_backup_destroyed_conn = {};
            if (m_pending_section_for_backup) {
                clearPendingSettingsSection();
            }
            Q_EMIT backupPendingChanged();
        });
    }
    if (was_pending != !m_pending_backup_wallet.isNull()) {
        Q_EMIT backupPendingChanged();
    }
}

void WalletNavigationController::clearPendingBackup()
{
    if (m_pending_section_for_backup) {
        clearPendingSettingsSection();
    }
    setPendingBackupWallet(nullptr);
}

void WalletNavigationController::tryApplyPendingSettingsSection()
{
    if (!m_settings_tab_active || !m_settings_view_ready || m_pending_settings_section.isEmpty()) {
        return;
    }
    m_pending_section_for_backup = false;
    const QString section = std::exchange(m_pending_settings_section, QString{});
    Q_EMIT pendingSettingsSectionChanged();
    Q_EMIT selectSettingsSectionRequested(section);
}

void WalletNavigationController::scheduleBackupEvaluation()
{
    if (m_backup_eval_scheduled || !m_pending_backup_wallet) return;
    m_backup_eval_scheduled = true;
    QMetaObject::invokeMethod(this, &WalletNavigationController::evaluatePendingBackup, Qt::QueuedConnection);
}

void WalletNavigationController::evaluatePendingBackup()
{
    m_backup_eval_scheduled = false;
    if (!m_pending_backup_wallet || !m_settings_tab_active || !m_settings_view_ready || !m_wallet_settings_visible) {
        return;
    }
    QObject* wallet = m_pending_backup_wallet.data();
    if (!wallet || wallet != m_active_wallet.data()) {
        clearPendingBackup();
        return;
    }
    clearPendingBackup();
    Q_EMIT startBackupRequested(wallet);
}
