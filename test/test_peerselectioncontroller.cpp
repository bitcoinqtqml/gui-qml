// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/peerselectioncontroller.h>
#include <qml/models/peerdetailsmodel.h>
#include <qml/models/peerlistmodel.h>
#include <qml/models/peerlistsortproxy.h>
#include <test/mocks/mocknode.h>
#include <test/mocks/testsession.h>

#include <QAbstractListModel>
#include <QList>
#include <QPersistentModelIndex>
#include <QtTest/QtTest>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
class FakePeerModel : public QAbstractListModel
{
public:
    enum Roles {
        NodeIdRole = Qt::UserRole + 1,
        TrafficRole,
    };

    struct Row {
        qint64 node_id{0};
        int traffic{0};
    };

    explicit FakePeerModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
        const Row& row = m_rows.at(static_cast<size_t>(index.row()));
        if (role == m_node_id_role) return row.node_id;
        if (role == TrafficRole) return row.traffic;
        return {};
    }

    QHash<int, QByteArray> roleNames() const override
    {
        ++m_role_names_calls;
        return {
            {m_node_id_role, "nodeId"},
            {TrafficRole, "traffic"},
        };
    }

    int roleNamesCalls() const { return m_role_names_calls; }

    void resetIds(std::initializer_list<qint64> ids)
    {
        beginResetModel();
        m_rows.clear();
        for (const qint64 id : ids) {
            m_rows.push_back(Row{id, 0});
        }
        endResetModel();
    }

    void resetWithNodeIdRole(int next_role, std::initializer_list<qint64> ids)
    {
        beginResetModel();
        m_node_id_role = next_role;
        m_rows.clear();
        for (const qint64 id : ids) {
            m_rows.push_back(Row{id, 0});
        }
        endResetModel();
    }

    void insertId(int row, qint64 id)
    {
        beginInsertRows({}, row, row);
        m_rows.insert(m_rows.begin() + row, Row{id, 0});
        endInsertRows();
    }

    void removeAt(int row)
    {
        beginRemoveRows({}, row, row);
        m_rows.erase(m_rows.begin() + row);
        endRemoveRows();
    }

    void moveRowTo(int source_row, int destination_row)
    {
        const int target = destination_row > source_row ? destination_row + 1 : destination_row;
        beginMoveRows({}, source_row, source_row, {}, target);
        const Row moved = m_rows.at(static_cast<size_t>(source_row));
        m_rows.erase(m_rows.begin() + source_row);
        m_rows.insert(m_rows.begin() + destination_row, moved);
        endMoveRows();
    }

    void reverseWithLayoutChanged()
    {
        Q_EMIT layoutAboutToBeChanged();
        const int count = static_cast<int>(m_rows.size());
        const QModelIndexList persistent = persistentIndexList();
        QModelIndexList updated;
        updated.reserve(persistent.size());
        for (const QModelIndex& idx : persistent) {
            updated.push_back(index(count - 1 - idx.row(), idx.column()));
        }
        std::reverse(m_rows.begin(), m_rows.end());
        changePersistentIndexList(persistent, updated);
        Q_EMIT layoutChanged();
    }

    void swapWithLayoutChanged(int row, qint64 next_id)
    {
        Q_EMIT layoutAboutToBeChanged();
        m_rows.at(static_cast<size_t>(row)).node_id = next_id;
        Q_EMIT layoutChanged();
    }

    void updateTraffic(int row, int traffic)
    {
        m_rows.at(static_cast<size_t>(row)).traffic = traffic;
        const QModelIndex idx = index(row, 0);
        Q_EMIT dataChanged(idx, idx, {TrafficRole});
    }

    void emitDataChangedAllRoles(int row)
    {
        const QModelIndex idx = index(row, 0);
        Q_EMIT dataChanged(idx, idx);
    }

    void mutateIdInPlace(int row, qint64 next_id)
    {
        m_rows.at(static_cast<size_t>(row)).node_id = next_id;
        const QModelIndex idx = index(row, 0);
        Q_EMIT dataChanged(idx, idx);
    }

private:
    std::vector<Row> m_rows;
    int m_node_id_role{NodeIdRole};
    mutable int m_role_names_calls{0};
};

