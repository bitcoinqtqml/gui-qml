// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/backupio.h>

#include <qml/filepaths.h>

#include <util/fs.h>
#include <util/fs_helpers.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <system_error>

namespace {

std::string Utf8(const QString& value)
{
    const auto bytes = value.toUtf8();
    return {bytes.constData(), static_cast<size_t>(bytes.size())};
}

QString CleanCanonicalPath(const QString& path)
{
    const QFileInfo info{path};
    const QString canonical{info.canonicalFilePath()};
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

bool IsSameOrInside(const QString& path, const QString& root)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    constexpr Qt::CaseSensitivity sensitivity{Qt::CaseInsensitive};
#else
    constexpr Qt::CaseSensitivity sensitivity{Qt::CaseSensitive};
#endif
    if (root.isEmpty()) return false;
    if (path.compare(root, sensitivity) == 0) return true;
    const QString prefix{root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')};
    return path.startsWith(prefix, sensitivity);
}

backup::Proposal ReadTarget(const QString& path, bool watch_only, const QDateTime& now)
{
    backup::Proposal result;
    result.path = path;
    const QFileInfo info{path};
    result.folder = QDir::toNativeSeparators(info.absolutePath());
    result.file_name = info.fileName();
    if (info.isSymLink() || (info.exists() && !info.isFile())) {
        result.error = backup::Error::UnsupportedTarget;
        return result;
    }
    const QFileInfo parent{info.absolutePath()};
    if (!parent.exists() || !parent.isDir()) {
        result.error = backup::Error::Inspection;
        return result;
    }
    result.exists = info.exists();
    if (result.exists) {
        result.is_wallet_file = backup::IsWalletDatabaseFile(path);
        const QString keep_both{backup::KeepBothPath(path, watch_only, now)};
        result.keep_both_path = keep_both;
        result.keep_both_file_name = QFileInfo{keep_both}.fileName();
    }
    return result;
}

bool IsProtectedDirectoryLocked(const QString& path, const backup::FileGuard& guard)
{
    if (!guard.protected_dirs) return false;
    const QFileInfo info{path};
    const QString resolved{CleanCanonicalPath(info.absolutePath()) + QLatin1Char('/') + info.fileName()};
    for (const QString& protected_dir : guard.protected_dirs()) {
        if (!protected_dir.isEmpty() && IsSameOrInside(resolved, CleanCanonicalPath(protected_dir))) {
            return true;
        }
    }
    return false;
}

bool IsWalletFileLocked(const QString& path, const backup::FileGuard& guard)
{
    if (!guard.wallet_files) return false;
    const fs::path destination{fs::PathFromString(Utf8(path))};
    std::error_code error;
    for (const QString& file : guard.wallet_files()) {
        const std::string utf8 = Utf8(file);
        for (const fs::path& candidate : {fs::PathFromString(utf8), fs::PathFromString(utf8 + "-journal")}) {
            if (fs::equivalent(destination, candidate, error)) return true;
        }
    }
    return false;
}

backup::Proposal ScreenLocked(backup::Proposal proposal, const backup::FileGuard& guard)
{
    if (proposal.error == backup::Error::None && IsProtectedDirectoryLocked(proposal.path, guard)) {
        proposal.error = backup::Error::ProtectedDirectory;
        return proposal;
    }
    if (proposal.error == backup::Error::None && proposal.exists && IsWalletFileLocked(proposal.path, guard)) {
        proposal.error = backup::Error::WalletFile;
    }
    return proposal;
}

} // namespace

bool backup::IsWalletDatabaseFile(const QString& path)
{
    QFile file{path};
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray header{file.read(72)};
    // Core stores the network magic as the SQLite application id.
    if (header.startsWith(QByteArray("SQLite format 3\0", 16)) && header.size() >= 72 &&
        header.mid(68, 4) != QByteArray(4, '\0')) {
        return true;
    }

    // Berkeley DB btree magic, in either byte order, as Core's IsBDBFile.
    if (file.size() < 4096 || header.size() < 16) return false;
    const QByteArray magic{header.mid(12, 4)};
    return magic == QByteArray("\x00\x05\x31\x62", 4) || magic == QByteArray("\x62\x31\x05\x00", 4);
}

QString backup::DefaultFileName(const QString& wallet_name, bool watch_only, const QDate& date)
{
    static const QRegularExpression separators{QStringLiteral("[\\\\/]")};
    static const QRegularExpression reserved{QStringLiteral("[:*?\"<>|]")};
    const QStringList parts{wallet_name.split(separators, Qt::SkipEmptyParts)};
    QString name{parts.isEmpty() ? QString{} : parts.last().trimmed()};
    name.replace(reserved, QStringLiteral("_"));
    if (name.isEmpty()) name = QStringLiteral("wallet");

    const QString stamp{date.toString(QStringLiteral("yyyy-MM-dd"))};
    return watch_only
        ? QStringLiteral("%1-watchonly-%2.dat").arg(name, stamp)
        : QStringLiteral("%1-%2.bak").arg(name, stamp);
}

QString backup::KeepBothPath(const QString& path, bool watch_only, const QDateTime& now)
{
    // A stamp left by an earlier save is replaced, not appended to.
    static const QRegularExpression old_stamp{QStringLiteral("-\\d{4}-\\d{2}-\\d{2}(-\\d{4})?(-\\d+)?$")};
    static const QRegularExpression watch_only_label{QStringLiteral("-watchonly$"), QRegularExpression::CaseInsensitiveOption};
    const QFileInfo info{path};
    QString base{info.completeBaseName()};
    base.remove(old_stamp);
    // The existing file can be the other type, so its label and suffix are not kept.
    base.remove(watch_only_label);
    if (base.isEmpty()) base = QStringLiteral("wallet");
    if (watch_only) base += QStringLiteral("-watchonly");
    const QString stem{base + QLatin1Char('-') + now.toString(QStringLiteral("yyyy-MM-dd-HHmm"))};
    const bool known_suffix{info.suffix().compare(QStringLiteral("bak"), Qt::CaseInsensitive) == 0 ||
                            info.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0};
    const QString suffix{known_suffix ? (watch_only ? QStringLiteral(".dat") : QStringLiteral(".bak"))
                         : info.suffix().isEmpty() ? QString{} : QLatin1Char('.') + info.suffix()};
    const QDir dir{info.absoluteDir()};

    for (int count{1};; ++count) {
        const QString name{count == 1 ? stem + suffix : QStringLiteral("%1-%2%3").arg(stem).arg(count).arg(suffix)};
        const QString candidate{dir.filePath(name)};
        if (!QFileInfo::exists(candidate)) return candidate;
    }
}

backup::Proposal backup::Inspect(const QString& raw, const QString& wallet_name, bool watch_only, const QDateTime& now)
{
    auto invalid = [] {
        Proposal p;
        p.error = Error::InvalidPath;
        return p;
    };
    if (raw.isEmpty() || raw.size() > 32'768 || raw.contains(QChar{0})) {
        return invalid();
    }
    QString path = raw;
    if (path.trimmed().isEmpty()) {
        return invalid();
    }
    if (path.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        path = FilePaths::LocalFilePath(path);
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) {
            return invalid();
        }
    } else if (path.contains(QStringLiteral("://"))) {
        return invalid();
    }
    if (path.contains(QChar{0})) {
        return invalid();
    }

