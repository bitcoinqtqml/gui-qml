// Copyright (c) 2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_OPTIONS_MODEL_H
#define BITCOIN_QML_MODELS_OPTIONS_MODEL_H

#include <common/args.h>
#include <txdb.h>
#include <common/settings.h>
#include <node/caches.h>
#include <node/chainstatemanager_args.h>
#include <kernel/caches.h>
#include <kernel/mempool_options.h>
#include <common/system.h>
#include <policy/policy.h>
#include <validation.h>

#include <qml/asynctask.h>
#include <qml/core_settings.h>
#include <qml/models/networkpreferences.h>
#include <qml/models/core_settings_model.h>
#include <qml/models/preferencesstore.h>
#include <qml/models/runtimenodesettings.h>
#include <qml/nodesession.h>

#include <atomic>
#include <exception>
#include <limits>
#include <memory>
#include <optional>

#include <QObject>
#include <QFlags>
#include <QFont>
#include <QSet>
#include <QString>
#include <QHash>
#include <QStringList>
#include <QVariantMap>
#include <QVariantList>
#include <QUrl>

/** Model for Bitcoin client options. */
class OptionsQmlModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool settingsReady READ settingsReady NOTIFY settingsReadyChanged)
    Q_PROPERTY(bool settingsPending READ settingsPending NOTIFY settingsPendingChanged)
    Q_PROPERTY(bool proxySavePending READ proxySavePending NOTIFY proxySavePendingChanged)
    Q_PROPERTY(QString settingsError READ settingsError NOTIFY settingsErrorChanged)
    Q_PROPERTY(bool validationPending READ validationPending NOTIFY validationPendingChanged)
    Q_PROPERTY(bool signerPathValidationPending READ signerPathValidationPending NOTIFY signerPathValidationChanged)
    Q_PROPERTY(QString signerPathError READ signerPathError NOTIFY signerPathValidationChanged)
    Q_PROPERTY(int dbcacheSizeMiB READ dbcacheSizeMiB WRITE setDbcacheSizeMiB NOTIFY dbcacheSizeMiBChanged)
    Q_PROPERTY(bool listen READ listen WRITE setListen NOTIFY listenChanged)
    Q_PROPERTY(int maxMempoolSizeMB READ maxMempoolSizeMB WRITE setMaxMempoolSizeMB NOTIFY maxMempoolSizeMBChanged)
    Q_PROPERTY(int maxMaxMempoolSizeMB READ maxMaxMempoolSizeMB CONSTANT)
    Q_PROPERTY(int minMaxMempoolSizeMB READ minMaxMempoolSizeMB CONSTANT)
    Q_PROPERTY(int maxDbcacheSizeMiB READ maxDbcacheSizeMiB CONSTANT)
    Q_PROPERTY(int minDbcacheSizeMiB READ minDbcacheSizeMiB CONSTANT)
    Q_PROPERTY(int maxScriptThreads READ maxScriptThreads CONSTANT)
    Q_PROPERTY(int minScriptThreads READ minScriptThreads CONSTANT)
    Q_PROPERTY(bool natpmp READ natpmp WRITE setNatpmp NOTIFY natpmpChanged)
    Q_PROPERTY(bool prune READ prune WRITE setPrune NOTIFY pruneChanged)
    Q_PROPERTY(int pruneSizeGB READ pruneSizeGB WRITE setPruneSizeGB NOTIFY pruneSizeGBChanged)
    Q_PROPERTY(int scriptThreads READ scriptThreads WRITE setScriptThreads NOTIFY scriptThreadsChanged)
    Q_PROPERTY(bool server READ server WRITE setServer NOTIFY serverChanged)
    Q_PROPERTY(QString dataDir READ dataDir WRITE setDataDir NOTIFY dataDirChanged)
    Q_PROPERTY(QString getDefaultDataDirString READ getDefaultDataDirString NOTIFY dataDirDefaultsChanged)
    Q_PROPERTY(QUrl getDefaultDataDirectory READ getDefaultDataDirectory NOTIFY dataDirDefaultsChanged)
    Q_PROPERTY(bool proxyEnabled READ proxyEnabled WRITE setProxyEnabled NOTIFY proxyEnabledChanged)
    Q_PROPERTY(QString proxyAddress READ proxyAddress WRITE setProxyAddress NOTIFY proxyAddressChanged)
    Q_PROPERTY(bool torEnabled READ torEnabled WRITE setTorEnabled NOTIFY torEnabledChanged)
    Q_PROPERTY(QString torAddress READ torAddress WRITE setTorAddress NOTIFY torAddressChanged)
    Q_PROPERTY(QString externalSignerPath READ externalSignerPath WRITE setExternalSignerPath NOTIFY externalSignerPathChanged)
    Q_PROPERTY(bool proxySettingsDirty READ proxySettingsDirty NOTIFY proxySettingsDirtyChanged)
    Q_PROPERTY(bool walletSettingsDirty READ walletSettingsDirty NOTIFY walletSettingsDirtyChanged)
    Q_PROPERTY(bool connectionSettingsDirty READ connectionSettingsDirty NOTIFY connectionSettingsDirtyChanged)
    Q_PROPERTY(bool storageSettingsDirty READ storageSettingsDirty NOTIFY storageSettingsDirtyChanged)
    Q_PROPERTY(bool developerSettingsDirty READ developerSettingsDirty NOTIFY developerSettingsDirtyChanged)
    Q_PROPERTY(bool mempoolSettingsDirty READ mempoolSettingsDirty NOTIFY mempoolSettingsDirtyChanged)
    Q_PROPERTY(bool restartRequired READ restartRequired NOTIFY restartRequiredChanged)
    Q_PROPERTY(CoreSettingsModel* coreSettings READ coreSettings CONSTANT)
    Q_PROPERTY(QVariantMap coreSettingStatuses READ coreSettingStatuses NOTIFY coreSettingStatusesChanged)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString languageSummary READ languageSummary NOTIFY languageChanged)
    Q_PROPERTY(QStringList availableLanguages READ availableLanguages NOTIFY availableLanguagesChanged)
    Q_PROPERTY(int displayUnit READ displayUnit WRITE setDisplayUnit NOTIFY displayUnitChanged)
    Q_PROPERTY(QString displayUnitLabel READ displayUnitLabel NOTIFY displayUnitChanged)
    Q_PROPERTY(QString thirdPartyTransactionUrls READ thirdPartyTransactionUrls WRITE setThirdPartyTransactionUrls NOTIFY thirdPartyTransactionUrlsChanged)
    Q_PROPERTY(QString moneyFontChoice READ moneyFontChoice WRITE setMoneyFontChoice NOTIFY moneyFontChoiceChanged)
    Q_PROPERTY(QFont moneyFont READ moneyFont NOTIFY moneyFontChanged)
    Q_PROPERTY(bool hideAmounts READ hideAmounts WRITE setHideAmounts NOTIFY hideAmountsChanged)
    Q_PROPERTY(bool amountsHidden READ amountsHidden NOTIFY amountsHiddenChanged)
    Q_PROPERTY(QString activityGrouping READ activityGrouping WRITE setActivityGrouping NOTIFY activityGroupingChanged)
    Q_PROPERTY(QString activityDisplayDensity READ activityDisplayDensity WRITE setActivityDisplayDensity NOTIFY activityDisplayDensityChanged)

