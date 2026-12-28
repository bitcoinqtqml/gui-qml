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
#include <functional>
#include <memory>

#include <QAbstractListModel>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSet>

struct LoadedWallet;
struct WalletLoadNotifications;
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
    Q_PROPERTY(QString importingWalletName READ importingWalletName NOTIFY walletImportInProgressChanged)
    Q_PROPERTY(QString walletLoadError READ walletLoadError NOTIFY walletLoadErrorChanged)
    Q_PROPERTY(QString walletLoadWarnings READ walletLoadWarnings NOTIFY walletLoadWarningsChanged)
    Q_PROPERTY(QString walletImportErrorTitle READ walletImportErrorTitle NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorDescription READ walletImportErrorDescription NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorHelpText READ walletImportErrorHelpText NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletCreateError READ walletCreateError NOTIFY walletCreateErrorChanged)
    Q_PROPERTY(bool walletMigrationInProgress READ walletMigrationInProgress NOTIFY walletMigrationInProgressChanged)
    Q_PROPERTY(QString walletMigrationError READ walletMigrationError NOTIFY walletMigrationErrorChanged)
    Q_PROPERTY(QString lastImportedWalletName READ lastImportedWalletName NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastImportedWalletKeyScheme READ lastImportedWalletKeyScheme NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString walletLocationOpenError READ walletLocationOpenError NOTIFY walletLocationOpenErrorChanged)

public:
    explicit WalletManager(NodeSession& session, PreferencesStore& preferences, const UrlOpener& url_opener, QObject* parent = nullptr);
    ~WalletManager() override;

    Q_INVOKABLE void setSelectedWallet(QString path, QString wallet_format = QString());
    Q_INVOKABLE bool isWalletOpen(const QString& path);
    Q_INVOKABLE void closeWallet(const QString& path);
    Q_INVOKABLE QString walletDisplayName(const QString& path) const;
    Q_INVOKABLE bool setWalletDisplayName(const QString& path, const QString& display_name);
    Q_INVOKABLE void createSingleSigWallet(const QString &name, const QString &passphrase);
    Q_INVOKABLE bool createExternalSignerWallet(const QString& name);
    Q_INVOKABLE void createWatchOnlyWallet(const QString &name, const QString &xpub);
    Q_INVOKABLE void importWallet(const QString& path);
    Q_INVOKABLE void clearWalletCreateStatus();
    Q_INVOKABLE void clearWalletLoadStatus();
    Q_INVOKABLE void migrateWallet(const QString& path, const QString& passphrase = QString());
    Q_INVOKABLE void clearWalletMigrationStatus();
    Q_INVOKABLE bool validateXpub(const QString& xpub) const;
    Q_INVOKABLE QString normalizeWalletPath(const QString& path) const;
    Q_INVOKABLE bool walletPathExists(const QString& path) const;
    Q_INVOKABLE QString walletNameAvailabilityError(const QString& name) const;
    Q_INVOKABLE bool openWalletLocation(WalletQmlModel* wallet);
    Q_INVOKABLE void clearWalletLocationOpenError();
    Q_INVOKABLE void requestOpenWalletSettings(WalletQmlModel* wallet);
    Q_INVOKABLE void requestOpenReceive(WalletQmlModel* wallet);
    Q_INVOKABLE void requestClosePaymentRequestDetail(WalletQmlModel* wallet);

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
    QString importingWalletName() const { return m_importing_wallet_name; }
    QString walletLoadError() const { return m_wallet_load_error; }
    QString walletLoadWarnings() const { return m_wallet_load_warnings; }
    QString walletImportErrorTitle() const;
    QString walletImportErrorDescription() const;
    QString walletImportErrorHelpText() const;
    QString walletCreateError() const { return m_wallet_create_error; }
    bool walletMigrationInProgress() const { return m_wallet_migration_in_progress; }
    QString walletMigrationError() const { return m_wallet_migration_error; }
    QString lastImportedWalletName() const { return m_last_imported_wallet_name; }
    QString lastImportedWalletKeyScheme() const { return m_last_imported_wallet_key_scheme; }
    QString walletLocationOpenError() const { return m_wallet_location_open_error; }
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
    void walletLoadErrorChanged();
    void walletLoadWarningsChanged();
    void walletCreateErrorChanged();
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
    void walletMigrationRequired(const QString& path);
    void walletMigrationPassphraseRequired(const QString& path);
    void walletMigrationSucceeded();
    void walletMigrationFailed();
    void lastImportedWalletInfoChanged();
    void openWalletSettingsRequested(WalletQmlModel* wallet);
    void walletDisplayNamesChanged();
    void openReceiveRequested(WalletQmlModel* wallet);
    void closePaymentRequestDetailRequested(WalletQmlModel* wallet);
    void walletLocationOpenErrorChanged();

