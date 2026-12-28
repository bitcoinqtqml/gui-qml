// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_BACKUPIO_H
#define BITCOIN_QML_MODELS_BACKUPIO_H

#include <QDate>
#include <QDateTime>
#include <QString>

#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace backup {

enum class Error {
    None,
    InvalidPath,
    Inspection,
    UnsupportedTarget,
    ProtectedDirectory,
    WalletFile,
    Staging,
    CoreBackup,
    Changed,
    Install,
};

struct Proposal {
    QString path;
    QString folder;
    QString file_name;
    QString keep_both_path;
    QString keep_both_file_name;
    bool exists{false};
    bool renamed{false};
    bool is_wallet_file{false};
    Error error{Error::None};
};

struct WriteResult {
    Error error{Error::None};
    QString producer_error;
};

/** Shared by the application's wallets; never held during user consent. */
struct FileGuard {
    std::mutex mutex;
    //! Wallet database files that no backup may replace. Called on a worker.
    std::function<std::vector<QString>()> wallet_files;
    //! Protected directories (wallets folder and open/retiring wallet folders)
    //! where no backup or watch-only copy may be saved. Called on a worker.
    std::function<std::vector<QString>()> protected_dirs;
};

using Producer = std::function<bool(const std::string&)>;
//! Returns empty QString on success, or an error description on failure.
using DetailedProducer = std::function<QString(const std::string&)>;

//! True for a SQLite or Berkeley DB wallet database of any network (read-only check).
bool IsWalletDatabaseFile(const QString& path);

//! Default file name for a backup or watch-only copy saved on date.
QString DefaultFileName(const QString& wallet_name, bool watch_only, const QDate& date = QDate::currentDate());

//! First free path next to path, stamped with now and named for the file type.
QString KeepBothPath(const QString& path, bool watch_only, const QDateTime& now = QDateTime::currentDateTime());

Proposal Inspect(const QString& raw,
                 const QString& wallet_name,
                 bool watch_only = false,
                 const QDateTime& now = QDateTime::currentDateTime());
//! Refuses destinations inside protected wallet directories or matching any of
//! the guard's wallet files (or their SQLite journals) by file identity.
Proposal Screen(Proposal proposal, FileGuard& guard);
WriteResult WriteDetailed(const Proposal& approved,
                          bool overwrite_approved,
                          const DetailedProducer& producer,
                          FileGuard& guard);
Error Write(const Proposal& approved, bool overwrite_approved, const Producer& producer, FileGuard& guard);

} // namespace backup

#endif // BITCOIN_QML_MODELS_BACKUPIO_H
