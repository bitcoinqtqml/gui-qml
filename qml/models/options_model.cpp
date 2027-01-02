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
} // namespace

OptionsQmlModel::OptionsQmlModel(NodeSession& session, PreferencesStore& preferences, ArgsManager& args)
    : m_runtime{session, args, preferences},
      m_preferences{preferences},
      m_alive{std::make_shared<std::atomic<OptionsQmlModel*>>(this)},
      m_signer_task{preferences.strand(), execution::SingleFlightPolicy::CancelPrevious},
      m_datadir_task{preferences.strand(), execution::SingleFlightPolicy::RejectIfBusy}
{
    buildAvailableLanguages();
    m_initial_core_values = m_core_settings.values();
    m_last_committed_core_values = m_initial_core_values;
    refreshCoreSettingStatuses();
    m_core_settings.setAfterChangeHandler([this](const QmlCoreSettings::Change& change, CoreSettingsModel::ChangeOrigin origin) {
        if (origin == CoreSettingsModel::ChangeOrigin::Preview || !QmlCoreSettings::ValuesChanged(change)) return;
        const auto before = dirtySections(change.before);
        if (!runCommand(RuntimeNodeSettings::SaveCore(change.setting_name, change.after))) {
            m_core_settings.clearTouchedSettings();
            m_core_settings.applyPreviewValuesPreservingTouched(change.before, m_core_settings.statuses());
            return;
        }
        QmlCoreSettings::EmitCoreSettingSignals(*this, change);
        emitDirtySignals(before);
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

void OptionsQmlModel::closeAdmission()
{
    if (m_stopping) return;
    m_stopping = true;
    if (m_proxy_save_pending) {
        m_proxy_save_pending = false;
        Q_EMIT proxySavePendingChanged();
    }
    m_signer_task.stop();
    m_datadir_task.stop();
    refreshCoreSettingStatuses();
}

void OptionsQmlModel::beginShutdown()
{
    closeAdmission();
    if (m_shutdown_drain_started) return;
    m_shutdown_drain_started = true;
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

void OptionsQmlModel::applyResult(RuntimeNodeSettings::Result& result)
{
    const bool initial = !m_ready;
    const bool was_amounts_hidden = amountsHidden();
    const auto before = dirtySections();
    const bool dbcache_changed = m_dbcache_size_mib != result.dbcache;
    const bool mempool_changed = m_max_mempool_size_mb != result.mempool;
    const bool threads_changed = m_script_threads != result.threads;
    const bool signer_changed = m_external_signer_path != result.signer;
    const bool data_dir_changed = m_dataDir != result.data_dir;
    const bool default_data_dir_changed = m_default_data_dir != result.default_data_dir;
    const bool custom_data_dir_changed = m_custom_datadir_string != result.custom_data_dir;
    const bool language_changed = m_language != result.language;
    if (initial) {
        updateCommittedState(result);
    }
    m_core_setting_statuses = std::move(result.statuses);
    m_core_settings.clearTouchedSettings();
    const auto change = m_core_settings.applyPreviewValuesPreservingTouched(result.core, {});
    m_dbcache_size_mib = result.dbcache;
    m_max_mempool_size_mb = result.mempool;
    m_script_threads = result.threads;
    m_external_signer_path = std::move(result.signer);
    m_dataDir = std::move(result.data_dir);
    m_default_data_dir = std::move(result.default_data_dir);
    m_custom_datadir_string = std::move(result.custom_data_dir);
    m_language = std::move(result.language);
    const bool languages_changed = listLanguage(m_language);
    m_chain = std::move(result.chain);
    if (result.display) {
        std::swap(m_display, *result.display);
    }
    m_ready = true;
    if (initial) {
        // Restart warnings compare edits to the running node, including
        // startup adjustments that can differ from saved overrides.
        m_initial_dbcache_size_mib = m_dbcache_size_mib;
        m_initial_script_threads = m_script_threads;
        m_initial_external_signer_path = m_external_signer_path;
        m_initial_core_values = result.effective_core;
        m_initial_max_mempool_size_mb = result.effective_mempool;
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
    if (result.display) emitPreferenceChanges(*result.display, /*emit_amounts_hidden=*/false);
    refreshCoreSettingStatuses();
    emitDirtySignals(before);
    if (initial) Q_EMIT settingsReadyChanged();
    if (amountsHidden() != was_amounts_hidden) Q_EMIT amountsHiddenChanged();
}

void OptionsQmlModel::updateCommittedState(const RuntimeNodeSettings::Result& result)
{
    m_last_committed_core_values = result.core;
    m_last_committed_dbcache_size_mib = result.dbcache;
    m_last_committed_max_mempool_size_mb = result.mempool;
    m_last_committed_script_threads = result.threads;
    m_last_committed_external_signer_path = result.signer;
    m_last_committed_language = result.language;
    if (result.display) {
        m_last_committed_display = *result.display;
    }
}

void OptionsQmlModel::restoreCommittedState()
{
    const auto before = dirtySections();
    const bool dbcache_changed = m_dbcache_size_mib != m_last_committed_dbcache_size_mib;
    const bool mempool_changed = m_max_mempool_size_mb != m_last_committed_max_mempool_size_mb;
    const bool threads_changed = m_script_threads != m_last_committed_script_threads;
    const bool signer_changed = m_external_signer_path != m_last_committed_external_signer_path;
    const bool language_changed = m_language != m_last_committed_language;
    m_core_settings.clearTouchedSettings();
    const auto change = m_core_settings.applyPreviewValuesPreservingTouched(m_last_committed_core_values, m_core_settings.statuses());
    m_dbcache_size_mib = m_last_committed_dbcache_size_mib;
    m_max_mempool_size_mb = m_last_committed_max_mempool_size_mb;
    m_script_threads = m_last_committed_script_threads;
    m_external_signer_path = m_last_committed_external_signer_path;
    m_language = m_last_committed_language;
    QmlCoreSettings::EmitCoreSettingSignals(*this, change);
    if (dbcache_changed) Q_EMIT dbcacheSizeMiBChanged(m_dbcache_size_mib);
    if (mempool_changed) Q_EMIT maxMempoolSizeMBChanged(m_max_mempool_size_mb);
    if (threads_changed) Q_EMIT scriptThreadsChanged(m_script_threads);
    if (signer_changed) Q_EMIT externalSignerPathChanged(m_external_signer_path);
    if (language_changed) Q_EMIT languageChanged();
    emitDirtySignals(before);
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
    const bool posted = m_runtime.post(std::move(command), initial, std::move(language),
        [alive = m_alive, revision, on_finished](RuntimeNodeSettings::Result result) {
            auto* self = alive->load(std::memory_order_acquire);
            if (!self) return;
            // Ordered writes run FIFO on PreferencesStore's strand: advance the
            // committed baseline for every successful command even if a newer
            // optimistic edit is already in flight.
            if (!result.failure && result.error.isEmpty()) {
                self->updateCommittedState(result);
            }
            if (revision == self->m_command_revision) {
                if (!result.failure) {
                    self->applyResult(result);
                } else {
                    self->restoreCommittedState();
                }
            }
            self->finishCommand(result.error, result.failure);
            if (on_finished) on_finished(!result.failure && result.error.isEmpty());
        });
    if (!posted) {
        if (--m_pending_commands == 0) setPending(false);
        if (on_finished) on_finished(false);
    }
    return posted;
}

OptionsQmlModel::Sections OptionsQmlModel::dirtySections(const QmlCoreSettings::Values& values) const
{
    const auto& initial = m_initial_core_values;
    Sections dirty;
    dirty.setFlag(Section::Connection, values.listen != initial.listen || values.server != initial.server);
    dirty.setFlag(Section::Storage, values.prune != initial.prune ||
        (values.prune && (values.prune_size_gb != initial.prune_size_gb || values.prune_target_mib != initial.prune_target_mib)));
    dirty.setFlag(Section::Proxy, values.proxy_enabled != initial.proxy_enabled ||
        (values.proxy_enabled && values.proxy_address != initial.proxy_address) ||
        values.tor_enabled != initial.tor_enabled || (values.tor_enabled && values.tor_address != initial.tor_address));
    dirty.setFlag(Section::Developer, m_dbcache_size_mib != m_initial_dbcache_size_mib || m_script_threads != m_initial_script_threads);
    dirty.setFlag(Section::Mempool, m_max_mempool_size_mb != m_initial_max_mempool_size_mb);
    dirty.setFlag(Section::Wallet, m_external_signer_path != m_initial_external_signer_path);
    return dirty;
}

void OptionsQmlModel::emitDirtySignals(Sections before)
{
    const auto after = dirtySections();
    const auto changed = before ^ after;
    if (changed.testFlag(Section::Connection)) Q_EMIT connectionSettingsDirtyChanged();
    if (changed.testFlag(Section::Storage)) Q_EMIT storageSettingsDirtyChanged();
    if (changed.testFlag(Section::Developer)) Q_EMIT developerSettingsDirtyChanged();
    if (changed.testFlag(Section::Mempool)) Q_EMIT mempoolSettingsDirtyChanged();
    if (changed.testFlag(Section::Proxy)) Q_EMIT proxySettingsDirtyChanged();
    if (changed.testFlag(Section::Wallet)) Q_EMIT walletSettingsDirtyChanged();
    if ((before == Sections{}) != (after == Sections{})) Q_EMIT restartRequiredChanged();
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
    return runCommand(RuntimeNodeSettings::SaveOverride(name, value));
}

void OptionsQmlModel::refreshCoreSettingStatuses()
{
    m_core_settings.setStatuses(coreSettingStatuses());
    Q_EMIT coreSettingStatusesChanged();
}

void OptionsQmlModel::setDbcacheSizeMiB(int new_dbcache_size_mib)
{
    if (!canEditCoreSetting(QStringLiteral("dbcache"))) return;
    if (new_dbcache_size_mib < minDbcacheSizeMiB() || new_dbcache_size_mib > maxDbcacheSizeMiB()) return;
    if (new_dbcache_size_mib != m_dbcache_size_mib) {
        const auto before = dirtySections();
        const int previous = m_dbcache_size_mib;
        m_dbcache_size_mib = new_dbcache_size_mib;
        if (!writeCoreSettingOverride(QStringLiteral("dbcache"), currentCoreSettingValue(QStringLiteral("dbcache")))) {
            m_dbcache_size_mib = previous;
            return;
        }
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
        const auto before = dirtySections();
        const int previous = m_max_mempool_size_mb;
        m_max_mempool_size_mb = new_max_mempool_size_mb;
        if (!writeCoreSettingOverride(QStringLiteral("maxmempool"), currentCoreSettingValue(QStringLiteral("maxmempool")))) {
            m_max_mempool_size_mb = previous;
            return;
        }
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
        const auto before = dirtySections();
        const int previous = m_script_threads;
        m_script_threads = new_script_threads;
        if (!writeCoreSettingOverride(QStringLiteral("par"), currentCoreSettingValue(QStringLiteral("par")))) {
            m_script_threads = previous;
            return;
        }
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
    if (!m_ready || m_stopping || m_validation_pending || m_proxy_save_pending) return false;
    const QString trimmed_proxy = proxy_address.trimmed();
    const QString trimmed_tor = tor_address.trimmed();
    if (proxy_enabled && !QmlCoreSettings::ProxyValidationError(trimmed_proxy).isEmpty()) return false;
    if (tor_enabled && !QmlCoreSettings::ProxyValidationError(trimmed_tor).isEmpty()) return false;

    const bool can_edit_proxy = canEditCoreSetting(QStringLiteral("proxy"));
    const bool can_edit_tor = canEditCoreSetting(QStringLiteral("onion"));
    if (!can_edit_proxy && !can_edit_tor) return false;

    std::optional<RuntimeNodeSettings::Proxy> proxy, onion;
    const QString default_addr = defaultProxyAddress();
    if (can_edit_proxy && QmlCoreSettings::ProxySectionChanged(proxy_enabled, trimmed_proxy, proxyEnabled(), proxyAddress(), default_addr)) {
        proxy = RuntimeNodeSettings::Proxy{proxy_enabled, trimmed_proxy};
    }
    if (can_edit_tor && QmlCoreSettings::ProxySectionChanged(tor_enabled, trimmed_tor, torEnabled(), torAddress(), default_addr)) {
        onion = RuntimeNodeSettings::Proxy{tor_enabled, trimmed_tor};
    }
    if (!proxy && !onion) {
        Q_EMIT proxyDraftSaved(true);
        return true;
    }
    m_proxy_save_pending = true;
    Q_EMIT proxySavePendingChanged();
    const bool accepted = runCommand(RuntimeNodeSettings::SaveProxies(proxy, onion), [this](bool ok) {
        if (m_proxy_save_pending) {
            m_proxy_save_pending = false;
            Q_EMIT proxySavePendingChanged();
        }
        Q_EMIT proxyDraftSaved(ok);
    });
    if (!accepted && m_proxy_save_pending) {
        m_proxy_save_pending = false;
        Q_EMIT proxySavePendingChanged();
    }
    return accepted;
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
    const common::SettingsValue value = normalized_path.isEmpty()
        ? common::SettingsValue{} : common::SettingsValue{normalized_path.toStdString()};
    if (!runCommand(RuntimeNodeSettings::SaveOverride(QStringLiteral("signer"), value,
        [normalized_path] { return SignerPathError(normalized_path); }))) {
        return;
    }
    const auto before = dirtySections();
    m_external_signer_path = normalized_path;
    Q_EMIT externalSignerPathChanged(m_external_signer_path);
    emitDirtySignals(before);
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
        QString message;
        try { std::rethrow_exception(failure); }
        catch (const std::exception& e) { message = QString::fromUtf8(e.what()); }
        catch (...) { message = tr("Unable to load or save settings."); }
        if (!error.isEmpty() && !message.contains(error)) {
            message = error + QLatin1Char(' ') + message;
        }
        setError(message);
    } else if (!error.isEmpty()) {
        setError(error);
    }
    if (--m_pending_commands == 0) setPending(false);
}

void OptionsQmlModel::emitPreferenceChanges(const NetworkPreferences& previous, bool emit_amounts_hidden)
{
    if (previous.display_unit != m_display.display_unit) Q_EMIT displayUnitChanged(m_display.display_unit);
    if (previous.transaction_urls != m_display.transaction_urls) Q_EMIT thirdPartyTransactionUrlsChanged();
    if (previous.hide_amounts != m_display.hide_amounts) {
        Q_EMIT hideAmountsChanged();
        if (emit_amounts_hidden && m_ready) Q_EMIT amountsHiddenChanged();
    }
    if (previous.money_font != m_display.money_font) {
        Q_EMIT moneyFontChoiceChanged();
        Q_EMIT moneyFontChanged();
    }
    if (previous.activity_grouping != m_display.activity_grouping) {
        Q_EMIT activityGroupingChanged();
    }
    if (previous.activity_display_density != m_display.activity_display_density) {
        Q_EMIT activityDisplayDensityChanged();
    }
}

void OptionsQmlModel::persistPreference(NetworkPreferences::Field field)
{
    if (!m_ready || m_stopping || m_validation_pending) return;
    if (m_pending_commands++ == 0) setError({});
    // A display edit must not invalidate an in-flight node rollback or vice versa.
    const quint64 revision = ++m_preference_revision;
    setPending(true);
    const bool posted = m_preferences.post([alive = m_alive, requested = m_display, field, chain = m_chain, revision](QSettings& settings) {
        std::optional<NetworkPreferences> saved;
        QString error;
        std::exception_ptr failure;
        try {
            error = requested.save(settings, field);
            saved = NetworkPreferences::Read(settings, chain);
        } catch (...) {
            failure = std::current_exception();
        }
        guithread::PostToGui([alive, revision, saved = std::move(saved), error, failure]() mutable {
            auto* self = alive->load(std::memory_order_acquire);
            if (!self) return;
            // Ordered display writes run FIFO on PreferencesStore's strand:
            // record every successful write in the committed baseline even if a
            // newer optimistic edit is already queued.
            if (saved && error.isEmpty() && !failure) {
                self->m_last_committed_display = *saved;
            }
            if (revision == self->m_preference_revision) {
                const NetworkPreferences target = saved ? *saved : self->m_last_committed_display;
                const NetworkPreferences previous = self->m_display;
                self->m_display = target;
                self->emitPreferenceChanges(previous);
                if (!saved && error.isEmpty() && !failure) {
                    error = tr("Unable to save settings.");
                }
            }
            self->finishCommand(error, failure);
        });
    });
    if (!posted) {
        const NetworkPreferences previous = m_display;
        m_display = m_last_committed_display;
        emitPreferenceChanges(previous);
        setError(tr("Unable to save settings."));
        if (--m_pending_commands == 0) setPending(false);
    }
}

void OptionsQmlModel::setLanguage(const QString& new_language)
{
    if (!canEditCoreSetting(QStringLiteral("lang")) || new_language == m_language) return;
    if (!runCommand(RuntimeNodeSettings::SaveOverride(QStringLiteral("lang"), common::SettingsValue{new_language.toStdString()}),
                    {}, new_language)) {
        return;
    }
    m_language = new_language;
    Q_EMIT languageChanged();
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
    new_display_unit = NetworkPreferences::NormalizeDisplayUnit(new_display_unit);
    if (!m_ready || m_stopping || m_validation_pending || new_display_unit == m_display.display_unit) return;
    m_display.display_unit = new_display_unit;
    Q_EMIT displayUnitChanged(m_display.display_unit);
    persistPreference(NetworkPreferences::Field::DisplayUnit);
}

void OptionsQmlModel::setThirdPartyTransactionUrls(const QString& urls)
{
    if (!m_ready || m_stopping || m_validation_pending || urls == m_display.transaction_urls) return;
    m_display.transaction_urls = urls;
    Q_EMIT thirdPartyTransactionUrlsChanged();
    persistPreference(NetworkPreferences::Field::TransactionUrls);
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
    const QString normalized = NetworkPreferences::NormalizeMoneyFont(choice);
    if (!m_ready || m_stopping || m_validation_pending || normalized == m_display.money_font) return;
    m_display.money_font = normalized;
    Q_EMIT moneyFontChoiceChanged();
    Q_EMIT moneyFontChanged();
    persistPreference(NetworkPreferences::Field::MoneyFont);
}

void OptionsQmlModel::setHideAmounts(bool hide)
{
    if (!m_ready || m_stopping || m_validation_pending || hide == m_display.hide_amounts) return;
    m_display.hide_amounts = hide;
    Q_EMIT hideAmountsChanged();
    Q_EMIT amountsHiddenChanged();
    persistPreference(NetworkPreferences::Field::HideAmounts);
}

void OptionsQmlModel::setActivityGrouping(const QString& grouping)
{
    const QString normalized = NetworkPreferences::NormalizeActivityGrouping(grouping);
    if (!m_ready || m_stopping || m_validation_pending || normalized == m_display.activity_grouping) return;
    m_display.activity_grouping = normalized;
    Q_EMIT activityGroupingChanged();
    persistPreference(NetworkPreferences::Field::ActivityGrouping);
}

void OptionsQmlModel::setActivityDisplayDensity(const QString& density)
{
    const QString normalized = NetworkPreferences::NormalizeActivityDisplayDensity(density);
    if (!m_ready || m_stopping || m_validation_pending || normalized == m_display.activity_display_density) return;
    m_display.activity_display_density = normalized;
    Q_EMIT activityDisplayDensityChanged();
    persistPreference(NetworkPreferences::Field::ActivityDisplayDensity);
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
