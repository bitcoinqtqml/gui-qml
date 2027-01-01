// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H
#define BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H

#include <qml/core_settings.h>
#include <qml/models/networkpreferences.h>
#include <qml/models/preferencesstore.h>
#include <qml/nodesession.h>

#include <exception>
#include <functional>
#include <optional>
#include <utility>

// Runtime only. Onboarding previews isolated arguments and applies its
// touched settings once, before a node exists.
class RuntimeNodeSettings
{
public:
    // A single worker reply. Only the GUI model retains the current values.
    struct Result {
        QString error;
        std::exception_ptr failure;
        std::optional<NetworkPreferences> display;
        QmlCoreSettings::Values core;
        QmlCoreSettings::Values effective_core;
        QVariantMap statuses;
        int dbcache{0};
        int mempool{0};
        int effective_mempool{0};
        int threads{0};
        QString signer;
        QString data_dir;
        QString default_data_dir;
        QString custom_data_dir;
        QString language;
        QString chain;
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

    // Run a single ordered settings write/readback on PreferencesStore's FIFO
    // strand via an AsyncTask tracked by NodeSession.
    template <typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    [[nodiscard]] bool run(execution::AsyncTask& task,
                           Command command,
                           bool initial,
                           std::optional<QString> language,
                           Done on_done,
                           Failed on_failed = {})
    {
        return m_session.runOnPreferences(
            m_preferences,
            task,
            m_preferences.withSettings([args = &m_args, command = std::move(command), initial,
                                        language = std::move(language)](QSettings& settings, interfaces::Node& node) mutable {
                return execute(node, *args, settings, command, initial, language);
            }),
            std::move(on_done),
            std::move(on_failed));
    }

    // Every accepted write runs on the preferences FIFO, including during shutdown.
    bool post(Command command, bool initial, std::optional<QString> language, std::function<void(Result)> done);

private:
    static Result execute(interfaces::Node& node,
                          ArgsManager& args,
                          QSettings& settings,
                          const Command& command,
                          bool initial,
                          const std::optional<QString>& language);

    NodeSession& m_session;
    ArgsManager& m_args;
    PreferencesStore& m_preferences;
};

#endif // BITCOIN_QML_MODELS_RUNTIMENODESETTINGS_H
