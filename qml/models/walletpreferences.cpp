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
#include <utility>

namespace {
constexpr char RECEIVE_ADDRESS_TYPES_SETTING[]{"qml_receive_address_types"};
} // namespace

WalletPreferences::WalletPreferences(const QString& wallet_name, PreferencesStore& store, ArgsManager* args)
    : m_store(&store),
      m_args(args),
      m_wallet_name(wallet_name),
      m_reservation_key(QStringLiteral("receiveAddressReservations/w_%1").arg(QString::fromLatin1(wallet_name.toUtf8().toHex())))
{
    if (args && args->IsArgSet("-addresstype")) {
        if (const auto configured = ParseOutputType(args->GetArg("-addresstype", ""))) {
            m_configured_type = QString::fromStdString(FormatOutputType(*configured));
        }
    }

    m_state->ready = false;
    const bool posted = store.post([key = m_reservation_key, wallet_name = m_wallet_name, args = m_args, state = m_state](QSettings& settings) {
        const QString saved_reservation = settings.value(key).toString();
        QString saved_preferred;
        if (args) {
            const auto types = args->GetPersistentSetting(RECEIVE_ADDRESS_TYPES_SETTING);
            if (types.isObject()) {
                const auto& type = types[wallet_name.toStdString()];
                if (type.isStr()) saved_preferred = QString::fromStdString(type.get_str());
            }
        }
        guithread::PostToGui([state, saved_reservation, saved_preferred] {
            if (!state->reservation_overridden) state->reservation = saved_reservation;
            if (!state->preferred_overridden) state->preferred_type = saved_preferred;
            state->ready = true;
            if (state->stopping.load(std::memory_order_acquire)) {
                state->ready_callbacks.clear();
                return;
            }
            auto callbacks = std::exchange(state->ready_callbacks, {});
            for (auto& callback : callbacks) callback();
        });
    });
    if (!posted) {
        m_state->ready = true;
    }
}

bool WalletPreferences::isReady() const
{
    return !m_state || m_state->ready;
}

void WalletPreferences::whenReady(std::function<void()> callback)
{
    if (!callback) return;
    if (!m_state) {
        callback();
        return;
    }
    if (m_state->stopping.load(std::memory_order_acquire)) return;
    if (m_state->ready) {
        callback();
        return;
    }
    m_state->ready_callbacks.push_back(std::move(callback));
}

QString WalletPreferences::preferredReceiveAddressType() const
{
    return m_state ? m_state->preferred_type : QString{};
}

QString WalletPreferences::reservedReceiveAddress() const
{
    return m_state ? m_state->reservation : QString{};
}

void WalletPreferences::setReservedReceiveAddress(const QString& address)
{
    if (!m_state || m_state->stopping.load(std::memory_order_acquire)) return;
    m_state->reservation = address;
    m_state->reservation_overridden = true;
    if (!m_store) return;
    m_store->post([key = m_reservation_key, address](QSettings& settings) {
        if (address.isEmpty()) settings.remove(key);
        else settings.setValue(key, address);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            LogWarning("Failed to save receive address reservation for key '%s'", key.toStdString());
        }
    });
}

void WalletPreferences::setPreferredReceiveAddressType(const QString& type)
{
    if (!m_state || m_state->stopping.load(std::memory_order_acquire)) return;
    // Reselecting the same type retries a failed write.
    const QString previous_type = m_state->preferred_type;
    const bool previous_overridden = m_state->preferred_overridden;
    m_state->preferred_type = type;
    m_state->preferred_overridden = true;
    if (!m_args || !m_store) return;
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
        m_state->preferred_type = previous_type;
        m_state->preferred_overridden = previous_overridden;
    }
}

void WalletPreferences::beginShutdown()
{
    if (!m_state) return;
    m_state->stopping.store(true, std::memory_order_release);
    if (guithread::IsOnGuiThread()) {
        m_state->ready_callbacks.clear();
    } else {
        guithread::PostToGui([state = m_state] {
            state->ready_callbacks.clear();
        });
    }
}

void WalletPreferences::drain(std::function<void()> on_drained) const
{
    if (!on_drained) return;
    if (!m_store) {
        guithread::PostToGui(std::move(on_drained));
        return;
    }
    auto deliver = [on_drained = std::move(on_drained)] {
        guithread::PostToGui(on_drained);
    };
    if (!m_store->strand().post(deliver)) {
        m_store->strand().whenDrained(std::move(deliver));
    }
}
