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
#include <univalue.h>

#include <utility>

namespace {
RuntimeNodeSettings::Snapshot ReadSnapshot(interfaces::Node& node, ArgsManager& args)
{
    RuntimeNodeSettings::Snapshot result;
    result.core = QmlCoreSettings::LoadDisplayValues(node, args);
    result.effective_core = result.core;
    result.effective_mempool = SettingTo<int64_t>(QmlCoreSettings::DisplaySettingValue(node, args, QStringLiteral("maxmempool"))).value_or(DEFAULT_MAX_MEMPOOL_SIZE_MB);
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
    result.allow_language_fallback = !QmlCoreSettings::IsCommandLineOverridden(args, QStringLiteral("lang"));
    const QString command_line_language = QString::fromStdString(args.GetArg("-lang", ""));
    if (!command_line_language.isEmpty()) result.language = command_line_language;
    return result;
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

bool RuntimeNodeSettings::post(Command command, std::function<void(Result)> done)
{
    return m_session.postOnPreferences(m_preferences, [args = &m_args, command = std::move(command), done = std::move(done)](interfaces::Node& node) {
        Result result;
        try {
            if (command) result.error = command(node, *args);
            result.snapshot = ReadSnapshot(node, *args);
        } catch (...) {
            result.failure = std::current_exception();
        }
        done(std::move(result));
    });
}
