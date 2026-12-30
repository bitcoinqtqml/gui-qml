// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H
#define BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H

#include <QObject>
#include <QString>
#include <QVariantMap>

/** Typed read-only state for the currently selected transaction in
 * TransactionActivityModel. All fields are updated atomically before emitting
 * per-property NOTIFY signals, and signals are emitted only on effective change.
 */
class TransactionActivityDetails : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasDetails READ hasDetails NOTIFY hasDetailsChanged)
    Q_PROPERTY(QString txid READ txid NOTIFY txidChanged)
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
    struct Data {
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

    explicit TransactionActivityDetails(QObject* parent = nullptr);

    bool hasDetails() const { return m_data.has_details; }
    QString txid() const { return m_data.txid; }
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

    bool apply(const Data& next);
    bool clear();

Q_SIGNALS:
    void hasDetailsChanged();
    void txidChanged();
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
    Data m_data;
};

#endif // BITCOIN_QML_MODELS_TRANSACTIONACTIVITYDETAILS_H
