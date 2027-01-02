// Copyright (c) 2024-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WALLETMANAGER_H
#define BITCOIN_QML_WALLETMANAGER_H

#include <qml/asynctask.h>
#include <qml/models/backupio.h>
#include <qml/models/preferencesstore.h>
#include <qml/models/walletlistmodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/nodesession.h>

#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <support/allocators/secure.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariantMap>

struct LoadedWallet;
struct WalletLoadState;
struct ProtectedWalletPaths;

class ExternalSignerModel;
class UrlOpener;

class OpenWalletsModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        WalletRole = Qt::UserRole + 1,
    };

    explicit OpenWalletsModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void appendWallet(WalletQmlModel* wallet);
    void removeWallet(WalletQmlModel* wallet);

private:
    std::vector<WalletQmlModel*> m_wallets;
};

//! Lets the GUI thread stop a wallet rescan that runs on a worker.
//! Core's abortRescan() borrows interfaces::Wallet& with no upstream
//! cancellation handle; during the pre-adoption handoff, detach() must wait
//! for an in-flight abort() before moving or destroying the temporary
//! unique_ptr<interfaces::Wallet>.
class RescanControl
{
public:
    //! Sets how to stop the rescan. False once cancelled.
    bool attach(std::function<void()> abort);
    void detach();
    void markCancelled();
    void cancel();
    bool cancelled() const;

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::function<void()> m_abort;
    bool m_aborting{false};
    bool m_cancelled{false};
};

//! How a rescan that finishes an interrupted import ended.
struct ImportRescanResult {
    enum class Status { Done, Stopped, Failed };
    Status status{Status::Stopped};
    //! For a stopped rescan, the time of the last block it read, if none failed before it.
    std::optional<int64_t> checkpoint{};
};

class WalletManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(WalletQmlModel* selectedWallet READ selectedWallet NOTIFY selectedWalletChanged)
    Q_PROPERTY(QList<QObject*> openWallets READ openWallets NOTIFY openWalletsChanged)
    Q_PROPERTY(OpenWalletsModel* openWalletsModel READ openWalletsModel CONSTANT)
    Q_PROPERTY(bool initialized READ initialized NOTIFY initializedChanged)
    Q_PROPERTY(bool isWalletLoaded READ isWalletLoaded NOTIFY isWalletLoadedChanged)
    Q_PROPERTY(bool noWalletsFound READ noWalletsFound NOTIFY noWalletsFoundChanged)
    Q_PROPERTY(bool walletLoadInProgress READ walletLoadInProgress NOTIFY walletLoadInProgressChanged)
    Q_PROPERTY(bool walletImportInProgress READ walletImportInProgress NOTIFY walletImportInProgressChanged)
    Q_PROPERTY(bool walletOperationInProgress READ walletOperationInProgress NOTIFY walletOperationInProgressChanged)
    Q_PROPERTY(QString importingWalletName READ importingWalletName NOTIFY walletImportInProgressChanged)
    Q_PROPERTY(QString walletLoadError READ walletLoadError NOTIFY walletLoadErrorChanged)
    Q_PROPERTY(QString walletLoadWarnings READ walletLoadWarnings NOTIFY walletLoadWarningsChanged)
    Q_PROPERTY(QString walletImportErrorTitle READ walletImportErrorTitle NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorDescription READ walletImportErrorDescription NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorHelpText READ walletImportErrorHelpText NOTIFY walletImportErrorChanged)
    Q_PROPERTY(bool walletImportCanMigrate READ walletImportCanMigrate NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorBackupPath READ walletImportErrorBackupPath NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletCreateError READ walletCreateError NOTIFY walletCreateErrorChanged)
    Q_PROPERTY(bool walletMigrationInProgress READ walletMigrationInProgress NOTIFY walletMigrationInProgressChanged)
    Q_PROPERTY(QString walletMigrationError READ walletMigrationError NOTIFY walletMigrationErrorChanged)
    Q_PROPERTY(bool walletMigrationNeedsPassphrase READ walletMigrationNeedsPassphrase NOTIFY walletMigrationNeedsPassphraseChanged)
    Q_PROPERTY(QString lastImportedWalletName READ lastImportedWalletName NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastImportedWalletKeyScheme READ lastImportedWalletKeyScheme NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastImportedWalletBackupPath READ lastImportedWalletBackupPath NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString walletLocationOpenError READ walletLocationOpenError NOTIFY walletLocationOpenErrorChanged)
    //! How much of its rescan a view-only import has done, in percent, or -1.
    Q_PROPERTY(int importProgress READ importProgress NOTIFY importProgressChanged)
    //! The oldest birth time, in seconds, whose transactions this node can find, or -1 for any.
    Q_PROPERTY(qint64 importHistoryStart READ importHistoryStart NOTIFY importHistoryStartChanged)

