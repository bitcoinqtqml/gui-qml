// Copyright (c) 2022-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/filepaths.h>
#include <qml/models/options_model.h>
#include <qml/localeinteger.h>

#include <common/args.h>
#include <common/settings.h>
#include <common/system.h>
#include <qml/bitcoinunits.h>
#include <qml/core_settings.h>
#include <qml/datadir.h>
#include <qml/guiconstants.h>
#include <univalue.h>

#include <algorithm>
#include <cassert>
#include <utility>

#include <QDebug>
#include <QEventLoop>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

namespace {
QString NormalizeCommandPath(const QString& path)
{
    return FilePaths::LocalFilePath(path.trimmed());
}

QString FirstCommandToken(const QString& command)
{
    static const QRegularExpression TOKEN_RE(QStringLiteral(R"re(^\s*(?:"([^"]+)"|'([^']+)'|(\S+)))re"));
    const auto match = TOKEN_RE.match(command);
    if (!match.hasMatch()) {
        return {};
    }
    for (int i = 1; i <= 3; ++i) {
        QString captured = match.captured(i);
        if (!captured.isEmpty()) {
            return captured;
        }
    }
    return {};
}

QString ExpandUserPath(const QString& path)
{
    if (path == QStringLiteral("~")) {
        return QDir::homePath();
    }
    if (path.startsWith(QStringLiteral("~/"))) {
        return QDir::homePath() + path.mid(1);
    }
    return path;
}

bool TokenLooksLikePath(const QString& token)
{
    return token.startsWith(QStringLiteral("/")) ||
           token.startsWith(QStringLiteral("./")) ||
           token.startsWith(QStringLiteral("../")) ||
           token.startsWith(QStringLiteral("~/")) ||
           token.contains(QLatin1Char('/')) ||
           token.contains(QLatin1Char('\\')) ||
           QDir::isAbsolutePath(token);
}

bool IsThirdPartyTransactionUrlSchemeAllowed(const QUrl& url)
{
    const QString scheme = url.scheme().toLower();
    return scheme == QStringLiteral("http") || scheme == QStringLiteral("https");
}

QVariantMap CoreSettingStatusesForNames(const QVariantMap& statuses, const QStringList& names)
{
    QVariantMap subset;
    for (const QString& name : names) {
        const auto it = statuses.constFind(name);
        if (it != statuses.constEnd()) {
            subset.insert(name, *it);
        }
    }
    return subset;
}
} // namespace

OptionsQmlModel::OptionsQmlModel(NodeSession& session, PreferencesStore& preferences, ArgsManager& args)
    : m_runtime{session, args, preferences.strand()},
      m_preferences{preferences},
      m_alive{std::make_shared<std::atomic<OptionsQmlModel*>>(this)},
      m_signer_task{preferences.strand(), execution::SingleFlightPolicy::CancelPrevious},
      m_datadir_task{preferences.strand(), execution::SingleFlightPolicy::RejectIfBusy}
{
    buildAvailableLanguages();
    resetDirtySnapshots();
    refreshCoreSettingStatuses();
    m_core_settings.setBeforeChangeHandler([this](CoreSettingsModel::ChangeOrigin) {
        m_core_change_dirty_snapshot = dirtySnapshot();
    });
    m_core_settings.setAfterChangeHandler([this](const QmlCoreSettings::Change& change, CoreSettingsModel::ChangeOrigin) {
        if (!m_applying_snapshot) applyRuntimeCoreChange(change, m_core_change_dirty_snapshot);
    });
    runCommand({});
}

OptionsQmlModel::~OptionsQmlModel()
{
    m_alive->store(nullptr, std::memory_order_release);
    m_stopping = true;
    m_signer_task.stop();
    m_datadir_task.stop();
}

void OptionsQmlModel::beginShutdown()
{
    if (m_stopping) return;
    m_stopping = true;
    m_signer_task.stop();
    m_datadir_task.stop();
    refreshCoreSettingStatuses();
    const bool posted = m_preferences.strand().post([alive = m_alive] {
        guithread::PostToGui([alive] {
            if (auto* self = alive->load(std::memory_order_acquire)) {
                Q_EMIT self->shutdownFinished();
            }
        });
    });
    if (!posted) {
        guithread::PostToGui([alive = m_alive] {
            if (auto* self = alive->load(std::memory_order_acquire)) {
                Q_EMIT self->shutdownFinished();
            }
        });
    }
}

void OptionsQmlModel::setError(const QString& error)
{
    if (m_error == error) return;
    m_error = error;
    Q_EMIT settingsErrorChanged();
}

void OptionsQmlModel::setPending(bool pending)
{
    if (m_pending == pending) return;
    m_pending = pending;
    refreshCoreSettingStatuses();
    Q_EMIT settingsPendingChanged();
}

void OptionsQmlModel::applySnapshot(RuntimeNodeSettings::Snapshot snapshot, std::optional<ApplicationPreferences> display)
{
    const bool initial = !m_ready;
    const DirtySnapshot before = dirtySnapshot();
    const bool dbcache_changed = m_dbcache_size_mib != snapshot.dbcache;
    const bool mempool_changed = m_max_mempool_size_mb != snapshot.mempool;
    const bool threads_changed = m_script_threads != snapshot.threads;
    const bool signer_changed = m_external_signer_path != snapshot.signer;
    const bool data_dir_changed = m_dataDir != snapshot.data_dir;
    const bool default_data_dir_changed = m_default_data_dir != snapshot.default_data_dir;
    const bool custom_data_dir_changed = m_custom_datadir_string != snapshot.custom_data_dir;
    const bool language_changed = m_language != snapshot.language;
    m_core_setting_statuses = std::move(snapshot.statuses);
    m_applying_snapshot = true;
    m_core_settings.clearTouchedSettings();
    const auto change = m_core_settings.applyPreviewValuesPreservingTouched(snapshot.core, {});
    m_applying_snapshot = false;
    m_dbcache_size_mib = snapshot.dbcache;
    m_max_mempool_size_mb = snapshot.mempool;
    m_script_threads = snapshot.threads;
    m_external_signer_path = std::move(snapshot.signer);
    m_dataDir = std::move(snapshot.data_dir);
    m_default_data_dir = std::move(snapshot.default_data_dir);
    m_custom_datadir_string = std::move(snapshot.custom_data_dir);
    m_language = std::move(snapshot.language);
    const bool languages_changed = listLanguage(m_language);
    m_chain = std::move(snapshot.chain);
    if (display) std::swap(m_display, *display);
    m_ready = true;
    if (initial) {
        resetDirtySnapshots();
        m_initial_core_values = snapshot.effective_core;
        m_initial_max_mempool_size_mb = snapshot.effective_mempool;
    }
    QmlCoreSettings::EmitCoreSettingSignals(*this, change);
    if (dbcache_changed) Q_EMIT dbcacheSizeMiBChanged(m_dbcache_size_mib);
    if (mempool_changed) Q_EMIT maxMempoolSizeMBChanged(m_max_mempool_size_mb);
    if (threads_changed) Q_EMIT scriptThreadsChanged(m_script_threads);
    if (signer_changed) Q_EMIT externalSignerPathChanged(m_external_signer_path);
    if (data_dir_changed) Q_EMIT dataDirChanged(m_dataDir);
    if (default_data_dir_changed) Q_EMIT dataDirDefaultsChanged();
    if (custom_data_dir_changed) Q_EMIT customDataDirStringChanged(m_custom_datadir_string);
    if (languages_changed) Q_EMIT availableLanguagesChanged();
    if (language_changed) Q_EMIT languageChanged();
    if (display) emitPreferenceChanges(*display);
    refreshCoreSettingStatuses();
    emitDirtySignals(before);
    if (initial) Q_EMIT settingsReadyChanged();
}

bool OptionsQmlModel::runCommand(RuntimeNodeSettings::Command command,
                                 std::function<void(bool)> on_finished,
                                 std::optional<QString> language)
{
    if (m_stopping) {
        if (on_finished) on_finished(false);
        return false;
    }
    if (m_pending_commands++ == 0) setError({});
    const quint64 revision = ++m_command_revision;
    const bool initial = !m_ready;
    setPending(true);
    // Both posts use the same FIFO. The second sees the completed Core
    // operation, so a failed language override never updates the GUI key.
    auto core = std::make_shared<RuntimeNodeSettings::Result>();
    auto on_finished_cb = std::make_shared<std::function<void(bool)>>(std::move(on_finished));
    const bool posted = m_runtime.post(std::move(command), [core](auto result) { *core = std::move(result); }) &&
        m_preferences.post([alive = m_alive, core, language, initial,
                            on_finished_cb, revision](QSettings& settings) mutable {
            std::optional<ApplicationPreferences> display;
            try {
                if (core->snapshot) {
                    auto& snapshot = *core->snapshot;
                    if (initial) display = ApplicationPreferences::Read(settings, snapshot.chain);
                    if (core->error.isEmpty() && language) core->error = ApplicationPreferences::SaveLanguage(settings, *language);
                    if (snapshot.language.isEmpty() && snapshot.allow_language_fallback) {
                        snapshot.language = ApplicationPreferences::ReadLanguage(settings, snapshot.chain);
                    }
                }
            } catch (...) {
                core->failure = std::current_exception();
            }
            guithread::PostToGui([alive, revision, core, display = std::move(display),
                                  on_finished_cb = std::move(on_finished_cb)]() mutable {
                auto* self = alive->load(std::memory_order_acquire);
                if (!self) return;
                if (!core->failure && core->snapshot && revision == self->m_command_revision) {
                    self->applySnapshot(std::move(*core->snapshot), std::move(display));
                }
                self->finishCommand(core->error, core->failure);
                if (*on_finished_cb) (*on_finished_cb)(!core->failure && core->error.isEmpty());
            });
        });
    if (!posted) {
        if (--m_pending_commands == 0) setPending(false);
        if (*on_finished_cb) (*on_finished_cb)(false);
    }
    return posted;
}

bool OptionsQmlModel::connectionSettingsDirty() const
{
    const QmlCoreSettings::Values& values = m_core_settings.values();
    return values.listen != m_initial_core_values.listen || values.server != m_initial_core_values.server;
}

bool OptionsQmlModel::storageSettingsDirty() const
{
    const QmlCoreSettings::Values& values = m_core_settings.values();
    if (values.prune != m_initial_core_values.prune) return true;
    return values.prune && (values.prune_size_gb != m_initial_core_values.prune_size_gb ||
                            values.prune_target_mib != m_initial_core_values.prune_target_mib);
}

bool OptionsQmlModel::developerSettingsDirty() const
{
    return m_dbcache_size_mib != m_initial_dbcache_size_mib ||
           m_script_threads != m_initial_script_threads;
}

bool OptionsQmlModel::restartRequired() const
{
    return connectionSettingsDirty() ||
           storageSettingsDirty() ||
           developerSettingsDirty() ||
           mempoolSettingsDirty() ||
           proxySettingsDirty() ||
           walletSettingsDirty();
}

QVariantMap OptionsQmlModel::coreSettingStatuses() const
{
    QVariantMap statuses = m_core_setting_statuses;
    if (!m_ready || m_stopping) {
        for (const auto& name : QmlCoreSettings::CoreSettingNames()) {
            auto status = statuses.value(name).toMap();
            status.insert(QStringLiteral("canEdit"), false);
            statuses.insert(name, status);
        }
    }
    return statuses;
}

QVariantMap OptionsQmlModel::coreSettingStatus(const QString& name) const
{
    return coreSettingStatuses().value(name).toMap();
}

void OptionsQmlModel::resetDirtySnapshots()
{
    m_initial_core_values = m_core_settings.values();
    m_initial_dbcache_size_mib = m_dbcache_size_mib;
    m_initial_max_mempool_size_mb = m_max_mempool_size_mb;
    m_initial_script_threads = m_script_threads;
    m_initial_external_signer_path = m_external_signer_path;
}

OptionsQmlModel::DirtySnapshot OptionsQmlModel::dirtySnapshot() const
{
    DirtySnapshot snapshot;
    snapshot.connection = connectionSettingsDirty();
    snapshot.storage = storageSettingsDirty();
    snapshot.developer = developerSettingsDirty();
    snapshot.mempool = mempoolSettingsDirty();
    snapshot.proxy = proxySettingsDirty();
    snapshot.wallet = walletSettingsDirty();
    snapshot.restart = restartRequired();
    return snapshot;
}

void OptionsQmlModel::emitDirtySignals(const DirtySnapshot& before)
{
    if (connectionSettingsDirty() != before.connection) Q_EMIT connectionSettingsDirtyChanged();
    if (storageSettingsDirty() != before.storage) Q_EMIT storageSettingsDirtyChanged();
    if (developerSettingsDirty() != before.developer) Q_EMIT developerSettingsDirtyChanged();
    if (mempoolSettingsDirty() != before.mempool) Q_EMIT mempoolSettingsDirtyChanged();
    if (proxySettingsDirty() != before.proxy) Q_EMIT proxySettingsDirtyChanged();
    if (walletSettingsDirty() != before.wallet) Q_EMIT walletSettingsDirtyChanged();
    if (restartRequired() != before.restart) Q_EMIT restartRequiredChanged();
}

void OptionsQmlModel::applyRuntimeCoreChange(const QmlCoreSettings::Change& change, const DirtySnapshot& before)
{
    if (!change.accepted || !QmlCoreSettings::ValuesChanged(change)) return;
    runCommand(RuntimeNodeSettings::SaveCore(change.setting_name, change.after));
    QmlCoreSettings::EmitCoreSettingSignals(*this, change);
    emitDirtySignals(before);
}

common::SettingsValue OptionsQmlModel::currentCoreSettingValue(const QString& name) const
{
    if (QmlCoreSettings::OnboardingCoreSettingNames().contains(name)) return m_core_settings.settingValue(name);
    if (name == QStringLiteral("dbcache")) return m_dbcache_size_mib;
    if (name == QStringLiteral("par")) return m_script_threads;
    if (name == QStringLiteral("maxmempool")) return m_max_mempool_size_mb;
    if (name == QStringLiteral("signer")) return common::SettingsValue{m_external_signer_path.toStdString()};
    if (name == QStringLiteral("lang")) return common::SettingsValue{m_language.toStdString()};
    return {};
}

bool OptionsQmlModel::canEditCoreSetting(const QString& name) const
{
    if (!m_ready || m_stopping || m_validation_pending) return false;
    return coreSettingStatus(name).value(QStringLiteral("canEdit"), false).toBool();
}

bool OptionsQmlModel::writeCoreSettingOverride(const QString& name, const common::SettingsValue& value)
{
    if (!canEditCoreSetting(name)) return false;
    runCommand(RuntimeNodeSettings::SaveOverride(name, value));
    return true;
}

void OptionsQmlModel::refreshCoreSettingStatuses()
{
    m_core_settings.setStatuses(CoreSettingStatusesForNames(coreSettingStatuses(), QmlCoreSettings::OnboardingCoreSettingNames()));
    Q_EMIT coreSettingStatusesChanged();
}

void OptionsQmlModel::setDbcacheSizeMiB(int new_dbcache_size_mib)
{
    if (!canEditCoreSetting(QStringLiteral("dbcache"))) return;
    if (new_dbcache_size_mib < minDbcacheSizeMiB() || new_dbcache_size_mib > maxDbcacheSizeMiB()) return;
    if (new_dbcache_size_mib != m_dbcache_size_mib) {
        const DirtySnapshot before = dirtySnapshot();
        m_dbcache_size_mib = new_dbcache_size_mib;
        writeCoreSettingOverride(QStringLiteral("dbcache"), currentCoreSettingValue(QStringLiteral("dbcache")));
        Q_EMIT dbcacheSizeMiBChanged(new_dbcache_size_mib);
        emitDirtySignals(before);
    }
}

QString OptionsQmlModel::commitDbcacheSizeMiB(const QString& text, const QString& locale_name)
{
    if (!canEditCoreSetting(QStringLiteral("dbcache"))) return tr("This setting is set by the command line.");
    const auto value = ParseLocalizedInteger(text, locale_name, minDbcacheSizeMiB(), maxDbcacheSizeMiB());
    if (!value) return tr("Enter a whole number of at least %1 MiB.").arg(minDbcacheSizeMiB());
    setDbcacheSizeMiB(*value);
    return {};
}

void OptionsQmlModel::setListen(bool new_listen)
{
    m_core_settings.changeListen(new_listen);
}

void OptionsQmlModel::setMaxMempoolSizeMB(int new_max_mempool_size_mb)
{
    if (!canEditCoreSetting(QStringLiteral("maxmempool"))) return;
    if (new_max_mempool_size_mb < minMaxMempoolSizeMB() || new_max_mempool_size_mb > maxMaxMempoolSizeMB()) return;
    if (new_max_mempool_size_mb != m_max_mempool_size_mb) {
        const DirtySnapshot before = dirtySnapshot();
        m_max_mempool_size_mb = new_max_mempool_size_mb;
        writeCoreSettingOverride(QStringLiteral("maxmempool"), currentCoreSettingValue(QStringLiteral("maxmempool")));
        Q_EMIT maxMempoolSizeMBChanged(new_max_mempool_size_mb);
        emitDirtySignals(before);
    }
}

QString OptionsQmlModel::commitMaxMempoolSizeMB(const QString& text, const QString& locale_name)
{
    if (!canEditCoreSetting(QStringLiteral("maxmempool"))) return tr("This setting is set by the command line.");
    const auto value = ParseLocalizedInteger(text, locale_name, minMaxMempoolSizeMB(), maxMaxMempoolSizeMB());
    if (!value) return tr("Enter a whole number between %1 and %2 MB.").arg(minMaxMempoolSizeMB()).arg(maxMaxMempoolSizeMB());
    setMaxMempoolSizeMB(*value);
    return {};
}

void OptionsQmlModel::setNatpmp(bool new_natpmp)
{
    m_core_settings.changeNatpmp(new_natpmp);
}

void OptionsQmlModel::setPrune(bool new_prune)
{
    m_core_settings.changePrune(new_prune);
}

void OptionsQmlModel::setPruneSizeGB(int new_prune_size_gb)
{
    m_core_settings.changePruneSizeGB(new_prune_size_gb);
}

QString OptionsQmlModel::commitPruneSizeGB(const QString& text, const QString& locale_name)
{
    return m_core_settings.commitPruneSizeGB(text, locale_name);
}

void OptionsQmlModel::setScriptThreads(int new_script_threads)
{
    if (!canEditCoreSetting(QStringLiteral("par"))) return;
    if (new_script_threads < minScriptThreads() || new_script_threads > maxScriptThreads()) return;
    if (new_script_threads != m_script_threads) {
        const DirtySnapshot before = dirtySnapshot();
        m_script_threads = new_script_threads;
        writeCoreSettingOverride(QStringLiteral("par"), currentCoreSettingValue(QStringLiteral("par")));
        Q_EMIT scriptThreadsChanged(new_script_threads);
        emitDirtySignals(before);
    }
}

QString OptionsQmlModel::commitScriptThreads(const QString& text, const QString& locale_name)
{
    if (!canEditCoreSetting(QStringLiteral("par"))) return tr("This setting is set by the command line.");
    const auto value = ParseLocalizedInteger(text, locale_name, minScriptThreads(), maxScriptThreads());
    if (!value) return tr("Enter a whole number between %1 and %2 threads.").arg(minScriptThreads()).arg(maxScriptThreads());
    setScriptThreads(*value);
    return {};
}

void OptionsQmlModel::setServer(bool new_server)
{
    m_core_settings.changeServer(new_server);
}

void OptionsQmlModel::setProxyEnabled(bool enabled)
{
    m_core_settings.changeProxyEnabled(enabled);
}

void OptionsQmlModel::setProxyAddress(const QString& address)
{
    commitProxyLocation(address);
}

void OptionsQmlModel::setTorEnabled(bool enabled)
{
    m_core_settings.changeTorEnabled(enabled);
}

void OptionsQmlModel::setTorAddress(const QString& address)
{
    commitTorLocation(address);
}

QString OptionsQmlModel::validateProxyLocation(const QString& location) const
{
    return m_core_settings.validateProxyLocation(location);
}

bool OptionsQmlModel::commitProxyLocation(const QString& location)
{
    const QmlCoreSettings::Change change = m_core_settings.changeProxyLocation(location);
    return change.accepted;
}

bool OptionsQmlModel::commitTorLocation(const QString& location)
{
    const QmlCoreSettings::Change change = m_core_settings.changeTorLocation(location);
    return change.accepted;
}

bool OptionsQmlModel::commitProxyDraft(bool proxy_enabled, const QString& proxy_address,
                                       bool tor_enabled, const QString& tor_address)
{
    if (!m_ready || m_stopping || m_validation_pending) return false;
    const QString trimmed_proxy = proxy_address.trimmed();
    const QString trimmed_tor = tor_address.trimmed();
    if (proxy_enabled && !QmlCoreSettings::ProxyValidationError(trimmed_proxy).isEmpty()) return false;
    if (tor_enabled && !QmlCoreSettings::ProxyValidationError(trimmed_tor).isEmpty()) return false;

    const bool can_edit_proxy = canEditCoreSetting(QStringLiteral("proxy"));
    const bool can_edit_tor = canEditCoreSetting(QStringLiteral("onion"));
    if (!can_edit_proxy && !can_edit_tor) return false;

    std::optional<RuntimeNodeSettings::Proxy> proxy, onion;
    if (can_edit_proxy) proxy = RuntimeNodeSettings::Proxy{proxy_enabled, trimmed_proxy};
    if (can_edit_tor) onion = RuntimeNodeSettings::Proxy{tor_enabled, trimmed_tor};
    return runCommand(RuntimeNodeSettings::SaveProxies(proxy, onion), [this](bool ok) {
        Q_EMIT proxyDraftSaved(ok);
    });
}

QString OptionsQmlModel::defaultProxyAddress() const
{
    return m_core_settings.defaultProxyAddress();
}

namespace {
QString SignerPathError(const QString& normalized_path)
{
    if (normalized_path.isEmpty()) return {};
    // Core splits the signer command at every space or tab and does not
    // handle quotes, so an executable whose path contains one never starts.
    static const QRegularExpression SPACE_RE(QStringLiteral(R"(\s)"));
    const QString token = FirstCommandToken(normalized_path);
    if (token.contains(SPACE_RE) ||
        (normalized_path.contains(SPACE_RE) && QFileInfo(ExpandUserPath(normalized_path)).isFile())) {
        //: Error under the external signer path field. Bitcoin Core cannot run a signer from a path that contains spaces.
        return OptionsQmlModel::tr("The signer path can't contain spaces. Move the signer to a folder whose path has no spaces.");
    }
    if (token.isEmpty() || !TokenLooksLikePath(token)) return {};
    const QFileInfo info(ExpandUserPath(token));
    if (!info.exists()) return OptionsQmlModel::tr("The configured signer path does not exist.");
    if (!info.isFile()) return OptionsQmlModel::tr("The configured signer path is not a file.");
    if (!info.isExecutable()) return OptionsQmlModel::tr("The configured signer path is not executable.");
    return {};
}

} // namespace

void OptionsQmlModel::setExternalSignerPath(const QString& path)
{
    if (!canEditCoreSetting(QStringLiteral("signer"))) return;
    const QString normalized_path = NormalizeCommandPath(path);
    if (normalized_path == m_external_signer_path) return;
    const auto before = dirtySnapshot();
    m_external_signer_path = normalized_path;
    Q_EMIT externalSignerPathChanged(m_external_signer_path);
    emitDirtySignals(before);
    const common::SettingsValue value = normalized_path.isEmpty()
        ? common::SettingsValue{} : common::SettingsValue{normalized_path.toStdString()};
    runCommand(RuntimeNodeSettings::SaveOverride(QStringLiteral("signer"), value,
        [normalized_path] { return SignerPathError(normalized_path); }));
}

QString OptionsQmlModel::normalizeSignerPath(const QString& path)
{
    return NormalizeCommandPath(path);
}

QString OptionsQmlModel::externalSignerPathValidationError(const QString& path) const
{
    return NormalizeCommandPath(path) == m_validated_signer_path ? m_signer_validation_error : QString{};
}

void OptionsQmlModel::requestExternalSignerPathValidation(const QString& path)
{
    if (m_stopping) return;
    const QString normalized = NormalizeCommandPath(path);
    m_requested_signer_path = normalized;
    m_signer_validation_pending = true;
    m_signer_validation_error.clear();
    Q_EMIT signerPathValidationChanged();
    const bool accepted = m_signer_task.run(
        [normalized] { return SignerPathError(normalized); },
        [this, normalized](const QString& error) {
            m_validated_signer_path = normalized;
            m_signer_validation_error = error;
            m_signer_validation_pending = false;
            Q_EMIT signerPathValidationChanged();
        },
        [this](std::exception_ptr) {
            m_signer_validation_error = tr("Unable to validate the signer path.");
            m_signer_validation_pending = false;
            Q_EMIT signerPathValidationChanged();
        });
    if (!accepted) {
        m_signer_validation_pending = false;
        Q_EMIT signerPathValidationChanged();
    }
}

QUrl OptionsQmlModel::externalSignerPathFolder(const QString& path) const
{
    // Start the file dialog next to the current signer executable, or in the
    // home folder rather than wherever the app happened to be started from.
    const QString token = FirstCommandToken(NormalizeCommandPath(path));
    if (!token.isEmpty() && TokenLooksLikePath(token)) {
        const QDir folder = QFileInfo(ExpandUserPath(token)).absoluteDir();
        if (folder.exists()) return QUrl::fromLocalFile(folder.absolutePath());
    }
    return QUrl::fromLocalFile(QDir::homePath());
}

QString OptionsQmlModel::getDefaultDataDirString()
{
    return m_default_data_dir;
}


QUrl OptionsQmlModel::getDefaultDataDirectory()
{
    QString path = getDefaultDataDirString();
    return QUrl::fromLocalFile(path);
}

bool OptionsQmlModel::setCustomDataDirArgs(QString path)
{
    return selectCustomDataDir(path);
}

QString OptionsQmlModel::getCustomDataDirString()
{
#ifdef __ANDROID__
    m_custom_datadir_string = m_custom_datadir_string.replace("content://com.android.externalstorage.documents/tree/primary%3A", "/storage/self/primary/");
#endif // __ANDROID__
    return m_custom_datadir_string;
}

QString OptionsQmlModel::validateCustomDataDir(const QString& path) const
{
    return QmlDataDir::NormalizeLocalPath(path) == m_validated_data_dir ? m_data_dir_validation_error : QString{};
}

bool OptionsQmlModel::selectCustomDataDir(const QString& path)
{
    if (!m_ready || m_stopping || m_pending || m_validation_pending) return false;
    const QString local_path = QmlDataDir::NormalizeLocalPath(path);
    m_validation_pending = true;
    Q_EMIT validationPendingChanged();
    setError({});
    const bool accepted = m_datadir_task.run(
        [local_path] {
            QString error;
            if (!QmlDataDir::PersistGuiDataDirSelection(local_path, &error)) return error;
            return QString{};
        },
        [this, local_path](const QString& error) {
            m_validated_data_dir = local_path;
            m_data_dir_validation_error = error;
            if (error.isEmpty()) {
                m_custom_datadir_string = local_path;
                Q_EMIT customDataDirStringChanged(local_path);
                setDataDir(local_path);
            }
            setError(error);
            m_validation_pending = false;
            Q_EMIT validationPendingChanged();
            Q_EMIT dataDirSelectionFinished(error.isEmpty(), error);
        },
        [this](std::exception_ptr) {
            const QString error = tr("Unable to select the data directory.");
            setError(error);
            m_validation_pending = false;
            Q_EMIT validationPendingChanged();
            Q_EMIT dataDirSelectionFinished(false, error);
        });
    if (!accepted) {
        m_validation_pending = false;
        Q_EMIT validationPendingChanged();
        return false;
    }
    return true;
}

void OptionsQmlModel::useDefaultDataDir()
{
    if (!m_ready || m_stopping || m_pending || m_validation_pending) return;
    m_validation_pending = true;
    Q_EMIT validationPendingChanged();
    const bool accepted = m_datadir_task.run(
        [] {
            QString error;
            if (!QmlDataDir::PersistDefaultDataDirSelection(&error)) return error;
            return QString{};
        },
        [this](const QString& error) {
            if (error.isEmpty()) {
                m_custom_datadir_string.clear();
                Q_EMIT customDataDirStringChanged({});
                setDataDir(m_default_data_dir);
            }
            setError(error);
            m_validation_pending = false;
            Q_EMIT validationPendingChanged();
            Q_EMIT dataDirSelectionFinished(error.isEmpty(), error);
        },
        [this](std::exception_ptr) {
            const QString error = tr("Unable to select the data directory.");
            setError(error);
            m_validation_pending = false;
            Q_EMIT validationPendingChanged();
            Q_EMIT dataDirSelectionFinished(false, error);
        });
    if (!accepted) {
        m_validation_pending = false;
        Q_EMIT validationPendingChanged();
    }
}

void OptionsQmlModel::setDataDir(QString new_data_dir)
{
    const QString normalized = QmlDataDir::NormalizeLocalPath(new_data_dir);
    const QString effective = normalized.isEmpty() ? getDefaultDataDirString() : normalized;
    if (effective == m_dataDir) return;
    m_dataDir = effective;
    Q_EMIT dataDirChanged(m_dataDir);
}

void OptionsQmlModel::buildAvailableLanguages()
{
    m_available_languages.clear();
    m_available_languages << "";  // empty = system default

    // Core's bitcoin_<tag>.qm only covers the Widgets GUI, so list the
    // languages that have an app translation.
    const QString prefix{QStringLiteral("bitcoin_qml_")};
    const QStringList files = QDir(QStringLiteral(":/translations")).entryList({prefix + "*.qm"}, QDir::Files);
    QStringList tags;
    for (const QString& file : files) {
        tags << file.mid(prefix.size()).chopped(3);
    }
    // The interface is written in English, so English needs no app catalog.
    if (!tags.contains(QStringLiteral("en"))) tags << QStringLiteral("en");
    tags.sort(Qt::CaseInsensitive);
    m_available_languages << tags;

    QFile coverage_file(QStringLiteral(":/translations/translation_coverage.json"));
    if (coverage_file.open(QIODevice::ReadOnly)) {
        const QJsonObject coverage = QJsonDocument::fromJson(coverage_file.readAll()).object();
        for (auto it = coverage.constBegin(); it != coverage.constEnd(); ++it) {
            m_translation_coverage.insert(it.key(), it.value().toInt());
        }
    }
}

// Keeps a saved language without an app translation, such as one only the
// Widgets GUI ships, selectable for the rest of the session.
bool OptionsQmlModel::listLanguage(const QString& locale_tag)
{
    if (locale_tag.isEmpty() || m_available_languages.contains(locale_tag)) return false;
    QStringList tags = m_available_languages.mid(1);
    tags << locale_tag;
    tags.sort(Qt::CaseInsensitive);
    m_available_languages = QStringList{QString{}} + tags;
    return true;
}

QString OptionsQmlModel::languageCoverageNote(const QString& locale_tag) const
{
    // Leaves room for text kept in English on purpose, like RPC console output.
    constexpr int FULL_TRANSLATION_PERCENT{90};
    if (locale_tag.isEmpty()) return {};
    // Falls back like QTranslator::load(), which loads the es catalog for es_ES.
    QString tag{locale_tag};
    while (!m_translation_coverage.contains(tag) && tag != QStringLiteral("en")) {
        const qsizetype cut{std::max(tag.lastIndexOf('_'), tag.lastIndexOf('.'))};
        if (cut < 0) break;
        tag.truncate(cut);
    }
    if (tag == QStringLiteral("en")) return {};
    const int percent = m_translation_coverage.value(tag, 0);
    if (percent >= FULL_TRANSLATION_PERCENT) return {};
    //: Shown under a language in the language picker. %1 is the share of translated text.
    return tr("Partially translated (%1%)").arg(percent);
}

void OptionsQmlModel::finishCommand(const QString& error, std::exception_ptr failure)
{
    if (failure) {
        try { std::rethrow_exception(failure); }
        catch (const std::exception& e) { setError(QString::fromUtf8(e.what())); }
        catch (...) { setError(tr("Unable to load or save settings.")); }
    } else if (!error.isEmpty()) {
        setError(error);
    }
    if (--m_pending_commands == 0) setPending(false);
}

void OptionsQmlModel::emitPreferenceChanges(const ApplicationPreferences& previous)
{
    if (previous.display_unit != m_display.display_unit) Q_EMIT displayUnitChanged(m_display.display_unit);
    if (previous.transaction_urls != m_display.transaction_urls) Q_EMIT thirdPartyTransactionUrlsChanged();
    if (previous.hide_amounts != m_display.hide_amounts) Q_EMIT hideAmountsChanged();
    if (previous.money_font != m_display.money_font) {
        Q_EMIT moneyFontChoiceChanged();
        Q_EMIT moneyFontChanged();
    }
}

void OptionsQmlModel::persistPreference(ApplicationPreferences::Field field)
{
    if (!m_ready || m_stopping || m_validation_pending) return;
    if (m_pending_commands++ == 0) setError({});
    // A display edit must not invalidate an in-flight node rollback or vice versa.
    const quint64 revision = ++m_preference_revision;
    setPending(true);
    const bool posted = m_preferences.post([alive = m_alive, requested = m_display, field, chain = m_chain, revision](QSettings& settings) {
        std::optional<ApplicationPreferences> saved;
        QString error;
        std::exception_ptr failure;
        try {
            error = requested.save(settings, field);
            saved = ApplicationPreferences::Read(settings, chain);
        } catch (...) {
            failure = std::current_exception();
        }
        guithread::PostToGui([alive, revision, saved = std::move(saved), error, failure]() mutable {
            auto* self = alive->load(std::memory_order_acquire);
            if (!self) return;
            if (saved && revision == self->m_preference_revision) {
                std::swap(self->m_display, *saved);
                self->emitPreferenceChanges(*saved);
            }
            self->finishCommand(error, failure);
        });
    });
    if (!posted && --m_pending_commands == 0) setPending(false);
}

void OptionsQmlModel::setLanguage(const QString& new_language)
{
    if (!canEditCoreSetting(QStringLiteral("lang")) || new_language == m_language) return;
    m_language = new_language;
    Q_EMIT languageChanged();
    runCommand(RuntimeNodeSettings::SaveOverride(QStringLiteral("lang"), common::SettingsValue{new_language.toStdString()}),
               {}, new_language);
}

QString OptionsQmlModel::languageSummary() const
{
    return languageLabel(m_language);
}

QString OptionsQmlModel::languageLabel(const QString& locale_tag) const
{
    if (locale_tag.isEmpty()) {
        return QObject::tr("System default");
    }
    QLocale locale(locale_tag);
    QString native = locale.nativeLanguageName();
    if (native.isEmpty()) {
        return locale_tag;
    }
    // Capitalize first letter of native name.
    native[0] = native[0].toUpper();
    QString english = QLocale::languageToString(locale.language());
    // Append territory disambiguation when the tag includes a territory code.
    if (locale_tag.contains('_')) {
        QString native_territory = locale.nativeTerritoryName();
        if (!native_territory.isEmpty()) {
            native += QStringLiteral(" (%1)").arg(native_territory);
        }
        english += QStringLiteral(" (%1)").arg(QLocale::territoryToString(locale.territory()));
    }
    return QStringLiteral("%1 \u2014 %2").arg(native, english);
}

void OptionsQmlModel::setDisplayUnit(int new_display_unit)
{
    new_display_unit = ApplicationPreferences::NormalizeDisplayUnit(new_display_unit);
    if (!m_ready || m_stopping || m_validation_pending || new_display_unit == m_display.display_unit) return;
    m_display.display_unit = new_display_unit;
    Q_EMIT displayUnitChanged(m_display.display_unit);
    persistPreference(ApplicationPreferences::Field::DisplayUnit);
}

void OptionsQmlModel::setThirdPartyTransactionUrls(const QString& urls)
{
    if (!m_ready || m_stopping || m_validation_pending || urls == m_display.transaction_urls) return;
    m_display.transaction_urls = urls;
    Q_EMIT thirdPartyTransactionUrlsChanged();
    persistPreference(ApplicationPreferences::Field::TransactionUrls);
}

QVariantList OptionsQmlModel::thirdPartyTransactionLinks(const QString& txid) const
{
    QVariantList links;
    const QStringList urls = m_display.transaction_urls.split(QLatin1Char('|'), Qt::SkipEmptyParts);
    for (QString url : urls) {
        url = url.trimmed();
        if (!url.contains(QStringLiteral("%s"))) continue;
        const QUrl parsed{url, QUrl::StrictMode};
        if (!IsThirdPartyTransactionUrlSchemeAllowed(parsed)) continue;
        const QString host = parsed.host();
        if (host.isEmpty()) continue;
        QVariantMap link;
        link.insert(QStringLiteral("host"), host);
        link.insert(QStringLiteral("url"), url.replace(QStringLiteral("%s"), txid));
        links.push_back(link);
    }
    return links;
}

void OptionsQmlModel::setMoneyFontChoice(const QString& choice)
{
    const QString normalized = ApplicationPreferences::NormalizeMoneyFont(choice);
    if (!m_ready || m_stopping || m_validation_pending || normalized == m_display.money_font) return;
    m_display.money_font = normalized;
    Q_EMIT moneyFontChoiceChanged();
    Q_EMIT moneyFontChanged();
    persistPreference(ApplicationPreferences::Field::MoneyFont);
}

void OptionsQmlModel::setHideAmounts(bool hide)
{
    if (!m_ready || m_stopping || m_validation_pending || hide == m_display.hide_amounts) return;
    m_display.hide_amounts = hide;
    Q_EMIT hideAmountsChanged();
    persistPreference(ApplicationPreferences::Field::HideAmounts);
}

QFont OptionsQmlModel::moneyFont() const
{
    if (m_display.useSystemFont()) {
        return QFontDatabase::systemFont(QFontDatabase::FixedFont);
    }
    QFont font{QStringLiteral("Roboto Mono")};
    font.setStyleName(QStringLiteral("Regular"));
    return font;
}

QString OptionsQmlModel::displayUnitLabel() const
{
    return QmlBitcoinUnits::label(QmlBitcoinUnits::fromDisplayUnit(m_display.display_unit));
}

QString OptionsQmlModel::displayUnitLabelForAmount(qint64 satoshi) const
{
    return QmlBitcoinUnits::displayLabel(QmlBitcoinUnits::fromDisplayUnit(m_display.display_unit), satoshi);
}
