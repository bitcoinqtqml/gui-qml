// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/walletdescriptorsmodel.h>

#include <qml/guithread.h>
#include <qml/models/listdiff.h>
#include <qml/util.h>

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
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <QRegularExpression>

namespace {

constexpr std::array DESCRIPTOR_EXPORT_TYPES{
    OutputType::BECH32M,
    OutputType::BECH32,
    OutputType::P2SH_SEGWIT,
    OutputType::LEGACY,
};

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
    // Invalid when receive and change could not be joined and are listed separately.
    WalletDescriptorParts parts;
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

    return {
        .text = text,
        .parts = WalletDescriptorParts{
            .opening = receive.script,
            .origin = receive.origin,
            .key = receive.xpub,
            .path = path,
            .closing = receive.closing,
            .checksum = checksum,
        },
    };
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

std::vector<WalletDescriptorExport> BuildActiveExports(const wallet::CWallet& raw_wallet)
{
    std::vector<WalletDescriptorExport> exports;
    LOCK(raw_wallet.cs_wallet);
    for (const OutputType type : DESCRIPTOR_EXPORT_TYPES) {
        const auto receive = ParseSingleKeyDescriptor(raw_wallet.GetScriptPubKeyMan(type, /*internal=*/false));
        if (!receive) continue;
        const wallet::ScriptPubKeyMan* change_man{raw_wallet.GetScriptPubKeyMan(type, /*internal=*/true)};
        const auto change = ParseSingleKeyDescriptor(change_man);
        // A change chain in another form is listed as it is, and no single key covers it.
        const bool change_unreadable{change_man && !change};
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
        // A bare key implies /0/* and /1/*, so any other layout needs the descriptor.
        const bool key_covers_both{!change_unreadable && receive->branch == QLatin1String("/0") &&
                                   change && descriptor.parts.isValid() && change->branch == QLatin1String("/1")};
        const QString id{QmlUtil::OutputTypeId(type)};
        exports.push_back(WalletDescriptorExport{
            .row_key = id,
            .id = id,
            .label = QmlUtil::OutputTypeLabel(type),
            .description = OutputTypeDescription(type),
            .script_name = DescriptorScriptName(type),
            .descriptor = descriptor.text,
            .parts = std::move(descriptor.parts),
            .receive_chain = receive->branch.mid(1),
            .change_chain = change ? change->branch.mid(1) : QString{},
            .covers_change = change.has_value() || descriptor.text.contains(QLatin1Char('\n')),
            .xpub = receive->xpub,
            .extended_key = key_covers_both ? Slip132ExtendedKey(receive->xpub, type) : QString{},
            .fingerprint = receive->fingerprint,
            .derivation_path = receive->derivation_path,
        });
    }
    return exports;
}

std::vector<WalletDescriptorExport> BuildInactiveExports(const wallet::CWallet& raw_wallet)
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

