// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_CONTROLLERS_PEERSELECTIONCONTROLLER_H
#define BITCOIN_QML_CONTROLLERS_PEERSELECTIONCONTROLLER_H

#include <QAbstractItemModel>
#include <QObject>
#include <QPointer>
#include <QSet>

/** View-scoped peer selection policy reconciled by stable nodeId. */
class PeerSelectionController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(bool autoSelectFirst READ autoSelectFirst WRITE setAutoSelectFirst NOTIFY autoSelectFirstChanged)
    Q_PROPERTY(qint64 selectedNodeId READ selectedNodeId NOTIFY selectedNodeIdChanged)
    Q_PROPERTY(int selectedRow READ selectedRow NOTIFY selectedRowChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY hasSelectionChanged)

public:
    static constexpr qint64 NO_SELECTION{-1};

    explicit PeerSelectionController(QObject* parent = nullptr);

    QAbstractItemModel* model() const { return m_model.data(); }
    void setModel(QAbstractItemModel* model);

    bool autoSelectFirst() const { return m_auto_select_first; }
    void setAutoSelectFirst(bool auto_select);

    qint64 selectedNodeId() const { return m_selected_node_id; }
    int selectedRow() const { return m_selected_row; }
    bool hasSelection() const { return m_selected_node_id >= 0 && m_selected_row >= 0; }

    Q_INVOKABLE bool selectNodeId(qint64 node_id);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void handlePeerDisconnected(qint64 node_id);

Q_SIGNALS:
    void modelChanged();
    void autoSelectFirstChanged();
    void selectedNodeIdChanged();
    void selectedRowChanged();
    void hasSelectionChanged();
    void selectionCleared();

private:
    void refreshNodeIdRole();
    void pruneDisconnectedNodeIds();
    int findRowForNodeId(qint64 node_id) const;
    qint64 nodeIdAt(int row) const;
    void reconcile();
    void applySelection(qint64 next_node_id, int next_row);
    void handleDataChanged(const QModelIndex& top_left, const QModelIndex& bottom_right);

    QPointer<QAbstractItemModel> m_model;
    int m_node_id_role{-1};
    bool m_auto_select_first{false};
    qint64 m_selected_node_id{NO_SELECTION};
    int m_selected_row{-1};
    QSet<qint64> m_disconnected_node_ids;
};

#endif // BITCOIN_QML_CONTROLLERS_PEERSELECTIONCONTROLLER_H
