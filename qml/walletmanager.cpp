// Copyright (c) 2024-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <qml/walletmanager.h>

#include <qml/filepaths.h>
#include <qml/guithread.h>
#include <qml/models/externalsignermodel.h>
#include <qml/models/walletbackupmodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/urlopener.h>
#include <qml/util.h>
#include <qml/viewonlyimport.h>
#include <qml/walletsession.h>

#include <chain.h>
#include <common/args.h>
#include <common/settings.h>
#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <support/allocators/secure.h>
#include <univalue.h>
#include <util/fs.h>
#include <util/result.h>
#include <wallet/context.h>
#include <wallet/imports.h>
#include <wallet/scan.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>
#include <util/translation.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMetaObject>
#include <QQmlEngine>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStringList>
#include <QTimer>

struct LoadedWallet {
    WalletSession::Pending session;
    WalletPreferences preferences;
};

struct WalletLoadState {
    std::mutex mutex;
    std::atomic_bool stopping{false};
    std::vector<WalletSession::Pending> tracked_sessions;
    std::atomic<int> pending_handoffs{0};
    // Suppress global wallet-loaded notifications while a create flow finishes setup.
    QString deferred_create_name;

    void track(const WalletSession::Pending& session)
    {
        if (!session) return;
        std::lock_guard lock{mutex};
        tracked_sessions.push_back(session);
    }

    void untrack(const void* session_id)
    {
        if (!session_id) return;
        std::lock_guard lock{mutex};
        std::erase_if(tracked_sessions, [session_id](const WalletSession::Pending& entry) {
            return entry.identity() == session_id;
        });
    }
};

struct ProtectedWalletPaths {
    std::mutex mutex;
    std::vector<QString> dirs;
};

namespace {
void DrainWalletLoadState(NodeSession& node_session, std::shared_ptr<WalletLoadState> state, std::function<void()> on_done)
{
    {
        std::lock_guard lock{state->mutex};
        state->deferred_create_name.clear();
    }
    // Disconnect outside state->mutex: Core serializes NotifyWalletLoaded with
    // wallets_mutex, so callbacks cannot run after disconnect() returns.
    node_session.disconnectWalletLoadHandler();
    std::vector<WalletSession::Pending> sessions;
    {
        std::lock_guard lock{state->mutex};
        sessions = std::exchange(state->tracked_sessions, {});
    }
    if (sessions.empty()) {
        if (on_done) on_done();
        return;
    }
    auto remaining = std::make_shared<std::atomic<size_t>>(sessions.size());
    auto done = std::make_shared<std::function<void()>>(std::move(on_done));
    auto finish_one = [remaining, done] {
        if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1 && *done) {
            auto fn = std::exchange(*done, {});
            fn();
        }
    };
    for (auto& session : sessions) {
        if (!session) {
            finish_one();
            continue;
        }
        session.closeAndDrainOnWorker(/*remove_wallet=*/false, finish_one);
    }
}

WalletQmlModel::KeyScheme KeySchemeForSession(const WalletSession::Pending& session)
{
    if (session.isExternalSignerKeyScheme()) return WalletQmlModel::KeyScheme::ExternalSigner;
    if (session.privateKeysDisabled()) return WalletQmlModel::KeyScheme::WatchOnly;
    if (session.isMultiKey()) return WalletQmlModel::KeyScheme::MultiKey;
    return WalletQmlModel::KeyScheme::SingleKey;
}

struct WalletCommandResult {
    bool handoff_started{false};
    QString error;
    QString original_error;
    QString warnings;
    QString resolved_target;
    bool migration_required{false};
    bool passphrase_required{false};
    bool needs_passphrase{false};
    bool shutdown_requested{false};
};

QString NormalizeWalletPathHelper(const QString& path)
{
    if (path.isEmpty()) {
        return {};
    }

    const QString normalized = FilePaths::LocalFilePath(path);
    if (normalized.isEmpty()) return {};
    return QFileInfo(normalized).absoluteFilePath();
}

QString JoinWarnings(const std::vector<bilingual_str>& warnings)
{
    QStringList lines;
    for (const auto& warning : warnings) {
        if (!warning.translated.empty()) {
            lines.append(QString::fromStdString(warning.translated));
        }
    }
    return lines.join('\n');
}

bool IsBackupLikeFile(const QFileInfo& file_info)
{
    const QString file_name = file_info.fileName().toLower();
    return file_name.endsWith(".bak") || file_name.endsWith(".legacy.bak");
}

bool ErrorContains(const QString& error, const QString& needle)
{
    return error.contains(needle, Qt::CaseInsensitive);
}

bool IsLegacyWalletImportError(const QString& error)
{
    // Match Bitcoin Core's legacy/BDB wallet errors (walletdb.cpp and wallet.cpp)
    // rather than a bare "migrat" substring that could appear in a file or wallet name.
    return ErrorContains(error, QStringLiteral("the wallet appears to be a legacy wallet"))
        || ErrorContains(error, QStringLiteral("wallet is a legacy wallet"))
        || ErrorContains(error, QStringLiteral("wallet migration tool"))
        || ErrorContains(error, QStringLiteral("(migratewallet rpc"));
}

bool IsLegacyMigrationBackupFilename(std::string_view filename, std::string_view prefix)
{
    constexpr std::string_view suffix{".legacy.bak"};
    if (prefix.empty() || filename.size() <= prefix.size() + 1 + suffix.size()) {
        return false;
    }
    if (!filename.starts_with(prefix) || filename[prefix.size()] != '_' || !filename.ends_with(suffix)) {
        return false;
    }
    const std::string_view timestamp = filename.substr(
        prefix.size() + 1, filename.size() - prefix.size() - 1 - suffix.size());
    return std::all_of(timestamp.begin(), timestamp.end(), [](unsigned char ch) {
        return std::isdigit(ch) != 0;
    });
}

QString InferWalletLoadTarget(interfaces::WalletLoader& loader, const QString& normalized_path)
{
    const QFileInfo selected_path(normalized_path);
    if (!selected_path.exists()) {
        return {};
    }

    const QString wallet_dir_path = QDir::cleanPath(
        QFileInfo(QString::fromStdString(loader.getWalletDir())).absoluteFilePath());
    const QDir wallet_dir(wallet_dir_path);

    auto walletTargetFromDir = [&wallet_dir, &wallet_dir_path](const QString& dir_path) {
        QString clean_dir_path = QDir::cleanPath(dir_path);
        QString relative_path = wallet_dir.relativeFilePath(clean_dir_path);
        if (!relative_path.startsWith("..") && relative_path != ".") {
            return relative_path;
        }
        if (clean_dir_path == wallet_dir_path) {
            return clean_dir_path;
        }
        return clean_dir_path;
    };

    if (selected_path.isDir()) {
        return walletTargetFromDir(selected_path.absoluteFilePath());
    }

    if (!selected_path.isFile() || IsBackupLikeFile(selected_path)) {
        return {};
    }

    QString file_name = selected_path.fileName();
    const QString parent_dir_path = QDir::cleanPath(selected_path.dir().absolutePath());

    if (file_name.compare("wallet.dat", Qt::CaseInsensitive) == 0) {
        const QString relative_parent = wallet_dir.relativeFilePath(parent_dir_path);
        if (!relative_parent.startsWith("..") || parent_dir_path == wallet_dir_path) {
            return walletTargetFromDir(parent_dir_path);
        }
        return {};
    }

    if (parent_dir_path == wallet_dir_path) {
        return file_name;
    }

    return {};
}

QString ResolveManagedWalletReference(interfaces::WalletLoader& loader, const QString& path, QString* wallet_format = nullptr)
{
    if (wallet_format) {
        wallet_format->clear();
    }

    if (path.isEmpty()) {
        return {};
    }

    const QString candidate = QDir::cleanPath(path);
    const auto wallet_dir_entries = loader.listWalletDir();

    for (const auto& [wallet_path, format] : wallet_dir_entries) {
        const QString listed_wallet = QDir::cleanPath(QString::fromStdString(wallet_path));
        if (listed_wallet == candidate) {
            if (wallet_format) {
                *wallet_format = QString::fromStdString(format);
            }
            return listed_wallet;
        }
    }

    const QString normalized_path = NormalizeWalletPathHelper(path);
    if (normalized_path.isEmpty() || !QFileInfo::exists(normalized_path)) {
        return {};
    }

    QString load_target = InferWalletLoadTarget(loader, normalized_path);
    if (load_target.isEmpty()) {
        return {};
    }

    const QString clean_load_target = QDir::cleanPath(load_target);
    for (const auto& [wallet_path, format] : wallet_dir_entries) {
        const QString listed_wallet = QDir::cleanPath(QString::fromStdString(wallet_path));
        if (listed_wallet == clean_load_target) {
            if (wallet_format) {
                *wallet_format = QString::fromStdString(format);
            }
            break;
        }
    }

    return load_target;
}

// The lowest height from which the node has every block up to the tip, or
// nullopt when it has them all. A pruned node dropped the older ones, and an
// assumeutxo node may not have them yet.
std::optional<int> FirstStoredHeight(interfaces::Chain& chain)
{
    // Like the wallet's check at load, only walk the blocks when some can be missing.
    if (!chain.havePruned() && !chain.hasAssumedValidChain()) return std::nullopt;
    const std::optional<int> tip{chain.getHeight()};
    if (!tip) return std::nullopt;
    int height{*tip};
    while (height > 0 && chain.haveBlockOnDisk(height - 1)) --height;
    if (height == 0) return std::nullopt;
    return height;
}

// The import rescans from the oldest timestamp, so it needs the blocks from then.
bool ScanBlocksMissing(interfaces::Chain& chain, std::optional<int> first_stored, std::optional<int64_t> oldest)
{
    int height{0};
    if (!first_stored || !oldest ||
        !chain.findFirstBlockWithTimeAndHeight(*oldest - TIMESTAMP_WINDOW, 0, interfaces::FoundBlock().height(height))) {
        return false;
    }
    return height < *first_stored;
}

// The oldest birth time whose rescan starts at a stored block, or nullopt for any.
std::optional<int64_t> EarliestScanTime(interfaces::Chain& chain)
{
    const std::optional<int> first{FirstStoredHeight(chain)};
    int64_t max_time{0};
    // One lookup, since getBlockHash() asserts if the chain got shorter in between.
    if (!first || !chain.findFirstBlockWithTimeAndHeight(0, *first - 1, interfaces::FoundBlock().maxTime(max_time))) return std::nullopt;
    // The rescan starts at the first block with a later maximum time than this, less the window.
    return max_time + TIMESTAMP_WINDOW + 1;
}

std::optional<fs::path> RemoveWalletFiles(const std::string& name, const std::vector<fs::path>& files)
{
    std::optional<fs::path> left;
    for (const fs::path& file : files) {
        std::error_code error;
        // A file that isn't there, like an unused journal, gives no error.
        if (!fs::remove(file, error) && error) left = file.parent_path();
    }
    std::error_code error;
    // Removed only when empty. Files left in it that are not the database stay.
    if (!name.empty() && !files.empty() && !left) fs::remove(files.front().parent_path(), error);
    return left;
}

// remove() only unloads the wallet. Its files are deleted too, so the name can
// be used again. Returns the directory of database files that couldn't be.
std::optional<fs::path> DiscardCreatedWallet(interfaces::WalletLoader& loader, std::unique_ptr<interfaces::Wallet> wallet)
{
    const std::string name{wallet->getWalletName()};
    wallet::WalletContext* context{loader.context()};
    std::shared_ptr<wallet::CWallet> shared{context ? wallet::GetWallet(*context, name) : nullptr};
    wallet->remove();
    wallet.reset();
    if (!shared) return std::nullopt;
    const std::vector<fs::path> files{shared->GetDatabase().Files()};
    // The database closes once the last reference is gone.
    wallet::WaitForDeleteWallet(std::move(shared));
    return RemoveWalletFiles(name, files);
}

QString UndeletedWalletText(const fs::path& directory)
{
    //: %1 is a folder.
    return WalletManager::tr("Its wallet files couldn't be deleted, so its name stays taken. Delete them from %1 to use it again.")
        .arg(QString::fromStdString(fs::PathToString(directory)));
}

// A view-only import saves its descriptors before it rescans. The wallet's
// best block is already the tip then, so after a crash it would load without
// the older transactions. This records where the rescan starts until it ends,
// and whether every descriptor was saved.
struct PendingImport {
    int64_t start{0};
    bool installed{false};
};

// The marker belongs to the wallet file, not to its name.
std::string WalletPath(interfaces::WalletLoader& loader, const std::string& wallet_name)
{
    const fs::path path{fs::PathFromString(loader.getWalletDir()) / fs::PathFromString(wallet_name)};
    std::error_code error;
    const fs::path canonical{fs::weakly_canonical(path, error)};
    return fs::PathToString(error ? path : canonical);
}

QString PendingImportKey(const std::string& wallet_path)
{
    return QStringLiteral("pendingViewOnlyImports/%1").arg(QString::fromLatin1(QByteArray::fromStdString(wallet_path).toHex()));
}

bool WritePendingImport(QSettings& settings, const std::string& wallet_path, std::optional<PendingImport> pending)
{
    const QString key{PendingImportKey(wallet_path)};
    settings.remove(key);
    if (pending) {
        settings.setValue(key + QStringLiteral("/start"), qlonglong(pending->start));
        settings.setValue(key + QStringLiteral("/installed"), pending->installed);
    }
    settings.sync();
    return settings.status() == QSettings::NoError;
}

std::optional<PendingImport> ReadPendingImport(QSettings& settings, const std::string& wallet_path)
{
    const QString key{PendingImportKey(wallet_path)};
    const QVariant start{settings.value(key + QStringLiteral("/start"))};
    if (!start.isValid()) return std::nullopt;
    return PendingImport{start.toLongLong(), settings.value(key + QStringLiteral("/installed")).toBool()};
}

// What the wallet takes as now for an import: the median time of the tip.
int64_t ChainNow(interfaces::WalletLoader& loader)
{
    wallet::WalletContext* context{loader.context()};
    int64_t time{0};
    if (context && context->chain) {
        interfaces::Chain& chain{*context->chain};
        // One lookup, since getBlockHash() asserts if the chain got shorter in between.
        if (const std::optional<int> height{chain.getHeight()};
            height && chain.findFirstBlockWithTimeAndHeight(0, *height, interfaces::FoundBlock().mtpTime(time))) {
            return time;
        }
    }
    return QDateTime::currentSecsSinceEpoch();
}