interfaces::Node::NodesStats MakeStats(std::initializer_list<CNodeStats> node_stats)
{
    interfaces::Node::NodesStats stats;
    for (const auto& node_stat : node_stats) {
        stats.emplace_back(node_stat, true, CNodeStateStats{});
    }
    return stats;
}

CNodeStats MakeNodeStats(NodeId node_id, std::string address, bool inbound, ConnectionType connection_type, Network network)
{
    CNodeStats stats{};
    stats.nodeid = node_id;
    stats.m_connected = NodeClock::time_point{std::chrono::seconds{1'000}};
    stats.m_addr_name = std::move(address);
    stats.fInbound = inbound;
    stats.m_conn_type = connection_type;
    stats.m_network = network;
    stats.m_min_ping_time = std::chrono::microseconds{1'500};
    stats.nSendBytes = 1'200;
    stats.nRecvBytes = 900;
    stats.cleanSubVer = "/Satoshi:28.0.0/";
    stats.m_transport_type = TransportProtocolType::V1;
    return stats;
}
} // namespace

class PeerSelectionControllerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initialSelectionFollowsAutoSelectFirst();
    void explicitSelectionAndClearSelection();
    void preservesSelectionAcrossInsertsRemovesMovesAndLayoutChanges();
    void reconcilesSameCountSwapsAcrossAllModelSignals();
    void removesSelectedPeerInWideAndCompactModes();
    void handlePeerDisconnectedExcludesDisconnectedPeer();
    void cachesNodeIdRolePerModelAndRefreshesOnResetOrReplacement();
    void modelReplacementNullAndDestruction();
    void realPeerListAndSortProxySameCountFilterSwapAndDisconnect();
};

void PeerSelectionControllerTests::initialSelectionFollowsAutoSelectFirst()
{
    FakePeerModel model;

    PeerSelectionController compact_controller;
    compact_controller.setModel(&model);
    QCOMPARE(compact_controller.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_controller.selectedRow(), -1);
    QVERIFY(!compact_controller.hasSelection());

    model.resetIds({10, 20});
    QCOMPARE(compact_controller.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_controller.selectedRow(), -1);
    QVERIFY(!compact_controller.hasSelection());

    // Switching from compact to wide selects the first row when nothing was selected.
    compact_controller.setAutoSelectFirst(true);
    QCOMPARE(compact_controller.selectedNodeId(), qint64{10});
    QCOMPARE(compact_controller.selectedRow(), 0);
    QVERIFY(compact_controller.hasSelection());

    // Switching back to compact preserves the existing valid selection.
    compact_controller.setAutoSelectFirst(false);
    QCOMPARE(compact_controller.selectedNodeId(), qint64{10});
    QCOMPARE(compact_controller.selectedRow(), 0);
    QVERIFY(compact_controller.hasSelection());

    // Compact with an explicit selection keeps that peer when switching to wide.
    QVERIFY(compact_controller.selectNodeId(20));
    compact_controller.setAutoSelectFirst(true);
    QCOMPARE(compact_controller.selectedNodeId(), qint64{20});
    QCOMPARE(compact_controller.selectedRow(), 1);

    // Wide controller attached to an already-populated model selects row 0 immediately.
    PeerSelectionController wide_controller;
    wide_controller.setAutoSelectFirst(true);
    QCOMPARE(wide_controller.selectedNodeId(), qint64{-1});
    wide_controller.setModel(&model);
    QCOMPARE(wide_controller.selectedNodeId(), qint64{10});
    QCOMPARE(wide_controller.selectedRow(), 0);
    QVERIFY(wide_controller.hasSelection());
}

void PeerSelectionControllerTests::explicitSelectionAndClearSelection()
{
    FakePeerModel model;
    model.resetIds({10, 20});

    PeerSelectionController controller;
    controller.setModel(&model);

    QSignalSpy node_spy(&controller, &PeerSelectionController::selectedNodeIdChanged);
    QSignalSpy row_spy(&controller, &PeerSelectionController::selectedRowChanged);
    QSignalSpy has_spy(&controller, &PeerSelectionController::hasSelectionChanged);
    QSignalSpy cleared_spy(&controller, &PeerSelectionController::selectionCleared);

    QVERIFY(!controller.selectNodeId(-1));
    QVERIFY(!controller.selectNodeId(99));
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(cleared_spy.count(), 0);

    QVERIFY(controller.selectNodeId(20));
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 1);
    QVERIFY(controller.hasSelection());
    QCOMPARE(node_spy.count(), 1);
    QCOMPARE(row_spy.count(), 1);
    QCOMPARE(has_spy.count(), 1);
    QCOMPARE(cleared_spy.count(), 0);

    // Re-selecting the current peer returns true without emitting redundant signals.
    QVERIFY(controller.selectNodeId(20));
    QCOMPARE(node_spy.count(), 1);
    QCOMPARE(row_spy.count(), 1);
    QCOMPARE(has_spy.count(), 1);

    // Selecting a missing peer fails without disturbing the current selection.
    QVERIFY(!controller.selectNodeId(42));
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 1);

    controller.clearSelection();
    QCOMPARE(controller.selectedNodeId(), qint64{-1});
    QCOMPARE(controller.selectedRow(), -1);
    QVERIFY(!controller.hasSelection());
    QCOMPARE(node_spy.count(), 2);
    QCOMPARE(row_spy.count(), 2);
    QCOMPARE(has_spy.count(), 2);
    QCOMPARE(cleared_spy.count(), 1);

    // Clearing again is a no-op.
    controller.clearSelection();
    QCOMPARE(cleared_spy.count(), 1);
}

