// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <base58.h>
#include <chainparams.h>
#include <hash.h>
#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <interfaces/wallet.h>
#include <key.h>
#include <key_io.h>
#include <node/context.h>
#include <outputtype.h>
#include <qml/models/walletdescriptorsmodel.h>
#include <qml/walletsession.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>
#include <test/qt_test_registry.h>
#include <tinyformat.h>
#include <univalue.h>
#include <util/strencodings.h>
#include <wallet/imports.h>
#include <wallet/sqlite.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace {

class ChainSelectionGuard
{
public:
    explicit ChainSelectionGuard(const ChainType chain_type)
        : m_previous_chain_type{Params().GetChainType()}
    {
        SelectParams(chain_type);
    }

    ~ChainSelectionGuard()
    {
        SelectParams(m_previous_chain_type);
    }

private:
    ChainType m_previous_chain_type;
};

class DescriptorMockWallet : public MockWallet
{
public:
    explicit DescriptorMockWallet(wallet::CWallet* raw_wallet = nullptr)
        : m_raw_wallet{raw_wallet}
    {
    }

    wallet::CWallet* wallet() override { return m_raw_wallet; }

    std::unique_ptr<interfaces::Handler> handleCanGetAddressesChanged(CanGetAddressesChangedFn fn) override
    {
        if (!m_raw_wallet) return {};
        return interfaces::MakeSignalHandler(m_raw_wallet->NotifyCanGetAddressesChanged.connect(std::move(fn)));
    }

    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn fn) override
    {
        if (!m_raw_wallet) return MockWallet::handleTransactionChanged(std::move(fn));
        return interfaces::MakeSignalHandler(m_raw_wallet->NotifyTransactionChanged.connect(std::move(fn)));
    }

private:
    wallet::CWallet* m_raw_wallet{nullptr};
};

CExtKey DeriveHardened(const CExtKey& key, std::initializer_list<uint32_t> path)
{
    CExtKey derived{key};
    for (const uint32_t index : path) {
        CExtKey child;
        Assert(derived.Derive(child, index | 0x80000000));
        derived = child;
    }
    return derived;
}

uint256 LoadDescriptor(wallet::CWallet& wallet, const std::string& descriptor, const wallet::KeyMap& keys = {},
                       int32_t next_index = 0, int32_t range_end = 0)
{
    FlatSigningProvider provider;
    std::string error;
    auto parsed = Parse(descriptor, provider, error, /*require_checksum=*/false);
    Assert(parsed.size() == 1);
    // Loading expands the range, or the one unranged position, from the cache.
    DescriptorCache cache;
    for (int32_t i{0}; i < (parsed.front()->IsRange() ? range_end : 1); ++i) {
        std::vector<CScript> scripts;
        FlatSigningProvider out;
        Assert(parsed.front()->Expand(i, provider, scripts, out, &cache));
    }
    wallet::WalletDescriptor wallet_descriptor{std::move(parsed.front()), 0, 0, range_end, next_index};
    wallet_descriptor.cache = cache;
    // Descriptor IDs are opaque, so any value unique to the descriptor works.
    const uint256 id{Hash(descriptor)};
    LOCK(wallet.cs_wallet);
    wallet.LoadDescriptorScriptPubKeyMan(id, wallet_descriptor, keys, {});
    return id;
}

void LoadActiveDescriptor(wallet::CWallet& wallet, const std::string& descriptor, OutputType type,
                          bool internal = false, const wallet::KeyMap& keys = {})
{
    const uint256 id{LoadDescriptor(wallet, descriptor, keys)};
    LOCK(wallet.cs_wallet);
    wallet.LoadActiveScriptPubKeyMan(id, type, internal);
}

WalletDescriptorExport ExportFor(const std::vector<WalletDescriptorExport>& exports, const QString& id)
{
    for (const WalletDescriptorExport& item : exports) {
        if (item.id == id) return item;
    }
    return {};
}

std::vector<unsigned char> DecodeExtendedKey(const QString& key)
{
    std::vector<unsigned char> data;
    Assert(DecodeBase58Check(key.toStdString(), data, BIP32_EXTKEY_WITH_VERSION_SIZE));
    return data;
}