public:
    explicit OptionsQmlModel(NodeSession& session, PreferencesStore& preferences, ArgsManager& args = gArgs);

    ~OptionsQmlModel() override;
    bool settingsReady() const { return m_ready; }
    bool settingsPending() const { return m_pending; }
    bool proxySavePending() const { return m_proxy_save_pending; }
    QString settingsError() const { return m_error; }
    bool validationPending() const { return m_validation_pending; }
    bool signerPathValidationPending() const { return m_signer_validation_pending; }
    QString signerPathError() const { return m_signer_validation_error; }
    Q_INVOKABLE void requestExternalSignerPathValidation(const QString& path);
    void closeAdmission();
    void beginShutdown();

    int dbcacheSizeMiB() const { return m_dbcache_size_mib; }
    void setDbcacheSizeMiB(int new_dbcache_size_mib);
    Q_INVOKABLE QString commitDbcacheSizeMiB(const QString& text, const QString& locale_name);
    bool listen() const { return m_core_settings.values().listen; }
    void setListen(bool new_listen);
    int maxMempoolSizeMB() const { return m_max_mempool_size_mb; }
    void setMaxMempoolSizeMB(int new_max_mempool_size_mb);
    Q_INVOKABLE QString commitMaxMempoolSizeMB(const QString& text, const QString& locale_name);
    int maxMaxMempoolSizeMB() const { return m_max_max_mempool_size_mb; }
    int minMaxMempoolSizeMB() const { return m_min_max_mempool_size_mb; }
    int maxDbcacheSizeMiB() const { return m_max_dbcache_size_mib; }
    int minDbcacheSizeMiB() const { return m_min_dbcache_size_mib; }
    int maxScriptThreads() const { return m_max_script_threads; }
    int minScriptThreads() const { return m_min_script_threads; }
    bool natpmp() const { return m_core_settings.values().natpmp; }
    void setNatpmp(bool new_natpmp);
    bool prune() const { return m_core_settings.values().prune; }
    void setPrune(bool new_prune);
    int pruneSizeGB() const { return m_core_settings.values().prune_size_gb; }
    void setPruneSizeGB(int new_prune_size);
    Q_INVOKABLE QString commitPruneSizeGB(const QString& text, const QString& locale_name);
    int scriptThreads() const { return m_script_threads; }
    void setScriptThreads(int new_script_threads);
    Q_INVOKABLE QString commitScriptThreads(const QString& text, const QString& locale_name);
    bool server() const { return m_core_settings.values().server; }
    void setServer(bool new_server);
    QString dataDir() const { return m_dataDir; }
    void setDataDir(QString new_data_dir);
    QString getDefaultDataDirString();
    QUrl getDefaultDataDirectory();
    Q_INVOKABLE bool setCustomDataDirArgs(QString path);
    Q_INVOKABLE QString getCustomDataDirString();
    Q_INVOKABLE QString validateCustomDataDir(const QString& path) const;
    Q_INVOKABLE bool selectCustomDataDir(const QString& path);
    Q_INVOKABLE void useDefaultDataDir();
    Q_INVOKABLE QString externalSignerPathValidationError(const QString& path) const;
    // The signer path as it is saved: trimmed, and a file URL as a local path.
    static QString normalizeSignerPath(const QString& path);
    Q_INVOKABLE QUrl externalSignerPathFolder(const QString& path) const;
    bool proxyEnabled() const { return m_core_settings.values().proxy_enabled; }
    void setProxyEnabled(bool enabled);
    QString proxyAddress() const { return m_core_settings.values().proxy_address; }
    void setProxyAddress(const QString& address);
    bool torEnabled() const { return m_core_settings.values().tor_enabled; }
    void setTorEnabled(bool enabled);
    QString torAddress() const { return m_core_settings.values().tor_address; }
    void setTorAddress(const QString& address);
    QString externalSignerPath() const { return m_external_signer_path; }
    void setExternalSignerPath(const QString& path);
    bool proxySettingsDirty() const { return dirtySections().testFlag(Section::Proxy); }
    bool walletSettingsDirty() const { return dirtySections().testFlag(Section::Wallet); }
    bool connectionSettingsDirty() const { return dirtySections().testFlag(Section::Connection); }
    bool storageSettingsDirty() const { return dirtySections().testFlag(Section::Storage); }
    bool developerSettingsDirty() const { return dirtySections().testFlag(Section::Developer); }
    bool mempoolSettingsDirty() const { return dirtySections().testFlag(Section::Mempool); }
    bool restartRequired() const { return dirtySections() != Sections{}; }
    CoreSettingsModel* coreSettings() { return &m_core_settings; }
    QVariantMap coreSettingStatuses() const;
    Q_INVOKABLE QVariantMap coreSettingStatus(const QString& name) const;
    Q_INVOKABLE QString validateProxyLocation(const QString& location) const;
    Q_INVOKABLE bool commitProxyLocation(const QString& location);
    Q_INVOKABLE bool commitTorLocation(const QString& location);
    Q_INVOKABLE bool commitProxyDraft(bool proxy_enabled, const QString& proxy_address,
                                      bool tor_enabled, const QString& tor_address);
    Q_INVOKABLE QString defaultProxyAddress() const;
    Q_INVOKABLE QVariantList thirdPartyTransactionLinks(const QString& txid) const;
    QString language() const { return m_language; }
    void setLanguage(const QString& new_language);
    QString languageSummary() const;
    QStringList availableLanguages() const { return m_available_languages; }
    Q_INVOKABLE QString languageLabel(const QString& locale_tag) const;
    //! Empty for a fully translated language, otherwise how partial it is.
    Q_INVOKABLE QString languageCoverageNote(const QString& locale_tag) const;
    int displayUnit() const { return m_display.display_unit; }
    void setDisplayUnit(int new_display_unit);
    QString displayUnitLabel() const;
    Q_INVOKABLE QString displayUnitLabelForAmount(qint64 satoshi) const;
    QString thirdPartyTransactionUrls() const { return m_display.transaction_urls; }
    void setThirdPartyTransactionUrls(const QString& urls);
    QString moneyFontChoice() const { return m_display.money_font; }
    void setMoneyFontChoice(const QString& choice);
    QFont moneyFont() const;
    bool hideAmounts() const { return m_display.hide_amounts; }
    void setHideAmounts(bool hide);
    bool amountsHidden() const { return !m_ready || m_display.hide_amounts; }
    QString activityGrouping() const { return m_display.activity_grouping; }
    void setActivityGrouping(const QString& grouping);
    QString activityDisplayDensity() const { return m_display.activity_display_density; }
    void setActivityDisplayDensity(const QString& density);