void PeerSelectionControllerTests::preservesSelectionAcrossInsertsRemovesMovesAndLayoutChanges()
{
    FakePeerModel model;
    model.resetIds({10, 20, 30});

    PeerSelectionController controller;
    controller.setAutoSelectFirst(true);
    controller.setModel(&model);
    QVERIFY(controller.selectNodeId(20));
    QCOMPARE(controller.selectedRow(), 1);

    QSignalSpy node_spy(&controller, &PeerSelectionController::selectedNodeIdChanged);
    QSignalSpy row_spy(&controller, &PeerSelectionController::selectedRowChanged);
    QSignalSpy cleared_spy(&controller, &PeerSelectionController::selectionCleared);

    // Insert above selected row.
    model.insertId(0, 5);
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 2);
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(row_spy.count(), 1);
    QCOMPARE(cleared_spy.count(), 0);

    // Remove a non-selected row above selected.
    model.removeAt(0);
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 1);
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(row_spy.count(), 2);

    // Move selected row via rowsMoved.
    model.moveRowTo(1, 2);
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 2);
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(row_spy.count(), 3);

    // Reverse order via layoutChanged.
    model.reverseWithLayoutChanged();
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 0);
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(row_spy.count(), 4);

    // Dynamic traffic dataChanged with unchanged nodeId emits nothing.
    model.updateTraffic(0, 999);
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 0);
    QCOMPARE(node_spy.count(), 0);
    QCOMPARE(row_spy.count(), 4);
    QCOMPARE(cleared_spy.count(), 0);
}

void PeerSelectionControllerTests::reconcilesSameCountSwapsAcrossAllModelSignals()
{
    FakePeerModel model;
    model.resetIds({10});

    PeerSelectionController wide;
    wide.setAutoSelectFirst(true);
    wide.setModel(&model);
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(wide.selectedRow(), 0);

    PeerSelectionController compact;
    compact.setModel(&model);
    QVERIFY(compact.selectNodeId(10));

    QSignalSpy wide_node_spy(&wide, &PeerSelectionController::selectedNodeIdChanged);
    QSignalSpy wide_cleared_spy(&wide, &PeerSelectionController::selectionCleared);
    QSignalSpy compact_cleared_spy(&compact, &PeerSelectionController::selectionCleared);

    // 1. Same-count swap via modelReset ([10] -> [20]).
    model.resetIds({20});
    QCOMPARE(wide.selectedNodeId(), qint64{20});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(wide_node_spy.count(), 1);
    QCOMPARE(wide_cleared_spy.count(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact.selectedRow(), -1);
    QCOMPARE(compact_cleared_spy.count(), 1);

    // 2. Same-count swap via layoutChanged ([20] -> [30]).
    QVERIFY(compact.selectNodeId(20));
    model.swapWithLayoutChanged(0, 30);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(wide_node_spy.count(), 2);
    QCOMPARE(wide_cleared_spy.count(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared_spy.count(), 2);

    // 3. Same-count swap via rowsRemoved + rowsInserted ([30] -> [] -> [40]).
    QVERIFY(compact.selectNodeId(30));
    model.removeAt(0);
    model.insertId(0, 40);
    QCOMPARE(wide.selectedNodeId(), qint64{40});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared_spy.count(), 3);

    // 4. Same-count swap via in-place dataChanged ([40] -> [50]).
    QVERIFY(compact.selectNodeId(40));
    model.mutateIdInPlace(0, 50);
    QCOMPARE(wide.selectedNodeId(), qint64{50});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared_spy.count(), 4);
}