std::string OriginDescriptor(const CExtKey& master, uint32_t purpose)
{
    const CKeyID id{master.key.GetPubKey().GetID()};
    return strprintf("[%s/%dh/1h/0h]%s", HexStr(std::span{id.begin(), 4}), purpose,
                     EncodeExtPubKey(DeriveHardened(master, {purpose, 1, 0}).Neuter()));
}

void PumpAll(ManualExecutor& executor)
{
    for (int pass{0}; pass < 5; ++pass) {
        executor.drain();
        QCoreApplication::processEvents();
    }
}

} // namespace

namespace wallet {
// importdescriptors runs this for each request; no header declares it.
ImportResult ImportDescriptor(CWallet& wallet, const ImportDescriptorRequest& request) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
} // namespace wallet

class WalletDescriptorsModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void descriptorExportsJoinReceiveAndChange();
    void descriptorExportsUseMainnetSlip132Prefixes();
    void descriptorExportsSkipMultiKeyDescriptors();
    void descriptorExportsIncludeUsedInactiveDescriptors();
    void canShowDescriptorsFollowsActiveDescriptors();
    void canShowDescriptorsWithOnlyPreviousKeys();
    void descriptorExportsChangeWhenAPreviousKeyReceives();
    void descriptorImportJsonListsEveryPublicDescriptor();
    void descriptorImportJsonImportsWithoutPrivateKeys();
    void ensureImportDataRefreshesActiveNextIndex();

private: // NOLINT(readability-redundant-access-specifiers)
    ECC_Context m_ecc_context;
};

