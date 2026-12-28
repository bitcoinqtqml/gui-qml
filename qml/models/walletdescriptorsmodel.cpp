// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletdescriptorsmodel.h>

#include <qml/guithread.h>

#include <base58.h>
#include <interfaces/handler.h>
#include <interfaces/wallet.h>
#include <outputtype.h>
#include <pubkey.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <sync.h>
#include <univalue.h>
#include <wallet/export.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/wallet.h>

#include <algorithm>
#include <array>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <vector>

#include <QPointer>
#include <QRegularExpression>

namespace {

constexpr std::array DESCRIPTOR_EXPORT_TYPES{
    OutputType::BECH32M,
    OutputType::BECH32,
    OutputType::P2SH_SEGWIT,
    OutputType::LEGACY,
};

QString OutputTypeId(OutputType type)
{
    return QString::fromStdString(FormatOutputType(type));
}

QString OutputTypeLabel(OutputType type)
{
    switch (type) {
    case OutputType::BECH32M:
        return QObject::tr("Bech32m (Taproot)");
    case OutputType::BECH32:
        return QObject::tr("Bech32 (SegWit)");
    case OutputType::P2SH_SEGWIT:
        return QObject::tr("Base58 (P2SH-SegWit)");
    case OutputType::LEGACY:
        return QObject::tr("Base58 (Legacy)");
    case OutputType::UNKNOWN:
        return {};
    }
    return {};
}

QString OutputTypeDescription(OutputType type)
{
    switch (type) {
    case OutputType::BECH32M:
        return QObject::tr("Lower fees · Better privacy");
    case OutputType::BECH32:
        return QObject::tr("Lower fees · Widely supported");
    case OutputType::P2SH_SEGWIT:
        return QObject::tr("Higher fees · Backward compatible");
    case OutputType::LEGACY:
        return QObject::tr("Higher fees · Not recommended");
    case OutputType::UNKNOWN:
        return {};
    }
    return {};
}

struct SingleKeyDescriptor {
    QString descriptor;
    QString script;
    QString origin;
    QString fingerprint;
    QString derivation_path;
    QString xpub;
    QString branch;
    QString closing;
    QString checksum;
};

// Matches a normalized single-key descriptor such as wpkh([fp/84h/0h/0h]xpub/0/*).
std::optional<SingleKeyDescriptor> ParseSingleKeyDescriptor(const wallet::ScriptPubKeyMan* spk_man)
{
    const auto* descriptor_spk_man = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(spk_man);
    std::string descriptor;
    if (!descriptor_spk_man || !descriptor_spk_man->GetDescriptorString(descriptor, /*priv=*/false)) {
        return std::nullopt;
    }

    static const QRegularExpression single_key_descriptor{QStringLiteral(
        R"(^((?:pkh|wpkh|sh\(wpkh|tr)\())"
        R"((\[([0-9a-f]{8})((?:/[0-9]+[h']?)*)\])?)"
        R"(([xt]pub[1-9A-HJ-NP-Za-km-z]+)((?:/[0-9]+)*)/\*(\)+)(?:#([0-9a-z]{8}))?$)")};
    const QRegularExpressionMatch match{single_key_descriptor.match(QString::fromStdString(descriptor))};
    if (!match.hasMatch()) return std::nullopt;

    return SingleKeyDescriptor{
        .descriptor = match.captured(0),
        .script = match.captured(1),
        .origin = match.captured(2),
        .fingerprint = match.captured(3),
        .derivation_path = match.captured(2).isEmpty() ? QString{} : QStringLiteral("m") + match.captured(4),
        .xpub = match.captured(5),
        .branch = match.captured(6),
        .closing = match.captured(7),
        .checksum = match.captured(8),
    };
}

struct WatchOnlyDescriptor {
    QString text;
    // Empty when receive and change could not be joined and are listed separately.
    QVariantMap parts;
};

// Joins the receive and change chains into one BIP 389 multipath descriptor.
WatchOnlyDescriptor MakeWatchOnlyDescriptor(const SingleKeyDescriptor& receive,
                                            const std::optional<SingleKeyDescriptor>& change)
{
    QString path{receive.branch + QStringLiteral("/*")};
    QString checksum{receive.checksum};
    QString text{receive.descriptor};
    if (change) {
        static const QRegularExpression single_step{QStringLiteral(R"(^/[0-9]+$)")};
        if (change->script != receive.script || change->origin != receive.origin || change->xpub != receive.xpub ||
            !single_step.match(receive.branch).hasMatch() || !single_step.match(change->branch).hasMatch()) {
            return {.text = receive.descriptor + QLatin1Char('\n') + change->descriptor, .parts = {}};
        }
        path = QStringLiteral("/<%1;%2>/*").arg(receive.branch.mid(1), change->branch.mid(1));
        const std::string descriptor{QString{receive.script + receive.origin + receive.xpub + path + receive.closing}.toStdString()};
        checksum = QString::fromStdString(GetDescriptorChecksum(descriptor));
        text = QString::fromStdString(descriptor) + QLatin1Char('#') + checksum;
    }

    QVariantMap parts;
    parts.insert(QStringLiteral("opening"), receive.script);
    parts.insert(QStringLiteral("origin"), receive.origin);
    parts.insert(QStringLiteral("key"), receive.xpub);
    parts.insert(QStringLiteral("path"), path);
    parts.insert(QStringLiteral("closing"), receive.closing);
    parts.insert(QStringLiteral("checksum"), checksum);
    return {.text = text, .parts = parts};
}

std::optional<OutputType> SingleKeyOutputType(const QString& script)
{
    if (script == QLatin1String("tr(")) return OutputType::BECH32M;
    if (script == QLatin1String("wpkh(")) return OutputType::BECH32;
    if (script == QLatin1String("sh(wpkh(")) return OutputType::P2SH_SEGWIT;
    if (script == QLatin1String("pkh(")) return OutputType::LEGACY;
    return std::nullopt;
}

QString DescriptorScriptName(OutputType type)
{
    switch (type) {
    case OutputType::BECH32M:
        return QStringLiteral("tr");
    case OutputType::BECH32:
        return QStringLiteral("wpkh");
    case OutputType::P2SH_SEGWIT:
        return QStringLiteral("sh(wpkh)");
    case OutputType::LEGACY:
        return QStringLiteral("pkh");
    case OutputType::UNKNOWN:
        return {};
    }
    return {};
}

// SLIP-132 prefixes (ypub, zpub, ...) tell xpub-only wallets which script type to derive.
QString Slip132ExtendedKey(const QString& xpub, OutputType type)
{
    using Version = std::array<unsigned char, 4>;
    static constexpr Version MAINNET_XPUB{0x04, 0x88, 0xb2, 0x1e};
    Version mainnet;
    Version testnet;
    switch (type) {
    case OutputType::P2SH_SEGWIT:
        mainnet = {0x04, 0x9d, 0x7c, 0xb2};
        testnet = {0x04, 0x4a, 0x52, 0x62};
        break;
    case OutputType::BECH32:
        mainnet = {0x04, 0xb2, 0x47, 0x46};
        testnet = {0x04, 0x5f, 0x1c, 0xf6};
        break;
    default:
        return xpub;
    }

    std::vector<unsigned char> data;
    if (!DecodeBase58Check(xpub.toStdString(), data, BIP32_EXTKEY_WITH_VERSION_SIZE) ||
        data.size() != BIP32_EXTKEY_WITH_VERSION_SIZE) {
        return {};
    }
    const Version& version{std::equal(MAINNET_XPUB.begin(), MAINNET_XPUB.end(), data.begin()) ? mainnet : testnet};
    std::copy(version.begin(), version.end(), data.begin());
    return QString::fromStdString(EncodeBase58Check(data));
}

std::vector<std::pair<uint256, bool>> SnapshotDescriptorState(const wallet::CWallet& raw_wallet)
{
    std::vector<std::pair<uint256, bool>> state;
    LOCK(raw_wallet.cs_wallet);
    for (const OutputType type : DESCRIPTOR_EXPORT_TYPES) {
        for (const bool internal : {false, true}) {
            const wallet::ScriptPubKeyMan* spk_man{raw_wallet.GetScriptPubKeyMan(type, internal)};
            state.emplace_back(spk_man ? spk_man->GetID() : uint256{}, true);
        }
    }
    const auto active_end{state.size()};
    for (const wallet::ScriptPubKeyMan* spk_man : raw_wallet.GetAllScriptPubKeyMans()) {
        const auto* desc_man = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(spk_man);
        if (!desc_man || raw_wallet.IsActiveScriptPubKeyMan(*desc_man)) continue;
        LOCK(desc_man->cs_desc_man);
        state.emplace_back(desc_man->GetID(), desc_man->GetWalletDescriptor().GetNext() > 0);
    }
    std::sort(state.begin() + static_cast<std::ptrdiff_t>(active_end), state.end());
    return state;
}

QVariantList BuildActiveExports(const wallet::CWallet& raw_wallet)
{
    QVariantList exports;
    LOCK(raw_wallet.cs_wallet);
    for (const OutputType type : DESCRIPTOR_EXPORT_TYPES) {
        const auto receive = ParseSingleKeyDescriptor(raw_wallet.GetScriptPubKeyMan(type, /*internal=*/false));
        if (!receive) continue;
        const wallet::ScriptPubKeyMan* change_man{raw_wallet.GetScriptPubKeyMan(type, /*internal=*/true)};
        const auto change = ParseSingleKeyDescriptor(change_man);
        // A change chain in another form is listed as it is, and no single key covers it.
        const bool change_unreadable{change_man && !change};
        QVariantMap item;
        item.insert(QStringLiteral("id"), OutputTypeId(type));
        item.insert(QStringLiteral("label"), OutputTypeLabel(type));
        item.insert(QStringLiteral("description"), OutputTypeDescription(type));
        WatchOnlyDescriptor descriptor{MakeWatchOnlyDescriptor(*receive, change)};
        if (change_unreadable) {
            std::string change_text;
            const auto* change_desc_man = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(change_man);
            if (change_desc_man && !change_desc_man->GetDescriptorString(change_text, /*priv=*/false)) {
                change_text.clear();
            }
            descriptor = {
                .text = change_text.empty()
                    ? receive->descriptor
                    : receive->descriptor + QLatin1Char('\n') + QString::fromStdString(change_text),
                .parts = {},
            };
        }
        item.insert(QStringLiteral("scriptName"), DescriptorScriptName(type));
        item.insert(QStringLiteral("descriptor"), descriptor.text);
        item.insert(QStringLiteral("descriptorParts"), descriptor.parts);
        item.insert(QStringLiteral("receiveChain"), receive->branch.mid(1));
        item.insert(QStringLiteral("changeChain"), change ? change->branch.mid(1) : QString{});
        item.insert(QStringLiteral("coversChange"), change.has_value() || descriptor.text.contains(QLatin1Char('\n')));
        item.insert(QStringLiteral("xpub"), receive->xpub);
        // A bare key implies /0/* and /1/*, so any other layout needs the descriptor.
        const bool key_covers_both{!change_unreadable && receive->branch == QLatin1String("/0") &&
                                   change && !descriptor.parts.isEmpty() && change->branch == QLatin1String("/1")};
        item.insert(QStringLiteral("extendedKey"), key_covers_both ? Slip132ExtendedKey(receive->xpub, type) : QString{});
        item.insert(QStringLiteral("fingerprint"), receive->fingerprint);
        item.insert(QStringLiteral("derivationPath"), receive->derivation_path);
        exports.append(item);
    }
    return exports;
}

QVariantList BuildInactiveExports(const wallet::CWallet& raw_wallet)
{
    struct Inactive {
        SingleKeyDescriptor descriptor;
        OutputType type;
        bool used;
    };
    std::vector<Inactive> found;
    LOCK(raw_wallet.cs_wallet);
    for (const wallet::ScriptPubKeyMan* spk_man : raw_wallet.GetAllScriptPubKeyMans()) {
        if (raw_wallet.IsActiveScriptPubKeyMan(*spk_man)) continue;
        const auto descriptor = ParseSingleKeyDescriptor(spk_man);
        const auto type = descriptor ? SingleKeyOutputType(descriptor->script) : std::nullopt;
        if (!type) continue;
        const auto& desc_man = static_cast<const wallet::DescriptorScriptPubKeyMan&>(*spk_man);
        LOCK(desc_man.cs_desc_man);
        found.push_back({*descriptor, *type, desc_man.GetWalletDescriptor().GetNext() > 0});
    }
    std::ranges::sort(found, {}, [](const Inactive& item) {
        return std::tuple{std::ranges::find(DESCRIPTOR_EXPORT_TYPES, item.type) - DESCRIPTOR_EXPORT_TYPES.begin(),
                          item.descriptor.origin, item.descriptor.xpub, item.descriptor.branch};
    });

    QVariantList exports;
    const auto append = [&](const Inactive& receive, const std::optional<SingleKeyDescriptor>& change) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), OutputTypeId(receive.type));
        item.insert(QStringLiteral("label"), OutputTypeLabel(receive.type));
        item.insert(QStringLiteral("scriptName"), DescriptorScriptName(receive.type));
        item.insert(QStringLiteral("descriptor"), MakeWatchOnlyDescriptor(receive.descriptor, change).text);
        item.insert(QStringLiteral("coversChange"), change.has_value());
        item.insert(QStringLiteral("xpub"), receive.descriptor.xpub);
        item.insert(QStringLiteral("fingerprint"), receive.descriptor.fingerprint);
        exports.append(item);
    };
    for (auto it = found.begin(); it != found.end();) {
        const auto end = std::find_if(it, found.end(), [&](const Inactive& item) {
            return item.type != it->type || item.descriptor.origin != it->descriptor.origin ||
                   item.descriptor.xpub != it->descriptor.xpub;
        });
        // next_index only moves once an address is handed out or seen in a transaction.
        if (std::any_of(it, end, [](const Inactive& item) { return item.used; })) {
            if (end - it == 2) {
                append(*it, std::next(it)->descriptor);
            } else {
                std::for_each(it, end, [&](const Inactive& item) { append(item, std::nullopt); });
            }
        }
        it = end;
    }
    return exports;
}