    path = QDir::cleanPath(QFileInfo{path}.absoluteFilePath());
    const QString initial{path};
    const bool directory = QFileInfo{path}.isDir();
    if (directory) {
        path = QDir{path}.filePath(DefaultFileName(wallet_name, watch_only, now.date()));
    } else if (!path.endsWith(QStringLiteral(".bak"), Qt::CaseInsensitive)
               && !path.endsWith(QStringLiteral(".dat"), Qt::CaseInsensitive)) {
        path += watch_only ? QStringLiteral(".dat") : QStringLiteral(".bak");
    }

    auto result = ReadTarget(path, watch_only, now);
    result.renamed = !directory && path != initial;
    return result;
}

backup::Proposal backup::Screen(Proposal proposal, FileGuard& guard)
{
    const std::lock_guard lock{guard.mutex};
    return ScreenLocked(std::move(proposal), guard);
}

backup::WriteResult backup::WriteDetailed(const Proposal& approved,
                                          bool overwrite_approved,
                                          const DetailedProducer& producer,
                                          FileGuard& guard)
{
    if (approved.error != Error::None || approved.path.isEmpty() || (approved.exists && !overwrite_approved)) {
        return {.error = Error::Changed, .producer_error = {}};
    }

    const QString parent = QFileInfo{approved.path}.absolutePath();
    QTemporaryDir staging{QDir{parent}.filePath(QStringLiteral(".bitcoin-backup-XXXXXX"))};
    if (!staging.isValid()) return {.error = Error::Staging, .producer_error = {}};

    const QString staged_path = staging.filePath(QStringLiteral("wallet.backup"));
    const QString producer_error = producer ? producer(Utf8(staged_path)) : QStringLiteral("missing producer");
    if (!producer_error.isEmpty()) return {.error = Error::CoreBackup, .producer_error = producer_error};

    const QFileInfo staged_info{staged_path};
    if (!staged_info.isFile() || staged_info.isSymLink()) return {.error = Error::CoreBackup, .producer_error = {}};
#ifndef Q_OS_WIN
    if (!QFile::setPermissions(staged_path, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        return {.error = Error::Staging, .producer_error = {}};
    }
#endif

    // Serialize the final identity check and install across application wallets.
    const std::lock_guard lock{guard.mutex};
    const auto current = ScreenLocked(ReadTarget(approved.path, /*watch_only=*/false, QDateTime::currentDateTime()), guard);
    if (current.error != Error::None) return {.error = current.error, .producer_error = {}};
    if (current.exists != approved.exists) return {.error = Error::Changed, .producer_error = {}};

    const bool installed = approved.exists
        ? RenameOver(fs::PathFromString(Utf8(staged_path)), fs::PathFromString(Utf8(approved.path)))
        : QFile::rename(staged_path, approved.path);
    if (!installed) return {.error = Error::Install, .producer_error = {}};

    DirectoryCommit(fs::PathFromString(Utf8(parent)));
    return {.error = Error::None, .producer_error = {}};
}

backup::Error backup::Write(const Proposal& approved, bool overwrite_approved, const Producer& producer,
                            FileGuard& guard)
{
    return WriteDetailed(approved, overwrite_approved, [&producer](const std::string& staged_path) -> QString {
        return producer && producer(staged_path) ? QString{} : QStringLiteral("backup failed");
    }, guard).error;
}