    std::vector<WalletDescriptorExport> exports;
    std::set<QString> seen_keys;
    const auto append = [&](const Inactive& receive, const std::optional<SingleKeyDescriptor>& change) {
        const QString descriptor_text{MakeWatchOnlyDescriptor(receive.descriptor, change).text};
        QString row_key{descriptor_text};
        int suffix{1};
        while (!seen_keys.insert(row_key).second) {
            row_key = QStringLiteral("%1#%2").arg(descriptor_text).arg(suffix++);
        }
        exports.push_back(WalletDescriptorExport{
            .row_key = std::move(row_key),
            .id = QmlUtil::OutputTypeId(receive.type),
            .label = QmlUtil::OutputTypeLabel(receive.type),
            .description = {},
            .script_name = DescriptorScriptName(receive.type),
            .descriptor = descriptor_text,
            .parts = {},
            .receive_chain = {},
            .change_chain = {},
            .covers_change = change.has_value(),
            .xpub = receive.descriptor.xpub,
            .extended_key = {},
            .fingerprint = receive.descriptor.fingerprint,
            .derivation_path = {},
        });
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

const WalletDescriptorExport* FindExportById(const std::vector<WalletDescriptorExport>& exports, const QString& address_type)
{
    for (const WalletDescriptorExport& entry : exports) {
        if (entry.id == address_type) return &entry;
    }
    return nullptr;
}

bool HasExportWithId(const std::vector<WalletDescriptorExport>& exports, const QString& address_type)
{
    return FindExportById(exports, address_type) != nullptr;
}

bool ExportsEqual(const WalletDescriptorExport* left, const WalletDescriptorExport* right)
{
    if (left == nullptr && right == nullptr) return true;
    if (left == nullptr || right == nullptr) return false;
    return *left == *right;
}

bool ComputeAllCoverChange(const std::vector<WalletDescriptorExport>& active,
                           const std::vector<WalletDescriptorExport>& inactive)
{
    if (active.empty() && inactive.empty()) return false;
    const auto covers = [](const WalletDescriptorExport& item) { return item.covers_change; };
    return std::ranges::all_of(active, covers) && std::ranges::all_of(inactive, covers);
}

QString ComputeSharedFingerprint(const std::vector<WalletDescriptorExport>& active,
                                 const std::vector<WalletDescriptorExport>& inactive)
{
    const WalletDescriptorExport* first = !active.empty() ? &active.front()
        : (!inactive.empty() ? &inactive.front() : nullptr);
    if (!first) return {};
    const QString& fingerprint = first->fingerprint;
    const auto matches = [&](const WalletDescriptorExport& item) { return item.fingerprint == fingerprint; };
    return (std::ranges::all_of(active, matches) && std::ranges::all_of(inactive, matches))
        ? fingerprint
        : QString{};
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

WalletDescriptorExportItem::WalletDescriptorExportItem(QString address_type,
                                                       const WalletDescriptorsModel& model,
                                                       QObject* parent)
    : QObject(parent)
    , m_address_type(std::move(address_type))
    , m_model(model)
{
}

const WalletDescriptorExport* WalletDescriptorExportItem::activeExport() const
{
    return m_model.findActiveExport(m_address_type);
}

bool WalletDescriptorExportItem::valid() const { return activeExport() != nullptr; }
bool WalletDescriptorExportItem::hasPreviousKeys() const { return m_model.hasPreviousKeysFor(m_address_type); }
QString WalletDescriptorExportItem::id() const { const auto* row = activeExport(); return row ? row->id : QString{}; }
QString WalletDescriptorExportItem::label() const { const auto* row = activeExport(); return row ? row->label : QString{}; }
QString WalletDescriptorExportItem::description() const { const auto* row = activeExport(); return row ? row->description : QString{}; }
QString WalletDescriptorExportItem::scriptName() const { const auto* row = activeExport(); return row ? row->script_name : QString{}; }
QString WalletDescriptorExportItem::descriptor() const { const auto* row = activeExport(); return row ? row->descriptor : QString{}; }
bool WalletDescriptorExportItem::hasDescriptorParts() const { const auto* row = activeExport(); return row && row->parts.isValid(); }
QString WalletDescriptorExportItem::partsOpening() const { const auto* row = activeExport(); return row ? row->parts.opening : QString{}; }
QString WalletDescriptorExportItem::partsOrigin() const { const auto* row = activeExport(); return row ? row->parts.origin : QString{}; }
QString WalletDescriptorExportItem::partsKey() const { const auto* row = activeExport(); return row ? row->parts.key : QString{}; }
QString WalletDescriptorExportItem::partsPath() const { const auto* row = activeExport(); return row ? row->parts.path : QString{}; }
QString WalletDescriptorExportItem::partsClosing() const { const auto* row = activeExport(); return row ? row->parts.closing : QString{}; }
QString WalletDescriptorExportItem::partsChecksum() const { const auto* row = activeExport(); return row ? row->parts.checksum : QString{}; }
QString WalletDescriptorExportItem::receiveChain() const { const auto* row = activeExport(); return row ? row->receive_chain : QString{}; }
QString WalletDescriptorExportItem::changeChain() const { const auto* row = activeExport(); return row ? row->change_chain : QString{}; }
bool WalletDescriptorExportItem::coversChange() const { const auto* row = activeExport(); return row && row->covers_change; }
QString WalletDescriptorExportItem::xpub() const { const auto* row = activeExport(); return row ? row->xpub : QString{}; }
QString WalletDescriptorExportItem::extendedKey() const { const auto* row = activeExport(); return row ? row->extended_key : QString{}; }
QString WalletDescriptorExportItem::fingerprint() const { const auto* row = activeExport(); return row ? row->fingerprint : QString{}; }
QString WalletDescriptorExportItem::derivationPath() const { const auto* row = activeExport(); return row ? row->derivation_path : QString{}; }

WalletDescriptorExportListModel::WalletDescriptorExportListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int WalletDescriptorExportListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_rows.size());
}

QVariant WalletDescriptorExportListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size())) {
        return {};
    }
    const WalletDescriptorExport& item = m_rows[static_cast<size_t>(index.row())];
    switch (role) {
    case IdRole:
        return item.id;
    case LabelRole:
        return item.label;
    case DescriptionRole:
        return item.description;
    case ScriptNameRole:
        return item.script_name;
    case DescriptorRole:
        return item.descriptor;
    case HasDescriptorPartsRole:
        return item.parts.isValid();
    case PartsOpeningRole:
        return item.parts.opening;
    case PartsOriginRole:
        return item.parts.origin;
    case PartsKeyRole:
        return item.parts.key;
    case PartsPathRole:
        return item.parts.path;
    case PartsClosingRole:
        return item.parts.closing;
    case PartsChecksumRole:
        return item.parts.checksum;
    case ReceiveChainRole:
        return item.receive_chain;
    case ChangeChainRole:
        return item.change_chain;
    case CoversChangeRole:
        return item.covers_change;
    case XpubRole:
        return item.xpub;
    case ExtendedKeyRole:
        return item.extended_key;
    case FingerprintRole:
        return item.fingerprint;
    case DerivationPathRole:
        return item.derivation_path;
    default:
        return {};
    }
}