enum class PublicImport { Importable, NeedsPrivateKeys, NoScripts };

PublicImport ClassifyPublicImport(const std::string& descriptor)
{
    FlatSigningProvider keys;
    std::string error;
    const auto parsed{Parse(descriptor, keys, error, /*require_checksum=*/false)};
    if (parsed.empty()) return PublicImport::NeedsPrivateKeys;
    // unused(), as addhdkey adds, has no addresses, and a wallet without
    // private keys rejects it.
    if (std::ranges::any_of(parsed, [](const auto& desc) { return !desc->HasScripts(); })) {
        return PublicImport::NoScripts;
    }
    // Hardened derivation after the key, as in a migrated wallet's old HD chain,
    // needs the private key, so importdescriptors rejects the public form.
    const bool expands{std::ranges::all_of(parsed, [&](const auto& desc) {
        std::vector<CScript> scripts;
        FlatSigningProvider out;
        return desc->Expand(0, keys, scripts, out);
    })};
    return expands ? PublicImport::Importable : PublicImport::NeedsPrivateKeys;
}

struct ImportSnapshot {
    QString json;
    int omitted{0};
};

// Every descriptor in the same form as listdescriptors, ready for importdescriptors.
ImportSnapshot BuildImportSnapshot(const wallet::CWallet& raw_wallet)
{
    size_t omitted{0};
    std::vector<wallet::WalletDescInfo> importable;
    {
        LOCK(raw_wallet.cs_wallet);
        auto exported{wallet::ExportDescriptors(raw_wallet, /*export_private=*/false)};
        if (!exported) return {};
        for (wallet::WalletDescInfo& info : *exported) {
            switch (ClassifyPublicImport(info.descriptor)) {
            case PublicImport::Importable:
                importable.push_back(std::move(info));
                break;
            case PublicImport::NeedsPrivateKeys:
                ++omitted;
                break;
            case PublicImport::NoScripts:
                break;
            }
        }
    }
    std::ranges::sort(importable, {}, &wallet::WalletDescInfo::descriptor);

    ImportSnapshot snapshot;
    snapshot.omitted = static_cast<int>(omitted);
    if (importable.empty()) return snapshot;

    UniValue descriptors{UniValue::VARR};
    for (const wallet::WalletDescInfo& info : importable) {
        UniValue item{UniValue::VOBJ};
        item.pushKV("desc", info.descriptor);
        // The import rescans from here, so "now" would miss older transactions.
        item.pushKV("timestamp", info.creation_time);
        item.pushKV("active", info.active);
        if (info.internal) item.pushKV("internal", *info.internal);
        if (info.range) {
            UniValue range{UniValue::VARR};
            range.push_back(info.range->first);
            // A used-up range ends before next_index, which importdescriptors rejects.
            range.push_back(std::max(info.range->second - 1, info.next_index));
            item.pushKV("range", std::move(range));
            item.pushKV("next_index", info.next_index);
        }
        descriptors.push_back(std::move(item));
    }
    snapshot.json = QString::fromStdString(descriptors.write(2));
    return snapshot;
}

} // namespace

