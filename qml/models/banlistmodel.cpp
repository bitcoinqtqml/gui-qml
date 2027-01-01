// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/banlistmodel.h>

#include <qml/localeformat.h>

#include <interfaces/node.h>
#include <net_types.h>
#include <qml/models/listdiff.h>

#include <QDateTime>

#include <string>
#include <utility>

BanListModel::BanListModel(NodeSession& session, QObject* parent, bool backend_ready)
    : QAbstractListModel(parent),
      m_session(session),
      m_refresh_task(session.strand(), execution::SingleFlightPolicy::Coalesce),
      m_unban_task(session.strand(), execution::SingleFlightPolicy::RejectIfBusy),
      m_backend_ready(backend_ready)
{
    connect(&LocaleFormat::instance(), &LocaleFormat::localeChanged, this, [this] {
        if (rowCount()) Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0), {static_cast<int>(BanRoles::BanUntilRole)});
    });
}

BanListModel::~BanListModel()
{
    beginShutdown();
}

void BanListModel::backendInitialized()
{
    if (m_stopping || m_backend_ready) return;
    m_backend_ready = true;
    refresh();
}

void BanListModel::beginShutdown()
{
    m_stopping = true;
    m_refresh_task.stop();
    m_unban_task.stop();
}

int BanListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_ban_list.size());
}

QVariant BanListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
    const BanListEntry& entry = m_ban_list.at(static_cast<size_t>(index.row()));
    switch (static_cast<BanRoles>(role)) {
    case BanRoles::AddressRole:
        return QString::fromStdString(entry.subnet.ToString());
    case BanRoles::BanUntilRole: {
        QDateTime dt = QDateTime::fromSecsSinceEpoch(entry.ban_entry.nBanUntil);
        //: Qt date and time format pattern for when a peer ban ends
        return LocaleFormat::format(dt, tr("MMMM d, yyyy h:mm AP"));
    }
    }
    return {};
}

QHash<int, QByteArray> BanListModel::roleNames() const
{
    return {
        {static_cast<int>(BanRoles::AddressRole), "address"},
        {static_cast<int>(BanRoles::BanUntilRole), "banUntil"},
    };
}

bool BanListModel::unbanAt(int row)
{
    if (m_stopping || !m_backend_ready || row < 0 || row >= rowCount()) return false;
    const CSubNet subnet = m_ban_list.at(static_cast<size_t>(row)).subnet;
    return m_session.run(m_unban_task,
        [subnet](interfaces::Node& node) {
            return node.unban(subnet);
        },
        [this](bool success) {
            if (m_stopping) return;
            Q_EMIT unbanFinished(success);
            if (success) refresh();
        });
}

void BanListModel::refresh()
{
    if (m_stopping || !m_backend_ready) return;
    // Coalesced best-effort refresh; rejected only while closing.
    (void)m_session.run(m_refresh_task,
        [](interfaces::Node& node) {
            banmap_t ban_map;
            node.getBanned(ban_map);
            std::vector<BanListEntry> entries;
            entries.reserve(ban_map.size());
            for (const auto& [subnet, entry] : ban_map) {
                entries.push_back(BanListEntry{subnet, entry});
            }
            return entries;
        },
        [this](std::vector<BanListEntry> next) {
            if (m_stopping) return;
            applyBanList(std::move(next));
        });
}

void BanListModel::applyBanList(std::vector<BanListEntry> next)
{
    const int old_count = count();
    listdiff::SyncRows(
        *this, m_ban_list, std::move(next),
        [](const BanListEntry& e) { return e.subnet.ToString(); },
        [](const BanListEntry& a, const BanListEntry& b) {
            return a.subnet == b.subnet && a.ban_entry.nBanUntil == b.ban_entry.nBanUntil;
        });
    if (count() != old_count) {
        Q_EMIT countChanged();
    }
}