void WalletDescriptorsModelTests::descriptorExportsJoinReceiveAndChange()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-export-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const CKeyID master_id{master.key.GetPubKey().GetID()};
    const std::string master_xpub{EncodeExtPubKey(master.Neuter())};
    const wallet::KeyMap master_keys{{master_id, master.key}};
    LoadActiveDescriptor(raw_wallet, "tr(" + master_xpub + "/86h/1h/0h/0/*)", OutputType::BECH32M, false, master_keys);
    LoadActiveDescriptor(raw_wallet, "tr(" + master_xpub + "/86h/1h/0h/1/*)", OutputType::BECH32M, true, master_keys);
    LoadActiveDescriptor(raw_wallet, "wpkh(" + master_xpub + "/84h/1h/0h/0/*)", OutputType::BECH32, false, master_keys);
    LoadActiveDescriptor(raw_wallet, "wpkh(" + master_xpub + "/84h/1h/0h/1/*)", OutputType::BECH32, true, master_keys);
    LoadActiveDescriptor(raw_wallet, "sh(wpkh(" + OriginDescriptor(master, 49) + "/0/*))", OutputType::P2SH_SEGWIT);
    const std::string legacy_receive{"pkh(" + OriginDescriptor(master, 44) + "/0/*)"};
    const std::string legacy_change{"pkh(" + OriginDescriptor(master, 45) + "/1/*)"};
    LoadActiveDescriptor(raw_wallet, legacy_receive, OutputType::LEGACY);
    LoadActiveDescriptor(raw_wallet, legacy_change, OutputType::LEGACY, true);

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    QAbstractItemModelTester active_tester{model.activeExports(), QAbstractItemModelTester::FailureReportingMode::QtTest};
    QAbstractItemModelTester inactive_tester{model.inactiveExports(), QAbstractItemModelTester::FailureReportingMode::QtTest};
    PumpAll(executor);

    const auto& exports = model.activeExports()->rows();
    QCOMPARE(exports.size(), size_t{4});
    QCOMPARE(model.activeExports()->count(), 4);
    QCOMPARE(model.activeExports()->idAt(0), QStringLiteral("bech32m"));
    QCOMPARE(exports.at(0).id, QStringLiteral("bech32m"));
    QVERIFY(!model.coversChange());
    QCOMPARE(model.sharedFingerprint(), QString::fromStdString(HexStr(std::span{master_id.begin(), 4})));
    QCOMPARE(model.activeExports()->data(model.activeExports()->index(0, 0), WalletDescriptorExportListModel::IdRole).toString(),
             QStringLiteral("bech32m"));
    QVERIFY(model.activeExports()->roleNames().contains(WalletDescriptorExportListModel::IdRole));
    QCOMPARE(model.activeExports()->roleNames().value(WalletDescriptorExportListModel::IdRole), QByteArray("exportId"));

    const std::string taproot{"tr(" + OriginDescriptor(master, 86) + "/<0;1>/*)"};
    const WalletDescriptorExport taproot_export{ExportFor(exports, QStringLiteral("bech32m"))};
    QCOMPARE(taproot_export.descriptor,
             QString::fromStdString(taproot + "#" + GetDescriptorChecksum(taproot)));
    QCOMPARE(taproot_export.extended_key,
             QString::fromStdString(EncodeExtPubKey(DeriveHardened(master, {86, 1, 0}).Neuter())));
    QCOMPARE(taproot_export.fingerprint,
             QString::fromStdString(HexStr(std::span{master_id.begin(), 4})));
    QCOMPARE(taproot_export.derivation_path, QStringLiteral("m/86h/1h/0h"));
    FlatSigningProvider provider;
    std::string error;
    QCOMPARE(Parse(taproot_export.descriptor.toStdString(), provider, error,
                   /*require_checksum=*/true).size(), 2U);
    QCOMPARE(taproot_export.script_name, QStringLiteral("tr"));
    QCOMPARE(taproot_export.receive_chain, QStringLiteral("0"));
    QCOMPARE(taproot_export.change_chain, QStringLiteral("1"));
    QVERIFY(taproot_export.covers_change);
    QVERIFY(taproot_export.parts.isValid());
    QCOMPARE(taproot_export.parts.opening, QStringLiteral("tr("));
    QCOMPARE(taproot_export.parts.origin + taproot_export.parts.key,
             QString::fromStdString(OriginDescriptor(master, 86)));
    QCOMPARE(taproot_export.parts.path, QStringLiteral("/<0;1>/*"));
    QCOMPARE(taproot_export.parts.closing, QStringLiteral(")"));
    QCOMPARE(taproot_export.parts.checksum, QString::fromStdString(GetDescriptorChecksum(taproot)));

    WalletDescriptorExportItem* taproot_item = model.exportForAddressType(QStringLiteral("bech32m"));
    QVERIFY(taproot_item != nullptr);
    QVERIFY(taproot_item->valid());
    QVERIFY(!taproot_item->hasPreviousKeys());
    QCOMPARE(taproot_item->descriptor(), taproot_export.descriptor);
    QVERIFY(taproot_item->hasDescriptorParts());
    QCOMPARE(taproot_item->partsOpening(), QStringLiteral("tr("));
    QCOMPARE(taproot_item->partsChecksum(), QString::fromStdString(GetDescriptorChecksum(taproot)));

    const WalletDescriptorExport segwit_export{ExportFor(exports, QStringLiteral("bech32"))};
    QVERIFY(segwit_export.descriptor.startsWith(QStringLiteral("wpkh([")) &&
            segwit_export.descriptor.contains(QStringLiteral("/<0;1>/*)#")));
    const QString vpub{segwit_export.extended_key};
    QVERIFY(vpub.startsWith(QStringLiteral("vpub")));
    const auto segwit_key{DecodeExtendedKey(QString::fromStdString(
        EncodeExtPubKey(DeriveHardened(master, {84, 1, 0}).Neuter())))};
    const auto vpub_key{DecodeExtendedKey(vpub)};
    QVERIFY(std::equal(segwit_key.begin() + 4, segwit_key.end(), vpub_key.begin() + 4, vpub_key.end()));

    // Without a change descriptor, an importer would use change addresses this wallet doesn't watch.
    const WalletDescriptorExport nested_export{ExportFor(exports, QStringLiteral("p2sh-segwit"))};
    QVERIFY(nested_export.extended_key.isEmpty());
    QVERIFY(nested_export.descriptor.startsWith(QStringLiteral("sh(wpkh([")));
    QVERIFY(nested_export.descriptor.contains(QStringLiteral("/0/*))#")));
    QCOMPARE(nested_export.change_chain, QString{});
    QVERIFY(!nested_export.covers_change);
    QVERIFY(nested_export.parts.isValid());
    QCOMPARE(nested_export.parts.opening, QStringLiteral("sh(wpkh("));
    QCOMPARE(nested_export.parts.path, QStringLiteral("/0/*"));
    QCOMPARE(nested_export.parts.closing, QStringLiteral("))"));
    QVERIFY(nested_export.descriptor.endsWith(QStringLiteral("#") + nested_export.parts.checksum));

    const WalletDescriptorExport legacy_export{ExportFor(exports, QStringLiteral("legacy"))};
    const QStringList legacy_lines{legacy_export.descriptor.split(QLatin1Char('\n'))};
    QCOMPARE(legacy_lines.size(), 2);
    QVERIFY(!legacy_export.parts.isValid());
    QVERIFY(legacy_lines.at(0).startsWith(QString::fromStdString(legacy_receive) + QLatin1Char('#')));
    QVERIFY(legacy_lines.at(1).startsWith(QString::fromStdString(legacy_change) + QLatin1Char('#')));
    QVERIFY(legacy_export.extended_key.isEmpty());
    QVERIFY(legacy_export.covers_change);

    wallet::CWallet branch_wallet{chain.get(), "watch-only-branch-test", nullptr};
    QVERIFY(branch_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));
    const std::string swapped{"wpkh(" + OriginDescriptor(master, 84)};
    LoadActiveDescriptor(branch_wallet, swapped + "/1/*)", OutputType::BECH32);
    LoadActiveDescriptor(branch_wallet, swapped + "/0/*)", OutputType::BECH32, true);
    auto branch_session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&branch_wallet));
    WalletDescriptorsModel branch_model{branch_session};
    PumpAll(executor);
    const WalletDescriptorExport swapped_export{ExportFor(branch_model.activeExports()->rows(), QStringLiteral("bech32"))};
    QCOMPARE(swapped_export.parts.path, QStringLiteral("/<1;0>/*"));
    QVERIFY(swapped_export.extended_key.isEmpty());
    QVERIFY(branch_model.coversChange());

    // A change chain this view can't read still keeps the key from being offered alone.
    wallet::CWallet unread_wallet{chain.get(), "watch-only-unread-change-test", nullptr};
    QVERIFY(unread_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));
    const std::string unread_receive{"wpkh(" + OriginDescriptor(master, 84) + "/0/*)"};
    const std::string unread_change{"wpkh(" + HexStr(DeriveHardened(master, {84, 1, 0}).key.GetPubKey()) + ")"};
    LoadActiveDescriptor(unread_wallet, unread_receive, OutputType::BECH32);
    LoadActiveDescriptor(unread_wallet, unread_change, OutputType::BECH32, true);
    auto unread_session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&unread_wallet));
    WalletDescriptorsModel unread_model{unread_session};
    PumpAll(executor);
    const WalletDescriptorExport unread_export{ExportFor(unread_model.activeExports()->rows(), QStringLiteral("bech32"))};
    QVERIFY(unread_export.extended_key.isEmpty());
    QVERIFY(!unread_export.parts.isValid());
    const QStringList unread_lines{unread_export.descriptor.split(QLatin1Char('\n'))};
    QCOMPARE(unread_lines.size(), 2);
    QVERIFY(unread_lines.at(0).startsWith(QString::fromStdString(unread_receive) + QLatin1Char('#')));
    QVERIFY(unread_lines.at(1).startsWith(QString::fromStdString(unread_change) + QLatin1Char('#')));
}