void PeerSelectionControllerTests::removesSelectedPeerInWideAndCompactModes()
{
    FakePeerModel model;
    model.resetIds({10, 20});

    PeerSelectionController wide;
    wide.setAutoSelectFirst(true);
    wide.setModel(&model);
    QCOMPARE(wide.selectedNodeId(), qint64{10});

    PeerSelectionController compact;
    compact.setModel(&model);
    QVERIFY(compact.selectNodeId(10));

    QSignalSpy wide_cleared_spy(&wide, &PeerSelectionController::selectionCleared);
    QSignalSpy compact_cleared_spy(&compact, &PeerSelectionController::selectionCleared);

    // Removing selected peer while another survives: wide switches directly, compact clears.
    model.removeAt(0);
    QCOMPARE(wide.selectedNodeId(), qint64{20});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(wide_cleared_spy.count(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact.selectedRow(), -1);
    QCOMPARE(compact_cleared_spy.count(), 1);

    // Removing the last peer clears wide too.
    model.removeAt(0);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide.selectedRow(), -1);
    QVERIFY(!wide.hasSelection());
    QCOMPARE(wide_cleared_spy.count(), 1);

    // Inserting a new peer into an empty list auto-selects in wide only.
    model.insertId(0, 30);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
}

void PeerSelectionControllerTests::handlePeerDisconnectedExcludesDisconnectedPeer()
{
    FakePeerModel model;
    model.resetIds({10, 20});

    PeerSelectionController wide;
    wide.setAutoSelectFirst(true);
    wide.setModel(&model);
    QCOMPARE(wide.selectedNodeId(), qint64{10});

    PeerSelectionController compact;
    compact.setModel(&model);
    QVERIFY(compact.selectNodeId(10));

    QSignalSpy wide_cleared_spy(&wide, &PeerSelectionController::selectionCleared);
    QSignalSpy compact_cleared_spy(&compact, &PeerSelectionController::selectionCleared);

    // Disconnect notification for an absent peer is a no-op.
    wide.handlePeerDisconnected(99);
    compact.handlePeerDisconnected(99);
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(compact.selectedNodeId(), qint64{10});

    // Selected peer disconnect before rowsRemoved: wide advances to #20, compact clears.
    wide.handlePeerDisconnected(10);
    compact.handlePeerDisconnected(10);
    QCOMPARE(wide.selectedNodeId(), qint64{20});
    QCOMPARE(wide.selectedRow(), 1);
    QCOMPARE(wide_cleared_spy.count(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared_spy.count(), 1);

    // When the row removal subsequently arrives, wide keeps #20 at row 0 and compact stays cleared.
    model.removeAt(0);
    QCOMPARE(wide.selectedNodeId(), qint64{20});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared_spy.count(), 1);

    // Disconnecting the sole remaining peer clears wide too.
    wide.handlePeerDisconnected(20);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide.selectedRow(), -1);
    QVERIFY(!wide.hasSelection());
    QCOMPARE(wide_cleared_spy.count(), 1);

    // Subsequent dataChanged notifications while row #20 is still present must NOT re-select #20.
    model.updateTraffic(0, 123);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide.selectedRow(), -1);
    QVERIFY(!wide.hasSelection());

    model.emitDataChangedAllRoles(0);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide.selectedRow(), -1);
    QVERIFY(!wide.selectNodeId(20));

    // Inserting a new live peer while disconnected #20 is still present selects the new live peer.
    model.insertId(1, 30);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 1);
    QVERIFY(wide.hasSelection());

    // Removing disconnected #20 shifts live #30 to row 0 and prunes #20 from exclusions.
    model.removeAt(0);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 0);

    // Sole peer #30 disconnects, receives dataChanged while present, then leaves the model.
    wide.handlePeerDisconnected(30);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide_cleared_spy.count(), 2);
    model.updateTraffic(0, 456);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    model.removeAt(0);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide_cleared_spy.count(), 2);

    // After #30 left the model, a new live peer (including a reused ID) can be selected normally.
    model.insertId(0, 40);
    QCOMPARE(wide.selectedNodeId(), qint64{40});
    QCOMPARE(wide.selectedRow(), 0);

    model.insertId(1, 30);
    QVERIFY(wide.selectNodeId(30));
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 1);

    // Disconnecting a non-selected present peer does not disturb current selection,
    // and prevents falling back to it if the selected peer also disconnects before removal.
    wide.handlePeerDisconnected(40);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 1);
    wide.handlePeerDisconnected(30);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide_cleared_spy.count(), 3);
}

