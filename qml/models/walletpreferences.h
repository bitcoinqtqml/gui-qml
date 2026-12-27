// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETPREFERENCES_H
#define BITCOIN_QML_MODELS_WALLETPREFERENCES_H

#include <QString>

#include <memory>

class ArgsManager;
class PreferencesStore;

// Construct on the wallet load worker, then use on the GUI thread. The
// application owns the store and Core settings until the workers drain.
class WalletPreferences
{
public:
    WalletPreferences() = default;
    WalletPreferences(const QString& wallet_name, PreferencesStore& store, ArgsManager* args = nullptr);

    const QString& preferredReceiveAddressType() const { return m_preferred_type; }
    const QString& configuredAddressType() const { return m_configured_type; }
    void setPreferredReceiveAddressType(const QString& type);

    // A reservation is an address to validate against the wallet, never a
    // choice of default type for future addresses.
    QString reservedReceiveAddress() const { return *m_reservation; }
    void setReservedReceiveAddress(const QString& address);

private:
    PreferencesStore* m_store{nullptr};
    ArgsManager* m_args{nullptr};
    QString m_wallet_name;
    QString m_preferred_type;
    QString m_configured_type;
    QString m_reservation_key;
    std::shared_ptr<QString> m_reservation{std::make_shared<QString>()};
};

#endif // BITCOIN_QML_MODELS_WALLETPREFERENCES_H