ImportRescanResult ResumeImport(interfaces::Wallet& wallet_iface, int64_t time, RescanControl& control,
                                const std::function<void(int)>& progress)
{
    using Status = ImportRescanResult::Status;
    wallet::CWallet* wallet{wallet_iface.wallet()};
    if (!wallet) return {Status::Stopped};
    wallet::WalletRescanReserver reserver{*wallet};
    // Another rescan of this wallet is running.
    if (!reserver.reserve()) return {Status::Failed};
    if (!control.attach([&wallet_iface] { wallet_iface.abortRescan(); })) return {Status::Stopped};
    // The abort refers to this frame, and Scan can throw.
    const auto detach{qScopeGuard([&control] { control.detach(); })};
    const auto progress_handler{wallet_iface.handleShowProgress(
        [&progress](const std::string&, int percent) { progress(percent); })};
    int start_height{0};
    uint256 start_block;
    if (!wallet->chain().findFirstBlockWithTimeAndHeight(time - TIMESTAMP_WINDOW, 0,
                                                         interfaces::FoundBlock().hash(start_block).height(start_height))) {
        return {Status::Done};
    }
    const wallet::ScanResult result{wallet->Scanner().Scan(start_block, start_height, /*max_height=*/{}, reserver, /*save_progress=*/true)};
    if (result.status == wallet::ScanResult::SUCCESS) return {Status::Done};
    if (result.status == wallet::ScanResult::FAILURE) return {Status::Failed};
    int64_t last_time{0};
    const bool checkpoint{result.last_failed_block.IsNull() && !result.last_scanned_block.IsNull() &&
                          wallet->chain().findBlock(result.last_scanned_block, interfaces::FoundBlock().time(last_time))};
    return {Status::Stopped, checkpoint ? std::optional<int64_t>{last_time} : std::nullopt};
}

QString ImportErrorText(const wallet::ImportError& error)
{
    const bilingual_str& message{error.wallet_error.message};
    return QString::fromStdString(message.translated.empty() ? message.original : message.translated);
}
} // namespace

OpenWalletsModel::OpenWalletsModel(QObject* parent)
    : QAbstractListModel(parent)
{
    QQmlEngine::setObjectOwnership(this, QQmlEngine::CppOwnership);
}

int OpenWalletsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_wallets.size());
}

QVariant OpenWalletsModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.parent().isValid() || index.column() != 0
        || index.row() < 0 || index.row() >= static_cast<int>(m_wallets.size())) {
        return {};
    }
    if (role == WalletRole) {
        return QVariant::fromValue(m_wallets[static_cast<size_t>(index.row())]);
    }
    return {};
}

QHash<int, QByteArray> OpenWalletsModel::roleNames() const
{
    return {
        {WalletRole, QByteArrayLiteral("wallet")},
    };
}

void OpenWalletsModel::appendWallet(WalletQmlModel* wallet)
{
    if (!wallet || !wallet->available()) return;
    if (std::find(m_wallets.begin(), m_wallets.end(), wallet) != m_wallets.end()) {
        return;
    }
    QQmlEngine::setObjectOwnership(wallet, QQmlEngine::CppOwnership);
    const int row = static_cast<int>(m_wallets.size());
    beginInsertRows(QModelIndex{}, row, row);
    m_wallets.push_back(wallet);
    endInsertRows();
    connect(wallet, &WalletQmlModel::availableChanged, this, [this, wallet]() {
        if (!wallet->available()) {
            removeWallet(wallet);
        }
    });
    connect(wallet, &QObject::destroyed, this, [this, wallet]() {
        removeWallet(wallet);
    });
}

void OpenWalletsModel::removeWallet(WalletQmlModel* wallet)
{
    if (!wallet) return;
    const auto it = std::find(m_wallets.begin(), m_wallets.end(), wallet);
    if (it == m_wallets.end()) return;
    disconnect(wallet, nullptr, this, nullptr);
    const int row = static_cast<int>(it - m_wallets.begin());
    beginRemoveRows(QModelIndex{}, row, row);
    m_wallets.erase(it);
    endRemoveRows();
}

bool RescanControl::attach(std::function<void()> abort)
{
    const std::lock_guard lock{m_mutex};
    if (m_cancelled) return false;
    m_abort = std::move(abort);
    return true;
}

void RescanControl::detach()
{
    std::unique_lock lock{m_mutex};
    m_cv.wait(lock, [this] { return !m_aborting; });
    m_abort = nullptr;
}

void RescanControl::markCancelled()
{
    const std::lock_guard lock{m_mutex};
    m_cancelled = true;
}

void RescanControl::cancel()
{
    std::function<void()> abort;
    {
        const std::lock_guard lock{m_mutex};
        m_cancelled = true;
        abort = std::move(m_abort);
        if (!abort) return;
        m_aborting = true;
    }
    const auto finish = qScopeGuard([this] {
        {
            const std::lock_guard lock{m_mutex};
            m_aborting = false;
        }
        m_cv.notify_all();
    });
    abort();
}

bool RescanControl::cancelled() const
{
    const std::lock_guard lock{m_mutex};
    return m_cancelled;
}