QHash<int, QByteArray> WalletDescriptorExportListModel::roleNames() const
{
    return {
        {IdRole, "exportId"},
        {LabelRole, "label"},
        {DescriptionRole, "description"},
        {ScriptNameRole, "scriptName"},
        {DescriptorRole, "descriptor"},
        {HasDescriptorPartsRole, "hasDescriptorParts"},
        {PartsOpeningRole, "partsOpening"},
        {PartsOriginRole, "partsOrigin"},
        {PartsKeyRole, "partsKey"},
        {PartsPathRole, "partsPath"},
        {PartsClosingRole, "partsClosing"},
        {PartsChecksumRole, "partsChecksum"},
        {ReceiveChainRole, "receiveChain"},
        {ChangeChainRole, "changeChain"},
        {CoversChangeRole, "coversChange"},
        {XpubRole, "xpub"},
        {ExtendedKeyRole, "extendedKey"},
        {FingerprintRole, "fingerprint"},
        {DerivationPathRole, "derivationPath"},
    };
}

QString WalletDescriptorExportListModel::idAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_rows.size())) return {};
    return m_rows[static_cast<size_t>(index)].id;
}

void WalletDescriptorExportListModel::sync(std::vector<WalletDescriptorExport> next)
{
    const auto previous_size = m_rows.size();
    listdiff::SyncRows(
        *this,
        m_rows,
        std::move(next),
        [](const WalletDescriptorExport& row) { return row.row_key.toStdString(); },
        [](const WalletDescriptorExport& a, const WalletDescriptorExport& b) { return a == b; });
    if (m_rows.size() != previous_size) {
        Q_EMIT countChanged();
    }
}

