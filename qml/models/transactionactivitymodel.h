// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_TRANSACTIONACTIVITYMODEL_H
#define BITCOIN_QML_MODELS_TRANSACTIONACTIVITYMODEL_H

#include <qml/models/transaction.h>
#include <qml/models/transactionactivity.h>
#include <qml/models/transactionactivitydetails.h>
#include <qml/wallethistory.h>

#include <atomic>
#include <memory>
#include <vector>

#include <QAbstractListModel>
#include <QCache>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QVariantMap>

namespace execution {
class AsyncTask;
class Executor;
} // namespace execution
class WalletQmlModel;

/** One row per wallet transaction or unpaid request. Actions belong to their
 * transaction and are never independently sorted, filtered or counted.
 *
 * Transactions come from the WalletHistory. A row is built when it is looked
 * at, so a new block only repaints what depends on the tip.
 *
 * This model owns the roles shared with its filter/export proxy.
 * activityType describes the transaction; each action has its own direction,
 * source, outputIndex (or inputs), amountSat, label and paymentRequests.
 */
class TransactionActivityModel : public QAbstractListModel, public TransactionActivityDetailsSource
{
    Q_OBJECT
    Q_INTERFACES(TransactionActivityDetailsSource)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString loadError READ loadError NOTIFY loadingChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int transactionCount READ transactionCount NOTIFY countChanged)
    Q_PROPERTY(int requestCount READ requestCount NOTIFY countChanged)

public:
    enum ActivityType {
        Send = int(TransactionActivity::Type::Send),
        Receive = int(TransactionActivity::Type::Receive),
        Multiple = int(TransactionActivity::Type::Multiple),
        Consolidation = int(TransactionActivity::Type::Consolidation),
        Split = int(TransactionActivity::Type::Split),
        InternalTransfer = int(TransactionActivity::Type::InternalTransfer),
        Mined = int(TransactionActivity::Type::Mined),
        Other = int(TransactionActivity::Type::Other),
    };
    Q_ENUM(ActivityType)
    enum ActionDirection {
        SendAction = int(TransactionAction::Direction::Send),
        ReceiveAction = int(TransactionAction::Direction::Receive),
        InternalAction = int(TransactionAction::Direction::Internal),
    };
    Q_ENUM(ActionDirection)
    enum ActionSource { Output = int(TransactionAction::Source::Output), WalletInputs = int(TransactionAction::Source::WalletInputs) };
    Q_ENUM(ActionSource)

    //! Maximum number of child actions shown inline in an ActivityRow before
    //! collapsing the remainder behind a summary line linking to details.
    static constexpr int kMaxInlineActions = 3;
    enum Role {
        AddressRole = Qt::UserRole + 1,
        AmountRole,
        DateTimeRole,
        DepthRole,
        LabelRole,
        StatusRole,
        TypeRole,
        TxidRole,
        ReplacesTxidRole,
        ReplacedByTxidRole,
        TimestampRole,
        IsPendingRequestRole,
        RequestIdRole,
        NetAmountSatRole,
        IdRole = Qt::UserRole + 100,
        ActivityTypeRole,
        ActionsRole,
        PreviewActionsRole,
        ActionCountRole,
        WalletDebitSatRole,
        WalletCreditSatRole,
        FeeSatRole,
        FeeKnownRole,
        StatusKnownRole,
        IsPendingRole,
        IsInactiveRole,
        PaymentRequestsRole,
        HasPaymentRequestRole,
        SearchTextRole,
        BlocksToMaturityRole,
        CanBumpRole,
        CanRebroadcastRole,
        ActionDirectionsRole, // a bit for each ActionDirection
    };

    explicit TransactionActivityModel(WalletQmlModel* wallet_model);
    execution::Executor* exportExecutor() const;
    ~TransactionActivityModel() override;
    bool loading() const { return m_loading; }
    QString loadError() const { return m_load_error; }
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return rowCount(); }
    int transactionCount() const { return rowCount() - requestCount(); }
    int requestCount() const { return int(m_unpaid.size()); }

    bool populateDetailPreview(const QString& txid,
                               bool& has_row,
                               QVariantMap& preview_flow,
                               QVariantMap& row_data) const override;
    TransactionActivityDetails::Data buildDetailData(
        const QString& txid,
        const QVariantMap& row_data,
        const QVariantMap& base_flow,
        bool flow_resolved,
        const QString& raw_transaction,
        bool can_bump) const override;
    bool detailSourceStopped() const override { return m_stopped; }
    QString detailSourceLoadError() const override { return m_load_error; }
    std::unique_ptr<DetailTask> createDetailTask() override;
    QMetaObject::Connection observeDetailSource(
        TransactionActivityDetails* observer,
        std::function<void(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details)> on_changed) override;

    Q_INVOKABLE QString rawTransaction(const QString& txid) const;
    Q_INVOKABLE QString transactionAmount(const QString& txid) const;
    Q_INVOKABLE QString transactionSummary(const QString& txid, bool hide_amounts) const;
    Q_INVOKABLE bool hasTransaction(const QString& txid) const;
    Q_INVOKABLE bool canRebroadcastTransaction(const QString& txid) const;
    Q_INVOKABLE QString paymentRequestUri(const QString& request_id) const;
    Q_INVOKABLE void reload();
    void setDisplayUnit(int unit);
    void stop();