WalletDescriptorsModel::WalletDescriptorsModel(std::shared_ptr<WalletSession> session, QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
{
    if (m_session) {
        m_refresh_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::Coalesce);
        m_import_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(),
            execution::SingleFlightPolicy::CancelPrevious,
            [this] { Q_EMIT importDataChanged(); });

        const QPointer<WalletDescriptorsModel> guard{this};
        // Core signals this when the active descriptors change.
        m_session->registerHandler([guard](interfaces::Wallet& wallet) {
            return wallet.handleCanGetAddressesChanged([guard] {
                guithread::PostToGui([guard] {
                    if (guard && !guard->m_stopping) guard->refresh();
                });
            });
        });
        // A payment to a previous key can advance next_index so it counts as used.
        m_session->registerHandler([guard](interfaces::Wallet& wallet) {
            return wallet.handleTransactionChanged([guard](const Txid&, ChangeType) {
                guithread::PostToGui([guard] {
                    if (guard && !guard->m_stopping) guard->refresh();
                });
            });
        });
        refresh();
    }
}

WalletDescriptorsModel::~WalletDescriptorsModel()
{
    stop();
}

void WalletDescriptorsModel::stop()
{
    m_stopping = true;
    if (m_refresh_task) m_refresh_task->stop();
    if (m_import_task) m_import_task->stop();
    m_session.reset();
}