public Q_SLOTS: // NOLINT(readability-redundant-access-specifiers)
    void setCustomDataDirString(const QString &new_custom_datadir_string) {
        m_custom_datadir_string = new_custom_datadir_string;
    }

Q_SIGNALS:
    void settingsReadyChanged();
    void settingsPendingChanged();
    void proxySavePendingChanged();
    void settingsErrorChanged();
    void validationPendingChanged();
    void signerPathValidationChanged();
    void dataDirSelectionFinished(bool success, const QString& error);
    void dataDirDefaultsChanged();
    void shutdownFinished();
    void dbcacheSizeMiBChanged(int new_dbcache_size_mib);
    void listenChanged(bool new_listen);
    void maxMempoolSizeMBChanged(int new_max_mempool_size_mb);
    void natpmpChanged(bool new_natpmp);
    void pruneChanged(bool new_prune);
    void pruneSizeGBChanged(int new_prune_size_gb);
    void scriptThreadsChanged(int new_script_threads);
    void serverChanged(bool new_server);
    void customDataDirStringChanged(QString new_custom_datadir_string);
    void dataDirChanged(QString new_data_dir);
    void proxyEnabledChanged(bool enabled);
    void proxyAddressChanged(QString address);
    void torEnabledChanged(bool enabled);
    void torAddressChanged(QString address);
    void proxyDraftSaved(bool ok);
    void externalSignerPathChanged(QString path);
    void proxySettingsDirtyChanged();
    void walletSettingsDirtyChanged();
    void connectionSettingsDirtyChanged();
    void storageSettingsDirtyChanged();
    void developerSettingsDirtyChanged();
    void mempoolSettingsDirtyChanged();
    void restartRequiredChanged();
    void coreSettingStatusesChanged();
    void languageChanged();
    void availableLanguagesChanged();
    void displayUnitChanged(int new_display_unit);
    void thirdPartyTransactionUrlsChanged();
    void moneyFontChoiceChanged();
    void moneyFontChanged();
    void hideAmountsChanged();
    void amountsHiddenChanged();
    void activityGroupingChanged();
    void activityDisplayDensityChanged();

