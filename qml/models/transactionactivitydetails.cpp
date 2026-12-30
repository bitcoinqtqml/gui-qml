// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/transactionactivitydetails.h>

#include <QMetaObject>

TransactionActivityDetails::TransactionActivityDetails(QObject* parent)
    : QObject(parent)
{
}

TransactionActivityDetails::~TransactionActivityDetails()
{
    m_detail_task.reset();
    if (m_source_connection) {
        QObject::disconnect(m_source_connection);
    }
}

TransactionActivityDetailsSource* TransactionActivityDetails::source() const
{
    return qobject_cast<TransactionActivityDetailsSource*>(m_activity_model.data());
}

void TransactionActivityDetails::cancelPending()
{
    if (m_detail_task) {
        m_detail_task->cancel();
    }
}

void TransactionActivityDetails::setActivityModel(QAbstractItemModel* model)
{
    if (m_activity_model == model) return;
    m_detail_task.reset();
    if (m_source_connection) {
        QObject::disconnect(m_source_connection);
        m_source_connection = {};
    }
    m_activity_model = model;
    if (auto* src = source()) {
        m_source_connection = src->observeDetailSource(
            this,
            [this](const QSet<QString>& changed_txids, bool reload_all, bool resolve_details) {
                if (m_txid.isEmpty()) return;
                if (!reload_all && !changed_txids.contains(m_txid)) return;
                if (!m_active) {
                    if (resolve_details) {
                        m_resolve_stale = true;
                    }
                    return;
                }
                auto* current_src = source();
                const bool source_failed = current_src && !current_src->detailSourceLoadError().isEmpty();
                const bool should_resolve = resolve_details && !source_failed;
                refreshFromSource(should_resolve);
                if (!should_resolve && !source_failed && m_flow_resolved) {
                    refreshBumpEligibility();
                }
            });
    }
    Q_EMIT activityModelChanged();
    if (!m_activity_model) {
        m_details_loading = false;
        if (m_txid.isEmpty()) {
            resetTarget(/*clear_displayed=*/true);
        } else {
            Data next = m_data;
            next.details_loading = false;
            apply(next);
        }
        return;
    }
    resetTarget(/*clear_displayed=*/true);
    if (m_active) {
        refreshFromSource(/*request_resolve=*/true);
    }
}

void TransactionActivityDetails::setTxid(const QString& txid)
{
    if (m_txid == txid) return;
    m_txid = txid;
    Q_EMIT txidChanged();
    resetTarget(/*clear_displayed=*/true);
    if (m_active) {
        refreshFromSource(/*request_resolve=*/true);
    }
}

void TransactionActivityDetails::setActive(bool active)
{
    if (m_active == active) return;
    m_active = active;
    Q_EMIT activeChanged();
    if (!m_active) {
        m_reactivation_pending = false;
        cancelPending();
        if (m_details_loading) {
            m_details_loading = false;
            Data next = m_data;
            next.details_loading = false;
            apply(next);
        }
        return;
    }
    if (!m_txid.isEmpty() && source()) {
        const bool needs_resolve = !m_flow_resolved || m_resolve_stale || m_resolved_missing || !m_resolved_error.isEmpty();
        refreshFromSource(needs_resolve, /*defer_removal=*/true);
        if (!needs_resolve && !m_reactivation_pending) {
            refreshBumpEligibility();
        }
    }
}

void TransactionActivityDetails::retry()
{
    if (!m_active || m_txid.isEmpty() || !source()) return;
    m_seen_in_source = false;
    m_resolved_missing = false;
    m_resolved_error.clear();
    refreshFromSource(/*request_resolve=*/true);
}

void TransactionActivityDetails::refreshBumpEligibility()
{
    auto* src = source();
    if (!m_active || m_details_loading || !m_flow_resolved || m_txid.isEmpty() || !src || src->detailSourceStopped()) {
        return;
    }
    if (!m_data.status_known || m_data.depth != 0 || m_data.is_inactive || !m_data.replaced_by_txid.isEmpty()) {
        return;
    }
    if (!m_detail_task) {
        m_detail_task = src->createDetailTask();
    }
    if (!m_detail_task) return;
    m_detail_task->checkBumpEligibility(m_txid, [this](bool can_bump) {
        applyResolvedCanBump(can_bump);
    });
}

