// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/runtimenodesettings.h>

#include <common/args.h>
#include <common/system.h>
#include <interfaces/node.h>
#include <kernel/caches.h>
#include <kernel/mempool_options.h>
#include <node/chainstatemanager_args.h>
#include <qml/datadir.h>
#include <qml/guithread.h>
#include <qml/models/preferencesstore.h>
#include <univalue.h>

#include <utility>

namespace {
void ReadSettings(interfaces::Node& node, ArgsManager& args, RuntimeNodeSettings::Result& result, bool initial)
{
    result.core = QmlCoreSettings::LoadDisplayValues(node, args);
    if (initial) {
        result.effective_core = result.core;
        result.effective_mempool = SettingTo<int64_t>(QmlCoreSettings::DisplaySettingValue(node, args, QStringLiteral("maxmempool"))).value_or(DEFAULT_MAX_MEMPOOL_SIZE_MB);
    }
    result.statuses = QmlCoreSettings::BuildCoreSettingStatuses(args, QmlCoreSettings::CoreSettingNames());
    // Startup interactions remain effective until restart. Once the user saves
    // an override, show that saved request while retaining the source/status
    // explaining the running node's startup adjustment.
    const auto saved_override = [&](const QString& name) {
        const auto status = result.statuses.value(name).toMap();
        return status.value(QStringLiteral("startupAdjusted")).toBool()
            && status.value(QStringLiteral("hasRwSetting")).toBool();
    };
    const auto display_value = [&](const QString& name) {
        return saved_override(name) ? node.getPersistentSetting(name.toStdString())
                                    : QmlCoreSettings::DisplaySettingValue(node, args, name);
    };
    if (saved_override(QStringLiteral("listen"))) result.core.listen = SettingToBool(display_value(QStringLiteral("listen"))).value_or(result.core.listen);
    if (saved_override(QStringLiteral("natpmp"))) result.core.natpmp = SettingToBool(display_value(QStringLiteral("natpmp"))).value_or(result.core.natpmp);
    result.dbcache = SettingTo<int64_t>(display_value(QStringLiteral("dbcache"))).value_or(DEFAULT_KERNEL_CACHE / 1_MiB);
    result.mempool = SettingTo<int64_t>(display_value(QStringLiteral("maxmempool"))).value_or(DEFAULT_MAX_MEMPOOL_SIZE_MB);
    result.threads = SettingTo<int64_t>(display_value(QStringLiteral("par"))).value_or(DEFAULT_SCRIPTCHECK_THREADS);
    result.signer = QString::fromStdString(SettingToString(QmlCoreSettings::DisplaySettingValue(node, args, QStringLiteral("signer"))).value_or(""));
    const QString gui_data_dir = QmlDataDir::ReadGuiDataDir();
    const QString active_data_dir = QString::fromStdString(args.GetDataDirBase().utf8string());
    result.default_data_dir = QmlDataDir::DefaultDataDirString();
    result.data_dir = !active_data_dir.isEmpty() &&
        (QmlDataDir::HasExplicitDataDirArg(args) || QmlDataDir::IsDefaultDataDir(gui_data_dir))
        ? active_data_dir : gui_data_dir;
    if (!QmlDataDir::IsDefaultDataDir(result.data_dir)) result.custom_data_dir = result.data_dir;
    result.language = QString::fromStdString(SettingToString(QmlCoreSettings::DisplaySettingValue(node, args, QStringLiteral("lang"))).value_or(""));
    result.chain = QString::fromStdString(args.GetChainTypeString());
    const QString command_line_language = QString::fromStdString(args.GetArg("-lang", ""));
    if (!command_line_language.isEmpty()) result.language = command_line_language;
}
} // namespace

RuntimeNodeSettings::Command RuntimeNodeSettings::SaveCore(const QString& name, const QmlCoreSettings::Values& values)
{
    return [session = QmlCoreSettings::Session{values}, name](interfaces::Node& node, ArgsManager& args) {
        QString error;
        const bool saved = QmlCoreSettings::PersistSettings(args, {name, name + QStringLiteral("-prev")},
            [&] { return session.writeToArgs(args, name); }, &error);
        if (saved && name == QStringLiteral("natpmp")) node.mapPort(session.values().natpmp);
        return error;
    };
}