void WalletDescriptorsModel::refresh()
{
    if (m_stopping || !m_session || !m_refresh_task) return;

    struct ExportsSnapshot {
        bool changed{false};
        QVariantList active;
        QVariantList inactive;
    };

    auto strand_state = m_strand_state;
    m_session->run(*m_refresh_task, [strand_state](interfaces::Wallet& wallet) -> ExportsSnapshot {
        ExportsSnapshot out;
        const wallet::CWallet* raw_wallet = wallet.wallet();
        if (!raw_wallet) {
            if (!strand_state->initialized || !strand_state->descriptor_state.empty()) {
                strand_state->initialized = true;
                strand_state->descriptor_state.clear();
                out.changed = true;
            }
            return out;
        }
        auto state = SnapshotDescriptorState(*raw_wallet);
        if (strand_state->initialized && state == strand_state->descriptor_state) {
            return out;
        }
        strand_state->initialized = true;
        strand_state->descriptor_state = std::move(state);
        out.changed = true;
        out.active = BuildActiveExports(*raw_wallet);
        out.inactive = BuildInactiveExports(*raw_wallet);
        return out;
    }, [this](ExportsSnapshot out) {
        if (m_stopping || !out.changed) return;
        m_active_exports = std::move(out.active);
        m_inactive_exports = std::move(out.inactive);
        m_can_show = !m_active_exports.isEmpty() || !m_inactive_exports.isEmpty();
        Q_EMIT changed();
        if (m_import_data_requested) {
            refreshImportData();
        }
    });
}

