// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_CONTROLLERS_WALLETNAVIGATIONCONTROLLER_H
#define BITCOIN_QML_CONTROLLERS_WALLETNAVIGATIONCONTROLLER_H

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>

/** Shell-scoped presentation controller coordinating shared settings section
 *  routing and deferred wallet backup activation. */
class WalletNavigationController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* activeWallet READ activeWallet WRITE setActiveWallet NOTIFY activeWalletChanged)
    Q_PROPERTY(bool settingsTabActive READ settingsTabActive WRITE setSettingsTabActive NOTIFY settingsTabActiveChanged)
    Q_PROPERTY(bool settingsViewReady READ settingsViewReady WRITE setSettingsViewReady NOTIFY settingsViewReadyChanged)
    Q_PROPERTY(bool walletSettingsVisible READ walletSettingsVisible WRITE setWalletSettingsVisible NOTIFY walletSettingsVisibleChanged)
    Q_PROPERTY(QString pendingSettingsSection READ pendingSettingsSection NOTIFY pendingSettingsSectionChanged)
    Q_PROPERTY(bool backupPending READ backupPending NOTIFY backupPendingChanged)

public:
    explicit WalletNavigationController(QObject* parent = nullptr);

    QObject* activeWallet() const { return m_active_wallet.data(); }
    void setActiveWallet(QObject* wallet);

    bool settingsTabActive() const { return m_settings_tab_active; }
    void setSettingsTabActive(bool active);

    bool settingsViewReady() const { return m_settings_view_ready; }
    void setSettingsViewReady(bool ready);

    bool walletSettingsVisible() const { return m_wallet_settings_visible; }
    void setWalletSettingsVisible(bool visible);

    QString pendingSettingsSection() const { return m_pending_settings_section; }
    bool backupPending() const { return !m_pending_backup_wallet.isNull(); }

    Q_INVOKABLE void requestSettingsSection(const QString& section);
    Q_INVOKABLE void requestWalletBackup(QObject* wallet);
    Q_INVOKABLE void cancelPendingBackup(QObject* wallet = nullptr);

Q_SIGNALS:
    void activeWalletChanged();
    void settingsTabActiveChanged();
    void settingsViewReadyChanged();
    void walletSettingsVisibleChanged();
    void pendingSettingsSectionChanged();
    void backupPendingChanged();

    void openSettingsTabRequested();
    void selectSettingsSectionRequested(const QString& section);
    void startBackupRequested(QObject* wallet);

private:
    void setPendingSettingsSection(const QString& section);
    void clearPendingSettingsSection();
    void setPendingBackupWallet(QObject* wallet);
    void clearPendingBackup();
    void tryApplyPendingSettingsSection();
    void scheduleBackupEvaluation();
    void evaluatePendingBackup();

    QPointer<QObject> m_active_wallet;
    QMetaObject::Connection m_active_wallet_destroyed_conn;
    QPointer<QObject> m_pending_backup_wallet;
    QMetaObject::Connection m_pending_backup_destroyed_conn;
    QString m_pending_settings_section;
    bool m_pending_section_for_backup{false};
    bool m_settings_tab_active{false};
    bool m_settings_view_ready{false};
    bool m_wallet_settings_visible{false};
    bool m_backup_eval_scheduled{false};
};

#endif // BITCOIN_QML_CONTROLLERS_WALLETNAVIGATIONCONTROLLER_H