void WalletDescriptorsModelTests::descriptorExportsUseMainnetSlip132Prefixes()
{
    ChainSelectionGuard chain_guard{ChainType::MAIN};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-mainnet-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    for (const bool internal : {false, true}) {
        const std::string branch{internal ? "/1/*" : "/0/*"};
        LoadActiveDescriptor(raw_wallet, "tr(" + OriginDescriptor(master, 86) + branch + ")", OutputType::BECH32M, internal);
        LoadActiveDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(master, 84) + branch + ")", OutputType::BECH32, internal);
        LoadActiveDescriptor(raw_wallet, "sh(wpkh(" + OriginDescriptor(master, 49) + branch + "))", OutputType::P2SH_SEGWIT, internal);
        LoadActiveDescriptor(raw_wallet, "pkh(" + OriginDescriptor(master, 44) + branch + ")", OutputType::LEGACY, internal);
    }

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);

    const auto& exports = model.activeExports()->rows();
    QVERIFY(ExportFor(exports, QStringLiteral("bech32m")).extended_key.startsWith(QStringLiteral("xpub")));
    QVERIFY(ExportFor(exports, QStringLiteral("bech32")).extended_key.startsWith(QStringLiteral("zpub")));
    QVERIFY(ExportFor(exports, QStringLiteral("p2sh-segwit")).extended_key.startsWith(QStringLiteral("ypub")));
    QVERIFY(ExportFor(exports, QStringLiteral("legacy")).extended_key.startsWith(QStringLiteral("xpub")));
}