void PeerSelectionControllerTests::cachesNodeIdRolePerModelAndRefreshesOnResetOrReplacement()
{
    FakePeerModel first_model;
    first_model.resetIds({10, 20, 30});

    PeerSelectionController controller;
    controller.setAutoSelectFirst(true);
    controller.setModel(&first_model);
    QCOMPARE(controller.selectedNodeId(), qint64{10});
    QCOMPARE(first_model.roleNamesCalls(), 1);

    // Normal model operations reuse the cached nodeId role without re-querying roleNames().
    QVERIFY(controller.selectNodeId(20));
    first_model.insertId(0, 5);
    first_model.moveRowTo(2, 3);
    first_model.reverseWithLayoutChanged();
    first_model.updateTraffic(0, 100);
    first_model.emitDataChangedAllRoles(0);
    first_model.removeAt(3);
    controller.handlePeerDisconnected(20);
    QCOMPARE(first_model.roleNamesCalls(), 1);

    // modelReset refreshes the cached role when the nodeId role integer changes.
    first_model.resetWithNodeIdRole(Qt::UserRole + 42, {100, 200});
    QCOMPARE(first_model.roleNamesCalls(), 2);
    QCOMPARE(controller.selectedNodeId(), qint64{100});
    QCOMPARE(controller.selectedRow(), 0);
    QVERIFY(controller.selectNodeId(200));
    QCOMPARE(controller.selectedRow(), 1);
    QCOMPARE(first_model.roleNamesCalls(), 2);

    // Replacing the model refreshes the cached role for the new model.
    FakePeerModel second_model;
    second_model.resetWithNodeIdRole(Qt::UserRole + 99, {200, 300});
    controller.setModel(&second_model);
    QCOMPARE(second_model.roleNamesCalls(), 1);
    QCOMPARE(controller.selectedNodeId(), qint64{200});
    QCOMPARE(controller.selectedRow(), 0);
    QVERIFY(controller.selectNodeId(300));
    QCOMPARE(controller.selectedRow(), 1);
    QCOMPARE(second_model.roleNamesCalls(), 1);
}

void PeerSelectionControllerTests::modelReplacementNullAndDestruction()
{
    FakePeerModel first_model;
    first_model.resetIds({10, 20});

    FakePeerModel second_model;
    second_model.resetIds({20, 30});

    PeerSelectionController controller;
    controller.setAutoSelectFirst(true);
    controller.setModel(&first_model);
    QVERIFY(controller.selectNodeId(20));

    // Switching to another model containing the same nodeId keeps it at its new row.
    controller.setModel(&second_model);
    QCOMPARE(controller.selectedNodeId(), qint64{20});
    QCOMPARE(controller.selectedRow(), 0);

    // Clearing the model clears selection.
    QSignalSpy cleared_spy(&controller, &PeerSelectionController::selectionCleared);
    controller.setModel(nullptr);
    QCOMPARE(controller.selectedNodeId(), qint64{-1});
    QCOMPARE(controller.selectedRow(), -1);
    QCOMPARE(cleared_spy.count(), 1);

    // Destroying the active model clears selection and model pointer safely.
    auto transient_model = std::make_unique<FakePeerModel>();
    transient_model->resetIds({77});
    controller.setModel(transient_model.get());
    QCOMPARE(controller.selectedNodeId(), qint64{77});
    transient_model.reset();
    QCOMPARE(controller.model(), nullptr);
    QCOMPARE(controller.selectedNodeId(), qint64{-1});
    QCOMPARE(controller.selectedRow(), -1);
    QCOMPARE(cleared_spy.count(), 2);
}