public:
    //! Rescans a loaded wallet from time (seconds), reporting progress in percent.
    using ResumeImportFn = std::function<ImportRescanResult(const std::string& wallet_name, int64_t time, RescanControl& control,
                                                            const std::function<void(int)>& progress)>;

    explicit WalletManager(NodeSession& session, PreferencesStore& preferences, const UrlOpener& url_opener, QObject* parent = nullptr,
                           ResumeImportFn resume_import = {});
    ~WalletManager() override;

    Q_INVOKABLE void setSelectedWallet(QString path, QString wallet_format = QString());
    Q_INVOKABLE bool isWalletOpen(const QString& path);
    Q_INVOKABLE void closeWallet(const QString& path);
    Q_INVOKABLE QString walletDisplayName(const QString& path) const;
    Q_INVOKABLE bool setWalletDisplayName(const QString& path, const QString& display_name);
    Q_INVOKABLE bool createSingleSigWallet(const QString &name, const QString &passphrase);
    Q_INVOKABLE bool createExternalSignerWallet(const QString& name);
    //! birth_time is when undated descriptors were created, in seconds, or -1 if unknown.
    //! address_type ("bech32", ...) is for a key that does not say its own.
    Q_INVOKABLE bool createWatchOnlyWallet(const QString& name, const QString& import_text, qint64 birth_time = -1,
                                           const QString& address_type = {});
    Q_INVOKABLE bool importWallet(const QString& path);
    Q_INVOKABLE void clearWalletCreateStatus();
    Q_INVOKABLE void clearWalletLoadStatus();
    Q_INVOKABLE bool migrateWallet(const QString& path, const QString& passphrase = QString());
    Q_INVOKABLE bool restoreAndMigrateWallet(const QString& path = QString(), const QString& passphrase = QString());
    Q_INVOKABLE void clearWalletMigrationStatus();
    Q_INVOKABLE QVariantMap describeViewOnlyImport(const QString& import_text, const QString& address_type = {}) const;
    //! Stops a view-only import. Its wallet is deleted.
    Q_INVOKABLE void cancelViewOnlyImport();
    //! Updates importHistoryStart, which changes as the node prunes or syncs.
    Q_INVOKABLE void refreshImportHistoryStart();
    Q_INVOKABLE QString normalizeWalletPath(const QString& path) const;
    Q_INVOKABLE bool walletPathExists(const QString& path) const;
    Q_INVOKABLE QString walletNameAvailabilityError(const QString& name) const;
    Q_INVOKABLE bool openWalletLocation(WalletQmlModel* wallet);
    Q_INVOKABLE void clearWalletLocationOpenError();
    //! Starts again the rescan that finishes an interrupted import, after it failed.
    Q_INVOKABLE void retryHistoryRecovery(WalletQmlModel* wallet);

    WalletQmlModel* selectedWallet() const;
    QList<QObject*> openWallets() const;
    OpenWalletsModel* openWalletsModel() { return &m_open_wallets_model; }
    void unloadWallets();
    void beginShutdown();
    bool initialized() const { return m_initialized; }
    bool isWalletLoaded() const { return m_is_wallet_loaded; }
    void setWalletLoaded(bool loaded);
    bool noWalletsFound() const { return m_no_wallets_found; }
    void setNoWalletsFound(bool no_wallets_found);
    bool walletLoadInProgress() const { return m_wallet_load_in_progress; }
    bool walletImportInProgress() const { return !m_importing_wallet_name.isEmpty(); }
    bool walletOperationInProgress() const { return m_wallet_load_in_progress || walletImportInProgress() || m_wallet_migration_in_progress; }
    QString importingWalletName() const { return m_importing_wallet_name; }
    QString walletLoadError() const { return m_wallet_load_error; }
    QString walletLoadWarnings() const { return m_wallet_load_warnings; }
    QString walletImportErrorTitle() const;
    QString walletImportErrorDescription() const;
    QString walletImportErrorHelpText() const;
    bool walletImportCanMigrate() const;
    QString walletImportErrorBackupPath() const { return m_wallet_import_error_backup_path; }
    QString walletCreateError() const { return m_wallet_create_error; }
    bool walletMigrationInProgress() const { return m_wallet_migration_in_progress; }
    QString walletMigrationError() const { return m_wallet_migration_error; }
    bool walletMigrationNeedsPassphrase() const { return m_wallet_migration_needs_passphrase; }
    QString lastImportedWalletName() const { return m_last_imported_wallet_name; }
    QString lastImportedWalletKeyScheme() const { return m_last_imported_wallet_key_scheme; }
    QString lastImportedWalletBackupPath() const { return m_last_imported_wallet_backup_path; }
    QString walletLocationOpenError() const { return m_wallet_location_open_error; }
    int importProgress() const { return m_import_progress; }
    qint64 importHistoryStart() const { return m_import_history_start; }
    // The signer checks that external signer wallet creation relies on.
    void setExternalSignerModel(ExternalSignerModel* model);