WalletDescriptorsModel::WalletDescriptorsModel(std::shared_ptr<WalletSession> session, QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
    , m_active_exports(this)
    , m_inactive_exports(this)
{
    if (m_session) {
        m_refresh_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(), execution::SingleFlightPolicy::Coalesce);
        m_import_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(),
            execution::SingleFlightPolicy::CancelPrevious,
            [this] { Q_EMIT importDataChanged(); });

        // Core signals this when the active descriptors change.
        connect(m_session.get(), &WalletSession::canGetAddressesChanged,
                this, &WalletDescriptorsModel::refresh);
        // A payment to a previous key can advance next_index so it counts as used.
        connect(m_session.get(), &WalletSession::transactionChanged,
                this, &WalletDescriptorsModel::onTransactionChanged);
        refresh();
    }
}

WalletDescriptorsModel::~WalletDescriptorsModel()
{
    stop();
}

bool WalletDescriptorsModel::canShow() const
{
    return !m_active_exports.isEmpty() || !m_inactive_exports.isEmpty();
}

bool WalletDescriptorsModel::coversChange() const
{
    return ComputeAllCoverChange(m_active_exports.rows(), m_inactive_exports.rows());
}

QString WalletDescriptorsModel::sharedFingerprint() const
{
    return ComputeSharedFingerprint(m_active_exports.rows(), m_inactive_exports.rows());
}

void WalletDescriptorsModel::stop()
{
    m_stopping = true;
    if (m_refresh_task) m_refresh_task->stop();
    if (m_import_task) m_import_task->stop();
    m_session.reset();
}

void WalletDescriptorsModel::onTransactionChanged()
{
    if (!m_initialized || m_has_unused_inactive) {
        refresh();
    }
}

void WalletDescriptorsModel::refresh()
{
    if (m_stopping || !m_session || !m_refresh_task) return;

    struct ExportsSnapshot {
        bool changed{false};
        bool has_unused_inactive{false};
        std::vector<WalletDescriptorExport> active;
        std::vector<WalletDescriptorExport> inactive;
    };

    auto strand_state = m_strand_state;
    // Coalesced best-effort export refresh; rejected only while closing.
    (void)m_session->run(*m_refresh_task, [strand_state](interfaces::Wallet& wallet) -> ExportsSnapshot {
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
        out.has_unused_inactive = std::any_of(
            state.begin(), state.end(), [](const auto& entry) { return !entry.second; });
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
        if (m_stopping) return;
        m_initialized = true;
        m_has_unused_inactive = out.has_unused_inactive;
        if (!out.changed) return;
        std::vector<WalletDescriptorExportItem*> changed_items;
        changed_items.reserve(static_cast<size_t>(m_active_items.size()));
        for (auto it = m_active_items.cbegin(); it != m_active_items.cend(); ++it) {
            const bool active_changed = !ExportsEqual(
                FindExportById(m_active_exports.rows(), it.key()),
                FindExportById(out.active, it.key()));
            const bool previous_changed =
                HasExportWithId(m_inactive_exports.rows(), it.key()) != HasExportWithId(out.inactive, it.key());
            if (active_changed || previous_changed) {
                changed_items.push_back(it.value());
            }
        }
        m_active_exports.sync(std::move(out.active));
        m_inactive_exports.sync(std::move(out.inactive));
        for (WalletDescriptorExportItem* item : changed_items) {
            Q_EMIT item->changed();
        }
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
    // Coalesced best-effort import refresh; rejected only while closing.
    (void)m_session->run(*m_import_task, [](interfaces::Wallet& wallet) -> ImportSnapshot {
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

const WalletDescriptorExport* WalletDescriptorsModel::findActiveExport(const QString& address_type) const
{
    return FindExportById(m_active_exports.rows(), address_type);
}

WalletDescriptorExportItem* WalletDescriptorsModel::exportForAddressType(const QString& address_type)
{
    if (auto* existing = m_active_items.value(address_type)) return existing;
    auto* item = new WalletDescriptorExportItem(address_type, *this, this);
    m_active_items.insert(address_type, item);
    return item;
}

bool WalletDescriptorsModel::hasPreviousKeysFor(const QString& address_type) const
{
    return HasExportWithId(m_inactive_exports.rows(), address_type);
}