public Q_SLOTS:
    void initialize();
    void publishOpenWalletsInfo();

private:
    enum class WalletLoadAction {
        Load,
        Create,
    };

    void handleLoadWallet(LoadedWallet loaded);
    void consumeWalletNotifications();
    WalletQmlModel* addOrSelectWalletModel(LoadedWallet loaded, bool select = true);
    void registerWalletModel(WalletQmlModel* wallet_model);
    void removeWalletModel(WalletQmlModel* wallet_model, bool remove = false);
    void retireWallet(WalletQmlModel* wallet_model, bool remove);
    void checkShutdownFinished();
    using WalletSetupFn = std::function<QString(interfaces::Wallet& wallet)>;
    void createWalletAsync(const QString& name,
                           SecureString passphrase,
                           uint64_t wallet_creation_flags,
                           WalletLoadAction load_action,
                           bool report_create_error,
                           WalletSetupFn setup_wallet = {});
    void startWalletImport(const QString& path);
    void startWalletLoad(const QString& path, const QString& wallet_format = QString());
    void startWalletMigration(const QString& path, SecureString passphrase);
    QString inferRestoreWalletName(const QString& normalized_path) const;
    QString walletDisplayNameKey(const QString& path) const;
    void applyWalletDisplayName(WalletQmlModel* wallet_model) const;
    bool walletNameExists(const QString& name) const;
    QString walletLocationPath(const WalletQmlModel* wallet) const;
    QString walletLocationPath(const QString& name) const;
    void syncBackupFileGuard();
    void setWalletCreateError(const QString& error);
    void setWalletLoadInProgress(bool in_progress);
    void setImportingWalletName(const QString& wallet_name);
    void failWalletImport(const QString& error, bool shutdown_requested = false);
    bool walletWorkerBusy() const { return m_wallet_load_in_progress || walletImportInProgress(); }
    void setWalletLoadError(const QString& error);
    void setWalletImportError(const QString& error);
    void setWalletLoadWarnings(const QString& warnings);
    void setWalletMigrationInProgress(bool in_progress);
    void setWalletMigrationError(const QString& error);
    void setLastImportedWalletInfo(const QString& wallet_name, const QString& key_scheme);
    void clearLastImportedWalletInfo();
    void publishWalletInfo(WalletQmlModel* wallet_model);
    void subscribeWalletInfo(WalletQmlModel* wallet_model);
    void setWalletLocationOpenError(const QString& error);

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
    NodeSession& m_session;
    PreferencesStore& m_preferences;
    execution::Strand m_lifecycle_strand;
    std::shared_ptr<std::atomic<WalletManager*>> m_drain_target;
    execution::AsyncTask m_command_task;
    execution::AsyncTask m_signer_task;
    QHash<QString, QString> m_display_names;
    WalletQmlModel* m_empty_wallet;
    WalletQmlModel* m_selected_wallet;
    mutable QMutex m_wallets_mutex;
    std::vector<WalletQmlModel*> m_wallets;
    OpenWalletsModel m_open_wallets_model;
    std::unique_ptr<interfaces::Handler> m_handler_load_wallet;
    std::shared_ptr<WalletLoadNotifications> m_load_notifications;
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
    QString m_wallet_load_warnings;
    QString m_wallet_create_error;
    bool m_wallet_migration_in_progress{false};
    QString m_wallet_migration_error;
    QString m_last_imported_wallet_name;
    QString m_last_imported_wallet_key_scheme;
    QString m_wallet_location_open_error;
    QPointer<ExternalSignerModel> m_external_signer;
    const UrlOpener& m_url_opener;

    // Suppress the global wallet-loaded notification while a multi-step create
    // flow (watch-only) finishes setup. The worker result publishes the wallet
    // through addOrSelectWalletModel() after setup completes.
    QString m_deferred_wallet_name;

};

#endif // BITCOIN_QML_WALLETMANAGER_H