private:
    enum class Section { Connection = 1, Storage = 2, Developer = 4, Mempool = 8, Proxy = 16, Wallet = 32 };
    using Sections = QFlags<Section>;
    Sections dirtySections(const QmlCoreSettings::Values& values) const;
    Sections dirtySections() const { return dirtySections(m_core_settings.values()); }
    void emitDirtySignals(Sections before);

    RuntimeNodeSettings m_runtime;
    PreferencesStore& m_preferences;
    CoreSettingsModel m_core_settings;
    std::shared_ptr<std::atomic<OptionsQmlModel*>> m_alive;
    execution::AsyncTask m_signer_task;
    execution::AsyncTask m_datadir_task;
    void applyResult(RuntimeNodeSettings::Result& result);
    void updateCommittedState(const RuntimeNodeSettings::Result& result);
    void restoreCommittedState();
    bool runCommand(RuntimeNodeSettings::Command command, std::function<void(bool)> on_finished = {},
                    std::optional<QString> language = std::nullopt);
    void finishCommand(const QString& error, std::exception_ptr failure);
    void emitPreferenceChanges(const NetworkPreferences& previous, bool emit_amounts_hidden = true);
    void persistPreference(NetworkPreferences::Field field);
    void setPending(bool pending);
    void setError(const QString& error);
    bool m_ready{false};
    bool m_pending{false};
    bool m_proxy_save_pending{false};
    int m_pending_commands{0};
    quint64 m_command_revision{0};
    quint64 m_preference_revision{0};
    bool m_stopping{false};
    bool m_shutdown_drain_started{false};
    bool m_validation_pending{false};
    bool m_signer_validation_pending{false};
    QString m_error;
    QString m_default_data_dir;
    QString m_validated_data_dir;
    QString m_data_dir_validation_error;
    QString m_validated_signer_path;
    QString m_signer_validation_error;

    // Properties that are exposed to QML.
    int m_dbcache_size_mib{DEFAULT_KERNEL_CACHE / 1_MiB};
    const int m_min_dbcache_size_mib{MIN_DBCACHE_BYTES / 1_MiB};
    const int m_max_dbcache_size_mib{std::numeric_limits<int>::max()};
    int m_max_mempool_size_mb{DEFAULT_MAX_MEMPOOL_SIZE_MB};
    const int m_min_max_mempool_size_mb{
        static_cast<int>((DEFAULT_CLUSTER_SIZE_LIMIT_KVB * 1000 * 40 + 999999) / 1000000)
    };
    const int m_max_max_mempool_size_mb{
        sizeof(void*) <= 4 ? 500 : 99999
    };
    const int m_max_script_threads{MAX_SCRIPTCHECK_THREADS};
    const int m_min_script_threads{-GetNumCores()};
    int m_script_threads{DEFAULT_SCRIPTCHECK_THREADS};
    QString m_custom_datadir_string;
    QString m_dataDir;
    QString m_external_signer_path;
    QmlCoreSettings::Values m_initial_core_values;
    int m_initial_dbcache_size_mib{DEFAULT_KERNEL_CACHE / 1_MiB};
    int m_initial_max_mempool_size_mb{DEFAULT_MAX_MEMPOOL_SIZE_MB};
    int m_initial_script_threads{DEFAULT_SCRIPTCHECK_THREADS};
    QString m_initial_external_signer_path;
    QmlCoreSettings::Values m_last_committed_core_values;
    int m_last_committed_dbcache_size_mib{DEFAULT_KERNEL_CACHE / 1_MiB};
    int m_last_committed_max_mempool_size_mb{DEFAULT_MAX_MEMPOOL_SIZE_MB};
    int m_last_committed_script_threads{DEFAULT_SCRIPTCHECK_THREADS};
    QString m_last_committed_external_signer_path;
    QString m_last_committed_language;
    NetworkPreferences m_last_committed_display;
    QString m_language;
    QStringList m_available_languages;
    QHash<QString, int> m_translation_coverage;
    QString m_chain;
    NetworkPreferences m_display;
    QVariantMap m_core_setting_statuses;

    common::SettingsValue currentCoreSettingValue(const QString& name) const;
    bool canEditCoreSetting(const QString& name) const;
    bool writeCoreSettingOverride(const QString& name, const common::SettingsValue& value);
    void refreshCoreSettingStatuses();
    void buildAvailableLanguages();
    bool listLanguage(const QString& locale_tag);
};

#endif // BITCOIN_QML_MODELS_OPTIONS_MODEL_H