void WalletDescriptorsModelTests::descriptorExportsSkipMultiKeyDescriptors()
{
    ManualExecutor executor;
    {
        auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(nullptr));
        WalletDescriptorsModel model{session};
        PumpAll(executor);
        QVERIFY(model.activeExports()->isEmpty());
    }

    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-multisig-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const std::string first{EncodeExtPubKey(DeriveHardened(master, {48, 1, 0, 2}).Neuter())};
    const std::string second{EncodeExtPubKey(DeriveHardened(master, {48, 1, 1, 2}).Neuter())};
    LoadActiveDescriptor(raw_wallet, "wsh(multi(1," + first + "/0/*," + second + "/0/*))", OutputType::BECH32);
    LoadActiveDescriptor(raw_wallet, "tr(" + first + "/0/*,pk(" + second + "/0/*))", OutputType::BECH32M);

    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);
    QVERIFY(model.activeExports()->isEmpty());
}

void WalletDescriptorsModelTests::descriptorExportsIncludeUsedInactiveDescriptors()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-inactive-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    // Encrypting a wallet replaces its active descriptors with ones from a new seed.
    CExtKey old_master;
    old_master.SetSeed(std::array<std::byte, 32>{});
    CExtKey new_master;
    std::array<std::byte, 32> new_seed;
    new_seed.fill(std::byte{1});
    new_master.SetSeed(new_seed);
    const std::string old_segwit{"wpkh(" + OriginDescriptor(old_master, 84)};
    LoadDescriptor(raw_wallet, old_segwit + "/0/*)", {}, /*next_index=*/2);
    LoadDescriptor(raw_wallet, old_segwit + "/1/*)");
    LoadDescriptor(raw_wallet, "tr(" + OriginDescriptor(old_master, 86) + "/0/*)");
    LoadDescriptor(raw_wallet, "tr(" + OriginDescriptor(old_master, 86) + "/1/*)");
    const std::string old_legacy{"pkh(" + OriginDescriptor(old_master, 44) + "/0/*)"};
    LoadDescriptor(raw_wallet, old_legacy, {}, /*next_index=*/1);
    LoadActiveDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(new_master, 84) + "/0/*)", OutputType::BECH32);
    LoadActiveDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(new_master, 84) + "/1/*)", OutputType::BECH32, true);

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);

    QCOMPARE(model.activeExports()->count(), 1);
    const auto& inactive = model.inactiveExports()->rows();
    QCOMPARE(inactive.size(), size_t{2});
    QCOMPARE(model.inactiveExports()->count(), 2);
    QVERIFY(model.sharedFingerprint().isEmpty());
    QVERIFY(model.hasPreviousKeysFor(QStringLiteral("bech32")));
    QVERIFY(model.hasPreviousKeysFor(QStringLiteral("legacy")));
    QVERIFY(!model.hasPreviousKeysFor(QStringLiteral("bech32m")));
    QVERIFY(model.exportForAddressType(QStringLiteral("bech32"))->hasPreviousKeys());

    const std::string joined{old_segwit + "/<0;1>/*)"};
    const WalletDescriptorExport& segwit{inactive.at(0)};
    QCOMPARE(segwit.id, QStringLiteral("bech32"));
    QCOMPARE(segwit.descriptor, QString::fromStdString(joined + "#" + GetDescriptorChecksum(joined)));
    QCOMPARE(segwit.script_name, QStringLiteral("wpkh"));
    QCOMPARE(segwit.xpub,
             QString::fromStdString(EncodeExtPubKey(DeriveHardened(old_master, {84, 1, 0}).Neuter())));
    const CKeyID old_id{old_master.key.GetPubKey().GetID()};
    QCOMPARE(segwit.fingerprint, QString::fromStdString(HexStr(std::span{old_id.begin(), 4})));
    QVERIFY(segwit.covers_change);

    const WalletDescriptorExport& legacy{inactive.at(1)};
    QCOMPARE(legacy.id, QStringLiteral("legacy"));
    QVERIFY(!legacy.covers_change);
    QVERIFY(legacy.descriptor.startsWith(QString::fromStdString(old_legacy) + QLatin1Char('#')));
}

