// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletpreferences.h>

#include <qml/core_settings.h>
#include <qml/guithread.h>
#include <qml/models/preferencesstore.h>

#include <common/args.h>
#include <outputtype.h>
#include <univalue.h>
#include <util/log.h>

#include <exception>
#include <string>

namespace {
constexpr char RECEIVE_ADDRESS_TYPES_SETTING[]{"qml_receive_address_types"};
} // namespace

WalletPreferences::WalletPreferences(const QString& wallet_name, PreferencesStore& store, ArgsManager* args)
    : m_store(&store),
      m_args(args),
      m_wallet_name(wallet_name),
      m_reservation_key(QStringLiteral("receiveAddressReservations/w_%1").arg(QString::fromLatin1(wallet_name.toUtf8().toHex())))
{
    if (args) {
        auto configured = ParseOutputType(args->GetArg("-addresstype", ""));
        if (!configured) {
            const auto setting = args->GetPersistentSetting("addresstype");
            if (setting.isStr()) configured = ParseOutputType(setting.get_str());
        }
        if (configured) m_configured_type = QString::fromStdString(FormatOutputType(*configured));
        const auto types = args->GetPersistentSetting(RECEIVE_ADDRESS_TYPES_SETTING);
        if (types.isObject()) {
            const auto& type = types[wallet_name.toStdString()];
            if (type.isStr()) m_preferred_type = QString::fromStdString(type.get_str());
        }
    }

    store.post([key = m_reservation_key, reservation = m_reservation](QSettings& settings) {
        const QString saved = settings.value(key).toString();
        guithread::PostToGui([reservation, saved] { *reservation = saved; });
    });
}

void WalletPreferences::setReservedReceiveAddress(const QString& address)
{
    // Detach even on clear so a late initial read cannot undo this change.
    m_reservation = std::make_shared<QString>(address);
    if (!m_store) return;
    m_store->post([key = m_reservation_key, address](QSettings& settings) {
        if (address.isEmpty()) settings.remove(key);
        else settings.setValue(key, address);
        settings.sync();
    });
}

void WalletPreferences::setPreferredReceiveAddressType(const QString& type)
{
    // Reselecting the same type retries a failed write.
    m_preferred_type = type;
    if (!m_args) return;
    ArgsManager& args = *m_args;
    const std::string wallet_name = m_wallet_name.toStdString();
    const std::string type_str = type.toStdString();
    const bool submitted = m_store->strand().post([&args, wallet_name, type_str] {
        QString error;
        try {
            if (!args.GetSettingsPath()) return;
            QmlCoreSettings::PersistSettings(args, {QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING)}, [&] {
                auto preferences = args.GetPersistentSetting(RECEIVE_ADDRESS_TYPES_SETTING);
                if (!preferences.isObject()) preferences = common::SettingsValue{UniValue::VOBJ};
                preferences.pushKV(wallet_name, type_str);
                QmlCoreSettings::SetRwSetting(args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
                return true;
            }, &error);
        } catch (const std::exception& exception) {
            error = QStringLiteral("unexpected exception: %1").arg(QString::fromUtf8(exception.what()));
        } catch (...) {
            error = QStringLiteral("unknown exception");
        }
        if (!error.isEmpty()) {
            LogWarning("Failed to save preferred receive address type '%s' for wallet '%s': %s",
                       type_str, wallet_name, error.toStdString());
        }
    });
    if (!submitted) {
        LogWarning("Failed to save preferred receive address type '%s' for wallet '%s': preferences store is closing",
                   type_str, wallet_name);
    }
}