Q_SIGNALS:
    void walletsDrained();
    void selectedWalletChanged();
    void openWalletsChanged();
    void initializedChanged();
    void isWalletLoadedChanged();
    void noWalletsFoundChanged();
    void walletLoadStateChanged(const QString& name,
                                WalletListModel::LoadState state,
                                const QString& error);
    void walletLoadInProgressChanged();
    void walletImportInProgressChanged();
    void walletOperationInProgressChanged();
    void walletLoadErrorChanged();
    void walletLoadWarningsChanged();
    void walletCreateErrorChanged();
    void walletCreateFailed(const QString& error);
    void walletLoadFailed(const QString& error);
    void walletInfoChanged(const QString& name,
                           qint64 balance,
                           int keySchemeKind);
    // Each carries the wallet that was opened, or null if it could not be.
    void walletLoadSucceeded(WalletQmlModel* wallet);
    void walletImportSucceeded(WalletQmlModel* wallet);
    void walletImportFailed();
    void walletImportErrorChanged();
    void walletCreateSucceeded(WalletQmlModel* wallet);
    void walletMigrationInProgressChanged();
    void walletMigrationErrorChanged();
    void walletMigrationNeedsPassphraseChanged();
    void walletMigrationRequired(const QString& path);
    void walletMigrationPassphraseRequired(const QString& path);
    void walletMigrationSucceeded();
    void walletMigrationFailed();
    void walletImportMigrationPassphraseRequired(const QString& path);
    void walletImportMigrationFailed();
    void lastImportedWalletInfoChanged();
    void walletDisplayNamesChanged();
    void walletLocationOpenErrorChanged();
    void importProgressChanged();
    void importHistoryStartChanged();

public Q_SLOTS:
    void initialize();
    void publishOpenWalletsInfo();