void TransactionActivityDetails::resetTarget(bool clear_displayed)
{
    m_reactivation_pending = false;
    m_resolve_stale = false;
    cancelPending();
    m_seen_in_source = false;
    m_was_present = false;
    m_details_loading = false;
    m_resolved_missing = false;
    m_flow_resolved = false;
    m_resolved_can_bump = false;
    m_resolved_error.clear();
    m_resolved_raw_transaction.clear();
    m_resolved_row_preview.clear();
    m_resolved_flow.clear();
    m_resolved_labels.clear();
    if (clear_displayed) {
        Data empty;
        empty.txid = m_txid;
        apply(empty);
    }
}

TransactionActivityDetailsSource::DetailStatus TransactionActivityDetails::computeStatus(bool has_row) const
{
    if (m_txid.isEmpty()) return TransactionActivityDetailsSource::DetailNone;
    if (m_resolved_missing || (m_seen_in_source && !has_row)) {
        return m_was_present
            ? TransactionActivityDetailsSource::DetailRemoved
            : TransactionActivityDetailsSource::DetailMissing;
    }
    if (!m_resolved_error.isEmpty() && !m_details_loading) return TransactionActivityDetailsSource::DetailError;
    return m_was_present
        ? TransactionActivityDetailsSource::DetailReady
        : TransactionActivityDetailsSource::DetailLoading;
}

void TransactionActivityDetails::refreshFromSource(bool request_resolve, bool defer_removal)
{
    auto* src = source();
    if (!src || m_txid.isEmpty()) {
        Data empty;
        empty.txid = m_txid;
        apply(empty);
        return;
    }
    bool has_row = false;
    QVariantMap preview_flow;
    QVariantMap row_data;
    src->populateDetailPreview(m_txid, has_row, preview_flow, row_data);
    if (has_row) {
        m_seen_in_source = true;
        m_was_present = true;
        m_resolved_missing = false;
        m_resolved_row_preview.clear();
    } else if (!m_seen_in_source && !m_resolved_row_preview.isEmpty() && !m_resolved_missing) {
        row_data = m_resolved_row_preview;
    }
    const bool removed_from_source = m_seen_in_source && !has_row;
    if (defer_removal && removed_from_source) {
        if (!m_reactivation_pending) {
            m_reactivation_pending = true;
            // Emit DetailRemoved after the active binding settles so a
            // navigation pop cannot re-enter visible/active evaluation.
            QMetaObject::invokeMethod(this, [this] {
                if (!m_reactivation_pending) return;
                m_reactivation_pending = false;
                if (!m_active || m_txid.isEmpty() || !source()) return;
                refreshFromSource(/*request_resolve=*/false, /*defer_removal=*/false);
            }, Qt::QueuedConnection);
        }
        return;
    }
    const bool stopped = src->detailSourceStopped();
    const QString source_error = src->detailSourceLoadError();
    if (!source_error.isEmpty() && m_resolved_error.isEmpty() && !request_resolve) {
        m_resolved_error = source_error;
    }
    const bool will_resolve = request_resolve && !stopped && m_active && !removed_from_source;
    if (will_resolve) {
        m_details_loading = true;
        m_resolved_error.clear();
        m_resolved_missing = false;
    } else if (stopped || (!source_error.isEmpty() && !request_resolve)) {
        m_details_loading = false;
        if (stopped) m_detail_task.reset();
    }
    const QVariantMap& base_flow = m_flow_resolved ? m_resolved_flow : preview_flow;
    Data next = src->buildDetailData(
        m_txid, row_data, base_flow, m_resolved_labels,
        m_flow_resolved, m_resolved_raw_transaction, m_resolved_can_bump);
    next.txid = m_txid;
    next.details_loading = m_details_loading;
    next.details_error = m_resolved_error;
    if (removed_from_source) {
        next.details_error = tr("This transaction is no longer available.");
        next.has_details = false;
    }
    next.detail_status = computeStatus(has_row);
    apply(next);
    if (will_resolve) {
        if (!m_detail_task) {
            m_detail_task = src->createDetailTask();
        }
        const bool started = m_detail_task && m_detail_task->resolve(
            m_txid,
            [this](const TransactionActivityDetailsSource::ResolvedDetail& resolved) {
                applyResolved(resolved);
            });
        if (!started) {
            TransactionActivityDetailsSource::ResolvedDetail failed;
            failed.failed = true;
            failed.error = tr("Wallet activity could not be loaded. Please try again.");
            applyResolved(failed);
        }
    }
}

