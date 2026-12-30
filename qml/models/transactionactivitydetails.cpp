// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/transactionactivitydetails.h>

TransactionActivityDetails::TransactionActivityDetails(QObject* parent)
    : QObject(parent)
{
}

bool TransactionActivityDetails::apply(const Data& next)
{
    const bool has_details_changed = m_data.has_details != next.has_details;
    const bool txid_changed = m_data.txid != next.txid;
    const bool details_loading_changed = m_data.details_loading != next.details_loading;
    const bool details_error_changed = m_data.details_error != next.details_error;
    const bool amount_changed = m_data.amount != next.amount;
    const bool timestamp_changed = m_data.timestamp_known != next.timestamp_known
        || m_data.timestamp != next.timestamp;
    const bool activity_type_changed = m_data.activity_type != next.activity_type;
    const bool status_changed = m_data.status != next.status;
    const bool depth_changed = m_data.depth != next.depth;
    const bool blocks_to_maturity_changed = m_data.blocks_to_maturity != next.blocks_to_maturity;
    const bool block_height_changed = m_data.block_height_known != next.block_height_known
        || m_data.block_height != next.block_height;
    const bool status_known_changed = m_data.status_known != next.status_known;
    const bool is_inactive_changed = m_data.is_inactive != next.is_inactive;
    const bool net_amount_sat_changed = m_data.net_amount_sat != next.net_amount_sat;
    const bool replaced_by_txid_changed = m_data.replaced_by_txid != next.replaced_by_txid;
    const bool can_bump_changed = m_data.can_bump != next.can_bump;
    const bool can_rebroadcast_changed = m_data.can_rebroadcast != next.can_rebroadcast;
    const bool fee_changed = m_data.fee_known != next.fee_known
        || m_data.fee_sat != next.fee_sat;
    const bool fee_rate_changed = m_data.fee_rate_known != next.fee_rate_known
        || (next.fee_rate_known && m_data.fee_rate_sat_per_vb != next.fee_rate_sat_per_vb);
    const bool size_changed = m_data.size != next.size;
    const bool virtual_size_changed = m_data.virtual_size != next.virtual_size;
    const bool weight_changed = m_data.weight != next.weight;
    const bool version_changed = m_data.version_known != next.version_known
        || m_data.version != next.version;
    const bool lock_time_changed = m_data.lock_time_known != next.lock_time_known
        || m_data.lock_time != next.lock_time;
    const bool signals_rbf_changed = m_data.signals_rbf_known != next.signals_rbf_known
        || m_data.signals_rbf != next.signals_rbf;
    const bool coinbase_changed = m_data.coinbase != next.coinbase;
    const bool raw_transaction_changed = m_data.raw_transaction != next.raw_transaction;
    const bool flow_changed = m_data.flow != next.flow;

    const bool any_changed = has_details_changed || txid_changed || details_loading_changed
        || details_error_changed || amount_changed || timestamp_changed || activity_type_changed
        || status_changed || depth_changed || blocks_to_maturity_changed || block_height_changed
        || status_known_changed || is_inactive_changed || net_amount_sat_changed
        || replaced_by_txid_changed || can_bump_changed || can_rebroadcast_changed || fee_changed
        || fee_rate_changed || size_changed || virtual_size_changed || weight_changed
        || version_changed || lock_time_changed || signals_rbf_changed || coinbase_changed
        || raw_transaction_changed || flow_changed;
    if (!any_changed) return false;

    m_data = next;

    if (txid_changed) Q_EMIT txidChanged();
    if (has_details_changed) Q_EMIT hasDetailsChanged();
    if (details_loading_changed) Q_EMIT detailsLoadingChanged();
    if (details_error_changed) Q_EMIT detailsErrorChanged();
    if (amount_changed) Q_EMIT amountChanged();
    if (timestamp_changed) Q_EMIT timestampChanged();
    if (activity_type_changed) Q_EMIT activityTypeChanged();
    if (status_changed) Q_EMIT statusChanged();
    if (depth_changed) Q_EMIT depthChanged();
    if (blocks_to_maturity_changed) Q_EMIT blocksToMaturityChanged();
    if (block_height_changed) Q_EMIT blockHeightChanged();
    if (status_known_changed) Q_EMIT statusKnownChanged();
    if (is_inactive_changed) Q_EMIT isInactiveChanged();
    if (net_amount_sat_changed) Q_EMIT netAmountSatChanged();
    if (replaced_by_txid_changed) Q_EMIT replacedByTxidChanged();
    if (can_bump_changed) Q_EMIT canBumpChanged();
    if (can_rebroadcast_changed) Q_EMIT canRebroadcastChanged();
    if (fee_changed) Q_EMIT feeChanged();
    if (fee_rate_changed) Q_EMIT feeRateChanged();
    if (size_changed) Q_EMIT sizeChanged();
    if (virtual_size_changed) Q_EMIT virtualSizeChanged();
    if (weight_changed) Q_EMIT weightChanged();
    if (version_changed) Q_EMIT versionChanged();
    if (lock_time_changed) Q_EMIT lockTimeChanged();
    if (signals_rbf_changed) Q_EMIT signalsRbfChanged();
    if (coinbase_changed) Q_EMIT coinbaseChanged();
    if (raw_transaction_changed) Q_EMIT rawTransactionChanged();
    if (flow_changed) Q_EMIT flowChanged();
    return true;
}

bool TransactionActivityDetails::clear()
{
    return apply(Data{});
}