private:
    enum class WalletLoadAction {
        Load,
        Create,
    };

    void handleLoadWallet(LoadedWallet loaded);
    WalletQmlModel* addOrSelectWalletModel(LoadedWallet loaded, bool select = true);
    void registerWalletModel(WalletQmlModel* wallet_model);
    void resumeInterruptedImport(WalletQmlModel* wallet_model);
    void startHistoryRecoveryRescan(WalletQmlModel* wallet_model, const QString& name, const std::string& path, int64_t start);
    void removeWalletModel(WalletQmlModel* wallet_model, bool remove = false);
    void retireWallet(WalletQmlModel* wallet_model, bool remove);
    void retireSession(WalletSession::Pending session, bool remove_wallet = false);
    void checkShutdownFinished();
    static bool startCommandWalletHandoff(
        NodeSession* node_session,
        PreferencesStore* preferences,
        const std::shared_ptr<WalletLoadState>& load_state,
        const std::shared_ptr<std::atomic<WalletManager*>>& target,
        std::unique_ptr<interfaces::Wallet> wallet,
        std::function<void(WalletManager&, LoadedWallet, bool ready)> on_gui_complete);
    using WalletSetupFn = std::function<QString(interfaces::Wallet& wallet)>;
    bool submitWalletCreation(const QString& name,
                              SecureString passphrase,
                              uint64_t wallet_creation_flags,
                              WalletLoadAction load_action,
                              bool report_create_error,
                              WalletSetupFn setup_wallet = {});
    void finishWatchOnlyCreate(const QString& wallet_name,
                               const std::string& path,
                               const std::shared_ptr<RescanControl>& import_control,
                               LoadedWallet loaded,
                               const QString& error,
                               const QString& warnings);
    void discardWalletSession(WalletSession::Pending session,
                              const QString& wallet_name,
                              const std::string& path);
    void startWalletImport(const QString& path);
    void finishWalletImport(LoadedWallet loaded,
                            const QString& error,
                            const QString& warnings,
                            const QString& imported_key_scheme,
                            bool shutdown_requested,
                            const QString& backup_path = QString(),
                            const QString& original_error = QString());
    void startWalletLoad(const QString& path, const QString& wallet_format = QString());
    void startWalletMigration(const QString& path, SecureString passphrase);
    void startRestoreAndMigrateWallet(const QString& path, SecureString passphrase);
    QString inferRestoreWalletName(const QString& normalized_path) const;
    QString walletDisplayNameKey(const QString& path) const;
    void applyWalletDisplayName(WalletQmlModel* wallet_model) const;
    bool walletNameExists(const QString& name) const;
    QString walletLocationPath(const WalletQmlModel* wallet) const;
    QString walletLocationPath(const QString& name) const;
    void syncBackupFileGuard();
    void setWalletCreateError(const QString& error);
    void failWalletCreate(const QString& error);
    void failWalletLoad(const QString& error);
    void setWalletLoadInProgress(bool in_progress);
    void setImportingWalletName(const QString& wallet_name);
    void failWalletImport(const QString& error,
                          bool shutdown_requested = false,
                          const QString& backup_path = QString(),
                          const QString& original_error = QString());
    void setWalletLoadError(const QString& error);
    void setWalletImportError(const QString& error,
                              const QString& backup_path = QString(),
                              const QString& original_error = QString());
    void clearWalletImportError();
    void setWalletLoadWarnings(const QString& warnings);
    void setWalletMigrationInProgress(bool in_progress);
    void setWalletMigrationError(const QString& error);
    void setWalletMigrationNeedsPassphrase(bool needs_passphrase);
    void setLastImportedWalletInfo(const QString& wallet_name,
                                   const QString& key_scheme,
                                   const QString& backup_path = QString());
    void clearLastImportedWalletInfo();
    void publishWalletInfo(WalletQmlModel* wallet_model);
    void subscribeWalletInfo(WalletQmlModel* wallet_model);
    void setWalletLocationOpenError(const QString& error);
    void setImportProgress(int progress);

    bool m_initialized{false};
    bool m_initializing{false};
    bool m_shutting_down{false};
    bool m_manager_drained{false};
    bool m_notifications_drained{false};
    bool m_preferences_draining{false};
    bool m_preferences_drained{false};
    bool m_shutdown_complete{false};
    QString m_wallet_dir;
    QStringList m_known_wallet_names;
    QSet<WalletQmlModel*> m_retiring_wallets;
    QSet<QString> m_retiring_wallet_names;
    int m_retiring_sessions{0};
    NodeSession& m_session;
    PreferencesStore& m_preferences;
    std::shared_ptr<std::atomic<WalletManager*>> m_drain_target;
    std::shared_ptr<std::atomic<int>> m_inflight_preferences_ops;
    execution::AsyncTask m_command_task;
    execution::AsyncTask m_history_start_task;
    QHash<QString, QString> m_display_names;
    WalletQmlModel* m_empty_wallet;
    WalletQmlModel* m_selected_wallet;
    std::vector<WalletQmlModel*> m_wallets;
    std::vector<LoadedWallet> m_deferred_loaded_wallets;
    OpenWalletsModel m_open_wallets_model;
    std::shared_ptr<WalletLoadState> m_load_state;
    std::shared_ptr<ProtectedWalletPaths> m_protected_wallet_paths;
    std::shared_ptr<backup::FileGuard> m_backup_file_guard{std::make_shared<backup::FileGuard>()};
    bool m_is_wallet_loaded{false};
    bool m_no_wallets_found{false};
    bool m_wallet_load_in_progress{false};
    QString m_importing_wallet_name;
    QString m_wallet_load_error;
    // Kept apart from the load error, which other wallet actions replace, so
    // the details of a background import failure outlive a wallet switch.
    QString m_wallet_import_error;
    QString m_wallet_import_error_original;
    QString m_wallet_import_error_backup_path;
    QString m_wallet_load_warnings;
    QString m_wallet_create_error;
    bool m_wallet_migration_in_progress{false};
    QString m_wallet_migration_error;
    bool m_wallet_migration_needs_passphrase{false};
    QString m_last_imported_wallet_name;
    QString m_last_imported_wallet_key_scheme;
    QString m_last_imported_wallet_backup_path;
    QString m_wallet_location_open_error;
    QPointer<ExternalSignerModel> m_external_signer;
    const UrlOpener& m_url_opener;
    ResumeImportFn m_resume_import_fn;
    QSet<QString> m_pending_import_lookups;
    std::shared_ptr<RescanControl> m_import_control;
    int m_import_progress{-1};
    qint64 m_import_history_start{-1};
};

#endif // BITCOIN_QML_WALLETMANAGER_H
