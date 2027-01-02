// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H
#define BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H

#include <QAbstractItemModel>
#include <QMap>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

class TransactionActivityDetails;

/** Core-free data source interface implemented by TransactionActivityModel (and
 * MockTransactionActivityModel in QML tests) so each page-owned
 * TransactionActivityDetails reads cached previews immediately and resolves
 * full details lazily on the existing wallet strand without manual retirement.
 */
class TransactionActivityDetailsSource
{
public:
    enum DetailStatus {
        DetailNone,
        DetailLoading,
        DetailReady,
        DetailError,
        DetailMissing,
        DetailRemoved,
    };

    struct Data {
        DetailStatus detail_status{DetailNone};
        bool has_details{false};
        QString txid;
        bool details_loading{false};
        QString details_error;
        QString amount;
        bool timestamp_known{false};
        qint64 timestamp{0};
        int activity_type{0};
        int status{0};
        int depth{0};
        int blocks_to_maturity{0};
        bool block_height_known{false};
        int block_height{0};
        bool status_known{false};
        bool is_inactive{false};
        qint64 net_amount_sat{0};
        QString replaced_by_txid;
        bool can_bump{false};
        bool can_rebroadcast{false};
        bool can_abandon{false};
        bool fee_known{false};
        qint64 fee_sat{0};
        bool fee_rate_known{false};
        double fee_rate_sat_per_vb{0.0};
        qint64 size{0};
        qint64 virtual_size{0};
        qint64 weight{0};
        bool version_known{false};
        qint64 version{0};
        bool lock_time_known{false};
        qint64 lock_time{0};
        bool signals_rbf_known{false};
        bool signals_rbf{false};
        bool coinbase{false};
        QString raw_transaction;
        QVariantMap flow;
    };

    struct ResolvedDetail {
        bool missing{false};
        bool failed{false};
        bool flow_resolved{false};
        bool can_bump{false};
        QString error;
        QString raw_transaction;
        QVariantMap flow;
        QVariantMap row_preview;
    };

    /** Single-flight async detail resolver owned by TransactionActivityDetails. */
    class DetailTask
    {
    public:
        virtual ~DetailTask() = default;
        virtual bool resolve(const QString& txid,
                             std::function<void(const ResolvedDetail&)> on_done) = 0;
        virtual bool checkBumpEligibility(const QString& txid,
                                          std::function<void(bool can_bump)> on_done) = 0;
        virtual void cancel() = 0;
    };

    virtual ~TransactionActivityDetailsSource() = default;
    virtual bool populateDetailPreview(const QString& txid,
                                       bool& has_row,
                                       QVariantMap& preview_flow,
                                       QVariantMap& row_data) const = 0;
    virtual Data buildDetailData(const QString& txid,
                                 const QVariantMap& row_data,
                                 const QVariantMap& base_flow,
                                 bool flow_resolved,
                                 const QString& raw_transaction,
                                 bool can_bump) const = 0;
    virtual bool detailSourceStopped() const = 0;
    virtual QString detailSourceLoadError() const = 0;
    virtual std::unique_ptr<DetailTask> createDetailTask() = 0;
    virtual QMetaObject::Connection observeDetailSource(
        TransactionActivityDetails* observer,
        std::function<void(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details)> on_changed) = 0;
};

Q_DECLARE_INTERFACE(TransactionActivityDetailsSource, "org.bitcoincore.qt.TransactionActivityDetailsSource/1.0")

/** Page-owned typed read-only state for one transaction detail view.
 * Normal Qt parent ownership destroys this object with its page; an owned
 * CancelPrevious DetailTask discards stale async completions automatically.
 */
