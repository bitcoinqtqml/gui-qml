// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletbackupmodel.h>

#include <qml/filepaths.h>

#include <interfaces/wallet.h>
#include <util/fs.h>
#include <util/translation.h>

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

namespace {

QString LocalizedString(const bilingual_str& value)
{
    return QString::fromStdString(value.translated.empty() ? value.original : value.translated);
}

backup::DetailedProducer MakeWalletProducer(interfaces::Wallet& wallet, bool watch_only)
{
    if (watch_only) {
        return [&wallet](const std::string& staged_path) -> QString {
            const auto result = wallet.exportWatchOnlyWallet(fs::PathFromString(staged_path));
            if (result) return {};
            const QString err = LocalizedString(util::ErrorString(result));
            return err.isEmpty() ? WalletBackupModel::tr("The watch-only wallet could not be exported.") : err;
        };
    }
    return [&wallet](const std::string& staged_path) -> QString {
        return wallet.backupWallet(staged_path) ? QString{} : WalletBackupModel::tr("Wallet backup failed.");
    };
}

} // namespace

WalletBackupModel::WalletBackupModel(std::shared_ptr<WalletSession> session,
                                     QObject* parent,
                                     std::shared_ptr<backup::FileGuard> file_guard)
    : QObject(parent)
    , m_session(std::move(session))
    , m_file_guard(file_guard ? std::move(file_guard) : std::make_shared<backup::FileGuard>())
{
    if (m_session) {
        m_backup_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(),
            execution::SingleFlightPolicy::RejectIfBusy,
            [this] {
                if (!busy()) m_active_watch_only = false;
                Q_EMIT busyChanged();
            });
    }
}

WalletBackupModel::~WalletBackupModel()
{
    stop();
}

bool WalletBackupModel::canExportWatchOnly() const
{
    // Like Bitcoin Core's GUI: a wallet without private keys is already watch-only.
    return m_session && !m_session->privateKeysDisabled();
}

QString WalletBackupModel::pendingOverwritePath() const
{
    return m_pending_proposal ? m_pending_proposal->path : QString{};
}

QString WalletBackupModel::pendingOverwriteFolder() const
{
    return m_pending_proposal ? m_pending_proposal->folder : QString{};
}

QString WalletBackupModel::pendingOverwriteFileName() const
{
    return m_pending_proposal ? m_pending_proposal->file_name : QString{};
}

bool WalletBackupModel::pendingOverwriteIsWalletFile() const
{
    return m_pending_proposal && m_pending_proposal->is_wallet_file;
}

QString WalletBackupModel::pendingKeepBothPath() const
{
    return m_pending_proposal ? QDir::toNativeSeparators(m_pending_proposal->keep_both_path) : QString{};
}

QString WalletBackupModel::pendingKeepBothFileName() const
{
    return m_pending_proposal ? m_pending_proposal->keep_both_file_name : QString{};
}

void WalletBackupModel::setFileGuard(std::shared_ptr<backup::FileGuard> file_guard)
{
    m_file_guard = file_guard ? std::move(file_guard) : std::make_shared<backup::FileGuard>();
}

void WalletBackupModel::setHistoryRecoveryRunning(bool running)
{
    m_history_recovery_running = running;
}

QString WalletBackupModel::historyRecoveryBlockedError()
{
    return tr("This wallet's import hasn't finished, so a backup could be missing older transactions. Back it up once the import is done.");
}

void WalletBackupModel::stop()
{
    clearPendingOverwrite();
    m_active_watch_only = false;
    if (m_backup_task) m_backup_task->stop();
    m_session.reset();
}

QString WalletBackupModel::defaultFileName(bool watch_only) const
{
    const QString wallet_name = m_session ? m_session->walletName() : QString{};
    return backup::DefaultFileName(wallet_name, watch_only, QDate::currentDate());
}

QString WalletBackupModel::defaultFilePath(bool watch_only, const QString& folder) const
{
    QString base_dir = folder.trimmed();
    if (!base_dir.isEmpty()) {
        base_dir = FilePaths::LocalFilePath(base_dir);
    }
    const QDir dir{base_dir.isEmpty() ? QDir::homePath() : QFileInfo{base_dir}.absoluteFilePath()};
    return QDir::toNativeSeparators(dir.filePath(defaultFileName(watch_only)));
}