void PeerSelectionControllerTests::realPeerListAndSortProxySameCountFilterSwapAndDisconnect()
{
    const auto initial_stats = MakeStats({
        MakeNodeStats(10, "10.0.0.10:8333", /*inbound=*/true, ConnectionType::INBOUND, NET_IPV4),
        MakeNodeStats(20, "10.0.0.20:8333", /*inbound=*/false, ConnectionType::OUTBOUND_FULL_RELAY, NET_IPV4),
    });
    const auto swapped_stats = MakeStats({
        MakeNodeStats(30, "10.0.0.30:8333", /*inbound=*/false, ConnectionType::OUTBOUND_FULL_RELAY, NET_IPV4),
    });
    const auto empty_stats = MakeStats({});

    MockNode node;
    const std::vector<interfaces::Node::NodesStats> responses{initial_stats, swapped_stats, empty_stats};
    size_t response_index{0};
    node.get_nodes_stats_fn = [&](interfaces::Node::NodesStats& result) {
        result = responses.at(response_index++);
        return true;
    };

    TestNodeSession ts{node};
    PeerListModel model{ts.session, nullptr};
    QTRY_COMPARE(model.rowCount(), 2);

    PeerListSortProxy proxy{nullptr};

    // Attach controller BEFORE setSourceModel to verify role resolution after modelReset.
    PeerSelectionController wide;
    wide.setAutoSelectFirst(true);
    wide.setModel(&proxy);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});

    PeerSelectionController compact;
    compact.setModel(&proxy);

    proxy.setSourceModel(&model);
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});

    // Two controllers on the same proxy own independent selections.
    QVERIFY(compact.selectNodeId(20));
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(compact.selectedNodeId(), qint64{20});

    // Sort change reorders rows without losing either controller's selection.
    proxy.setSortBy(QStringLiteral("nodeId"));
    proxy.setSortAscending(false);
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(wide.selectedRow(), 1);
    QCOMPARE(compact.selectedNodeId(), qint64{20});
    QCOMPARE(compact.selectedRow(), 0);

    // Filter to inbound only: proxy keeps only #10 (removes compact's #20).
    QSignalSpy compact_cleared(&compact, &PeerSelectionController::selectionCleared);
    proxy.setDirectionFilters({QStringLiteral("inbound")});
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(wide.selectedNodeId(), qint64{10});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared.count(), 1);

    // Same-count filter swap: inbound [#10] -> outbound [#20] (count remains 1).
    QVERIFY(compact.selectNodeId(10));
    proxy.setDirectionFilters({QStringLiteral("outbound")});
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(wide.selectedNodeId(), qint64{20});
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared.count(), 2);

    // Same-count backend refresh swap: [#10, #20] -> [#30] while outbound filter is active (count stays 1).
    QVERIFY(compact.selectNodeId(20));
    PeerDetailsModel* details_20 = proxy.peerDetailsAt(0);
    QVERIFY(details_20 != nullptr);
    QSignalSpy disconnected_spy(details_20, &PeerDetailsModel::disconnected);

    model.refresh();
    QTRY_COMPARE(node.calls.getNodesStats.load(), 2);
    QTRY_COMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(wide.selectedRow(), 0);
    QCOMPARE(compact.selectedNodeId(), qint64{-1});
    QCOMPARE(compact_cleared.count(), 3);
    QCOMPARE(disconnected_spy.count(), 1);

    // Late disconnected callback for the already-reconciled peer is a no-op.
    wide.handlePeerDisconnected(20);
    QCOMPARE(wide.selectedNodeId(), qint64{30});
    QCOMPARE(wide.selectedRow(), 0);

    // Disconnecting the last peer empties the proxy and clears wide selection.
    QSignalSpy wide_cleared(&wide, &PeerSelectionController::selectionCleared);
    model.refresh();
    QTRY_COMPARE(node.calls.getNodesStats.load(), 3);
    QTRY_COMPARE(proxy.rowCount(), 0);
    QCOMPARE(wide.selectedNodeId(), qint64{-1});
    QCOMPARE(wide.selectedRow(), -1);
    QVERIFY(!wide.hasSelection());
    QCOMPARE(wide_cleared.count(), 1);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PeerSelectionControllerTests)
#else
QTEST_MAIN(PeerSelectionControllerTests)
#endif
#include "test_peerselectioncontroller.moc"
