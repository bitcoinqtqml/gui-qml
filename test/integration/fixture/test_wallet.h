// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_TEST_INTEGRATION_FIXTURE_TEST_WALLET_H
#define BITCOIN_QML_TEST_INTEGRATION_FIXTURE_TEST_WALLET_H

#include <test/integration/fixture/test_util.h>
#include <qml/models/walletbackupmodel.h>
#include <qml/walletqmlcontroller.h>
#include <script/descriptor.h>

#include <QFileInfo>
#include <QPointer>
#include <QSignalSpy>

#include <stdexcept>

namespace qmltest {
inline UniValue Rpc(BitcoinQmlApplication& app, const std::string& method,
                    const UniValue& params = UniValue{UniValue::VARR}, const QString& wallet = {})
{
    try {
        return Call(app, &interfaces::Node::executeRpc, method, params.isNull() ? UniValue{UniValue::VARR} : params,
                    wallet.isEmpty() ? std::string{} : "/wallet/" + wallet.toStdString());
    } catch (const UniValue& error) {
        throw std::runtime_error{"RPC " + method + " failed: " + error.write()};
    }
}

inline UniValue Json(const std::string& text)
{
    UniValue value;
    if (!value.read(text)) throw std::runtime_error{"Invalid test JSON: " + text};
    return value;
}

inline WalletQmlModel* WaitForWallet(BitcoinQmlApplication& app, const QString& name)
{
    auto* controller = Model<WalletQmlController>(app, "walletController");
    if (!controller || !QTest::qWaitFor([&] {
            if (!controller->isWalletLoaded() || controller->walletLoadInProgress()) return false;
            for (QObject* item : controller->openWallets()) {
                auto* wallet = qobject_cast<WalletQmlModel*>(item);
                if (wallet && wallet->name() == name) return true;
            }
            return false;
        }, 30'000)) return nullptr;
    if (!controller->selectedWallet() || controller->selectedWallet()->name() != name) {
        controller->setSelectedWallet(name);
    }
    if (!QTest::qWaitFor([&] {
            return controller->selectedWallet() && controller->selectedWallet()->name() == name;
        }, 10'000)) return nullptr;
    return controller->selectedWallet();
}

inline WalletQmlModel* CreateWallet(BitcoinQmlApplication& app, const QString& name = "integration")
{
    UniValue params{UniValue::VOBJ};
    params.pushKV("wallet_name", name.toStdString());
    Rpc(app, "createwallet", params);
    return WaitForWallet(app, name);
}

// Hardened derivation cannot replenish an exhausted keypool while locked.
inline bool EncryptWallet(WalletQmlModel& wallet, const QString& passphrase)
{
    QSignalSpy encrypted{&wallet, &WalletQmlModel::encryptFinished};
    if (!wallet.encryptWallet(passphrase)) return false;
    if (!QTest::qWaitFor([&] { return !encrypted.isEmpty(); }, 30'000)) return false;
    if (!encrypted.at(0).at(0).toBool()) return false;
    return QTest::qWaitFor([&] { return wallet.isEncrypted() && wallet.isLocked(); }, 30'000);
}

inline bool BackupWallet(WalletQmlModel& wallet, const QString& path)
{
    auto* backup_model = wallet.backup();
    if (!backup_model) return false;
    QSignalSpy finished{backup_model, &WalletBackupModel::backupFinished};
    if (!wallet.backupWallet(path)) return false;
    if (!QTest::qWaitFor([&] { return !finished.isEmpty(); }, 30'000)) return false;
    return finished.at(0).at(0).toBool() && QFileInfo{path}.size() > 0;
}

inline WalletQmlModel* CreateLockedHardenedWallet(BitcoinQmlApplication& app, const QString& name, const QString& passphrase)
{
    UniValue params{UniValue::VOBJ};
    params.pushKV("wallet_name", name.toStdString());
    params.pushKV("blank", true);
    Rpc(app, "createwallet", params);
    auto* wallet = WaitForWallet(app, name);
    if (!wallet || !EncryptWallet(*wallet, passphrase)) return nullptr;
    UniValue unlock{UniValue::VARR};
    unlock.push_back(passphrase.toStdString());
    unlock.push_back(60);
    Rpc(app, "walletpassphrase", unlock, name);

    const std::string key{"tprv8ZgxMBicQKsPdYeeZbPSKd2KYLmeVKtcFA7kqCxDvDR13MQ6us8HopUR2wLcS2ZKPhLyKsqpDL2FtL73LMHcgoCL7DXsciA8eX8nbjCR2eG"};
    UniValue descriptors{UniValue::VARR};
    for (int branch{0}; branch < 2; ++branch) {
        const auto descriptor = "wpkh(" + key + "/" + std::to_string(branch) + "h/*h)";
        UniValue entry{UniValue::VOBJ};
        entry.pushKV("desc", descriptor + "#" + GetDescriptorChecksum(descriptor));
        entry.pushKV("timestamp", "now");
        entry.pushKV("active", true);
        entry.pushKV("internal", branch == 1);
        entry.pushKV("range", Json("[0,0]"));
        descriptors.push_back(entry);
    }
    const auto imported = Rpc(app, "importdescriptors", Json("[" + descriptors.write() + "]"), name);
    for (const auto& entry : imported.getValues()) {
        if (!entry.find_value("success").get_bool()) throw std::runtime_error{"Descriptor import failed: " + entry.write()};
    }
    Rpc(app, "keypoolrefill", Json("[1]"), name);
    Rpc(app, "walletlock", {}, name);
    QPointer<WalletQmlModel> previous_wallet{wallet};
    Rpc(app, "unloadwallet", {}, name);
    if (!QTest::qWaitFor([&] { return previous_wallet.isNull(); }, 30'000)) return nullptr;
    UniValue load_params{UniValue::VARR};
    load_params.push_back(name.toStdString());
    Rpc(app, "loadwallet", load_params);
    wallet = WaitForWallet(app, name);
    if (!wallet || !QTest::qWaitFor([&] { return wallet->isLocked(); }, 30'000)) return nullptr;
    return wallet;
}

inline QString NewAddress(BitcoinQmlApplication& app, const QString& wallet, const char* type = "bech32")
{
    UniValue params{UniValue::VARR};
    params.push_back("");
    params.push_back(type);
    return QString::fromStdString(Rpc(app, "getnewaddress", params, wallet).get_str());
}

inline bool FundWallet(BitcoinQmlApplication& app, WalletQmlModel& wallet)
{
    UniValue params{UniValue::VARR};
    params.push_back(101);
    params.push_back(NewAddress(app, wallet.name()).toStdString());
    Rpc(app, "generatetoaddress", params);
    return QTest::qWaitFor([&] { return wallet.balanceSatoshi() > 0; }, 30'000);
}
} // namespace qmltest

#endif // BITCOIN_QML_TEST_INTEGRATION_FIXTURE_TEST_WALLET_H
