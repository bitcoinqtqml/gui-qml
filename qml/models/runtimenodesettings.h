// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H
#define BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H

#include <qml/core_settings.h>
#include <qml/nodesession.h>

#include <exception>
#include <functional>
#include <optional>

class PreferencesStore;

// Runtime only. Onboarding previews isolated arguments and applies its
// touched settings once, before a node exists.
class RuntimeNodeSettings
{
public:
    struct Snapshot {
        QmlCoreSettings::Values core;
        QmlCoreSettings::Values effective_core;
        QVariantMap statuses;
        int dbcache;
        int mempool;
        int effective_mempool;
        int threads;
        QString signer;
        QString data_dir;
        QString default_data_dir;
        QString custom_data_dir;
        QString language;
        QString chain;
        bool allow_language_fallback;
    };

    struct Proxy {
        bool enabled;
        QString address;
    };

    using Command = std::function<QString(interfaces::Node&, ArgsManager&)>;
    static Command SaveCore(const QString& name, const QmlCoreSettings::Values& values);
    static Command SaveOverride(const QString& name, const common::SettingsValue& value,
                                std::function<QString()> validate = {});
    static Command SaveProxies(std::optional<Proxy> proxy, std::optional<Proxy> onion);

    RuntimeNodeSettings(NodeSession& session, ArgsManager& args, PreferencesStore& preferences)
        : m_session(session), m_args(args), m_preferences(preferences) {}

    // Run and read back on the same FIFO as GUI preferences. Completion
    // runs on the worker, including after a failed write or read.
    struct Result {
        std::optional<Snapshot> snapshot;
        QString error;
        std::exception_ptr failure;
    };
    bool post(Command command, std::function<void(Result)> done);

private:
    NodeSession& m_session;
    ArgsManager& m_args;
    PreferencesStore& m_preferences;
};

#endif // BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H