QString WalletBackupModel::errorMessageFor(backup::Error error,
                                           bool watch_only,
                                           const QString& producer_error,
                                           const QString& folder)
{
    switch (error) {
    case backup::Error::None:
        return {};
    case backup::Error::InvalidPath:
        return tr("Choose a valid destination file for the wallet backup.");
    case backup::Error::Inspection:
        if (!folder.isEmpty()) {
            //: %1 is a folder path.
            return tr("The folder %1 does not exist.").arg(folder);
        }
        return tr("Choose a valid destination file for the wallet backup.");
    case backup::Error::UnsupportedTarget:
        return tr("Cannot back up to a symbolic link or non-file destination.");
    case backup::Error::ProtectedDirectory:
        return tr("Wallet files can't be saved in the wallets folder or in an open wallet's folder. Choose another location.");
    case backup::Error::WalletFile:
        return tr("Cannot overwrite an active wallet database file.");
    case backup::Error::Changed:
        return tr("The backup destination changed before the backup could be saved. Please try again.");
    case backup::Error::CoreBackup:
        if (!producer_error.isEmpty()) return producer_error;
        return watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
    case backup::Error::Staging:
    case backup::Error::Install:
        return watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
    }
    return watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
}

void WalletBackupModel::emitFinished(bool success, bool watch_only, const QString& path, const QString& err)
{
    setError(err);
    Q_EMIT saveFinished(success, watch_only, path, err);
    if (!watch_only) {
        Q_EMIT backupFinished(success, err);
    }
}

bool WalletBackupModel::backupWallet(const QString& path)
{
    return saveWalletFile(path, /*watch_only=*/false);
}

bool WalletBackupModel::exportWatchOnlyWallet(const QString& path)
{
    return saveWalletFile(path, /*watch_only=*/true);
}

bool WalletBackupModel::saveWalletFile(const QString& path, bool watch_only)
{
    if (busy()) {
        return false;
    }
    clearError();
    clearPendingOverwrite();
    if (!m_session || !m_backup_task) {
        const QString err = tr("No wallet is selected.");
        emitFinished(false, watch_only, {}, err);
        return false;
    }
    if (m_history_recovery_running) {
        emitFinished(false, watch_only, {}, historyRecoveryBlockedError());
        return false;
    }
    if (watch_only && !canExportWatchOnly()) {
        const QString err = tr("A watch-only wallet cannot export a watch-only copy.");
        emitFinished(false, true, {}, err);
        return false;
    }

    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        const QString err = tr("Choose where to save the file.");
        emitFinished(false, watch_only, {}, err);
        return false;
    }

    struct SaveOutcome {
        backup::Error error{backup::Error::None};
        QString producer_error;
        bool needs_confirmation{false};
        backup::Proposal proposal;
    };

    auto guard = m_file_guard;
    m_active_watch_only = watch_only;

    const bool accepted = m_session->run(*m_backup_task, [guard, trimmed, watch_only](interfaces::Wallet& wallet) -> SaveOutcome {
        SaveOutcome out;
        auto proposal = backup::Screen(
            backup::Inspect(trimmed, QString::fromStdString(wallet.getWalletName()), watch_only), *guard);
        if (proposal.error != backup::Error::None) {
            out.error = proposal.error;
            out.proposal = std::move(proposal);
            return out;
        }
        // Any existing destination pauses for explicit Replace / Keep both consent
        // because the file dialog skips native overwrite confirmation.
        if (proposal.exists) {
            out.needs_confirmation = true;
            out.proposal = std::move(proposal);
            return out;
        }
        const auto written = backup::WriteDetailed(
            proposal, /*overwrite_approved=*/false, MakeWalletProducer(wallet, watch_only), *guard);
        out.error = written.error;
        out.producer_error = written.producer_error;
        out.proposal = std::move(proposal);
        return out;
    }, [this, watch_only](SaveOutcome out) {
        if (out.needs_confirmation) {
            m_pending_proposal = std::move(out.proposal);
            m_pending_watch_only = watch_only;
            Q_EMIT overwriteConfirmationChanged();
            return;
        }
        const QString err = errorMessageFor(out.error, watch_only, out.producer_error, out.proposal.folder);
        emitFinished(err.isEmpty(), watch_only, QDir::toNativeSeparators(out.proposal.path), err);
    }, [this, watch_only](std::exception_ptr) {
        const QString err = watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
        emitFinished(false, watch_only, {}, err);
    });
    if (!accepted) {
        m_active_watch_only = false;
    }
    return accepted;
}

