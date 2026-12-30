// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/controllers/peerselectioncontroller.h>

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QPersistentModelIndex>

PeerSelectionController::PeerSelectionController(QObject* parent)
    : QObject(parent)
{
}

void PeerSelectionController::setModel(QAbstractItemModel* model)
{
    if (m_model == model) return;
    if (m_model) disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    m_disconnected_node_ids.clear();
    refreshNodeIdRole();
    if (m_model) {
        connect(m_model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex& parent) {
            if (!parent.isValid()) reconcile();
        });
        connect(m_model, &QAbstractItemModel::rowsRemoved, this, [this](const QModelIndex& parent) {
            if (!parent.isValid()) reconcile();
        });
        connect(m_model, &QAbstractItemModel::rowsMoved, this,
                [this](const QModelIndex& source_parent, int, int, const QModelIndex& destination_parent) {
                    if (!source_parent.isValid() || !destination_parent.isValid()) reconcile();
                });
        connect(m_model, &QAbstractItemModel::layoutChanged, this,
                [this](const QList<QPersistentModelIndex>& parents) {
                    if (parents.isEmpty() || parents.contains(QPersistentModelIndex{})) reconcile();
                });
        connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
            refreshNodeIdRole();
            reconcile();
        });
        connect(m_model, &QAbstractItemModel::dataChanged, this, &PeerSelectionController::handleDataChanged);
        connect(m_model, &QObject::destroyed, this, [this] {
            m_model.clear();
            m_node_id_role = -1;
            m_disconnected_node_ids.clear();
            applySelection(NO_SELECTION, -1);
            Q_EMIT modelChanged();
        });
    }
    Q_EMIT modelChanged();
    reconcile();
}

void PeerSelectionController::setAutoSelectFirst(bool auto_select)
{
    if (m_auto_select_first == auto_select) return;
    m_auto_select_first = auto_select;
    Q_EMIT autoSelectFirstChanged();
    reconcile();
}

bool PeerSelectionController::selectNodeId(qint64 node_id)
{
    if (!m_model || node_id < 0 || m_disconnected_node_ids.contains(node_id)) return false;
    const int row = findRowForNodeId(node_id);
    if (row < 0) return false;
    applySelection(node_id, row);
    return true;
}

void PeerSelectionController::clearSelection()
{
    applySelection(NO_SELECTION, -1);
}

void PeerSelectionController::handlePeerDisconnected(qint64 node_id)
{
    if (!m_model || node_id < 0) return;
    if (findRowForNodeId(node_id) < 0) return;
    m_disconnected_node_ids.insert(node_id);
    if (node_id == m_selected_node_id) {
        reconcile();
    }
}

void PeerSelectionController::refreshNodeIdRole()
{
    m_node_id_role = -1;
    if (!m_model) return;
    const QHash<int, QByteArray> roles = m_model->roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if (it.value() == QByteArrayLiteral("nodeId")) {
            m_node_id_role = it.key();
            return;
        }
    }
}

void PeerSelectionController::pruneDisconnectedNodeIds()
{
    if (m_disconnected_node_ids.isEmpty()) return;
    if (!m_model || m_node_id_role < 0) {
        m_disconnected_node_ids.clear();
        return;
    }
    for (auto it = m_disconnected_node_ids.begin(); it != m_disconnected_node_ids.end();) {
        if (findRowForNodeId(*it) < 0) {
            it = m_disconnected_node_ids.erase(it);
        } else {
            ++it;
        }
    }
}

int PeerSelectionController::findRowForNodeId(qint64 node_id) const
{
    if (!m_model || node_id < 0 || m_node_id_role < 0) return -1;

    const int rows = m_model->rowCount();
    for (int row = 0; row < rows; ++row) {
        if (nodeIdAt(row) == node_id) return row;
    }
    return -1;
}

qint64 PeerSelectionController::nodeIdAt(int row) const
{
    if (!m_model || m_node_id_role < 0 || row < 0 || row >= m_model->rowCount()) return NO_SELECTION;
    bool ok = false;
    const qint64 value = m_model->data(m_model->index(row, 0), m_node_id_role).toLongLong(&ok);
    return (ok && value >= 0) ? value : NO_SELECTION;
}

void PeerSelectionController::reconcile()
{
    if (!m_model) {
        m_disconnected_node_ids.clear();
        applySelection(NO_SELECTION, -1);
        return;
    }

    pruneDisconnectedNodeIds();

    if (m_selected_node_id >= 0 && !m_disconnected_node_ids.contains(m_selected_node_id)) {
        const int row = findRowForNodeId(m_selected_node_id);
        if (row >= 0) {
            applySelection(m_selected_node_id, row);
            return;
        }
    }

    if (m_auto_select_first && m_node_id_role >= 0) {
        const int rows = m_model->rowCount();
        for (int row = 0; row < rows; ++row) {
            const qint64 candidate = nodeIdAt(row);
            if (candidate >= 0 && !m_disconnected_node_ids.contains(candidate)) {
                applySelection(candidate, row);
                return;
            }
        }
    }

    applySelection(NO_SELECTION, -1);
}

void PeerSelectionController::applySelection(qint64 next_node_id, int next_row)
{
    if (next_node_id < 0 || next_row < 0) {
        next_node_id = NO_SELECTION;
        next_row = -1;
    }

    const bool was_selected = hasSelection();
    const bool node_changed = (m_selected_node_id != next_node_id);
    const bool row_changed = (m_selected_row != next_row);

    if (!node_changed && !row_changed) return;

    m_selected_node_id = next_node_id;
    m_selected_row = next_row;
    const bool is_selected = hasSelection();

    if (row_changed) Q_EMIT selectedRowChanged();
    if (node_changed) Q_EMIT selectedNodeIdChanged();
    if (was_selected != is_selected) Q_EMIT hasSelectionChanged();
    if (was_selected && !is_selected) Q_EMIT selectionCleared();
}

void PeerSelectionController::handleDataChanged(const QModelIndex& top_left, const QModelIndex& bottom_right)
{
    if (!m_model || top_left.parent().isValid() || bottom_right.parent().isValid()) return;
    pruneDisconnectedNodeIds();
    if (m_selected_row >= 0) {
        if (m_selected_row < top_left.row() || m_selected_row > bottom_right.row()) return;
        if (nodeIdAt(m_selected_row) == m_selected_node_id) return;
        reconcile();
    } else if (m_auto_select_first) {
        reconcile();
    }
}