void WalletDescriptorsModel::ensureImportData()
{
    if (m_stopping || !m_session || !m_import_task) return;
    m_import_data_requested = true;
    refreshImportData();
}

void WalletDescriptorsModel::refreshImportData()
{
    if (m_stopping || !m_session || !m_import_task) return;
    m_session->run(*m_import_task, [](interfaces::Wallet& wallet) -> ImportSnapshot {
        const wallet::CWallet* raw_wallet = wallet.wallet();
        if (!raw_wallet) return {};
        return BuildImportSnapshot(*raw_wallet);
    }, [this](ImportSnapshot snapshot) {
        if (m_stopping) return;
        m_omitted_import_count = snapshot.omitted;
        m_import_json = std::move(snapshot.json);
        Q_EMIT importDataChanged();
    });
}

QVariantMap WalletDescriptorsModel::exportForAddressType(const QString& address_type) const
{
    for (const QVariant& entry : m_active_exports) {
        const QVariantMap item = entry.toMap();
        if (item.value(QStringLiteral("id")).toString() == address_type) {
            return item;
        }
    }
    return {};
}

bool WalletDescriptorsModel::hasPreviousKeysFor(const QString& address_type) const
{
    for (const QVariant& entry : m_inactive_exports) {
        if (entry.toMap().value(QStringLiteral("id")).toString() == address_type) {
            return true;
        }
    }
    return false;
}