RuntimeNodeSettings::Command RuntimeNodeSettings::SaveOverride(const QString& name, const common::SettingsValue& value,
                                                              std::function<QString()> validate)
{
    return [name, value, validate = std::move(validate)](interfaces::Node& node, ArgsManager& args) {
        QString error = validate ? validate() : QString{};
        if (!error.isEmpty()) return error;
        const bool saved = QmlCoreSettings::PersistSettings(args, {name},
            [&] { return QmlCoreSettings::WriteCoreSettingOverride(args, name, value); }, &error);
        if (saved && name == QStringLiteral("signer")) node.forceSetting("signer", value);
        return error;
    };
}

RuntimeNodeSettings::Command RuntimeNodeSettings::SaveProxies(std::optional<Proxy> proxy, std::optional<Proxy> onion)
{
    return [proxy, onion](interfaces::Node&, ArgsManager& args) {
        QStringList keys;
        if (proxy) keys << QStringLiteral("proxy") << QStringLiteral("proxy-prev");
        if (onion) keys << QStringLiteral("onion") << QStringLiteral("onion-prev");
        QString error;
        QmlCoreSettings::PersistSettings(args, keys, [&] {
            if (proxy && !QmlCoreSettings::WriteProxySetting(args, QStringLiteral("proxy"), proxy->enabled, proxy->address)) return false;
            if (onion && !QmlCoreSettings::WriteProxySetting(args, QStringLiteral("onion"), onion->enabled, onion->address)) return false;
            return true;
        }, &error);
        return error;
    };
}

RuntimeNodeSettings::Result RuntimeNodeSettings::execute(
    interfaces::Node& node,
    ArgsManager& args,
    QSettings& settings,
    const Command& command,
    bool initial,
    const std::optional<QString>& language)
{
    Result result;
    std::optional<common::SettingsValue> previous_lang;
    bool lang_saved_in_core{false};
    if (language && !QmlCoreSettings::IsCommandLineOverridden(args, QStringLiteral("lang"))) {
        previous_lang = args.GetPersistentSetting("lang");
    }
    if (command) {
        result.error = command(node, args);
        lang_saved_in_core = language.has_value() && result.error.isEmpty();
    }
    ReadSettings(node, args, result, initial);
    if (initial) result.display = NetworkPreferences::Read(settings, result.chain);
    if (result.error.isEmpty() && language) {
        const QString lang_error = NetworkPreferences::SaveLanguage(settings, *language);
        if (!lang_error.isEmpty()) {
            result.error = lang_error;
            if (lang_saved_in_core && previous_lang) {
                QString rollback_error;
                QmlCoreSettings::PersistSettings(args, {QStringLiteral("lang")}, [&] {
                    return QmlCoreSettings::WriteCoreSettingOverride(
                        args,
                        QStringLiteral("lang"),
                        previous_lang->isNull() ? common::SettingsValue{} : *previous_lang);
                }, &rollback_error);
                if (!rollback_error.isEmpty()) {
                    result.error += QLatin1Char(' ') + rollback_error;
                }
                ReadSettings(node, args, result, initial);
            }
        }
    }
    if (result.language.isEmpty() && !QmlCoreSettings::IsCommandLineOverridden(args, QStringLiteral("lang"))) {
        result.language = NetworkPreferences::ReadLanguage(settings, result.chain);
    }
    return result;
}

bool RuntimeNodeSettings::post(Command command, bool initial, std::optional<QString> language, std::function<void(Result)> done)
{
    // Keep persistence and readback in one strand turn. A failed Core save
    // must restore the displayed value without changing the GUI language key.
    auto work = [args = &m_args, command = std::move(command), initial, language = std::move(language),
                 done = std::move(done)](QSettings& settings, interfaces::Node& node) mutable {
        Result result;
        try {
            result = execute(node, *args, settings, command, initial, language);
        } catch (...) {
            result.failure = std::current_exception();
        }
        guithread::PostToGui([done = std::move(done), result = std::move(result)]() mutable {
            done(std::move(result));
        });
    };
    return m_session.postOnPreferences(m_preferences, m_preferences.withSettings(std::move(work)));
}