void TransactionActivityDetails::applyResolvedCanBump(bool can_bump)
{
    if (!m_active || m_details_loading || !m_flow_resolved || m_txid.isEmpty()) return;
    if (m_resolved_can_bump == can_bump) return;
    m_resolved_can_bump = can_bump;
    const bool effective_can_bump = m_resolved_can_bump
        && m_data.status_known && m_data.depth == 0
        && !m_data.is_inactive && m_data.replaced_by_txid.isEmpty();
    if (m_data.can_bump == effective_can_bump) return;
    m_data.can_bump = effective_can_bump;
    Q_EMIT canBumpChanged();
}

void TransactionActivityDetails::applyResolved(
    const TransactionActivityDetailsSource::ResolvedDetail& resolved)
{
    if (!m_active) return;
    m_details_loading = false;
    if (resolved.failed) {
        m_resolved_error = resolved.error;
    } else if (resolved.missing) {
        m_resolved_missing = true;
        m_resolved_error = tr("This transaction is no longer available.");
        m_flow_resolved = false;
        m_resolved_flow.clear();
        m_resolved_raw_transaction.clear();
        m_resolved_row_preview.clear();
        m_resolved_labels.clear();
        m_resolved_can_bump = false;
    } else {
        m_resolved_missing = false;
        m_resolved_error.clear();
        if (resolved.flow_resolved) {
            m_flow_resolved = true;
            m_resolve_stale = false;
            m_resolved_flow = resolved.flow;
            m_resolved_raw_transaction = resolved.raw_transaction;
            m_resolved_labels = resolved.labels;
            m_resolved_can_bump = resolved.can_bump;
        }
    }
    auto* src = source();
    if (!src) return;
    bool has_row = false;
    QVariantMap preview_flow;
    QVariantMap row_data;
    src->populateDetailPreview(m_txid, has_row, preview_flow, row_data);
    if (has_row) {
        m_seen_in_source = true;
        m_resolved_row_preview.clear();
    } else if (!resolved.row_preview.isEmpty() && !resolved.missing) {
        m_resolved_row_preview = resolved.row_preview;
        row_data = m_resolved_row_preview;
    } else if (!m_seen_in_source && !m_resolved_row_preview.isEmpty() && !resolved.missing) {
        row_data = m_resolved_row_preview;
    }
    const bool has_effective_row = has_row || !row_data.isEmpty();
    if (has_effective_row && !resolved.missing) {
        m_was_present = true;
    }
    const bool removed_from_source = m_seen_in_source && !has_row;
    const QVariantMap& base_flow = m_flow_resolved ? m_resolved_flow : preview_flow;
    Data next = src->buildDetailData(
        m_txid, row_data, base_flow, m_resolved_labels,
        m_flow_resolved, m_resolved_raw_transaction, m_resolved_can_bump);
    next.txid = m_txid;
    next.details_loading = m_details_loading;
    next.details_error = m_resolved_error;
    if (removed_from_source || (m_was_present && m_resolved_missing)) {
        next.details_error = tr("This transaction is no longer available.");
        next.has_details = false;
    }
    next.detail_status = computeStatus(has_row);
    apply(next);
}

bool TransactionActivityDetails::apply(const Data& next)
{
    const bool detail_status_changed = m_data.detail_status != next.detail_status;
    const bool has_details_changed = m_data.has_details != next.has_details;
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

    const bool any_changed = detail_status_changed || has_details_changed
        || details_loading_changed || details_error_changed || amount_changed
        || timestamp_changed || activity_type_changed || status_changed || depth_changed
        || blocks_to_maturity_changed || block_height_changed || status_known_changed
        || is_inactive_changed || net_amount_sat_changed || replaced_by_txid_changed
        || can_bump_changed || can_rebroadcast_changed || fee_changed || fee_rate_changed
        || size_changed || virtual_size_changed || weight_changed || version_changed
        || lock_time_changed || signals_rbf_changed || coinbase_changed
        || raw_transaction_changed || flow_changed;
    if (!any_changed) return false;

    m_data = next;

    if (detail_status_changed) Q_EMIT detailStatusChanged();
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