Q_SIGNALS:
    void loadingChanged();
    void countChanged();
    void detailSourceUpdated(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details);

private:
    using RowData = QMap<int, QVariant>;
    struct Request;
    using RequestPtr = std::shared_ptr<const Request>;
    //! A transaction, or a payment request that has not been paid.
    struct Row {
        WalletHistory::RecordPtr transaction;
        RequestPtr request;

        explicit operator bool() const { return transaction || request; }
        bool operator==(const Row&) const = default;
        //! Pending payments and requests come before everything else.
        bool onTop() const;
        qint64 time() const;
    };
    static bool Before(const Row& a, const Row& b);

    void historyChanged(const WalletHistory::Change& change);
    void requestsChanged();
    void readRequests();
    std::vector<RequestPtr> unpaidRequests() const;
    QList<RequestPtr> requestsFor(const TransactionAction& action) const;
    void showRows();
    void replaceRow(const Row& before, const Row& after);
    void updateRequestRows();
    void repaint(const QList<int>& roles);

    const RowData& built(const Row& row) const;
    RowData buildTransaction(const HistoryRecord& record) const;
    RowData buildRequest(const Request& request) const;
    QVariantMap rowData(const HistoryRecord& record) const;
    QString searchText(const Row& row) const;

    static bool resolveFlow(interfaces::Wallet& wallet,
                            const Txid& txid,
                            ResolvedDetail& resolved,
                            const std::atomic_bool& cancelled);
    static ResolvedDetail resolveDetailFromWallet(
        interfaces::Wallet& wallet,
        const QString& txid,
        WalletHistory::RecordPtr record,
        int tip,
        int display_unit,
        const std::atomic_bool& cancelled);
    void updateState();
    QVariantMap decorateFlow(const QVariantMap& base_flow) const;
    QString formatAmount(CAmount amount, bool receive) const;

    WalletQmlModel* const m_wallet_model;
    WalletHistory* const m_history;
    int m_display_unit{0};
    std::vector<Row> m_rows;                    // in the order shown
    QHash<QString, QList<RequestPtr>> m_requests; // all of them, by address
    std::vector<RequestPtr> m_unpaid;           // those with a row of their own
    mutable QCache<const void*, RowData> m_built;
    bool m_stopped{false}, m_loading{false};
    QString m_load_error;
};

#endif // BITCOIN_QML_MODELS_TRANSACTIONACTIVITYMODEL_H