bool WalletBackupModel::confirmOverwrite()
{
    if (busy() || !m_pending_proposal || !m_session || !m_backup_task) {
        return false;
    }
    if (m_history_recovery_running) {
        const bool watch_only = m_pending_watch_only;
        clearPendingOverwrite();
        emitFinished(false, watch_only, {}, historyRecoveryBlockedError());
        return false;
    }
    clearError();
    const auto proposal = *m_pending_proposal;
    const bool watch_only = m_pending_watch_only;
    auto guard = m_file_guard;
    m_active_watch_only = watch_only;

    const bool accepted = m_session->run(*m_backup_task, [guard, proposal, watch_only](interfaces::Wallet& wallet) -> backup::WriteResult {
        return backup::WriteDetailed(
            proposal, /*overwrite_approved=*/true, MakeWalletProducer(wallet, watch_only), *guard);
    }, [this, watch_only, path = QDir::toNativeSeparators(proposal.path), folder = proposal.folder](backup::WriteResult result) {
        const QString err = errorMessageFor(result.error, watch_only, result.producer_error, folder);
        emitFinished(err.isEmpty(), watch_only, path, err);
    }, [this, watch_only](std::exception_ptr) {
        const QString err = watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
        emitFinished(false, watch_only, {}, err);
    });

    if (accepted) {
        clearPendingOverwrite();
    } else {
        m_active_watch_only = false;
    }
    return accepted;
}

bool WalletBackupModel::confirmKeepBoth()
{
    if (busy() || !m_pending_proposal || !m_session || !m_backup_task) {
        return false;
    }
    if (m_history_recovery_running) {
        const bool watch_only = m_pending_watch_only;
        clearPendingOverwrite();
        emitFinished(false, watch_only, {}, historyRecoveryBlockedError());
        return false;
    }
    clearError();
    const QString keep_both_path = m_pending_proposal->keep_both_path;
    const bool watch_only = m_pending_watch_only;
    auto guard = m_file_guard;
    m_active_watch_only = watch_only;

    struct KeepBothOutcome {
        backup::WriteResult write;
        QString path;
        QString folder;
    };

    const bool accepted = m_session->run(*m_backup_task, [guard, keep_both_path, watch_only](interfaces::Wallet& wallet) -> KeepBothOutcome {
        KeepBothOutcome out;
        const QString wallet_name = QString::fromStdString(wallet.getWalletName());
        auto proposal = backup::Screen(backup::Inspect(keep_both_path, wallet_name, watch_only), *guard);
        if (proposal.error == backup::Error::None && proposal.exists) {
            const QString fresh = backup::KeepBothPath(proposal.path, watch_only, QDateTime::currentDateTime());
            proposal = backup::Screen(backup::Inspect(fresh, wallet_name, watch_only), *guard);
        }
        out.path = QDir::toNativeSeparators(proposal.path);
        out.folder = proposal.folder;
        if (proposal.error != backup::Error::None) {
            out.write.error = proposal.error;
            return out;
        }
        out.write = backup::WriteDetailed(
            proposal, /*overwrite_approved=*/false, MakeWalletProducer(wallet, watch_only), *guard);
        return out;
    }, [this, watch_only](KeepBothOutcome out) {
        const QString err = errorMessageFor(out.write.error, watch_only, out.write.producer_error, out.folder);
        emitFinished(err.isEmpty(), watch_only, out.path, err);
    }, [this, watch_only](std::exception_ptr) {
        const QString err = watch_only ? tr("The watch-only wallet could not be exported.") : tr("Wallet backup failed.");
        emitFinished(false, watch_only, {}, err);
    });

    if (accepted) {
        clearPendingOverwrite();
    } else {
        m_active_watch_only = false;
    }
    return accepted;
}

void WalletBackupModel::cancelOverwrite()
{
    clearPendingOverwrite();
}

void WalletBackupModel::clearError()
{
    setError({});
}

void WalletBackupModel::clearPendingOverwrite()
{
    if (!m_pending_proposal) return;
    m_pending_proposal.reset();
    m_pending_watch_only = false;
    Q_EMIT overwriteConfirmationChanged();
}

void WalletBackupModel::setError(const QString& error)
{
    if (m_error != error) {
        m_error = error;
        Q_EMIT errorChanged();
    }
}