void WalletDescriptorsModelTests::canShowDescriptorsFollowsActiveDescriptors()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-availability-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);
    QVERIFY(!model.canShow());

    WalletDescriptorExportItem* bech32_item = model.exportForAddressType(QStringLiteral("bech32"));
    QVERIFY(!bech32_item->valid());
    QSignalSpy item_changed{bech32_item, &WalletDescriptorExportItem::changed};
    QSignalSpy changed{&model, &WalletDescriptorsModel::changed};
    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    LoadActiveDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(master, 84) + "/0/*)", OutputType::BECH32);
    PumpAll(executor);
    QVERIFY(changed.count() > 0);
    QVERIFY(item_changed.count() > 0);
    QVERIFY(bech32_item->valid());
    QVERIFY(model.canShow());
}

void WalletDescriptorsModelTests::canShowDescriptorsWithOnlyPreviousKeys()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-previous-keys-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    LoadDescriptor(raw_wallet, "pkh(" + OriginDescriptor(master, 44) + "/0/*)");
    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);
    QVERIFY(!model.canShow());

    // No active descriptor is left, as after deactivating one over RPC.
    LoadDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(master, 84) + "/0/*)", {}, /*next_index=*/2);
    model.refresh();
    PumpAll(executor);
    QVERIFY(model.activeExports()->isEmpty());
    QCOMPARE(model.inactiveExports()->count(), 1);
    QVERIFY(model.canShow());
}

void WalletDescriptorsModelTests::descriptorExportsChangeWhenAPreviousKeyReceives()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "watch-only-previous-key-receives-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const std::string previous{"wpkh(" + OriginDescriptor(master, 84) + "/0/*)"};
    LoadDescriptor(raw_wallet, previous);

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);
    QVERIFY(!model.canShow());

    QSignalSpy changed{&model, &WalletDescriptorsModel::changed};
    // Receiving moves next_index without a can-get-addresses change.
    LoadDescriptor(raw_wallet, previous, {}, /*next_index=*/1);
    PumpAll(executor);
    QCOMPARE(changed.count(), 0);
    raw_wallet.NotifyTransactionChanged(Txid::FromUint256(uint256::ONE), CT_NEW);
    PumpAll(executor);
    QCOMPARE(changed.count(), 1);
    QVERIFY(model.canShow());
    QCOMPARE(model.inactiveExports()->count(), 1);

    // Once every inactive descriptor is used, subsequent transactions do not rescan.
    QCOMPARE(executor.pending(), size_t{0});
    raw_wallet.NotifyTransactionChanged(Txid::FromUint256(uint256::ONE), CT_UPDATED);
    QCOMPARE(executor.pending(), size_t{0});
}