WalletManager::WalletManager(NodeSession& session, PreferencesStore& preferences, const UrlOpener& url_opener, QObject* parent,
                             ResumeImportFn resume_import)
    : QObject(parent)
    , m_session(session)
    , m_preferences(preferences)
    , m_drain_target(std::make_shared<std::atomic<WalletManager*>>(this))
    , m_inflight_preferences_ops(std::make_shared<std::atomic<int>>(0))
    , m_command_task(session.walletLifecycleExecutor(), execution::TaskPolicy::RejectIfBusy)
    , m_history_start_task(session.normalExecutor(), execution::TaskPolicy::CancelPrevious)
    , m_empty_wallet(new WalletQmlModel(this))
    , m_selected_wallet(m_empty_wallet)
    , m_load_state(std::make_shared<WalletLoadState>())
    , m_protected_wallet_paths(std::make_shared<ProtectedWalletPaths>())
    , m_url_opener(url_opener)
    , m_resume_import_fn(std::move(resume_import))
{
    QQmlEngine::setObjectOwnership(m_empty_wallet, QQmlEngine::CppOwnership);
    m_backup_file_guard->protected_dirs = [protected_paths = m_protected_wallet_paths]() {
        const std::lock_guard lock{protected_paths->mutex};
        return protected_paths->dirs;
    };
    m_backup_file_guard->wallet_files = [protected_paths = m_protected_wallet_paths]() {
        std::vector<QString> dirs;
        {
            const std::lock_guard lock{protected_paths->mutex};
            dirs = protected_paths->dirs;
        }
        std::vector<QString> files;
        for (const QString& dir : dirs) {
            if (dir.isEmpty()) continue;
            const QFileInfo info{dir};
            if (info.isFile()) {
                files.push_back(dir);
                continue;
            }
            if (!info.isDir()) continue;
            QDirIterator it(dir, {QStringLiteral("wallet.dat")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                files.push_back(it.next());
            }
        }
        return files;
    };
    m_empty_wallet->setNodeSession(&m_session);
    m_preferences.post([target = m_drain_target](QSettings& settings) {
        QHash<QString, QString> aliases;
        settings.beginGroup(QStringLiteral("walletDisplayNames"));
        for (const QString& key : settings.childKeys()) {
            const QString val = settings.value(key).toString().trimmed();
            if (!val.isEmpty()) aliases.insert(key.trimmed(), val);
        }
        settings.endGroup();
        guithread::PostToGui([target, aliases = std::move(aliases)]() mutable {
            if (auto* self = target->load(std::memory_order_acquire)) {
                self->m_display_names = std::move(aliases);
                for (WalletQmlModel* w : self->m_wallets) self->applyWalletDisplayName(w);
                Q_EMIT self->walletDisplayNamesChanged();
            }
        });
    });
}

WalletManager::~WalletManager()
{
    m_drain_target->store(nullptr, std::memory_order_release);
    beginShutdown();
    m_retiring_wallets.remove(m_empty_wallet);
    qDeleteAll(m_retiring_wallets);
    m_retiring_wallets.clear();
    delete m_empty_wallet;
}

void WalletManager::setSelectedWallet(QString path, QString wallet_format)
{
    if (m_retiring_wallet_names.contains(path)) {
        const QString error = tr("This wallet is still closing.");
        setWalletLoadError(error);
        Q_EMIT walletLoadStateChanged(path, WalletListModel::LoadState::LoadError, error);
        return;
    }
    if (!m_initialized) {
        setWalletLoadError(tr("Wallets are still loading. Try again in a moment."));
        return;
    }

    if (!m_wallets.empty()) {
        for (WalletQmlModel* wallet : m_wallets) {
            if (wallet->name() == path) {
                clearWalletLoadStatus();
                m_selected_wallet = wallet;
                Q_EMIT selectedWalletChanged();
                return;
            }
        }
    }

    if (walletOperationInProgress()) {
        return;
    }

    startWalletLoad(path, wallet_format);
}

bool WalletManager::isWalletOpen(const QString& path)
{
    if (path.trimmed().isEmpty()) {
        return false;
    }

    for (WalletQmlModel* wallet : m_wallets) {
        if (wallet->name() == path) {
            return true;
        }
    }
    return false;
}

void WalletManager::publishWalletInfo(WalletQmlModel* wallet_model)
{
    if (!wallet_model) return;
    Q_EMIT walletInfoChanged(
        wallet_model->name(),
        wallet_model->balanceSatoshi(),
        static_cast<int>(wallet_model->keySchemeKind()));
}

void WalletManager::publishOpenWalletsInfo()
{
    const auto snapshot = m_wallets;
    for (WalletQmlModel* wallet_model : snapshot) {
        publishWalletInfo(wallet_model);
    }
}

void WalletManager::subscribeWalletInfo(WalletQmlModel* wallet_model)
{
    if (!wallet_model) return;
    // Sender is the wallet model, so Qt auto-disconnects when the model is
    // destroyed in closeWallet/unloadWallets.
    QObject::connect(wallet_model, &WalletQmlModel::balanceChanged,
                     this, [this, wallet_model]() {
                         publishWalletInfo(wallet_model);
                     });
}

QString WalletManager::walletLocationPath(const WalletQmlModel* wallet) const
{
    if (!wallet || wallet == m_empty_wallet) {
        return {};
    }
    return walletLocationPath(wallet->name().trimmed());
}

QString WalletManager::walletLocationPath(const QString& name) const
{
    if (name.isEmpty()) {
        return {};
    }

    QFileInfo wallet_path{name};
    if (!wallet_path.isAbsolute()) {
        const QDir wallet_dir{m_wallet_dir};
        wallet_path = QFileInfo{wallet_dir.filePath(name)};
    }

    return wallet_path.absoluteFilePath();
}

void WalletManager::syncBackupFileGuard()
{
    std::vector<QString> dirs;
    if (!m_wallet_dir.isEmpty()) {
        dirs.push_back(m_wallet_dir);
    }
    for (const WalletQmlModel* loaded : m_wallets) {
        if (!loaded || loaded == m_empty_wallet) continue;
        // Keep the exact wallet name: trimming could name a different folder.
        const QString location = walletLocationPath(loaded->name());
        if (!location.isEmpty()) dirs.push_back(location);
    }
    for (const QString& retiring : m_retiring_wallet_names) {
        const QString location = walletLocationPath(retiring);
        if (!location.isEmpty()) dirs.push_back(location);
    }
    const std::lock_guard lock{m_protected_wallet_paths->mutex};
    m_protected_wallet_paths->dirs = std::move(dirs);
}

bool WalletManager::openWalletLocation(WalletQmlModel* wallet)
{
    clearWalletLocationOpenError();

    const QString wallet_path{walletLocationPath(wallet)};
    if (wallet_path.isEmpty()) {
        setWalletLocationOpenError(tr("No wallet file is available to view."));
        return false;
    }

    const QFileInfo wallet_location{wallet_path};
    if (!wallet_location.exists()) {
        setWalletLocationOpenError(tr("Wallet file not found: %1").arg(wallet_path));
        return false;
    }

    const QString open_path = wallet_location.isDir()
        ? wallet_location.absoluteFilePath()
        : wallet_location.absolutePath();
    if (!m_url_opener.openLocalPath(open_path)) {
        setWalletLocationOpenError(tr("Could not open wallet file location."));
        return false;
    }

    return true;
}

void WalletManager::clearWalletLocationOpenError()
{
    setWalletLocationOpenError({});
}

void WalletManager::closeWallet(const QString& path)
{
    if (!m_initialized) {
        setWalletLoadError(tr("Wallets are still loading. Try again in a moment."));
        return;
    }

    // Core announces an imported wallet before the restore returns, and the
    // result would add the closed wallet back.
    if (walletImportInProgress() && path.trimmed() == m_importing_wallet_name) {
        return;
    }

    clearWalletLoadStatus();
    clearWalletMigrationStatus();

    const auto wallet_it = std::find_if(m_wallets.begin(), m_wallets.end(), [&](WalletQmlModel* wallet) {
        return wallet->name() == path;
    });
    if (wallet_it == m_wallets.end()) {
        return;
    }
    WalletQmlModel* wallet_to_close = *wallet_it;

    removeWalletModel(wallet_to_close, true);
}

QString WalletManager::walletDisplayName(const QString& path) const
{
    const QString trimmed_path = path.trimmed();
    if (trimmed_path.isEmpty()) {
        return {};
    }

    const auto it = m_display_names.constFind(trimmed_path);
    return (it != m_display_names.constEnd() && !it->isEmpty()) ? *it : trimmed_path;
}

bool WalletManager::setWalletDisplayName(const QString& path, const QString& display_name)
{
    if (m_shutting_down) {
        return false;
    }
    const QString trimmed_path = path.trimmed();
    if (trimmed_path.isEmpty()) {
        return false;
    }

    const QString trimmed_name = display_name.trimmed();
    const QString key = walletDisplayNameKey(trimmed_path);
    if (trimmed_name.isEmpty() || trimmed_name == trimmed_path) {
        m_display_names.remove(trimmed_path);
        m_preferences.post([key](QSettings& settings) {
            settings.remove(key);
            settings.sync();
        });
    } else {
        m_display_names.insert(trimmed_path, trimmed_name);
        m_preferences.post([key, trimmed_name](QSettings& settings) {
            settings.setValue(key, trimmed_name);
            settings.sync();
        });
    }

    for (WalletQmlModel* wallet : m_wallets) {
        if (wallet->name() == trimmed_path) {
            applyWalletDisplayName(wallet);
        }
    }

    Q_EMIT walletDisplayNamesChanged();
    return true;
}

WalletQmlModel* WalletManager::selectedWallet() const
{
    return m_selected_wallet;
}

QList<QObject*> WalletManager::openWallets() const
{
    return QList<QObject*>(m_wallets.begin(), m_wallets.end());
}

void WalletManager::unloadWallets()
{
    beginShutdown();
}

void WalletManager::beginShutdown()
{
    if (m_shutting_down) return;
    m_shutting_down = true;
    m_load_state->stopping.store(true, std::memory_order_release);
    m_initialized = false;
    Q_EMIT initializedChanged();
    if (m_selected_wallet != m_empty_wallet) {
        m_selected_wallet = m_empty_wallet;
        Q_EMIT selectedWalletChanged();
    }
    auto deferred = std::exchange(m_deferred_loaded_wallets, {});
    for (auto& loaded : deferred) {
        loaded.preferences.beginShutdown();
        retireSession(std::move(loaded.session));
    }
    const auto wallets = m_wallets;
    for (auto* wallet : wallets) removeWalletModel(wallet);
    retireWallet(m_empty_wallet, false);
    cancelViewOnlyImport();
    m_command_task.stop();
    m_history_start_task.stop();
    // Sweep 1: disconnect the load-wallet handler and close tracked unadopted
    // sessions directly on the elastic pool rather than the wallet lifecycle
    // strand so an in-flight migration rollback blocked in WaitForDeleteWallet
    // unblocks.
    if (!m_session.pool().post([node_session = &m_session, state = m_load_state, target = m_drain_target] {
            DrainWalletLoadState(*node_session, state, [target] {
                guithread::PostToGui([target] {
                    if (auto* self = target->load(std::memory_order_acquire)) {
                        self->m_notifications_drained = true;
                        self->checkShutdownFinished();
                    }
                });
            });
        })) {
        m_notifications_drained = true;
    }
    // Sweep 2: after wallet lifecycle strand drains, catch any handler or
    // session created by an already-running initialize() or wallet command.
    m_session.closeWalletLifecycle([node_session = &m_session, state = m_load_state, target = m_drain_target] {
        DrainWalletLoadState(*node_session, state, [target] {
            guithread::PostToGui([target] {
                if (auto* self = target->load(std::memory_order_acquire)) {
                    self->m_manager_drained = true;
                    self->checkShutdownFinished();
                }
            });
        });
    });
}

void WalletManager::retireSession(WalletSession::Pending session, bool remove_wallet)
{
    if (!session) return;
    m_load_state->untrack(session.identity());
    ++m_retiring_sessions;
    session.close(remove_wallet, [target = m_drain_target] {
        if (auto* self = target->load(std::memory_order_acquire)) {
            --self->m_retiring_sessions;
            self->checkShutdownFinished();
        }
    });
}

bool WalletManager::startCommandWalletHandoff(
    NodeSession* node_session,
    PreferencesStore* preferences,
    const std::shared_ptr<WalletLoadState>& load_state,
    const std::shared_ptr<std::atomic<WalletManager*>>& target,
    std::unique_ptr<interfaces::Wallet> wallet,
    std::function<void(WalletManager&, LoadedWallet, bool ready)> on_gui_complete)
{
    auto session = WalletSession::CreatePending(node_session->pool(), std::move(wallet), node_session);
    if (!session) return false;
    bool stopping{false};
    {
        std::lock_guard lock{load_state->mutex};
        load_state->tracked_sessions.push_back(session);
        stopping = load_state->stopping.load(std::memory_order_acquire);
        if (!stopping) {
            load_state->pending_handoffs.fetch_add(1, std::memory_order_acq_rel);
        }
    }
    if (stopping) {
        session.close(/*remove_wallet=*/false);
        return true;
    }
    session.prepareAsync([target, load_state, preferences, on_gui_complete = std::move(on_gui_complete)](
                             WalletSession::Pending prepared, bool ready) mutable {
        if (!ready || load_state->stopping.load(std::memory_order_acquire)) {
            if (ready) {
                prepared.close(/*remove_wallet=*/false);
            } else {
                load_state->untrack(prepared.identity());
            }
            if (load_state->stopping.load(std::memory_order_acquire)) {
                load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                guithread::PostToGui([target] {
                    if (auto* self = target->load(std::memory_order_acquire)) {
                        self->checkShutdownFinished();
                    }
                });
                return;
            }
            guithread::PostToGui([target, load_state, on_gui_complete = std::move(on_gui_complete)]() mutable {
                auto* self = target->load(std::memory_order_acquire);
                if (self && !self->m_shutting_down && on_gui_complete) {
                    on_gui_complete(*self, LoadedWallet{}, false);
                }
                load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                if (self) self->checkShutdownFinished();
            });
            return;
        }
        WalletPreferences wallet_prefs{prepared.walletName(), *preferences, &gArgs};
        LoadedWallet loaded{std::move(prepared), std::move(wallet_prefs)};
        guithread::PostToGui([target, load_state, loaded = std::move(loaded), on_gui_complete = std::move(on_gui_complete)]() mutable {
            auto* self = target->load(std::memory_order_acquire);
            if (!self || self->m_shutting_down) {
                loaded.preferences.beginShutdown();
                if (self) {
                    self->retireSession(std::move(loaded.session));
                } else if (loaded.session) {
                    loaded.session.close(/*remove_wallet=*/false);
                }
                load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                if (self) self->checkShutdownFinished();
                return;
            }
            if (on_gui_complete) {
                on_gui_complete(*self, std::move(loaded), true);
            }
            load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
            self->checkShutdownFinished();
        });
    });
    return true;
}

void WalletManager::retireWallet(WalletQmlModel* model, bool remove)
{
    if (!model || m_retiring_wallets.contains(model)) return;
    m_retiring_wallets.insert(model);
    const auto name = model->name();
    if (model != m_empty_wallet) m_retiring_wallet_names.insert(name);
    syncBackupFileGuard();
    connect(model, &WalletQmlModel::shutdownFinished, this, [this, model, name] {
        m_retiring_wallets.remove(model);
        m_retiring_wallet_names.remove(name);
        syncBackupFileGuard();
        if (model != m_empty_wallet) model->deleteLater();
        checkShutdownFinished();
    });
    model->beginShutdown(remove);
}

void WalletManager::checkShutdownFinished()
{
    if (!m_shutting_down || !m_manager_drained || !m_notifications_drained ||
        m_inflight_preferences_ops->load(std::memory_order_acquire) != 0 ||
        !m_retiring_wallets.empty() || m_retiring_sessions > 0 ||
        m_load_state->pending_handoffs.load(std::memory_order_acquire) > 0 ||
        m_shutdown_complete) {
        return;
    }
    if (!m_preferences_drained) {
        if (!m_preferences_draining) {
            m_preferences_draining = true;
            auto deliver = [target = m_drain_target] {
                guithread::PostToGui([target] {
                    if (auto* self = target->load(std::memory_order_acquire)) {
                        self->m_preferences_drained = true;
                        self->checkShutdownFinished();
                    }
                });
            };
            if (!m_preferences.strand().post(deliver)) {
                m_preferences.strand().whenDrained(std::move(deliver));
            }
        }
        return;
    }
    m_shutdown_complete = true;
    Q_EMIT walletsDrained();
}

void WalletManager::registerWalletModel(WalletQmlModel* wallet_model)
{
    if (!wallet_model) return;
    QQmlEngine::setObjectOwnership(wallet_model, QQmlEngine::CppOwnership);
    if (wallet_model->backup()) {
        wallet_model->backup()->setFileGuard(m_backup_file_guard);
    }
    connect(wallet_model, &WalletQmlModel::walletUnloaded, this, [this, wallet_model]() {
        removeWalletModel(wallet_model);
    }, Qt::QueuedConnection);
    resumeInterruptedImport(wallet_model);
}

void WalletManager::resumeInterruptedImport(WalletQmlModel* wallet_model)
{
    if (!wallet_model || m_shutting_down) return;
    const auto session = wallet_model->walletSession();
    if (!session || session->isClosing() || session->backgroundActive()) return;
    const QString name{wallet_model->name()};
    if (m_pending_import_lookups.contains(name)) return;
    m_pending_import_lookups.insert(name);

    const QPointer<WalletQmlModel> model{wallet_model};
    const auto target = m_drain_target;
    const auto inflight = m_inflight_preferences_ops;
    auto finish_lookup = [target, inflight, model, name](std::string path, std::optional<PendingImport> pending) {
        guithread::PostToGui([target, inflight, model, name, path = std::move(path), pending] {
            inflight->fetch_sub(1, std::memory_order_acq_rel);
            auto* self = target->load(std::memory_order_acquire);
            if (!self) return;
            self->m_pending_import_lookups.remove(name);
            if (self->m_shutting_down) {
                self->checkShutdownFinished();
                return;
            }
            if (!model || !model->available() || !pending) return;
            // Rescanning can't add the descriptors that were never saved.
            if (!pending->installed) {
                model->setHistoryRecovery(QStringLiteral("incomplete"));
                return;
            }
            self->startHistoryRecoveryRescan(model, name, path, pending->start);
        });
    };

    inflight->fetch_add(1, std::memory_order_acq_rel);
    if (!m_session.post([preferences = &m_preferences, name, finish_lookup](interfaces::Node& node) {
        const std::string path{WalletPath(node.walletLoader(), name.toStdString())};
        if (!preferences->post([path, finish_lookup](QSettings& settings) {
            finish_lookup(path, ReadPendingImport(settings, path));
        })) {
            finish_lookup(path, std::nullopt);
        }
    })) {
        m_pending_import_lookups.remove(name);
        inflight->fetch_sub(1, std::memory_order_acq_rel);
    }
}

void WalletManager::startHistoryRecoveryRescan(WalletQmlModel* wallet_model, const QString& name,
                                               const std::string& path, int64_t start)
{
    if (!wallet_model || m_shutting_down) return;
    const auto session = wallet_model->walletSession();
    if (!session || session->isClosing() || session->backgroundActive()) return;

    auto control{std::make_shared<RescanControl>()};
    auto result_out{std::make_shared<ImportRescanResult>(ImportRescanResult{ImportRescanResult::Status::Failed})};
    wallet_model->setHistoryRecovery(QStringLiteral("running"));

    const QPointer<WalletQmlModel> model{wallet_model};
    const auto target = m_drain_target;
    const auto inflight = m_inflight_preferences_ops;
    auto progress = [model](int percent) {
        guithread::PostToGui([model, percent] {
            if (model && model->historyRecovery() == QStringLiteral("running")) {
                model->setHistoryRecovery(QStringLiteral("running"), percent < 100 ? percent : -1);
            }
        });
    };
    const auto post_finished = [target, inflight, model](bool failed) {
        guithread::PostToGui([target, inflight, model, failed] {
            inflight->fetch_sub(1, std::memory_order_acq_rel);
            if (model) model->setHistoryRecovery(failed ? QStringLiteral("failed") : QString{});
            if (auto* self = target->load(std::memory_order_acquire)) {
                self->checkShutdownFinished();
            }
        });
    };

    inflight->fetch_add(1, std::memory_order_acq_rel);
    const bool started = session->runBackground(
        [resume = m_resume_import_fn, name_str = name.toStdString(), start, control,
         progress = std::move(progress), result_out](interfaces::Wallet& wallet) mutable {
            try {
                *result_out = resume
                    ? resume(name_str, start, *control, progress)
                    : ResumeImport(wallet, start, *control, progress);
            } catch (const std::exception&) {
                *result_out = {ImportRescanResult::Status::Failed};
            }
        },
        [control] { control->cancel(); },
        [preferences = &m_preferences, path, start, result_out, post_finished]() {
            using Status = ImportRescanResult::Status;
            const ImportRescanResult result{*result_out};
            const bool failed{result.status != Status::Done};
            std::optional<std::optional<PendingImport>> marker_update;
            if (result.status == Status::Done) {
                marker_update = std::optional<PendingImport>{std::nullopt};
            } else if (result.status == Status::Stopped && result.checkpoint && *result.checkpoint > start) {
                // The next rescan starts a window before the last block read.
                marker_update = std::optional<PendingImport>{PendingImport{*result.checkpoint, /*installed=*/true}};
            }

            if (marker_update) {
                if (!preferences->post([path, next = *marker_update, failed, post_finished](QSettings& settings) {
                    WritePendingImport(settings, path, next);
                    post_finished(failed);
                })) {
                    post_finished(failed);
                }
            } else {
                // The marker stays otherwise, so the next load tries again.
                post_finished(failed);
            }
        });
    if (!started) {
        inflight->fetch_sub(1, std::memory_order_acq_rel);
        wallet_model->setHistoryRecovery(QStringLiteral("failed"));
    }
}

void WalletManager::retryHistoryRecovery(WalletQmlModel* wallet)
{
    if (!wallet || m_shutting_down || wallet->historyRecovery() != QStringLiteral("failed")) return;
    resumeInterruptedImport(wallet);
}

void WalletManager::removeWalletModel(WalletQmlModel* wallet_model, bool remove)
{
    if (!wallet_model || wallet_model == m_empty_wallet) {
        return;
    }

    QString wallet_name;
    WalletQmlModel* next_selected_wallet{nullptr};
    const auto wallet_it = std::find(m_wallets.begin(), m_wallets.end(), wallet_model);
    if (wallet_it == m_wallets.end()) {
        return;
    }

    wallet_name = wallet_model->name();
    for (WalletQmlModel* wallet : m_wallets) {
        if (wallet != wallet_model) {
            next_selected_wallet = wallet;
            break;
        }
    }
    m_wallets.erase(wallet_it);

    if (m_selected_wallet == wallet_model) {
        m_selected_wallet = next_selected_wallet ? next_selected_wallet : m_empty_wallet;
        Q_EMIT selectedWalletChanged();
    }
    // Select the next wallet before dropping this one, so views never see a
    // selected wallet that is no longer open.
    m_open_wallets_model.removeWallet(wallet_model);
    Q_EMIT openWalletsChanged();

    Q_EMIT walletLoadStateChanged(wallet_name,
                                  WalletListModel::LoadState::Closed,
                                  QString{});
    setWalletLoaded(next_selected_wallet != nullptr);
    retireWallet(wallet_model, remove);
}

WalletQmlModel* WalletManager::addOrSelectWalletModel(LoadedWallet loaded, bool select)
{
    auto& session = loaded.session;
    if (!session) {
        return nullptr;
    }

    if (m_shutting_down || session.isClosing() || session.isUnloaded()) {
        loaded.preferences.beginShutdown();
        retireSession(std::move(session));
        return nullptr;
    }

    const QString loaded_wallet_name = session.walletName();
    WalletQmlModel* existing_wallet{nullptr};
    bool selection_changed{false};
    for (WalletQmlModel* wallet_model : m_wallets) {
        if (wallet_model->name() == loaded_wallet_name) {
            existing_wallet = wallet_model;
            if (select || m_selected_wallet == m_empty_wallet) {
                selection_changed = (m_selected_wallet != wallet_model);
                m_selected_wallet = wallet_model;
            }
            publishWalletInfo(wallet_model);
            break;
        }
    }
    if (existing_wallet) {
        // Retire the duplicate wallet handle off the GUI thread and wait for drain.
        loaded.preferences.beginShutdown();
        retireSession(std::move(session));
        applyWalletDisplayName(existing_wallet);
        Q_EMIT walletLoadStateChanged(existing_wallet->name(),
                                      WalletListModel::LoadState::Open,
                                      QString{});
        if (selection_changed || select) {
            Q_EMIT selectedWalletChanged();
        }
        setWalletLoaded(true);
        setNoWalletsFound(false);
        return existing_wallet;
    }

    if (!loaded_wallet_name.isEmpty() && !m_known_wallet_names.contains(loaded_wallet_name)) {
        m_known_wallet_names.append(loaded_wallet_name);
    }

    m_load_state->untrack(session.identity());
    auto wallet_model = new WalletQmlModel(WalletSession::Adopt(std::move(session)), std::move(loaded.preferences));
    wallet_model->moveToThread(this->thread());
    registerWalletModel(wallet_model);
    const bool should_select = select || m_selected_wallet == m_empty_wallet;
    applyWalletDisplayName(wallet_model);
    if (should_select) {
        m_selected_wallet = wallet_model;
    }
    m_wallets.push_back(wallet_model);
    m_open_wallets_model.appendWallet(wallet_model);
    syncBackupFileGuard();
    Q_EMIT openWalletsChanged();
    subscribeWalletInfo(wallet_model);
    Q_EMIT walletLoadStateChanged(loaded_wallet_name,
                                  WalletListModel::LoadState::Open,
                                  QString{});
    publishWalletInfo(wallet_model);
    if (should_select) {
        Q_EMIT selectedWalletChanged();
    }
    setWalletLoaded(true);
    setNoWalletsFound(false);
    return wallet_model;
}

bool WalletManager::submitWalletCreation(const QString& name,
                                         SecureString passphrase,
                                         uint64_t wallet_creation_flags,
                                         WalletLoadAction load_action,
                                         bool report_create_error,
                                         WalletSetupFn setup_wallet)
{
    if (m_shutting_down) {
        QmlUtil::ClearSecureString(passphrase);
        return false;
    }
    const QString wallet_name = name.trimmed();
    {
        std::lock_guard lock{m_load_state->mutex};
        m_load_state->deferred_create_name = wallet_name;
    }
    setWalletLoadInProgress(true);

    const auto target = m_drain_target;
    const auto load_state = m_load_state;
    auto on_gui_complete = [load_action, report_create_error](WalletManager& self, LoadedWallet loaded, bool ready) {
        self.setWalletLoadInProgress(false);
        if (!ready || !loaded.session) {
            if (report_create_error) self.failWalletCreate(tr("Wallet creation failed."));
            else self.failWalletLoad(tr("Wallet creation failed."));
            return;
        }
        WalletQmlModel* wallet_model = self.addOrSelectWalletModel(std::move(loaded));
        if (load_action == WalletLoadAction::Load) Q_EMIT self.walletLoadSucceeded(wallet_model);
        else if (load_action == WalletLoadAction::Create) Q_EMIT self.walletCreateSucceeded(wallet_model);
    };

    if (!m_session.run(m_command_task, [node_session = &m_session,
                             preferences = &m_preferences, target, load_state, wallet_name,
                             passphrase = std::move(passphrase), wallet_creation_flags,
                             setup_wallet = std::move(setup_wallet),
                             on_gui_complete = std::move(on_gui_complete)](interfaces::Node& node) mutable {
        const auto clear_deferred = qScopeGuard([load_state, wallet_name] {
            std::lock_guard lock{load_state->mutex};
            if (load_state->deferred_create_name == wallet_name) {
                load_state->deferred_create_name.clear();
            }
        });
        WalletCommandResult out;
        std::vector<bilingual_str> warnings;
        auto wallet = node.walletLoader().createWallet(wallet_name.toStdString(), passphrase, wallet_creation_flags, warnings);
        QmlUtil::ClearSecureString(passphrase);
        out.warnings = JoinWarnings(warnings);
        if (!wallet) {
            const auto error = util::ErrorString(wallet);
            out.error = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
            if (out.error.isEmpty()) out.error = tr("Wallet creation failed.");
        } else {
            const std::string path{WalletPath(node.walletLoader(), wallet_name.toStdString())};
            // A marker left by a wallet deleted outside the app isn't this one's.
            // Posted on the FIFO preferences strand before the model loads so
            // resumeInterruptedImport() always observes the cleared state.
            preferences->post([path](QSettings& settings) {
                WritePendingImport(settings, path, std::nullopt);
            });
            if (setup_wallet && !(out.error = setup_wallet(**wallet)).isEmpty()) {
                if (const auto left{DiscardCreatedWallet(node.walletLoader(), std::move(*wallet))}) {
                    out.error += QLatin1Char(' ') + UndeletedWalletText(*left);
                }
            } else {
                const QString warnings_copy = out.warnings;
                out.handoff_started = startCommandWalletHandoff(
                    node_session, preferences, load_state, target, std::move(*wallet),
                    [warnings_copy, on_gui_complete = std::move(on_gui_complete)](WalletManager& self, LoadedWallet loaded, bool ready) mutable {
                        self.setWalletLoadWarnings(warnings_copy);
                        on_gui_complete(self, std::move(loaded), ready);
                    });
            }
        }
        return out;
    }, [this, report_create_error](WalletCommandResult out) {
        if (out.handoff_started) return;
        setWalletLoadWarnings(out.warnings);
        setWalletLoadInProgress(false);
        const QString error = out.error.isEmpty() ? tr("Wallet creation failed.") : out.error;
        if (report_create_error) failWalletCreate(error);
        else failWalletLoad(error);
    }, [this, report_create_error](std::exception_ptr) {
        setWalletLoadInProgress(false);
        if (report_create_error) failWalletCreate(tr("Wallet creation failed."));
        else failWalletLoad(tr("Wallet creation failed."));
    })) {
        {
            std::lock_guard lock{m_load_state->mutex};
            if (m_load_state->deferred_create_name == wallet_name) {
                m_load_state->deferred_create_name.clear();
            }
        }
        setWalletLoadInProgress(false);
        if (!m_shutting_down) {
            if (report_create_error) failWalletCreate(tr("Wallet creation failed."));
            else failWalletLoad(tr("Wallet creation failed."));
        }
        return false;
    }
    return true;
}

bool WalletManager::createSingleSigWallet(const QString &name, const QString &passphrase)
{
    // A rejected busy/shutdown invocation must not mutate active operation
    // state or emit a terminal failure signal for an in-flight caller.
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    clearWalletCreateStatus();
    clearWalletLoadStatus();
    clearWalletMigrationStatus();
    if (!m_initialized) {
        failWalletCreate(tr("Wallets are still loading. Try again in a moment."));
        return false;
    }

    const QString name_error = walletNameAvailabilityError(name);
    if (!name_error.isEmpty()) {
        failWalletCreate(name_error);
        return false;
    }

    SecureString secure_passphrase{QmlUtil::SecureStringFromQString(passphrase)};
    return submitWalletCreation(name.trimmed(),
                                std::move(secure_passphrase),
                                wallet::WALLET_FLAG_DESCRIPTORS,
                                WalletLoadAction::Create,
                                /*report_create_error=*/true);
}

void WalletManager::setExternalSignerModel(ExternalSignerModel* model)
{
    m_external_signer = model;
}

bool WalletManager::createExternalSignerWallet(const QString& name)
{
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    clearWalletLoadStatus();
    clearWalletMigrationStatus();
#ifndef ENABLE_EXTERNAL_SIGNER
    //: Shown when creating an external signer wallet in a build compiled without external signer support.
    failWalletLoad(tr("This build does not support external signers."));
    return false;
#endif
    if (!m_initialized) {
        failWalletLoad(tr("Wallets are still loading. Try again in a moment."));
        return false;
    }

    const QString wallet_name = name.trimmed();
    const QString name_error = walletNameAvailabilityError(wallet_name);
    if (!name_error.isEmpty()) {
        failWalletLoad(name_error);
        return false;
    }

    // The signer was checked on the page that offers creation; Core checks
    // the device again while creating the wallet.
    switch (m_external_signer ? m_external_signer->status() : ExternalSignerModel::Status::NotSet) {
    case ExternalSignerModel::Status::Ready:
        break;
    case ExternalSignerModel::Status::NotSet:
        failWalletLoad(tr("Set an external signer path in Wallet settings first."));
        return false;
    case ExternalSignerModel::Status::NotResponding:
    case ExternalSignerModel::Status::DeviceNotReady:
        failWalletLoad(m_external_signer->error());
        return false;
    case ExternalSignerModel::Status::MultipleDevices:
        failWalletLoad(tr("More than one external signer was found. Connect only one device and try again."));
        return false;
    default:
        failWalletLoad(tr("Connect an external signer and try again."));
        return false;
    }

    constexpr uint64_t flags = wallet::WALLET_FLAG_DESCRIPTORS |
        wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS |
        wallet::WALLET_FLAG_EXTERNAL_SIGNER;
    return submitWalletCreation(wallet_name,
                                SecureString{},
                                flags,
                                WalletLoadAction::Load,
                                /*report_create_error=*/false);
}

bool WalletManager::createWatchOnlyWallet(const QString& name, const QString& import_text, qint64 birth_time,
                                          const QString& address_type)
{
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    clearWalletLoadStatus();
    clearWalletMigrationStatus();
    if (!m_initialized) {
        failWalletLoad(tr("Wallets are still loading. Try again in a moment."));
        return false;
    }

    ViewOnlyImport input{ParseViewOnlyImport(import_text, address_type)};
    if (input.kind == ViewOnlyImport::Kind::Empty) {
        failWalletLoad(tr("Enter descriptors, or an extended public key (xpub)."));
        return false;
    }
    if (!input.error.isEmpty()) {
        failWalletLoad(input.error);
        return false;
    }
    if (input.requests.empty()) {
        failWalletLoad(tr("Choose the address type of this key."));
        return false;
    }
    if (!input.undated.empty()) {
        if (birth_time < 0) {
            failWalletLoad(tr("Choose when this wallet was created."));
            return false;
        }
        for (const size_t index : input.undated) input.requests[index].timestamp = birth_time;
    }

    const QString name_error = walletNameAvailabilityError(name);
    if (!name_error.isEmpty()) {
        failWalletLoad(name_error);
        return false;
    }

    const QString wallet_name = name.trimmed();
    const uint64_t creation_flags = wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS |
                                    wallet::WALLET_FLAG_DESCRIPTORS |
                                    wallet::WALLET_FLAG_BLANK_WALLET;
    // Only undated requests take the chosen date, so a dated one can need pruned blocks whatever the date.
    std::optional<int64_t> oldest_dated;
    for (size_t i = 0; i < input.requests.size(); ++i) {
        const std::optional<int64_t>& time{input.requests[i].timestamp};
        if (time && std::ranges::find(input.undated, i) == input.undated.end()) {
            oldest_dated = std::min(oldest_dated.value_or(*time), *time);
        }
    }
    const std::optional<int64_t> chosen_date{input.undated.empty() ? std::nullopt : std::optional{birth_time}};
    auto requests = std::make_shared<std::vector<wallet::ImportDescriptorRequest>>(std::move(input.requests));
    if (m_shutting_down) {
        return false;
    }
    auto control{std::make_shared<RescanControl>()};
    m_import_control = control;
    setImportProgress(-1);
    {
        std::lock_guard lock{m_load_state->mutex};
        m_load_state->deferred_create_name = wallet_name;
    }
    setWalletLoadInProgress(true);

    const auto target = m_drain_target;
    const auto inflight = m_inflight_preferences_ops;
    const auto load_state = m_load_state;
    auto post_finish = [target, inflight, wallet_name, control](std::string path, LoadedWallet loaded,
                                                                QString error, QString warnings,
                                                                bool decrement_inflight = false) {
        guithread::PostToGui([target, inflight, wallet_name, path = std::move(path), control,
                              loaded = std::move(loaded), error = std::move(error),
                              warnings = std::move(warnings), decrement_inflight]() mutable {
            auto* self = target->load(std::memory_order_acquire);
            if (self) {
                self->finishWatchOnlyCreate(wallet_name, path, control, std::move(loaded), error, warnings);
            } else {
                loaded.preferences.beginShutdown();
                if (loaded.session) loaded.session.close(/*remove_wallet=*/false);
            }
            if (decrement_inflight) inflight->fetch_sub(1, std::memory_order_acq_rel);
            if (self) self->checkShutdownFinished();
        });
    };

    if (!m_session.postWalletLifecycle(
        [node_session = &m_session, preferences = &m_preferences, target, inflight, load_state,
         wallet_name, oldest_dated, chosen_date, requests = std::move(requests),
         control, post_finish](interfaces::Node& node) mutable {
            const auto clear_deferred = qScopeGuard([load_state, wallet_name] {
                std::lock_guard lock{load_state->mutex};
                if (load_state->deferred_create_name == wallet_name) {
                    load_state->deferred_create_name.clear();
                }
            });
            // Checked before the wallet file exists, so another date can be tried with the same name.
            if (wallet::WalletContext* context = node.walletLoader().context(); context && context->chain) {
                const std::optional<int> first_stored{FirstStoredHeight(*context->chain)};
                if (ScanBlocksMissing(*context->chain, first_stored, oldest_dated)) {
                    post_finish({}, {},
                        tr("This node doesn't have the blocks from when these descriptors were created, so it can't find their older transactions. Import them on a node that has all blocks."),
                        {});
                    return;
                }
                if (ScanBlocksMissing(*context->chain, first_stored, chosen_date)) {
                    // The node pruned since the form offered this date, so offer the new oldest one.
                    guithread::PostToGui([target] {
                        if (auto* self = target->load(std::memory_order_acquire)) {
                            self->refreshImportHistoryStart();
                        }
                    });
                    post_finish({}, {},
                        tr("This node doesn't have the blocks from when this wallet was created, so it can't find the older transactions. Choose a later date, or import it on a node that has all blocks."),
                        {});
                    return;
                }
            }

            std::vector<bilingual_str> warnings;
            auto wallet = node.walletLoader().createWallet(wallet_name.toStdString(), SecureString{}, creation_flags, warnings);
            const QString warnings_text = JoinWarnings(warnings);
            if (!wallet) {
                const auto error = util::ErrorString(wallet);
                QString error_text = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
                if (error_text.isEmpty()) error_text = tr("Wallet creation failed.");
                post_finish({}, {}, std::move(error_text), warnings_text);
                return;
            }

            const std::string path{WalletPath(node.walletLoader(), wallet_name.toStdString())};
            // Resolved here, so the marker starts where the wallet's rescan does.
            const int64_t start{ResolveImportTimes(*requests, ChainNow(node.walletLoader()))};
            auto created_wallet = std::make_shared<std::unique_ptr<interfaces::Wallet>>(std::move(*wallet));

            // Persist the pending-import marker on PreferencesStore's strand without blocking
            // the wallet lifecycle strand, then resume descriptor import back on it.
            // Keep inflight incremented until the GUI completion callback runs so shutdown
            // cannot emit walletsDrained() while a worker or queued GUI callback owns session.
            inflight->fetch_add(1, std::memory_order_acq_rel);
            if (!preferences->post([node_session, preferences, target, load_state, wallet_name,
                                    path, start, warnings_text, created_wallet, requests, control,
                                    post_finish](QSettings& settings) mutable {
                const bool marker_ok = WritePendingImport(settings, path, PendingImport{start, /*installed=*/false});
                const bool posted_resume = node_session->postWalletLifecycle(
                    [node_session, preferences, target, load_state, wallet_name, path, start,
                     warnings_text, created_wallet, requests, control, marker_ok,
                     post_finish](interfaces::Node& node) mutable {
                        const QString cancelled{tr("The import was cancelled, and its wallet was deleted.")};
                        QString error;
                        bool keep_wallet{false};
                        bool write_final_marker{false};
                        std::optional<PendingImport> final_marker;

                        if (!marker_ok) {
                            error = tr("The app couldn't save its settings, which it needs to finish the import if it closes during it. Check that its settings can be written, then try again.");
                        } else if (!control->attach([w = created_wallet->get()] { w->abortRescan(); })) {
                            error = cancelled;
                        } else {
                            // The abort refers to this wallet, which is gone once this returns or throws.
                            const auto detach{qScopeGuard([&control] { control->detach(); })};
                            try {
                                std::vector<wallet::ImportResult> results;
                                {
                                    // The rescan starts after every request is handled, even when some failed.
                                    bool checked{false};
                                    interfaces::Wallet& w = **created_wallet;
                                    const auto progress{w.handleShowProgress([&, control, target, preferences](const std::string&, int percent) {
                                        if (!std::exchange(checked, true)) {
                                            const wallet::CWallet* raw_wallet{w.wallet()};
                                            if (raw_wallet && DescriptorsSaved(*raw_wallet, *requests)) {
                                                preferences->post([path, start](QSettings& s) {
                                                    WritePendingImport(s, path, PendingImport{start, /*installed=*/true});
                                                });
                                            }
                                        }
                                        // Starting a rescan clears an earlier abort.
                                        if (control->cancelled()) w.abortRescan();
                                        guithread::PostToGui([target, percent] {
                                            if (auto* self = target->load(std::memory_order_acquire)) {
                                                self->setImportProgress(percent < 100 ? percent : -1);
                                            }
                                        });
                                    })};
                                    // Imports the descriptors, then rescans from the oldest timestamp.
                                    results = w.importDescriptors(*requests);
                                }
                                if (control->cancelled()) {
                                    error = cancelled;
                                } else {
                                    for (const wallet::ImportResult& result : results) {
                                        if (result.has_error()) {
                                            error = ImportErrorText(*result.error);
                                            break;
                                        }
                                    }
                                    if (error.isEmpty() && node.shutdownRequested()) {
                                        // Shutdown stops the rescan early without an error. The next start finishes it.
                                        write_final_marker = true;
                                        final_marker = PendingImport{start, /*installed=*/true};
                                        keep_wallet = true;
                                        error = tr("The import will finish the next time the app starts.");
                                    }
                                }
                            } catch (const std::exception&) {
                                keep_wallet = false;
                                error = tr("Wallet creation failed.");
                            }
                        }

                        LoadedWallet loaded;
                        if (error.isEmpty()) {
                            auto session = WalletSession::CreatePending(node_session->pool(), std::move(*created_wallet), node_session);
                            if (!session) {
                                post_finish(path, {}, tr("Wallet creation failed."), warnings_text, /*decrement_inflight=*/true);
                                return;
                            }
                            bool stopping{false};
                            {
                                std::lock_guard lock{load_state->mutex};
                                load_state->tracked_sessions.push_back(session);
                                stopping = load_state->stopping.load(std::memory_order_acquire);
                            }
                            if (stopping) {
                                session.close(/*remove_wallet=*/false);
                                post_finish(path, {}, {}, warnings_text, /*decrement_inflight=*/true);
                                return;
                            }
                            session.prepareAsync([preferences, load_state, path, warnings_text, post_finish](
                                                     WalletSession::Pending prepared, bool ready) mutable {
                                if (!ready || load_state->stopping.load(std::memory_order_acquire)) {
                                    if (ready) {
                                        prepared.close(/*remove_wallet=*/false);
                                    } else {
                                        load_state->untrack(prepared.identity());
                                    }
                                    post_finish(path, {},
                                                load_state->stopping.load(std::memory_order_acquire) ? QString{} : tr("Wallet creation failed."),
                                                warnings_text, /*decrement_inflight=*/true);
                                    return;
                                }
                                WalletPreferences wallet_prefs{prepared.walletName(), *preferences, &gArgs};
                                LoadedWallet prepared_loaded{std::move(prepared), std::move(wallet_prefs)};
                                if (!preferences->post([path, prepared_loaded, warnings_text, post_finish](QSettings& s) mutable {
                                        WritePendingImport(s, path, std::nullopt);
                                        post_finish(path, std::move(prepared_loaded), {}, warnings_text, /*decrement_inflight=*/true);
                                    })) {
                                    post_finish(path, std::move(prepared_loaded), {}, warnings_text, /*decrement_inflight=*/true);
                                }
                            });
                            return;
                        } else if (!keep_wallet) {
                            if (const auto left{DiscardCreatedWallet(node.walletLoader(), std::move(*created_wallet))}) {
                                // The marker stays, so the leftover wallet loads with a warning.
                                error += QLatin1Char(' ') + UndeletedWalletText(*left);
                            } else if (marker_ok) {
                                write_final_marker = true;
                                final_marker = std::nullopt;
                            }
                        } else {
                            // Keep the wallet files on disk, just drop the temporary handle on shutdown.
                            created_wallet->reset();
                        }

                        if (write_final_marker) {
                            if (!preferences->post([path, final_marker, loaded,
                                                    error, warnings_text, post_finish](QSettings& s) mutable {
                                WritePendingImport(s, path, final_marker);
                                post_finish(path, std::move(loaded), std::move(error), warnings_text, /*decrement_inflight=*/true);
                            })) {
                                post_finish(path, std::move(loaded), std::move(error), warnings_text, /*decrement_inflight=*/true);
                            }
                        } else {
                            post_finish(path, std::move(loaded), std::move(error), warnings_text, /*decrement_inflight=*/true);
                        }
                    });
                if (!posted_resume) {
                    // Shutting down: drop the temporary wallet handle off-GUI and unblock drain.
                    created_wallet->reset();
                    post_finish(path, {}, tr("The import will finish the next time the app starts."), warnings_text, /*decrement_inflight=*/true);
                }
            })) {
                QString error = tr("The app couldn't save its settings, which it needs to finish the import if it closes during it. Check that its settings can be written, then try again.");
                if (const auto left{DiscardCreatedWallet(node.walletLoader(), std::move(*created_wallet))}) {
                    error += QLatin1Char(' ') + UndeletedWalletText(*left);
                }
                post_finish(path, {}, std::move(error), warnings_text, /*decrement_inflight=*/true);
            }
        })) {
        {
            std::lock_guard lock{m_load_state->mutex};
            if (m_load_state->deferred_create_name == wallet_name) {
                m_load_state->deferred_create_name.clear();
            }
        }
        if (m_import_control == control) m_import_control.reset();
        setWalletLoadInProgress(false);
        if (!m_shutting_down) {
            failWalletLoad(tr("Wallet creation failed."));
        }
        return false;
    }
    return true;
}

void WalletManager::finishWatchOnlyCreate(const QString& wallet_name,
                                          const std::string& path,
                                          const std::shared_ptr<RescanControl>& import_control,
                                          LoadedWallet loaded,
                                          const QString& error,
                                          const QString& warnings)
{
    {
        std::lock_guard lock{m_load_state->mutex};
        if (m_load_state->deferred_create_name == wallet_name) {
            m_load_state->deferred_create_name.clear();
        }
    }
    if (m_import_control == import_control) m_import_control.reset();
    setImportProgress(-1);
    if (m_shutting_down) {
        setWalletLoadInProgress(false);
        loaded.preferences.beginShutdown();
        retireSession(std::move(loaded.session));
        checkShutdownFinished();
        return;
    }
    setWalletLoadWarnings(warnings);

    // A cancel can arrive after the worker last checked for one. Keep the
    // controller busy until the cancelled wallet is unloaded and deleted so
    // the same name cannot be retried mid-deletion.
    if (loaded.session && import_control && import_control->cancelled()) {
        failWalletLoad(tr("The import was cancelled, and its wallet was deleted."));
        loaded.preferences.beginShutdown();
        discardWalletSession(std::move(loaded.session), wallet_name, path);
        checkShutdownFinished();
        return;
    }

    setWalletLoadInProgress(false);

    if (!loaded.session) {
        failWalletLoad(error);
        checkShutdownFinished();
        return;
    }

    WalletQmlModel* wallet_model = addOrSelectWalletModel(std::move(loaded));
    if (wallet_model) {
        Q_EMIT walletCreateSucceeded(wallet_model);
    }
    checkShutdownFinished();
}

void WalletManager::discardWalletSession(WalletSession::Pending session,
                                         const QString& wallet_name,
                                         const std::string& path)
{
    if (!session) return;
    m_load_state->untrack(session.identity());
    const auto target = m_drain_target;
    const auto inflight = m_inflight_preferences_ops;
    const std::string name_str = wallet_name.toStdString();

    inflight->fetch_add(1, std::memory_order_acq_rel);
    if (!m_session.postWalletLifecycle(
        [target, inflight, session, name_str, path](interfaces::Node& node) mutable {
            wallet::WalletContext* context{node.walletLoader().context()};
            auto shared_wallet = std::make_shared<std::shared_ptr<wallet::CWallet>>(
                context ? wallet::GetWallet(*context, name_str) : nullptr);
            auto files = std::make_shared<std::vector<fs::path>>(
                *shared_wallet ? (*shared_wallet)->GetDatabase().Files() : std::vector<fs::path>{});

            session.close(/*remove_wallet=*/true, [target, inflight, name_str, path, files, shared_wallet]() {
                auto* self = target->load(std::memory_order_acquire);
                if (!self) {
                    shared_wallet->reset();
                    inflight->fetch_sub(1, std::memory_order_acq_rel);
                    return;
                }
                if (!self->m_session.postWalletLifecycle(
                    [preferences = &self->m_preferences, target, inflight, name_str, path, files, shared_wallet](interfaces::Node&) {
                        if (*shared_wallet) {
                            wallet::WaitForDeleteWallet(std::move(*shared_wallet));
                        }
                        const auto left{RemoveWalletFiles(name_str, *files)};
                        const QString undeleted = left ? UndeletedWalletText(*left) : QString{};
                        if (!left) {
                            if (preferences->post([target, inflight, path](QSettings& s) {
                                WritePendingImport(s, path, std::nullopt);
                                guithread::PostToGui([target, inflight] {
                                    inflight->fetch_sub(1, std::memory_order_acq_rel);
                                    if (auto* ctrl = target->load(std::memory_order_acquire)) {
                                        ctrl->setWalletLoadInProgress(false);
                                        ctrl->checkShutdownFinished();
                                    }
                                });
                            })) {
                                return;
                            }
                        }
                        guithread::PostToGui([target, inflight, undeleted] {
                            inflight->fetch_sub(1, std::memory_order_acq_rel);
                            if (auto* ctrl = target->load(std::memory_order_acquire)) {
                                if (!undeleted.isEmpty()) {
                                    ctrl->setWalletLoadError(tr("The import was cancelled.") + QLatin1Char(' ') + undeleted);
                                }
                                ctrl->setWalletLoadInProgress(false);
                                ctrl->checkShutdownFinished();
                            }
                        });
                    })) {
                    // Shutting down: drop shared_wallet off-GUI if the pool is still accepting work.
                    if (!self->m_session.pool().post([shared_wallet, target, inflight]() {
                        shared_wallet->reset();
                        guithread::PostToGui([target, inflight] {
                            inflight->fetch_sub(1, std::memory_order_acq_rel);
                            if (auto* ctrl = target->load(std::memory_order_acquire)) {
                                ctrl->setWalletLoadInProgress(false);
                                ctrl->checkShutdownFinished();
                            }
                        });
                    })) {
                        shared_wallet->reset();
                        inflight->fetch_sub(1, std::memory_order_acq_rel);
                        self->setWalletLoadInProgress(false);
                        self->checkShutdownFinished();
                    }
                }
            });
        })) {
        retireSession(std::move(session), /*remove_wallet=*/true);
        inflight->fetch_sub(1, std::memory_order_acq_rel);
        setWalletLoadInProgress(false);
        checkShutdownFinished();
    }
}

void WalletManager::refreshImportHistoryStart()
{
    // Best-effort history-start refresh; rejected only while closing.
    (void)m_session.run(m_history_start_task, [](interfaces::Node& node) {
        wallet::WalletContext* context{node.walletLoader().context()};
        if (!context || !context->chain) return qint64{-1};
        return qint64{EarliestScanTime(*context->chain).value_or(-1)};
    }, [this](qint64 start) {
        if (m_import_history_start == start) return;
        m_import_history_start = start;
        Q_EMIT importHistoryStartChanged();
    });
}

bool WalletManager::importWallet(const QString& path)
{
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    if (!m_initialized) {
        failWalletImport(tr("Wallets are still loading. Try again in a moment."));
        return false;
    }
    startWalletImport(path);
    return walletImportInProgress();
}

void WalletManager::clearWalletCreateStatus()
{
    setWalletCreateError(QString());
}

void WalletManager::clearWalletLoadStatus()
{
    setWalletLoadError(QString());
    setWalletLoadWarnings(QString());
}

bool WalletManager::migrateWallet(const QString& path, const QString& passphrase)
{
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    if (!m_initialized) {
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Wallets are still loading. Try again in a moment."));
        return false;
    }
    startWalletMigration(path, QmlUtil::SecureStringFromQString(passphrase));
    return m_wallet_migration_in_progress;
}

bool WalletManager::restoreAndMigrateWallet(const QString& path, const QString& passphrase)
{
    if (m_shutting_down || walletOperationInProgress()) {
        return false;
    }
    if (!m_initialized) {
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Wallets are still loading. Try again in a moment."));
        Q_EMIT walletImportMigrationFailed();
        return false;
    }
    const QString target_path = path.trimmed().isEmpty() ? m_wallet_import_error_backup_path : normalizeWalletPath(path);
    startRestoreAndMigrateWallet(target_path, QmlUtil::SecureStringFromQString(passphrase));
    return m_wallet_migration_in_progress;
}

void WalletManager::clearWalletMigrationStatus()
{
    setWalletMigrationError(QString());
    setWalletMigrationNeedsPassphrase(false);
}

QVariantMap WalletManager::describeViewOnlyImport(const QString& import_text, const QString& address_type) const
{
    return DescribeViewOnlyImport(import_text, address_type);
}

void WalletManager::cancelViewOnlyImport()
{
    if (!m_import_control) return;
    auto control = m_import_control;
    control->markCancelled();
    // Dispatch abort off the GUI thread; if the pool is already shutting down
    // and rejects the task, call cancel() inline (Core's abortRescan() only
    // sets an atomic flag, so it does not block the GUI thread).
    if (!m_session.pool().post([control] { control->cancel(); })) {
        control->cancel();
    }
}

void WalletManager::setImportProgress(int progress)
{
    if (m_import_progress == progress) return;
    m_import_progress = progress;
    Q_EMIT importProgressChanged();
}

QString WalletManager::normalizeWalletPath(const QString& path) const
{
    return NormalizeWalletPathHelper(path);
}

bool WalletManager::walletPathExists(const QString& path) const
{
    const QString normalized = normalizeWalletPath(path);
    return !normalized.isEmpty() && QFileInfo::exists(normalized);
}

bool WalletManager::walletNameExists(const QString& name) const
{
    const QString candidate = name.trimmed();
    if (candidate.isEmpty()) {
        return false;
    }

    for (const QString& real_name : m_known_wallet_names) {
        if (real_name.compare(candidate, Qt::CaseInsensitive) == 0) {
            return true;
        }
        // Reject names that collide with another wallet's stored display alias.
        if (walletDisplayName(real_name).compare(candidate, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    for (WalletQmlModel* wallet : m_wallets) {
        if (wallet->name().compare(candidate, Qt::CaseInsensitive) == 0) {
            return true;
        }
        if (wallet->displayName().compare(candidate, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    return false;
}

QString WalletManager::walletNameAvailabilityError(const QString& name) const
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return tr("Enter a wallet name.");
    }
    if (trimmed.endsWith(QLatin1Char('/')) || trimmed.endsWith(QLatin1Char('\\'))) {
        return tr("Wallet name cannot end with a path separator.");
    }

    if (walletNameExists(trimmed)) {
        return tr("A wallet with this name already exists");
    }

    return {};
}

QString WalletManager::walletImportErrorTitle() const
{
    const QString error = m_wallet_import_error.trimmed();
    if (error.isEmpty()) {
        return {};
    }
    const QString match_error = m_wallet_import_error_original.isEmpty() ? error : m_wallet_import_error_original;

    if (IsLegacyWalletImportError(match_error)) {
        return tr("This wallet needs to be migrated");
    }
    if (ErrorContains(match_error, "does not exist")) {
        return tr("We couldn't find that file");
    }
    if (ErrorContains(match_error, "already exists") || ErrorContains(match_error, "database file exists")) {
        return tr("A wallet with this name already exists");
    }
    if (ErrorContains(match_error, "verification failed") || ErrorContains(match_error, "not supported")) {
        return tr("This wallet type is not supported");
    }
    return tr("This wallet couldn't be imported");
}

QString WalletManager::walletImportErrorDescription() const
{
    const QString error = m_wallet_import_error.trimmed();
    if (error.isEmpty()) {
        return {};
    }
    const QString match_error = m_wallet_import_error_original.isEmpty() ? error : m_wallet_import_error_original;

    if (IsLegacyWalletImportError(match_error)) {
        return tr("The selected backup appears to come from a legacy wallet format. It needs to be migrated before it can be used here.");
    }
    if (ErrorContains(match_error, "does not exist")) {
        return tr("The selected file is no longer available at that location. Choose the backup file again and retry.");
    }
    if (ErrorContains(match_error, "already exists") || ErrorContains(match_error, "database file exists")) {
        return tr("Importing this backup would create a wallet that already exists in your wallet directory. Remove or rename the existing wallet first, then try again.");
    }
    if (ErrorContains(match_error, "verification failed") || ErrorContains(match_error, "not supported")) {
        return tr("The file looks like a wallet backup, but this application could not verify or open it in a supported format.");
    }
    return tr("The selected file could not be restored as a wallet. Check that it is a valid wallet backup, then try another file.");
}

QString WalletManager::walletImportErrorHelpText() const
{
    QString error = m_wallet_import_error.trimmed();
    if (error.isEmpty()) {
        return {};
    }
    const QString match_error = m_wallet_import_error_original.isEmpty() ? error : m_wallet_import_error_original;

    if (walletImportCanMigrate()) {
        //: Help text shown when a selected wallet backup uses the legacy format and can be restored and migrated in-app.
        return tr("Migrating restores a copy of this backup into your wallet directory and updates it to the descriptor format. Your original backup file is not modified.");
    }
    if (IsLegacyWalletImportError(match_error)) {
        return tr("If this is a legacy wallet backup, migrate it with the wallet migration tool before importing it here.");
    }
    return error;
}

bool WalletManager::walletImportCanMigrate() const
{
    const QString error = m_wallet_import_error.trimmed();
    const QString match_error = m_wallet_import_error_original.isEmpty() ? error : m_wallet_import_error_original;
    return !m_wallet_import_error_backup_path.isEmpty() && IsLegacyWalletImportError(match_error);
}

QString WalletManager::inferRestoreWalletName(const QString& normalized_path) const
{
    const QFileInfo selected_path(normalized_path);
    if (!selected_path.exists() || selected_path.isDir()) {
        return {};
    }

    QString wallet_name;
    QString file_name = selected_path.fileName();

    if (file_name.compare("wallet.dat", Qt::CaseInsensitive) == 0) {
        wallet_name = selected_path.dir().dirName();
    } else if (file_name.toLower().endsWith(".legacy.bak")) {
        wallet_name = file_name.left(file_name.size() - QString(".legacy.bak").size());
    } else {
        wallet_name = selected_path.completeBaseName();
    }

    if (wallet_name.isEmpty()) {
        wallet_name = QStringLiteral("restored-wallet");
    }
    return wallet_name;
}

QString WalletManager::walletDisplayNameKey(const QString& path) const
{
    return QStringLiteral("walletDisplayNames/%1").arg(path);
}

void WalletManager::applyWalletDisplayName(WalletQmlModel* wallet_model) const
{
    if (!wallet_model) {
        return;
    }
    wallet_model->setDisplayName(walletDisplayName(wallet_model->name()));
}
void WalletManager::startWalletImport(const QString& path)
{
    if (m_shutting_down) return;
    const QString normalized_path = normalizeWalletPath(path);
    clearWalletMigrationStatus();
    clearWalletLoadStatus();
    clearLastImportedWalletInfo();
    setWalletImportError(QString());

    if (normalized_path.isEmpty()) {
        failWalletImport(tr("Choose a wallet backup file."));
        return;
    }

    if (!QFileInfo::exists(normalized_path)) {
        failWalletImport(tr("The selected wallet path does not exist."));
        return;
    }

    const QString restore_wallet_name = inferRestoreWalletName(normalized_path);
    if (restore_wallet_name.isEmpty()) {
        failWalletImport(tr("Choose a wallet backup file."));
        return;
    }

    setImportingWalletName(restore_wallet_name);

    const auto target = m_drain_target;
    const auto inflight = m_inflight_preferences_ops;
    const auto load_state = m_load_state;
    auto post_restore = [node_session = &m_session, preferences = &m_preferences,
                         target, inflight, load_state, normalized_path, restore_wallet_name]() {
        if (!node_session->postWalletLifecycle(
            [node_session, preferences, target, inflight, load_state,
             normalized_path, restore_wallet_name](interfaces::Node& node) {
                WalletCommandResult out;
                bool handed_off{false};
                try {
                    std::vector<bilingual_str> warnings;
                    auto wallet = node.walletLoader().restoreWallet(fs::PathFromString(normalized_path.toStdString()),
                        restore_wallet_name.toStdString(), warnings, true);
                    out.warnings = JoinWarnings(warnings);
                    if (!wallet) {
                        const bilingual_str error = util::ErrorString(wallet);
                        out.error = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
                        out.original_error = QString::fromStdString(error.original);
                        out.shutdown_requested = node.shutdownRequested();
                    } else {
                        const QString warnings_copy = out.warnings;
                        handed_off = startCommandWalletHandoff(
                            node_session, preferences, load_state, target, std::move(*wallet),
                            [warnings_copy](WalletManager& self, LoadedWallet loaded, bool ready) {
                                if (!ready || !loaded.session) {
                                    self.finishWalletImport({}, tr("Wallet import failed."), warnings_copy, {}, false);
                                    return;
                                }
                                const QString key_scheme = WalletQmlModel::keySchemeDisplayText(KeySchemeForSession(loaded.session));
                                self.finishWalletImport(std::move(loaded), {}, warnings_copy, key_scheme, false);
                            });
                        if (!handed_off) out.error = tr("Wallet import failed.");
                    }
                } catch (const std::exception&) {
                    out.error = tr("Wallet import failed.");
                }
                if (handed_off) {
                    inflight->fetch_sub(1, std::memory_order_acq_rel);
                    if (load_state->stopping.load(std::memory_order_acquire)) {
                        guithread::PostToGui([target] {
                            if (auto* self = target->load(std::memory_order_acquire)) {
                                self->checkShutdownFinished();
                            }
                        });
                    }
                    return;
                }
                guithread::PostToGui([target, inflight, normalized_path, out = std::move(out)]() mutable {
                    auto* self = target->load(std::memory_order_acquire);
                    if (self) {
                        self->finishWalletImport({}, out.error, out.warnings, {}, out.shutdown_requested, normalized_path, out.original_error);
                    }
                    inflight->fetch_sub(1, std::memory_order_acq_rel);
                    if (self) self->checkShutdownFinished();
                });
            })) {
            guithread::PostToGui([target, inflight] {
                inflight->fetch_sub(1, std::memory_order_acq_rel);
                if (auto* self = target->load(std::memory_order_acquire)) {
                    self->setImportingWalletName(QString());
                    self->checkShutdownFinished();
                }
            });
        }
    };

    inflight->fetch_add(1, std::memory_order_acq_rel);
    // A marker left by a wallet deleted outside the app isn't the restored one's. Cleared
    // before the restore loads the wallet, and only when nothing is there, since restoring
    // over an existing wallet fails and that wallet may still need its marker.
    if (!m_session.post([preferences = &m_preferences, restore_wallet_name, post_restore](interfaces::Node& node) {
        const std::string wallet_target{WalletPath(node.walletLoader(), restore_wallet_name.toStdString())};
        std::error_code exists_error;
        if (fs::status(fs::PathFromString(wallet_target), exists_error).type() == fs::file_type::not_found) {
            if (!preferences->post([wallet_target, post_restore](QSettings& settings) {
                WritePendingImport(settings, wallet_target, std::nullopt);
                post_restore();
            })) {
                post_restore();
            }
        } else {
            post_restore();
        }
    })) {
        post_restore();
    }
}

void WalletManager::finishWalletImport(LoadedWallet loaded,
                                       const QString& error,
                                       const QString& warnings,
                                       const QString& imported_key_scheme,
                                       bool shutdown_requested,
                                       const QString& backup_path,
                                       const QString& original_error)
{
    if (m_shutting_down) {
        setImportingWalletName(QString());
        loaded.preferences.beginShutdown();
        retireSession(std::move(loaded.session));
        checkShutdownFinished();
        return;
    }
    setWalletLoadWarnings(warnings);
    if (!loaded.session) {
        failWalletImport(error.isEmpty() ? tr("Wallet import failed.") : error, shutdown_requested, backup_path, original_error);
        checkShutdownFinished();
        return;
    }
    clearWalletImportError();
    setLastImportedWalletInfo(loaded.session.walletName(), imported_key_scheme);
    WalletQmlModel* wallet_model = addOrSelectWalletModel(std::move(loaded), /*select=*/m_selected_wallet == m_empty_wallet);
    // Core announces the wallet before restoreWallet() returns, so only
    // this result marks the end of the import.
    setImportingWalletName(QString());
    Q_EMIT walletImportSucceeded(wallet_model);
    checkShutdownFinished();
}

void WalletManager::handleLoadWallet(LoadedWallet loaded)
{
    // External wallet loads (e.g. RPC createwallet/loadwallet) must not steal
    // the active selection from a wallet already selected in the UI.
    addOrSelectWalletModel(std::move(loaded), /*select=*/false);
}

void WalletManager::initialize()
{
    if (m_initialized || m_initializing || m_shutting_down) return;
    // wallet_loader is not set when -disablewallet is passed; bail out.
    if (gArgs.GetBoolArg("-disablewallet", false)) {
        return;
    }
    m_initializing = true;
    struct InitResult {
        QString wallet_dir;
        QStringList known_wallet_names;
        std::vector<LoadedWallet> initial_sessions;
    };
    const auto target = m_drain_target;
    const auto load_state = m_load_state;
    const bool posted = m_session.postWalletLifecycle(
        [target, load_state,
         node_session = &m_session, preferences = &m_preferences](interfaces::Node& node) mutable {
            if (load_state->stopping.load(std::memory_order_acquire)) return;
            auto handler = node.walletLoader().handleLoadWallet(
                [target, load_state, node_session, preferences](std::unique_ptr<interfaces::Wallet> wallet) {
                    if (!wallet) return;
                    QString deferred_name;
                    {
                        std::lock_guard lock{load_state->mutex};
                        if (load_state->stopping.load(std::memory_order_acquire)) return;
                        deferred_name = load_state->deferred_create_name;
                    }
                    if (!deferred_name.isEmpty() &&
                        QString::fromStdString(wallet->getWalletName()) == deferred_name) {
                        return;
                    }
                    // Only attach the lock-safe unload handler here; defer metadata
                    // reads and WalletPreferences creation onto the wallet's own strand.
                    auto session = WalletSession::CreatePending(node_session->pool(), std::move(wallet), node_session);
                    if (!session) return;
                    bool stopping{false};
                    {
                        std::lock_guard lock{load_state->mutex};
                        load_state->tracked_sessions.push_back(session);
                        stopping = load_state->stopping.load(std::memory_order_acquire);
                        if (!stopping) {
                            load_state->pending_handoffs.fetch_add(1, std::memory_order_acq_rel);
                        }
                    }
                    if (stopping) {
                        session.close(/*remove_wallet=*/false);
                        return;
                    }
                    session.prepareAsync([target, load_state, preferences](WalletSession::Pending prepared, bool ready) {
                        if (!ready || load_state->stopping.load(std::memory_order_acquire)) {
                            if (ready) {
                                prepared.close(/*remove_wallet=*/false);
                            } else {
                                load_state->untrack(prepared.identity());
                            }
                            load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                            guithread::PostToGui([target] {
                                if (auto* self = target->load(std::memory_order_acquire)) {
                                    self->checkShutdownFinished();
                                }
                            });
                            return;
                        }
                        WalletPreferences wallet_prefs{prepared.walletName(), *preferences, &gArgs};
                        LoadedWallet loaded{std::move(prepared), std::move(wallet_prefs)};
                        guithread::PostToGui([target, load_state, loaded = std::move(loaded)]() mutable {
                            auto* self = target->load(std::memory_order_acquire);
                            if (!self || self->m_shutting_down) {
                                loaded.preferences.beginShutdown();
                                if (self) {
                                    self->retireSession(std::move(loaded.session));
                                } else if (loaded.session) {
                                    loaded.session.close(/*remove_wallet=*/false);
                                }
                                load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                                if (self) self->checkShutdownFinished();
                                return;
                            }
                            if (!self->m_initialized) {
                                self->m_deferred_loaded_wallets.push_back(std::move(loaded));
                            } else {
                                self->handleLoadWallet(std::move(loaded));
                            }
                            load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                            self->checkShutdownFinished();
                        });
                    });
                });

            if (load_state->stopping.load(std::memory_order_acquire)) {
                if (handler) {
                    handler->disconnect();
                    handler.reset();
                }
                return;
            }
            if (!node_session->installWalletLoadHandler(std::move(handler))) {
                return;
            }

            auto result = std::make_shared<InitResult>();
            result->wallet_dir = QString::fromStdString(node.walletLoader().getWalletDir());
            for (const auto& [wallet_path, info] : node.walletLoader().listWalletDir()) {
                Q_UNUSED(info);
                result->known_wallet_names.append(QString::fromStdString(wallet_path));
            }
            auto wallets = node.walletLoader().getWallets();
            std::vector<WalletSession::Pending> pending_sessions;
            pending_sessions.reserve(wallets.size());
            for (auto& wallet : wallets) {
                if (auto session = WalletSession::CreatePending(node_session->pool(), std::move(wallet), node_session)) {
                    pending_sessions.push_back(std::move(session));
                }
            }
            if (!pending_sessions.empty()) {
                std::lock_guard lock{load_state->mutex};
                for (const auto& session : pending_sessions) {
                    load_state->tracked_sessions.push_back(session);
                }
            }

            if (load_state->stopping.load(std::memory_order_acquire)) {
                for (auto& session : pending_sessions) {
                    session.close(/*remove_wallet=*/false);
                }
                return;
            }

            load_state->pending_handoffs.fetch_add(1, std::memory_order_acq_rel);
            result->initial_sessions.resize(pending_sessions.size());
            auto deliver_init = [target, load_state, result]() mutable {
                if (load_state->stopping.load(std::memory_order_acquire)) {
                    for (auto& loaded : result->initial_sessions) {
                        loaded.preferences.beginShutdown();
                        if (loaded.session) loaded.session.close(/*remove_wallet=*/false);
                    }
                    result->initial_sessions.clear();
                    load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                    guithread::PostToGui([target] {
                        if (auto* self = target->load(std::memory_order_acquire)) {
                            self->checkShutdownFinished();
                        }
                    });
                    return;
                }

                guithread::PostToGui([target, load_state, result = std::move(result)]() mutable {
                    auto* self = target->load(std::memory_order_acquire);
                    if (!self || self->m_shutting_down) {
                        for (auto& loaded : result->initial_sessions) {
                            loaded.preferences.beginShutdown();
                            if (self) {
                                self->retireSession(std::move(loaded.session));
                            } else if (loaded.session) {
                                loaded.session.close(/*remove_wallet=*/false);
                            }
                        }
                        result->initial_sessions.clear();
                        load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                        if (self) self->checkShutdownFinished();
                        return;
                    }

                    self->m_initializing = false;
                    self->m_wallet_dir = std::move(result->wallet_dir);
                    self->m_known_wallet_names = std::move(result->known_wallet_names);

                    QStringList loaded_wallet_names;
                    loaded_wallet_names.reserve(static_cast<qsizetype>(result->initial_sessions.size()));
                    for (auto& [session, wallet_preferences] : result->initial_sessions) {
                        if (!session) continue;
                        if (session.isClosing() || session.isUnloaded()) {
                            wallet_preferences.beginShutdown();
                            self->retireSession(std::move(session));
                            continue;
                        }
                        load_state->untrack(session.identity());
                        const QString wallet_name = session.walletName();
                        loaded_wallet_names.append(wallet_name);
                        if (!wallet_name.isEmpty() && !self->m_known_wallet_names.contains(wallet_name)) {
                            self->m_known_wallet_names.append(wallet_name);
                        }
                        auto* wallet_model = new WalletQmlModel(WalletSession::Adopt(std::move(session)), std::move(wallet_preferences));
                        self->registerWalletModel(wallet_model);
                        self->applyWalletDisplayName(wallet_model);
                        self->m_wallets.push_back(wallet_model);
                        self->subscribeWalletInfo(wallet_model);
                    }
                    self->syncBackupFileGuard();
                    for (const QString& wallet_name : loaded_wallet_names) {
                        Q_EMIT self->walletLoadStateChanged(wallet_name,
                                                            WalletListModel::LoadState::Open,
                                                            QString{});
                    }
                    for (WalletQmlModel* wallet_model : self->m_wallets) {
                        self->publishWalletInfo(wallet_model);
                    }
                    if (!self->m_wallets.empty()) {
                        self->m_selected_wallet = self->m_wallets.front();
                        const auto initial_wallets = self->m_wallets;
                        for (WalletQmlModel* wallet_model : initial_wallets) {
                            self->m_open_wallets_model.appendWallet(wallet_model);
                        }
                        Q_EMIT self->openWalletsChanged();
                        self->setWalletLoaded(true);
                        self->setNoWalletsFound(false);
                        Q_EMIT self->selectedWalletChanged();
                    }

                    self->m_initialized = true;
                    Q_EMIT self->initializedChanged();
                    auto deferred = std::exchange(self->m_deferred_loaded_wallets, {});
                    for (auto& loaded : deferred) {
                        self->handleLoadWallet(std::move(loaded));
                    }
                    load_state->pending_handoffs.fetch_sub(1, std::memory_order_acq_rel);
                    self->checkShutdownFinished();
                });
            };

            if (pending_sessions.empty()) {
                deliver_init();
                return;
            }

            auto remaining = std::make_shared<std::atomic<size_t>>(pending_sessions.size());
            for (size_t i = 0; i < pending_sessions.size(); ++i) {
                pending_sessions[i].prepareAsync(
                    [i, result, remaining, deliver_init, load_state, preferences](
                        WalletSession::Pending prepared, bool ready) mutable {
                        if (ready && !load_state->stopping.load(std::memory_order_acquire)) {
                            WalletPreferences wallet_prefs{prepared.walletName(), *preferences, &gArgs};
                            result->initial_sessions[i] = LoadedWallet{std::move(prepared), std::move(wallet_prefs)};
                        } else if (ready) {
                            prepared.close(/*remove_wallet=*/false);
                        } else {
                            load_state->untrack(prepared.identity());
                        }
                        if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {
                            deliver_init();
                        }
                    });
            }
        });
    if (!posted) {
        m_initializing = false;
    }
}

void WalletManager::setWalletLoaded(bool loaded)
{
    if (m_is_wallet_loaded != loaded) {
        m_is_wallet_loaded = loaded;
        Q_EMIT isWalletLoadedChanged();
    }
}

void WalletManager::setNoWalletsFound(bool no_wallets_found)
{
    if (m_no_wallets_found != no_wallets_found) {
        m_no_wallets_found = no_wallets_found;
        Q_EMIT noWalletsFoundChanged();
    }
}

void WalletManager::startWalletLoad(const QString& path, const QString& wallet_format)
{
    if (m_shutting_down) return;
    clearWalletMigrationStatus();
    clearWalletLoadStatus();

    if (path.trimmed().isEmpty()) {
        failWalletLoad(tr("Choose a wallet to open."));
        return;
    }

    const QString preset_target = wallet_format.isEmpty() ? QString{} : QDir::cleanPath(path);
    if (wallet_format == "bdb") {
        Q_EMIT walletMigrationRequired(preset_target);
        return;
    }

    setWalletLoadInProgress(true);
    if (!preset_target.isEmpty()) {
        Q_EMIT walletLoadStateChanged(preset_target, WalletListModel::LoadState::Loading, QString{});
    }

    const auto target_guard = m_drain_target;
    const auto load_state = m_load_state;
    if (!m_session.run(m_command_task, [node_session = &m_session,
                             preferences = &m_preferences, path, preset_target, target_guard, load_state](interfaces::Node& node) {
        WalletCommandResult out;
        QString load_target = preset_target;
        if (load_target.isEmpty()) {
            QString resolved_format;
            load_target = ResolveManagedWalletReference(node.walletLoader(), path, &resolved_format);
            if (load_target.isEmpty()) {
                out.error = tr("The selected wallet is not available in the wallet directory.");
                return out;
            }
            if (resolved_format == "bdb") {
                out.migration_required = true;
                out.resolved_target = load_target;
                return out;
            }
            guithread::PostToGui([target_guard, load_target] {
                if (auto* self = target_guard->load(std::memory_order_acquire)) {
                    Q_EMIT self->walletLoadStateChanged(load_target, WalletListModel::LoadState::Loading, QString{});
                }
            });
        }
        out.resolved_target = load_target;
        std::vector<bilingual_str> warnings;
        auto wallet = node.walletLoader().loadWallet(load_target.toStdString(), warnings);
        out.warnings = JoinWarnings(warnings);
        if (!wallet) {
            out.error = QString::fromStdString(util::ErrorString(wallet).translated);
        } else {
            const QString warnings_copy = out.warnings;
            const QString state_target = out.resolved_target.isEmpty() ? preset_target : out.resolved_target;
            out.handoff_started = startCommandWalletHandoff(
                node_session, preferences, load_state, target_guard, std::move(*wallet),
                [warnings_copy, state_target](WalletManager& self, LoadedWallet loaded, bool ready) {
                    self.setWalletLoadInProgress(false);
                    self.setWalletLoadWarnings(warnings_copy);
                    if (!ready || !loaded.session) {
                        const QString error = tr("Wallet could not be opened.");
                        self.failWalletLoad(error);
                        if (!state_target.isEmpty()) {
                            Q_EMIT self.walletLoadStateChanged(state_target, WalletListModel::LoadState::LoadError, error);
                        }
                        return;
                    }
                    WalletQmlModel* wallet_model = self.addOrSelectWalletModel(std::move(loaded));
                    Q_EMIT self.walletLoadSucceeded(wallet_model);
                });
        }
        return out;
    }, [this, preset_target](WalletCommandResult out) {
        if (out.handoff_started) return;
        setWalletLoadInProgress(false);
        setWalletLoadWarnings(out.warnings);
        if (out.migration_required) {
            Q_EMIT walletMigrationRequired(out.resolved_target);
            return;
        }
        const QString error = out.error.isEmpty() ? tr("Wallet could not be opened.") : out.error;
        failWalletLoad(error);
        const QString state_target = out.resolved_target.isEmpty() ? preset_target : out.resolved_target;
        if (!state_target.isEmpty()) {
            Q_EMIT walletLoadStateChanged(state_target, WalletListModel::LoadState::LoadError, error);
        }
    }, [this, preset_target](std::exception_ptr) {
        setWalletLoadInProgress(false);
        const QString error = tr("Wallet could not be opened.");
        failWalletLoad(error);
        if (!preset_target.isEmpty()) {
            Q_EMIT walletLoadStateChanged(preset_target, WalletListModel::LoadState::LoadError, error);
        }
    })) {
        setWalletLoadInProgress(false);
        if (!m_shutting_down) {
            const QString error = tr("Wallet could not be opened.");
            failWalletLoad(error);
            if (!preset_target.isEmpty()) {
                Q_EMIT walletLoadStateChanged(preset_target, WalletListModel::LoadState::LoadError, error);
            }
        }
    }
}

void WalletManager::startWalletMigration(const QString& path, SecureString passphrase)
{
    if (m_shutting_down) {
        QmlUtil::ClearSecureString(passphrase);
        return;
    }
    clearWalletLoadStatus();
    clearWalletMigrationStatus();

    if (path.trimmed().isEmpty()) {
        QmlUtil::ClearSecureString(passphrase);
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Choose a wallet to update."));
        Q_EMIT walletMigrationFailed();
        return;
    }

    setWalletMigrationInProgress(true);

    const auto target = m_drain_target;
    const auto load_state = m_load_state;
    if (!m_session.run(m_command_task, [node_session = &m_session,
                             preferences = &m_preferences, target, load_state, path, passphrase = std::move(passphrase)](interfaces::Node& node) mutable {
        WalletCommandResult out;
        const QString wallet_reference = ResolveManagedWalletReference(node.walletLoader(), path);
        if (wallet_reference.isEmpty()) {
            QmlUtil::ClearSecureString(passphrase);
            out.error = tr("The selected wallet is not available in the wallet directory.");
            return out;
        }
        if (passphrase.empty() && node.walletLoader().isEncrypted(wallet_reference.toStdString())) {
            out.passphrase_required = true;
            out.resolved_target = wallet_reference;
            return out;
        }
        auto result = node.walletLoader().migrateWallet(wallet_reference.toStdString(), passphrase, /*load_wallet=*/true);
        QmlUtil::ClearSecureString(passphrase);
        if (!result) {
            const bilingual_str error = util::ErrorString(result);
            // Upstream gap: interfaces::WalletLoader::migrateWallet exposes no
            // typed error code for an incorrect passphrase; inspect the
            // untranslated Core original text (not the translated string).
            out.needs_passphrase = ErrorContains(QString::fromStdString(error.original), QStringLiteral("passphrase"));
            out.error = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
            if (out.error.isEmpty()) out.error = tr("Wallet update failed.");
        } else if (result->wallet) {
            out.handoff_started = startCommandWalletHandoff(
                node_session, preferences, load_state, target, std::move(result->wallet),
                [](WalletManager& self, LoadedWallet loaded, bool ready) {
                    self.setWalletMigrationInProgress(false);
                    if (!ready || !loaded.session) {
                        self.setWalletMigrationNeedsPassphrase(false);
                        self.setWalletMigrationError(tr("Wallet update failed."));
                        Q_EMIT self.walletMigrationFailed();
                        return;
                    }
                    self.addOrSelectWalletModel(std::move(loaded), /*select=*/true);
                    self.clearWalletMigrationStatus();
                    Q_EMIT self.walletMigrationSucceeded();
                });
        }
        return out;
    }, [this](WalletCommandResult out) {
        if (out.handoff_started) return;
        setWalletMigrationInProgress(false);
        if (out.passphrase_required) {
            setWalletMigrationNeedsPassphrase(true);
            Q_EMIT walletMigrationPassphraseRequired(out.resolved_target);
            return;
        }
        if (!out.error.isEmpty()) {
            setWalletMigrationNeedsPassphrase(out.needs_passphrase);
            setWalletMigrationError(out.error);
            Q_EMIT walletMigrationFailed();
            return;
        }
        clearWalletMigrationStatus();
        Q_EMIT walletMigrationSucceeded();
    }, [this](std::exception_ptr) {
        setWalletMigrationInProgress(false);
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Wallet update failed."));
        Q_EMIT walletMigrationFailed();
    })) {
        setWalletMigrationInProgress(false);
        if (!m_shutting_down) {
            setWalletMigrationNeedsPassphrase(false);
            setWalletMigrationError(tr("Wallet update failed."));
            Q_EMIT walletMigrationFailed();
        }
    }
}

void WalletManager::startRestoreAndMigrateWallet(const QString& path, SecureString passphrase)
{
    if (m_shutting_down) {
        QmlUtil::ClearSecureString(passphrase);
        return;
    }
    clearWalletLoadStatus();
    clearWalletMigrationStatus();
    clearLastImportedWalletInfo();

    const QString normalized_path = normalizeWalletPath(path);
    if (normalized_path.isEmpty()) {
        QmlUtil::ClearSecureString(passphrase);
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Choose a wallet backup file."));
        Q_EMIT walletImportMigrationFailed();
        return;
    }
    const QString restore_wallet_name = inferRestoreWalletName(normalized_path);
    if (restore_wallet_name.isEmpty()) {
        QmlUtil::ClearSecureString(passphrase);
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Choose a wallet backup file."));
        Q_EMIT walletImportMigrationFailed();
        return;
    }

    setWalletMigrationInProgress(true);

    const auto target = m_drain_target;
    const auto load_state = m_load_state;
    if (!m_session.run(m_command_task, [node_session = &m_session,
                             preferences = &m_preferences, target, load_state, normalized_path, restore_wallet_name,
                             passphrase = std::move(passphrase)](interfaces::Node& node) mutable {
        WalletCommandResult out;
        std::error_code backup_ec;
        if (!fs::exists(fs::status(fs::PathFromString(normalized_path.toStdString()), backup_ec))) {
            QmlUtil::ClearSecureString(passphrase);
            //: Error shown when the selected legacy wallet backup file no longer exists on disk.
            out.error = tr("The selected wallet path does not exist.");
            return out;
        }
        const std::string wallet_name = restore_wallet_name.toStdString();
        const std::string wallet_dir_str = node.walletLoader().getWalletDir();
        const bool can_cleanup_disk = !wallet_dir_str.empty();
        const fs::path wallet_dir = can_cleanup_disk ? fs::PathFromString(wallet_dir_str) : fs::path{};
        const fs::path wallet_path = can_cleanup_disk
            ? (wallet_dir / fs::PathFromString(wallet_name))
            : fs::path{};
        std::error_code path_ec;
        const fs::file_status path_status = can_cleanup_disk
            ? fs::symlink_status(wallet_path, path_ec)
            : fs::file_status{fs::file_type::none};
        const bool path_existed = path_status.type() != fs::file_type::not_found;
        std::error_code wallet_file_ec;
        const fs::file_status wallet_file_status = can_cleanup_disk
            ? fs::symlink_status(wallet_path / "wallet.dat", wallet_file_ec)
            : fs::file_status{fs::file_type::none};
        const bool wallet_file_existed = wallet_file_status.type() != fs::file_type::not_found;
        auto cleanup_restored = [&] {
            if (!can_cleanup_disk) return;
            std::error_code remove_ec;
            if (!path_existed || (!wallet_file_existed && fs::is_directory(path_status))) {
                fs::remove(wallet_path / "wallet.dat", remove_ec);
            }
            if (!path_existed) {
                for (const auto& entry : fs::directory_iterator(wallet_path, remove_ec)) {
                    if (remove_ec) break;
                    std::error_code entry_ec;
                    const auto status = fs::symlink_status(entry.path(), entry_ec);
                    if (!entry_ec && !fs::is_directory(status)) {
                        fs::remove(entry.path(), entry_ec);
                    }
                }
                remove_ec.clear();
                fs::remove(wallet_path, remove_ec);
            }
        };

        std::vector<bilingual_str> warnings;
        auto restored = node.walletLoader().restoreWallet(
            fs::PathFromString(normalized_path.toStdString()), wallet_name, warnings, /*load_after_restore=*/false);
        out.warnings = JoinWarnings(warnings);
        if (!restored) {
            cleanup_restored();
            QmlUtil::ClearSecureString(passphrase);
            const bilingual_str error = util::ErrorString(restored);
            out.error = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
            if (out.error.isEmpty()) out.error = tr("Wallet restore failed.");
            return out;
        }
        if (passphrase.empty() && node.walletLoader().isEncrypted(wallet_name)) {
            cleanup_restored();
            out.passphrase_required = true;
            out.resolved_target = normalized_path;
            return out;
        }

        std::string backup_prefix;
        std::set<std::string> pre_existing_legacy_backups;
        if (can_cleanup_disk) {
            std::error_code prefix_ec;
            const fs::path canonical_wallet_path = fs::weakly_canonical(wallet_path, prefix_ec);
            backup_prefix = fs::PathToString((prefix_ec ? wallet_path : canonical_wallet_path).filename());
            std::error_code iter_ec;
            for (const auto& entry : fs::directory_iterator(wallet_dir, iter_ec)) {
                if (iter_ec) break;
                const std::string filename = fs::PathToString(entry.path().filename());
                if (IsLegacyMigrationBackupFilename(filename, backup_prefix)) {
                    pre_existing_legacy_backups.insert(filename);
                }
            }
        }
        auto cleanup_new_legacy_backups = [&] {
            if (!can_cleanup_disk || backup_prefix.empty()) return;
            std::error_code iter_ec;
            for (const auto& entry : fs::directory_iterator(wallet_dir, iter_ec)) {
                if (iter_ec) break;
                const std::string filename = fs::PathToString(entry.path().filename());
                if (!IsLegacyMigrationBackupFilename(filename, backup_prefix)
                    || pre_existing_legacy_backups.contains(filename)) {
                    continue;
                }
                std::error_code entry_ec;
                const auto status = fs::symlink_status(entry.path(), entry_ec);
                if (!entry_ec && !fs::is_directory(status)) {
                    fs::remove(entry.path(), entry_ec);
                }
            }
        };

        auto result = node.walletLoader().migrateWallet(wallet_name, passphrase, /*load_wallet=*/true);
        QmlUtil::ClearSecureString(passphrase);
        if (!result) {
            cleanup_restored();
            cleanup_new_legacy_backups();
            const bilingual_str error = util::ErrorString(result);
            out.needs_passphrase = ErrorContains(QString::fromStdString(error.original), QStringLiteral("passphrase"));
            out.error = QString::fromStdString(error.translated.empty() ? error.original : error.translated);
            if (out.error.isEmpty()) out.error = tr("Wallet update failed.");
        } else if (result->wallet) {
            const std::string migrated_name = result->wallet->getWalletName();
            const QString migration_backup_path = QString::fromStdString(fs::PathToString(result->backup_path));
            if (wallet::WalletContext* context = node.walletLoader().context(); context && context->chain) {
                // restoreWallet(..., load_after_restore=false) skips persisting the
                // startup wallet list, and migrateWallet loads with load_on_start=nullopt.
                wallet::UpdateWalletSetting(*context->chain, migrated_name, /*load_on_startup=*/true, warnings);
                out.warnings = JoinWarnings(warnings);
            }
            const QString warnings_copy = out.warnings;
            out.handoff_started = startCommandWalletHandoff(
                node_session, preferences, load_state, target, std::move(result->wallet),
                [warnings_copy, migration_backup_path](WalletManager& self, LoadedWallet loaded, bool ready) {
                    self.setWalletMigrationInProgress(false);
                    self.setWalletLoadWarnings(warnings_copy);
                    if (!ready || !loaded.session) {
                        self.setWalletMigrationNeedsPassphrase(false);
                        self.setWalletMigrationError(tr("Wallet update failed."));
                        Q_EMIT self.walletImportMigrationFailed();
                        return;
                    }
                    const QString key_scheme = WalletQmlModel::keySchemeDisplayText(KeySchemeForSession(loaded.session));
                    self.setLastImportedWalletInfo(loaded.session.walletName(), key_scheme, migration_backup_path);
                    self.clearWalletImportError();
                    self.clearWalletMigrationStatus();
                    WalletQmlModel* wallet_model = self.addOrSelectWalletModel(std::move(loaded), /*select=*/true);
                    Q_EMIT self.walletImportSucceeded(wallet_model);
                });
            if (!out.handoff_started) {
                out.error = tr("Wallet update failed.");
            }
        } else {
            out.error = tr("Wallet update failed.");
        }
        return out;
    }, [this](WalletCommandResult out) {
        if (out.handoff_started) return;
        setWalletMigrationInProgress(false);
        setWalletLoadWarnings(out.warnings);
        if (out.passphrase_required) {
            setWalletMigrationNeedsPassphrase(true);
            Q_EMIT walletImportMigrationPassphraseRequired(out.resolved_target);
            return;
        }
        setWalletMigrationNeedsPassphrase(out.needs_passphrase);
        setWalletMigrationError(out.error.isEmpty() ? tr("Wallet update failed.") : out.error);
        Q_EMIT walletImportMigrationFailed();
    }, [this](std::exception_ptr) {
        setWalletMigrationInProgress(false);
        setWalletMigrationNeedsPassphrase(false);
        setWalletMigrationError(tr("Wallet update failed."));
        Q_EMIT walletImportMigrationFailed();
    })) {
        setWalletMigrationInProgress(false);
        if (!m_shutting_down) {
            setWalletMigrationNeedsPassphrase(false);
            setWalletMigrationError(tr("Wallet update failed."));
            Q_EMIT walletImportMigrationFailed();
        }
    }
}

void WalletManager::setWalletCreateError(const QString& error)
{
    if (m_wallet_create_error != error) {
        m_wallet_create_error = error;
        Q_EMIT walletCreateErrorChanged();
    }
}

void WalletManager::failWalletCreate(const QString& error)
{
    setWalletCreateError(error);
    Q_EMIT walletCreateFailed(error);
}

void WalletManager::failWalletLoad(const QString& error)
{
    setWalletLoadError(error);
    Q_EMIT walletLoadFailed(error);
}

void WalletManager::setWalletLoadInProgress(bool in_progress)
{
    if (m_wallet_load_in_progress != in_progress) {
        const bool was_busy = walletOperationInProgress();
        m_wallet_load_in_progress = in_progress;
        Q_EMIT walletLoadInProgressChanged();
        if (was_busy != walletOperationInProgress()) {
            Q_EMIT walletOperationInProgressChanged();
        }
    }
}

void WalletManager::setImportingWalletName(const QString& wallet_name)
{
    if (m_importing_wallet_name != wallet_name) {
        const bool was_busy = walletOperationInProgress();
        m_importing_wallet_name = wallet_name;
        Q_EMIT walletImportInProgressChanged();
        if (was_busy != walletOperationInProgress()) {
            Q_EMIT walletOperationInProgressChanged();
        }
    }
}

void WalletManager::setWalletLoadError(const QString& error)
{
    if (m_wallet_load_error != error) {
        m_wallet_load_error = error;
        Q_EMIT walletLoadErrorChanged();
    }
}

void WalletManager::failWalletImport(const QString& error,
                                     bool shutdown_requested,
                                     const QString& backup_path,
                                     const QString& original_error)
{
    // Shutdown aborts the rescan. Reporting that would reopen the import
    // modal over the shutdown screen.
    if (m_shutting_down || shutdown_requested) {
        setImportingWalletName(QString());
        return;
    }
    setWalletImportError(error, backup_path, original_error);
    setImportingWalletName(QString());
    Q_EMIT walletImportFailed();
}

void WalletManager::setWalletImportError(const QString& error,
                                         const QString& backup_path,
                                         const QString& original_error)
{
    if (m_wallet_import_error != error
        || m_wallet_import_error_backup_path != backup_path
        || m_wallet_import_error_original != original_error) {
        m_wallet_import_error = error;
        m_wallet_import_error_backup_path = backup_path;
        m_wallet_import_error_original = original_error;
        Q_EMIT walletImportErrorChanged();
    }
}

void WalletManager::clearWalletImportError()
{
    setWalletImportError(QString(), QString(), QString());
}

void WalletManager::setWalletLoadWarnings(const QString& warnings)
{
    if (m_wallet_load_warnings != warnings) {
        m_wallet_load_warnings = warnings;
        Q_EMIT walletLoadWarningsChanged();
    }
}

void WalletManager::setWalletMigrationInProgress(bool in_progress)
{
    if (m_wallet_migration_in_progress != in_progress) {
        const bool was_busy = walletOperationInProgress();
        m_wallet_migration_in_progress = in_progress;
        Q_EMIT walletMigrationInProgressChanged();
        if (was_busy != walletOperationInProgress()) {
            Q_EMIT walletOperationInProgressChanged();
        }
    }
}

void WalletManager::setWalletMigrationError(const QString& error)
{
    if (m_wallet_migration_error != error) {
        m_wallet_migration_error = error;
        Q_EMIT walletMigrationErrorChanged();
    }
}

void WalletManager::setWalletMigrationNeedsPassphrase(bool needs_passphrase)
{
    if (m_wallet_migration_needs_passphrase != needs_passphrase) {
        m_wallet_migration_needs_passphrase = needs_passphrase;
        Q_EMIT walletMigrationNeedsPassphraseChanged();
    }
}

void WalletManager::setLastImportedWalletInfo(const QString& wallet_name,
                                              const QString& key_scheme,
                                              const QString& backup_path)
{
    if (m_last_imported_wallet_name == wallet_name &&
        m_last_imported_wallet_key_scheme == key_scheme &&
        m_last_imported_wallet_backup_path == backup_path) {
        return;
    }

    m_last_imported_wallet_name = wallet_name;
    m_last_imported_wallet_key_scheme = key_scheme;
    m_last_imported_wallet_backup_path = backup_path;
    Q_EMIT lastImportedWalletInfoChanged();
}

void WalletManager::clearLastImportedWalletInfo()
{
    setLastImportedWalletInfo(QString(), QString(), QString());
}

void WalletManager::setWalletLocationOpenError(const QString& error)
{
    if (m_wallet_location_open_error == error) {
        return;
    }

    m_wallet_location_open_error = error;
    Q_EMIT walletLocationOpenErrorChanged();
}
