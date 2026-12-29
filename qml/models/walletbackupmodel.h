// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETBACKUPMODEL_H
#define BITCOIN_QML_MODELS_WALLETBACKUPMODEL_H

#include <qml/asynctask.h>
#include <qml/models/backupio.h>
#include <qml/walletsession.h>

#include <memory>
#include <optional>

#include <QObject>
#include <QString>

class WalletBackupModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool exportingWatchOnly READ exportingWatchOnly NOTIFY busyChanged)
    Q_PROPERTY(bool canExportWatchOnly READ canExportWatchOnly CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool overwriteConfirmationPending READ overwriteConfirmationPending NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwritePath READ pendingOverwritePath NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwriteFolder READ pendingOverwriteFolder NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwriteFileName READ pendingOverwriteFileName NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(bool pendingOverwriteIsWalletFile READ pendingOverwriteIsWalletFile NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingKeepBothPath READ pendingKeepBothPath NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingKeepBothFileName READ pendingKeepBothFileName NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(bool pendingOverwriteWatchOnly READ pendingOverwriteWatchOnly NOTIFY overwriteConfirmationChanged)

public:
    explicit WalletBackupModel(std::shared_ptr<WalletSession> session = nullptr,
                               QObject* parent = nullptr,
                               std::shared_ptr<backup::FileGuard> file_guard = nullptr);
    ~WalletBackupModel() override;

    bool busy() const { return m_backup_task && m_backup_task->busy(); }
    bool exportingWatchOnly() const { return busy() && m_active_watch_only; }
    bool canExportWatchOnly() const;
    QString error() const { return m_error; }
    bool overwriteConfirmationPending() const { return m_pending_proposal.has_value(); }
    QString pendingOverwritePath() const;
    QString pendingOverwriteFolder() const;
    QString pendingOverwriteFileName() const;
    bool pendingOverwriteIsWalletFile() const;
    QString pendingKeepBothPath() const;
    QString pendingKeepBothFileName() const;
    bool pendingOverwriteWatchOnly() const { return m_pending_proposal.has_value() && m_pending_watch_only; }

    void setFileGuard(std::shared_ptr<backup::FileGuard> file_guard);
    void setHistoryRecoveryRunning(bool running);
    void stop();
    Q_INVOKABLE QString defaultFileName(bool watch_only = false) const;
    Q_INVOKABLE QString defaultFilePath(bool watch_only = false, const QString& folder = {}) const;
    Q_INVOKABLE bool backupWallet(const QString& path);
    Q_INVOKABLE bool exportWatchOnlyWallet(const QString& path);
    Q_INVOKABLE bool saveWalletFile(const QString& path, bool watch_only = false);
    Q_INVOKABLE bool confirmOverwrite();
    Q_INVOKABLE bool confirmKeepBoth();
    Q_INVOKABLE void cancelOverwrite();
    Q_INVOKABLE void clearError();

Q_SIGNALS:
    void busyChanged();
    void errorChanged();
    void overwriteConfirmationChanged();
    void backupFinished(bool success, const QString& error);
    void saveFinished(bool success, bool watchOnly, const QString& path, const QString& error);

private:
    void setError(const QString& error);
    void clearPendingOverwrite();
    void emitFinished(bool success, bool watch_only, const QString& path, const QString& err);
    static QString historyRecoveryBlockedError();
    static QString errorMessageFor(backup::Error error,
                                   bool watch_only,
                                   const QString& producer_error = {},
                                   const QString& folder = {});

    std::shared_ptr<WalletSession> m_session;
    std::shared_ptr<backup::FileGuard> m_file_guard;
    std::unique_ptr<execution::AsyncTask> m_backup_task;
    std::optional<backup::Proposal> m_pending_proposal;
    bool m_pending_watch_only{false};
    bool m_active_watch_only{false};
    bool m_history_recovery_running{false};
    QString m_error;
};

#endif // BITCOIN_QML_MODELS_WALLETBACKUPMODEL_H