void WalletDescriptorsModelTests::descriptorImportJsonListsEveryPublicDescriptor()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "descriptor-import-json-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS));

    CExtKey old_master;
    old_master.SetSeed(std::array<std::byte, 32>{});
    CExtKey new_master;
    std::array<std::byte, 32> new_seed;
    new_seed.fill(std::byte{1});
    new_master.SetSeed(new_seed);
    const std::string old_receive{"wpkh(" + OriginDescriptor(old_master, 84) + "/0/*)"};
    LoadDescriptor(raw_wallet, old_receive, {}, /*next_index=*/2);
    const std::string new_receive{"wpkh(" + OriginDescriptor(new_master, 84) + "/0/*)"};
    const std::string new_change{"wpkh(" + OriginDescriptor(new_master, 84) + "/1/*)"};
    LoadActiveDescriptor(raw_wallet, new_receive, OutputType::BECH32);
    LoadActiveDescriptor(raw_wallet, new_change, OutputType::BECH32, /*internal=*/true);
    // A migrated wallet's old HD chain derives hardened children, which needs the private key.
    const CKeyID old_id{old_master.key.GetPubKey().GetID()};
    LoadDescriptor(raw_wallet, "pkh(" + EncodeExtPubKey(old_master.Neuter()) + "/0h/0h/*h)", {{old_id, old_master.key}});

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    model.ensureImportData();
    PumpAll(executor);

    QCOMPARE(model.omittedImportCount(), 1);
    UniValue parsed;
    QVERIFY(parsed.read(model.importJson().toStdString()));
    QVERIFY(parsed.isArray());
    QCOMPARE(parsed.size(), size_t{3});

    std::map<std::string, UniValue> by_descriptor;
    for (const UniValue& item : parsed.getValues()) {
        const std::string desc{item["desc"].get_str()};
        QVERIFY(desc.find("prv") == std::string::npos);
        const auto checksum{desc.rfind('#')};
        QVERIFY(checksum != std::string::npos);
        by_descriptor.emplace(desc.substr(0, checksum), item);
    }
    std::vector<std::string> order;
    for (const UniValue& item : parsed.getValues()) order.push_back(item["desc"].get_str());
    QVERIFY(std::ranges::is_sorted(order));

    const UniValue& old_item{by_descriptor.at(old_receive)};
    QCOMPARE(old_item["active"].get_bool(), false);
    QVERIFY(old_item["internal"].isNull());
    QCOMPARE(old_item["next_index"].getInt<int>(), 2);
    QCOMPARE(old_item["timestamp"].getInt<int64_t>(), int64_t{0});
    QVERIFY(old_item["range"].isArray());

    QCOMPARE(by_descriptor.at(new_receive)["active"].get_bool(), true);
    QCOMPARE(by_descriptor.at(new_receive)["internal"].get_bool(), false);
    QCOMPARE(by_descriptor.at(new_change)["internal"].get_bool(), true);
}

