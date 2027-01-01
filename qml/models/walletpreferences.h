// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETPREFERENCES_H
#define BITCOIN_QML_MODELS_WALLETPREFERENCES_H

#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class ArgsManager;
class PreferencesStore;

// Construct on the wallet load worker, then use on the GUI thread. The
// application owns the store and Core settings until the workers drain.
class WalletPreferences
{
public:
    WalletPreferences() = default;
    WalletPreferences(const QString& wallet_name, PreferencesStore& store, ArgsManager* args = nullptr);

    bool isReady() const;
    void whenReady(std::function<void()> callback);

    QString preferredReceiveAddressType() const;
    const QString& configuredAddressType() const { return m_configured_type; }
    void setPreferredReceiveAddressType(const QString& type);

    // A reservation is an address to validate against the wallet, never a
    // choice of default type for future addresses.
    QString reservedReceiveAddress() const;
    void setReservedReceiveAddress(const QString& address);

    void beginShutdown();
    void drain(std::function<void()> on_drained) const;

private:
    struct State {
        QString preferred_type;
        QString reservation;
        bool preferred_overridden{false};
        bool reservation_overridden{false};
        bool ready{true};
        std::atomic<bool> stopping{false};
        std::vector<std::function<void()>> ready_callbacks;
    };

    PreferencesStore* m_store{nullptr};
    ArgsManager* m_args{nullptr};
    QString m_wallet_name;
    QString m_configured_type;
    QString m_reservation_key;
    std::shared_ptr<State> m_state{std::make_shared<State>()};
};

#endif // BITCOIN_QML_MODELS_WALLETPREFERENCES_H