class TransactionActivityDetails : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* activityModel READ activityModel WRITE setActivityModel NOTIFY activityModelChanged)
    Q_PROPERTY(QString txid READ txid WRITE setTxid NOTIFY txidChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(DetailStatus detailStatus READ detailStatus NOTIFY detailStatusChanged)
    Q_PROPERTY(bool hasDetails READ hasDetails NOTIFY hasDetailsChanged)
    Q_PROPERTY(bool detailsLoading READ detailsLoading NOTIFY detailsLoadingChanged)
    Q_PROPERTY(QString detailsError READ detailsError NOTIFY detailsErrorChanged)
    Q_PROPERTY(QString amount READ amount NOTIFY amountChanged)
    Q_PROPERTY(bool timestampKnown READ timestampKnown NOTIFY timestampChanged)
    Q_PROPERTY(qint64 timestamp READ timestamp NOTIFY timestampChanged)
    Q_PROPERTY(int activityType READ activityType NOTIFY activityTypeChanged)
    Q_PROPERTY(int status READ status NOTIFY statusChanged)
    Q_PROPERTY(int depth READ depth NOTIFY depthChanged)
    Q_PROPERTY(int blocksToMaturity READ blocksToMaturity NOTIFY blocksToMaturityChanged)
    Q_PROPERTY(bool blockHeightKnown READ blockHeightKnown NOTIFY blockHeightChanged)
    Q_PROPERTY(int blockHeight READ blockHeight NOTIFY blockHeightChanged)
    Q_PROPERTY(bool statusKnown READ statusKnown NOTIFY statusKnownChanged)
    Q_PROPERTY(bool isInactive READ isInactive NOTIFY isInactiveChanged)
    Q_PROPERTY(qint64 netAmountSat READ netAmountSat NOTIFY netAmountSatChanged)
    Q_PROPERTY(QString replacedByTxid READ replacedByTxid NOTIFY replacedByTxidChanged)
    Q_PROPERTY(bool canBump READ canBump NOTIFY canBumpChanged)
    Q_PROPERTY(bool canRebroadcast READ canRebroadcast NOTIFY canRebroadcastChanged)
    Q_PROPERTY(bool canAbandon READ canAbandon NOTIFY canAbandonChanged)
    Q_PROPERTY(bool feeKnown READ feeKnown NOTIFY feeChanged)
    Q_PROPERTY(qint64 feeSat READ feeSat NOTIFY feeChanged)
    Q_PROPERTY(bool feeRateKnown READ feeRateKnown NOTIFY feeRateChanged)
    Q_PROPERTY(double feeRateSatPerVb READ feeRateSatPerVb NOTIFY feeRateChanged)
    Q_PROPERTY(qint64 size READ size NOTIFY sizeChanged)
    Q_PROPERTY(qint64 virtualSize READ virtualSize NOTIFY virtualSizeChanged)
    Q_PROPERTY(qint64 weight READ weight NOTIFY weightChanged)
    Q_PROPERTY(bool versionKnown READ versionKnown NOTIFY versionChanged)
    Q_PROPERTY(qint64 version READ version NOTIFY versionChanged)
    Q_PROPERTY(bool lockTimeKnown READ lockTimeKnown NOTIFY lockTimeChanged)
    Q_PROPERTY(qint64 lockTime READ lockTime NOTIFY lockTimeChanged)
    Q_PROPERTY(bool signalsRbfKnown READ signalsRbfKnown NOTIFY signalsRbfChanged)
    Q_PROPERTY(bool signalsRbf READ signalsRbf NOTIFY signalsRbfChanged)
    Q_PROPERTY(bool coinbase READ coinbase NOTIFY coinbaseChanged)
    Q_PROPERTY(QString rawTransaction READ rawTransaction NOTIFY rawTransactionChanged)
    Q_PROPERTY(QVariantMap flow READ flow NOTIFY flowChanged)

public:
    enum DetailStatus {
        DetailNone = TransactionActivityDetailsSource::DetailNone,
        DetailLoading = TransactionActivityDetailsSource::DetailLoading,
        DetailReady = TransactionActivityDetailsSource::DetailReady,
        DetailError = TransactionActivityDetailsSource::DetailError,
        DetailMissing = TransactionActivityDetailsSource::DetailMissing,
        DetailRemoved = TransactionActivityDetailsSource::DetailRemoved,
    };
    Q_ENUM(DetailStatus)

    using Data = TransactionActivityDetailsSource::Data;

    explicit TransactionActivityDetails(QObject* parent = nullptr);
    ~TransactionActivityDetails() override;

    QAbstractItemModel* activityModel() const { return m_activity_model.data(); }
    void setActivityModel(QAbstractItemModel* model);
    QString txid() const { return m_txid; }
    void setTxid(const QString& txid);
    bool active() const { return m_active; }
    void setActive(bool active);

    DetailStatus detailStatus() const { return static_cast<DetailStatus>(m_data.detail_status); }
    bool hasDetails() const { return m_data.has_details; }
    bool detailsLoading() const { return m_data.details_loading; }
    QString detailsError() const { return m_data.details_error; }
    QString amount() const { return m_data.amount; }
    bool timestampKnown() const { return m_data.timestamp_known; }
    qint64 timestamp() const { return m_data.timestamp; }
    int activityType() const { return m_data.activity_type; }
    int status() const { return m_data.status; }
    int depth() const { return m_data.depth; }
    int blocksToMaturity() const { return m_data.blocks_to_maturity; }
    bool blockHeightKnown() const { return m_data.block_height_known; }
    int blockHeight() const { return m_data.block_height; }
    bool statusKnown() const { return m_data.status_known; }
    bool isInactive() const { return m_data.is_inactive; }
    qint64 netAmountSat() const { return m_data.net_amount_sat; }
    QString replacedByTxid() const { return m_data.replaced_by_txid; }
    bool canBump() const { return m_data.can_bump; }
    bool canRebroadcast() const { return m_data.can_rebroadcast; }
    bool canAbandon() const { return m_data.can_abandon; }
    bool feeKnown() const { return m_data.fee_known; }
    qint64 feeSat() const { return m_data.fee_sat; }
    bool feeRateKnown() const { return m_data.fee_rate_known; }
    double feeRateSatPerVb() const { return m_data.fee_rate_sat_per_vb; }
    qint64 size() const { return m_data.size; }
    qint64 virtualSize() const { return m_data.virtual_size; }
    qint64 weight() const { return m_data.weight; }
    bool versionKnown() const { return m_data.version_known; }
    qint64 version() const { return m_data.version; }
    bool lockTimeKnown() const { return m_data.lock_time_known; }
    qint64 lockTime() const { return m_data.lock_time; }
    bool signalsRbfKnown() const { return m_data.signals_rbf_known; }
    bool signalsRbf() const { return m_data.signals_rbf; }
    bool coinbase() const { return m_data.coinbase; }
    QString rawTransaction() const { return m_data.raw_transaction; }
    QVariantMap flow() const { return m_data.flow; }

    Q_INVOKABLE void retry();
    Q_INVOKABLE void refreshBumpEligibility();
    void applyResolved(const TransactionActivityDetailsSource::ResolvedDetail& resolved);
    bool apply(const Data& next);
    bool clear();

Q_SIGNALS:
    void activityModelChanged();
    void txidChanged();
    void activeChanged();
    void detailStatusChanged();
    void hasDetailsChanged();
    void detailsLoadingChanged();
    void detailsErrorChanged();
    void amountChanged();
    void timestampChanged();
    void activityTypeChanged();
    void statusChanged();
    void depthChanged();
    void blocksToMaturityChanged();
    void blockHeightChanged();
    void statusKnownChanged();
    void isInactiveChanged();
    void netAmountSatChanged();
    void replacedByTxidChanged();
    void canBumpChanged();
    void canRebroadcastChanged();
    void canAbandonChanged();
    void feeChanged();
    void feeRateChanged();
    void sizeChanged();
    void virtualSizeChanged();
    void weightChanged();
    void versionChanged();
    void lockTimeChanged();
    void signalsRbfChanged();
    void coinbaseChanged();
    void rawTransactionChanged();
    void flowChanged();

private:
    void cancelPending();
    void resetTarget(bool clear_displayed);
    void refreshFromSource(bool request_resolve, bool defer_removal = false);
    void applyResolvedCanBump(bool can_bump);
    TransactionActivityDetailsSource::DetailStatus computeStatus(bool has_row) const;
    TransactionActivityDetailsSource* source() const;

    QPointer<QAbstractItemModel> m_activity_model;
    QMetaObject::Connection m_source_connection;
    std::unique_ptr<TransactionActivityDetailsSource::DetailTask> m_detail_task;
    QString m_txid;
    bool m_active{true};
    bool m_reactivation_pending{false};
    bool m_resolve_stale{false};
    bool m_seen_in_source{false};
    bool m_was_present{false};
    bool m_details_loading{false};
    bool m_resolved_missing{false};
    bool m_flow_resolved{false};
    bool m_resolved_can_bump{false};
    QString m_resolved_error;
    QString m_resolved_raw_transaction;
    QVariantMap m_resolved_row_preview;
    QVariantMap m_resolved_flow;
    Data m_data;
};

#endif // BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H
