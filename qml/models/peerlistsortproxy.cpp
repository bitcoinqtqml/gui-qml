// Copyright (c) 2023-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/peerlistsortproxy.h>
#include <qml/models/peerdetailsmodel.h>
#include <qml/models/peerlistmodel.h>
#include <qml/models/preferencesstore.h>
#include <util/check.h>
#include <util/log.h>

namespace {
const QString KEY_SORT_BY = QStringLiteral("peerListSortBy");
const QString KEY_SORT_ASCENDING = QStringLiteral("peerListSortAscending");
const QString KEY_DIRECTION_FILTERS = QStringLiteral("peerDirectionFilters");
const QString KEY_CONNECTION_TYPE_FILTERS = QStringLiteral("peerConnectionTypeFilters");
const QString KEY_NETWORK_FILTERS = QStringLiteral("peerNetworkFilters");
const QString KEY_TRANSPORT_FILTERS = QStringLiteral("peerTransportFilters");

QString NormalizeSavedSortBy(const QString& value)
{
    static const QStringList VALID_SORTS{
        QStringLiteral("nodeId"),
        QStringLiteral("address"),
        QStringLiteral("connectionType"),
        QStringLiteral("subversion"),
        QStringLiteral("sent"),
        QStringLiteral("received"),
    };
    return VALID_SORTS.contains(value) ? value : QStringLiteral("nodeId");
}

QStringList DecodeSavedFilter(const QString& value, const QStringList& valid_options, bool single_selection = false)
{
    QStringList selected;
    for (const QString& candidate : value.split(QLatin1Char(','))) {
        if (selected.contains(candidate) || !valid_options.contains(candidate)) continue;
        selected.append(candidate);
        if (single_selection) return selected;
    }
    return selected.size() == valid_options.size() ? QStringList{} : selected;
}

QString DirectionKey(const CNodeStats& stats)
{
    return stats.fInbound ? QStringLiteral("inbound") : QStringLiteral("outbound");
}

QString ConnectionTypeKey(ConnectionType type)
{
    switch (type) {
    case ConnectionType::INBOUND: return QStringLiteral("inbound");
    case ConnectionType::OUTBOUND_FULL_RELAY: return QStringLiteral("full-relay");
    case ConnectionType::MANUAL: return QStringLiteral("manual");
    case ConnectionType::FEELER: return QStringLiteral("feeler");
    case ConnectionType::BLOCK_RELAY: return QStringLiteral("block-relay");
    case ConnectionType::ADDR_FETCH: return QStringLiteral("address-fetch");
    case ConnectionType::PRIVATE_BROADCAST: return QStringLiteral("private-broadcast");
    }
    return {};
}

QString NetworkKey(Network network)
{
    switch (network) {
    case NET_UNROUTABLE: return QStringLiteral("unroutable");
    case NET_IPV4: return QStringLiteral("ipv4");
    case NET_IPV6: return QStringLiteral("ipv6");
    case NET_ONION: return QStringLiteral("onion");
    case NET_I2P: return QStringLiteral("i2p");
    case NET_CJDNS: return QStringLiteral("cjdns");
    case NET_INTERNAL: return QStringLiteral("internal");
    case NET_MAX: break;
    }
    return {};
}

QString TransportKey(TransportProtocolType transport)
{
    switch (transport) {
    case TransportProtocolType::DETECTING: return QStringLiteral("detecting");
    case TransportProtocolType::V1: return QStringLiteral("v1");
    case TransportProtocolType::V2: return QStringLiteral("v2");
    }
    return {};
}
} // namespace

PeerListSortProxy::PeerListSortProxy(QObject* parent, PreferencesStore* preferences)
    : QSortFilterProxyModel(parent),
      m_preferences(preferences)
{
    m_sort_role = PeerListModel::NetNodeId;
    setSortRole(m_sort_role);
    setDynamicSortFilter(true);
    loadPreferences();

    const auto notify_count = [this] { Q_EMIT countChanged(); };
    connect(this, &QAbstractItemModel::rowsInserted, this, notify_count);
    connect(this, &QAbstractItemModel::rowsRemoved, this, notify_count);
    connect(this, &QAbstractItemModel::modelReset, this, notify_count);
}

void PeerListSortProxy::beginShutdown()
{
    m_stopping = true;
}