void WalletDescriptorsModelTests::descriptorImportJsonImportsWithoutPrivateKeys()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "descriptor-import-round-trip-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const CKeyID master_id{master.key.GetPubKey().GetID()};
    // With -keypool=1, handing out an address leaves next_index at the end of the range.
    const std::string receive{"wpkh(" + OriginDescriptor(master, 84) + "/0/*)"};
    const uint256 receive_id{LoadDescriptor(raw_wallet, receive, {}, /*next_index=*/1, /*range_end=*/1)};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.LoadActiveScriptPubKeyMan(receive_id, OutputType::BECH32, /*internal=*/false);
    }
    LoadActiveDescriptor(raw_wallet, "wpkh(" + OriginDescriptor(master, 84) + "/1/*)", OutputType::BECH32, /*internal=*/true);
    // addhdkey stores an unused() descriptor, which has no addresses.
    CExtKey hd_key;
    std::array<std::byte, 32> hd_seed;
    hd_seed.fill(std::byte{2});
    hd_key.SetSeed(hd_seed);
    LoadDescriptor(raw_wallet, "unused(" + EncodeExtPubKey(hd_key.Neuter()) + ")", {{hd_key.key.GetPubKey().GetID(), hd_key.key}});
    LoadDescriptor(raw_wallet, "pkh(" + EncodeExtPubKey(master.Neuter()) + "/0h/0h/*h)", {{master_id, master.key}});

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    model.ensureImportData();
    PumpAll(executor);

    QCOMPARE(model.omittedImportCount(), 1);
    UniValue parsed;
    QVERIFY(parsed.read(model.importJson().toStdString()));
    QCOMPARE(parsed.size(), size_t{2});

    wallet::CWallet watch_wallet{chain.get(), "descriptor-import-round-trip-watch", wallet::MakeInMemoryWalletDatabase()};
    QVERIFY(watch_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS));
    LOCK(watch_wallet.cs_wallet);
    for (const UniValue& item : parsed.getValues()) {
        wallet::ImportDescriptorRequest request;
        request.descriptor = item["desc"].get_str();
        request.timestamp = item["timestamp"].getInt<int64_t>();
        request.active = item["active"].get_bool();
        if (!item["internal"].isNull()) request.internal = item["internal"].get_bool();
        if (!item["range"].isNull()) {
            request.range = std::make_pair(item["range"][0].getInt<int64_t>(), item["range"][1].getInt<int64_t>());
        }
        if (!item["next_index"].isNull()) request.next_index = item["next_index"].getInt<int64_t>();
        const wallet::ImportResult result{wallet::ImportDescriptor(watch_wallet, request)};
        QVERIFY2(!result.has_error(), result.error ? result.error->wallet_error.message.original.c_str() : "");
    }

    const auto* imported = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(
        watch_wallet.GetScriptPubKeyMan(OutputType::BECH32, /*internal=*/false));
    QVERIFY(imported);
    LOCK(imported->cs_desc_man);
    QCOMPARE(imported->GetWalletDescriptor().GetNext(), 1);
}

void WalletDescriptorsModelTests::ensureImportDataRefreshesActiveNextIndex()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "descriptor-import-next-index-test", nullptr};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS));

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const std::string receive{"wpkh(" + OriginDescriptor(master, 84) + "/0/*)"};
    const uint256 receive_id{LoadDescriptor(raw_wallet, receive, {}, /*next_index=*/1, /*range_end=*/10)};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.LoadActiveScriptPubKeyMan(receive_id, OutputType::BECH32, /*internal=*/false);
    }

    auto read_next_index = [](const QString& json) -> int64_t {
        UniValue parsed;
        if (!parsed.read(json.toStdString()) || parsed.size() != 1) return -1;
        return parsed[0]["next_index"].getInt<int64_t>();
    };

    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<DescriptorMockWallet>(&raw_wallet));
    WalletDescriptorsModel model{session};
    PumpAll(executor);

    model.ensureImportData();
    QVERIFY(model.importDataLoading());
    PumpAll(executor);
    QVERIFY(!model.importDataLoading());
    QCOMPARE(read_next_index(model.importJson()), int64_t{1});

    // Advance next_index on the already-active descriptor and supersede an in-flight refresh.
    LoadDescriptor(raw_wallet, receive, {}, /*next_index=*/2, /*range_end=*/10);
    model.ensureImportData();
    QVERIFY(model.importDataLoading());
    LoadDescriptor(raw_wallet, receive, {}, /*next_index=*/3, /*range_end=*/10);
    model.ensureImportData();
    QVERIFY(model.importDataLoading());

    // Step only the superseded work item: loading must stay true and stale JSON must not publish.
    QVERIFY(executor.step());
    QCoreApplication::processEvents();
    QVERIFY(model.importDataLoading());
    QCOMPARE(read_next_index(model.importJson()), int64_t{1});

    PumpAll(executor);
    QVERIFY(!model.importDataLoading());
    QCOMPARE(read_next_index(model.importJson()), int64_t{3});
}

BITCOINQML_REGISTER_QT_TEST(WalletDescriptorsModelTests)
#include <test_walletdescriptorsmodel.moc>