void PeerListSortProxy::setSourceModel(QAbstractItemModel* source_model)
{
    QSortFilterProxyModel::setSourceModel(source_model);
    m_sort_role = RoleNameToRole(m_sort_by);
    setSortRole(m_sort_role);
    sort(0, m_sort_ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
}

void PeerListSortProxy::loadPreferences()
{
    if (!m_preferences) return;
    static const QStringList DIRECTION_OPTIONS{QStringLiteral("inbound"), QStringLiteral("outbound")};
    static const QStringList CONNECTION_TYPE_OPTIONS{
        QStringLiteral("full-relay"), QStringLiteral("block-relay"), QStringLiteral("manual")};
    static const QStringList NETWORK_OPTIONS{
        QStringLiteral("ipv4"), QStringLiteral("ipv6"), QStringLiteral("onion"),
        QStringLiteral("i2p"), QStringLiteral("cjdns"), QStringLiteral("unroutable")};
    static const QStringList TRANSPORT_OPTIONS{QStringLiteral("v1"), QStringLiteral("v2")};

    const QVariantMap initial = m_preferences->readInitialValues(
        {}, {KEY_SORT_BY, KEY_SORT_ASCENDING, KEY_DIRECTION_FILTERS,
             KEY_CONNECTION_TYPE_FILTERS, KEY_NETWORK_FILTERS, KEY_TRANSPORT_FILTERS});
    if (initial.contains(KEY_SORT_BY)) {
        m_sort_by = NormalizeSavedSortBy(initial.value(KEY_SORT_BY).toString());
    }
    if (initial.contains(KEY_SORT_ASCENDING)) {
        m_sort_ascending = initial.value(KEY_SORT_ASCENDING).toBool();
    }
    if (initial.contains(KEY_DIRECTION_FILTERS)) {
        m_direction_filters = DecodeSavedFilter(
            initial.value(KEY_DIRECTION_FILTERS).toString(), DIRECTION_OPTIONS, /*single_selection=*/true);
    }
    if (initial.contains(KEY_CONNECTION_TYPE_FILTERS)) {
        m_connection_type_filters = DecodeSavedFilter(
            initial.value(KEY_CONNECTION_TYPE_FILTERS).toString(), CONNECTION_TYPE_OPTIONS);
    }
    if (initial.contains(KEY_NETWORK_FILTERS)) {
        m_network_filters = DecodeSavedFilter(
            initial.value(KEY_NETWORK_FILTERS).toString(), NETWORK_OPTIONS);
    }
    if (initial.contains(KEY_TRANSPORT_FILTERS)) {
        m_transport_filters = DecodeSavedFilter(
            initial.value(KEY_TRANSPORT_FILTERS).toString(), TRANSPORT_OPTIONS);
    }
}

void PeerListSortProxy::persistSetting(const QString& key, const QVariant& value)
{
    if (!m_preferences || m_stopping) return;
    if (!m_preferences->post([key, value](QSettings& settings) {
            settings.setValue(key, value);
            settings.sync();
            if (settings.status() != QSettings::NoError) {
                LogWarning("Failed to save peer list setting '%s'", key.toStdString());
            }
        })) {
        LogWarning("Failed to schedule peer list setting persistence for '%s'", key.toStdString());
    }
}

QHash<int, QByteArray> PeerListSortProxy::roleNames() const
{
    if (sourceModel()) {
        return sourceModel()->roleNames();
    }
    return {};
}

int PeerListSortProxy::RoleNameToRole(const QString & name) const
{
    auto role_names = roleNames();
    auto keys = role_names.keys(name.toUtf8());
    if (!keys.empty()) {
        return keys.first();
    } else {
        return PeerListModel::NetNodeId;
    }
}

QVariant PeerListSortProxy::data(const QModelIndex& index, int role) const
{
    if (role == PeerListModel::StatsRole) {
        return QVariant::fromValue(peerDetailsAt(index.row()));
    }

    return QSortFilterProxyModel::data(index, role);
}

PeerDetailsModel* PeerListSortProxy::peerDetailsAt(int row) const
{
    if (row < 0 || row >= rowCount() || !sourceModel()) return nullptr;

    const QModelIndex proxy_index = index(row, 0);
    const QModelIndex source_index = mapToSource(proxy_index);
    const qint64 node_id = sourceModel()->data(source_index, PeerListModel::NetNodeId).toLongLong();
    if (auto existing = m_detail_models.value(node_id)) return existing;

    const auto stats = sourceModel()->data(source_index, PeerListModel::StatsRole)
        .value<const CNodeCombinedStats*>();
    auto* peer_model = qobject_cast<PeerListModel*>(sourceModel());
    if (!stats || !peer_model) return nullptr;

    auto* details = new PeerDetailsModel(stats, peer_model);
    m_detail_models.insert(node_id, details);
    connect(details, &PeerDetailsModel::disconnected, this, [this, node_id, details] {
        if (m_detail_models.value(node_id) == details) m_detail_models.remove(node_id);
        details->deleteLater();
    });
    return details;
}

QString PeerListSortProxy::sortBy() const
{
    return m_sort_by;
}

void PeerListSortProxy::setSortBy(const QString & roleName)
{
    if (m_sort_by == roleName) return;

    m_sort_by = roleName;
    m_sort_role = RoleNameToRole(roleName);
    setSortRole(m_sort_role);
    sort(0, m_sort_ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    persistSetting(KEY_SORT_BY, m_sort_by);
    Q_EMIT sortByChanged(roleName);
}

void PeerListSortProxy::setSortAscending(bool ascending)
{
    if (m_sort_ascending == ascending) return;
    m_sort_ascending = ascending;
    sort(0, m_sort_ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    persistSetting(KEY_SORT_ASCENDING, m_sort_ascending);
    Q_EMIT sortAscendingChanged(ascending);
}

void PeerListSortProxy::setSearchText(const QString& search_text)
{
    if (m_search_text == search_text) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_search_text = search_text;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    Q_EMIT searchTextChanged(search_text);
}

void PeerListSortProxy::setDirectionFilters(const QStringList& filters)
{
    if (m_direction_filters == filters) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_direction_filters = filters;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    persistSetting(KEY_DIRECTION_FILTERS, m_direction_filters.join(QLatin1Char(',')));
    Q_EMIT directionFiltersChanged(filters);
}

void PeerListSortProxy::setConnectionTypeFilters(const QStringList& filters)
{
    if (m_connection_type_filters == filters) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_connection_type_filters = filters;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    persistSetting(KEY_CONNECTION_TYPE_FILTERS, m_connection_type_filters.join(QLatin1Char(',')));
    Q_EMIT connectionTypeFiltersChanged(filters);
}

void PeerListSortProxy::setNetworkFilters(const QStringList& filters)
{
    if (m_network_filters == filters) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_network_filters = filters;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    persistSetting(KEY_NETWORK_FILTERS, m_network_filters.join(QLatin1Char(',')));
    Q_EMIT networkFiltersChanged(filters);
}

void PeerListSortProxy::setTransportFilters(const QStringList& filters)
{
    if (m_transport_filters == filters) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_transport_filters = filters;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    persistSetting(KEY_TRANSPORT_FILTERS, m_transport_filters.join(QLatin1Char(',')));
    Q_EMIT transportFiltersChanged(filters);
}

bool PeerListSortProxy::filterAcceptsRow(int source_row, const QModelIndex& source_parent) const
{
    if (!sourceModel()) return false;
    const QModelIndex source_index = sourceModel()->index(source_row, 0, source_parent);
    const auto* stats = sourceModel()->data(source_index, PeerListModel::StatsRole)
        .value<const CNodeCombinedStats*>();
    if (!stats) return false;

    if (!m_direction_filters.isEmpty() && !m_direction_filters.contains(DirectionKey(stats->nodeStats))) return false;
    if (!m_connection_type_filters.isEmpty()
        && !m_connection_type_filters.contains(ConnectionTypeKey(stats->nodeStats.m_conn_type))) return false;
    if (!m_network_filters.isEmpty() && !m_network_filters.contains(NetworkKey(stats->nodeStats.m_network))) return false;
    if (!m_transport_filters.isEmpty()
        && !m_transport_filters.contains(TransportKey(stats->nodeStats.m_transport_type))) return false;

    const QString needle = m_search_text.trimmed();
    if (needle.isEmpty()) return true;

    if (needle.size() > 1 && needle.startsWith(QLatin1Char('#'))) {
        const QStringView digits = QStringView{needle}.sliced(1);
        bool all_digits = true;
        for (const QChar c : digits) {
            if (!c.isDigit()) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) {
            bool ok = false;
            const qlonglong parsed = digits.toLongLong(&ok);
            return ok && parsed == stats->nodeStats.nodeid;
        }
    }

    const QList<int> searchable_roles{
        PeerListModel::NetNodeId,
        PeerListModel::Address,
        PeerListModel::Direction,
        PeerListModel::ConnectionType,
        PeerListModel::Network,
        PeerListModel::Transport,
        PeerListModel::Subversion,
        PeerListModel::Sent,
        PeerListModel::Received,
    };
    for (const int role : searchable_roles) {
        if (sourceModel()->data(source_index, role).toString().contains(needle, Qt::CaseInsensitive)) return true;
    }
    return false;
}

bool PeerListSortProxy::lessThan(const QModelIndex& left_index, const QModelIndex& right_index) const
{
    const CNodeStats left_stats = Assert(sourceModel()->data(left_index, PeerListModel::StatsRole).value<const CNodeCombinedStats*>())->nodeStats;
    const CNodeStats right_stats = Assert(sourceModel()->data(right_index, PeerListModel::StatsRole).value<const CNodeCombinedStats*>())->nodeStats;

    switch (m_sort_role) {
    case PeerListModel::NetNodeId:
        return left_stats.nodeid < right_stats.nodeid;
    case PeerListModel::Age:
        return left_stats.m_connected > right_stats.m_connected;
    case PeerListModel::Address:
        return sourceModel()->data(left_index, m_sort_role).toString().localeAwareCompare(
            sourceModel()->data(right_index, m_sort_role).toString()) < 0;
    case PeerListModel::Direction:
    case PeerListModel::ConnectionType:
    case PeerListModel::Network:
        return sourceModel()->data(left_index, m_sort_role).toString().localeAwareCompare(
            sourceModel()->data(right_index, m_sort_role).toString()) < 0;
    case PeerListModel::Ping:
        return left_stats.m_min_ping_time < right_stats.m_min_ping_time;
    case PeerListModel::Sent:
        return left_stats.nSendBytes < right_stats.nSendBytes;
    case PeerListModel::Received:
        return left_stats.nRecvBytes < right_stats.nRecvBytes;
    case PeerListModel::Subversion:
    case PeerListModel::Transport:
        return sourceModel()->data(left_index, m_sort_role).toString().localeAwareCompare(
            sourceModel()->data(right_index, m_sort_role).toString()) < 0;
    }
    return false;
}
