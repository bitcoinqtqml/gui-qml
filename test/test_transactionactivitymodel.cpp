// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/activityfilterproxymodel.h>
#include <qml/models/transactionactivitymodel.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/threadpool.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mockwallet.h>

#include <core_io.h>
#include <key_io.h>
#include <script/solver.h>

#include <QAbstractItemModelTester>
#include <QElapsedTimer>
#include <QFile>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <thread>
#include <atomic>
#include <QSemaphore>
#include <QScopeGuard>
#include <stdexcept>

namespace {
using Model = TransactionActivityModel;
using ActivityProxy = ActivityFilterProxyModel;

struct Output { CAmount amount; bool mine; bool change{false}; unsigned char key{1}; };

interfaces::WalletTx MakeTx(const std::vector<std::pair<CAmount, bool>>& inputs,
                          const std::vector<Output>& outputs, qint64 time = 1'789'200'000)
{
    interfaces::WalletTx wtx{};
    CMutableTransaction tx;
    for (const auto& [amount, mine] : inputs) {
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{uint8_t(tx.vin.size() + 1)}), 0});
        wtx.txin_is_mine.push_back(mine);
        if (mine) wtx.debit += amount;
    }
    for (const auto& output : outputs) {
        uint160 key;
        key.begin()[0] = output.key;
        const CTxDestination address{PKHash{key}};
        tx.vout.emplace_back(output.amount, GetScriptForDestination(address));
        wtx.txout_address.push_back(address);
        wtx.txout_address_is_mine.push_back(output.mine);
        wtx.txout_is_mine.push_back(output.mine);
        wtx.txout_is_change.push_back(output.change);
        if (output.mine) wtx.credit += output.amount;
        if (output.change) wtx.change += output.amount;
    }
    wtx.tx = MakeTransactionRef(tx);
    wtx.time = time;
    return wtx;
}

QString Id(const interfaces::WalletTx& tx) { return QString::fromStdString(tx.tx->GetHash().ToString()); }
QString Address(const interfaces::WalletTx& tx, int output = 0) { return QString::fromStdString(EncodeDestination(tx.txout_address[output])); }
qint64 Time(int month, int day, int hour = 12) { return QDateTime(QDate(2026, month, day), QTime(hour, 3)).toSecsSinceEpoch(); }

QmlRecentRequestEntry Request(int id, const QString& address, const QString& label = "Rent", CAmount amount = 50'000)
{
    QmlRecentRequestEntry entry;
    entry.id = id;
    entry.date = QDateTime::fromSecsSinceEpoch(Time(9, 11, 9));
    entry.recipient.address = address.toStdString();
    entry.recipient.label = label.toStdString();
    entry.recipient.amount = amount;
    return entry;
}

struct ReadGate {
    QSemaphore entered, release;
    std::atomic_bool enabled{true};
    void wait() { if (enabled.exchange(false)) { entered.release(); release.acquire(); } }
};

class ActivityWallet : public StubWallet
{
public:
    std::map<Txid, interfaces::WalletTx> transactions;
    std::map<Txid, interfaces::WalletTxStatus> statuses;
    std::map<std::string, std::string> labels;
    std::vector<TransactionChangedFn> callbacks;
    std::map<std::string, wallet::AddressPurpose> purposes;
    std::optional<interfaces::WalletTx> send_draft;
    CTransactionRef previous_tx;
    std::map<Txid, CTransactionRef> flow_parents;
    std::atomic_int parent_reads{0};
    std::atomic_int bump_reads{0};
    std::atomic_int rebroadcast_reads{0};
    std::map<Txid, bool> can_rebroadcast;
    bool broadcast_enabled{true};
    bool can_bump_default{true};
    std::atomic_bool blocking_read_on_gui{false};
    std::atomic_bool fail_history{false};
    std::atomic_bool fail_tx_read{false};
    std::shared_ptr<ReadGate> history_gate, parent_gate, bump_gate;
    void blockingRead() { if (QThread::currentThread() == qApp->thread()) blocking_read_on_gui = true; }
    bool external_signer{false};
    std::atomic_int address_writes{0};
    std::atomic_int commits{0};
    std::atomic_bool busy{false};
    bool snapshot_on_worker{false};
    uint256 tip{1};
    std::atomic_int status_reads{0};
    int label_reads{0};
    int snapshots{0};

    void put(const interfaces::WalletTx& tx, int depth = 6)
    {
        transactions[tx.tx->GetHash()] = tx;
        auto& status = statuses[tx.tx->GetHash()];
        status = {};
        status.depth_in_main_chain = depth;
        status.is_in_main_chain = depth > 0;
    }
    void notify(const interfaces::WalletTx& tx, ChangeType change)
    {
        for (const auto& callback : callbacks) callback(tx.tx->GetHash(), change);
    }
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        blockingRead();
        std::set<interfaces::WalletTx> result;
        for (const auto& [id, tx] : transactions) result.insert(tx);
        if (history_gate) history_gate->wait();
        if (fail_history) throw std::runtime_error("wallet read failed");
        return result;
    }
    interfaces::WalletTx getWalletTx(const Txid& id) override
    {
        blockingRead();
        ++snapshots;
        snapshot_on_worker |= QThread::currentThread() != qApp->thread();
        if (fail_tx_read) throw std::runtime_error("wallet tx read failed");
        const auto it = transactions.find(id);
        return it == transactions.end() ? interfaces::WalletTx{} : it->second;
    }
    CTransactionRef getTx(const Txid& id) override
    {
        blockingRead();
        if (parent_gate) parent_gate->wait();
        ++parent_reads;
        const auto it = flow_parents.find(id);
        return it == flow_parents.end() ? CTransactionRef{} : it->second;
    }
    bool tryGetTxStatus(const Txid& id, interfaces::WalletTxStatus& status, int& height, int64_t& time) override
    {
        ++status_reads;
        if (busy || !statuses.contains(id)) return false;
        status = statuses.at(id);
        height = 100;
        time = 1'789'200'000;
        return true;
    }
    bool tryGetBalances(interfaces::WalletBalances&, uint256& hash) override
    {
        if (busy) return false;
        hash = tip;
        return true;
    }
    bool getAddress(const CTxDestination& address, std::string* label, wallet::AddressPurpose* purpose) override
    {
        blockingRead();
        ++label_reads;
        if (!labels.contains(EncodeDestination(address))) return false;
        if (label) *label = labels.at(EncodeDestination(address));
        if (purpose) *purpose = purposes[EncodeDestination(address)];
        return true;
    }
    bool setAddressBook(const CTxDestination& address, const std::string& label,
                        const std::optional<wallet::AddressPurpose>& purpose) override
    {
        ++address_writes;
        labels[EncodeDestination(address)] = label;
        if (purpose) purposes[EncodeDestination(address)] = *purpose;
        return true;
    }
    CAmount getAvailableBalance(const wallet::CCoinControl&) override { return 10 * COIN; }
    CAmount getBalance() override { return 10 * COIN; }
    bool privateKeysDisabled() override { return external_signer; }
    bool hasExternalSigner() override { return external_signer; }
    util::Result<wallet::CreatedTransactionResult> createTransaction(const std::vector<wallet::CRecipient>&,
        const wallet::CCoinControl&, bool, std::optional<unsigned int>) override
    {
        if (!send_draft) return util::Error{Untranslated("No send draft")};
        return wallet::CreatedTransactionResult{send_draft->tx, 1'000, 3, FeeReason::FEE_RATE_ESTIMATOR};
    }
    std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options, size_t*,
                                            PartiallySignedTransaction& psbt, bool& complete) override
    {
        complete = options.sign;
        for (auto& input : psbt.inputs) {
            input.non_witness_utxo = previous_tx;
            if (complete) input.final_script_sig = CScript{} << std::vector<unsigned char>{};
        }
        return std::nullopt;
    }
    void commitTransaction(CTransactionRef tx, const std::vector<std::string>&) override
    {
        ++commits;
        send_draft->tx = std::move(tx);
        put(*send_draft, 0);
        notify(*send_draft, CT_NEW);
    }
    bool transactionCanBeBroadcast(const Txid& id) override
    {
        blockingRead();
        ++rebroadcast_reads;
        if (!broadcast_enabled) return false;
        const auto it = can_rebroadcast.find(id);
        return it != can_rebroadcast.end() && it->second;
    }
    bool transactionCanBeBumped(const Txid&) override
    {
        blockingRead();
        if (bump_gate) bump_gate->wait();
        ++bump_reads;
        return can_bump_default;
    }
    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn callback) override
    {
        callbacks.push_back(std::move(callback));
        return {};
    }
    std::map<Txid, bool> in_mempool;
    interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& tx_status,
                                            std::vector<std::string>&, std::vector<std::string>&,
                                            bool& is_in_mempool, int& num_blocks) override
    {
        const auto it = transactions.find(txid);
        if (it == transactions.end()) return {};
        if (const auto sit = statuses.find(txid); sit != statuses.end()) tx_status = sit->second;
        const auto mit = in_mempool.find(txid);
        is_in_mempool = mit == in_mempool.end() ? true : mit->second;
        num_blocks = 100;
        return it->second;
    }
};

bool ExportCsv(ActivityProxy& proxy, const QString& path)
{
    QSignalSpy finished(&proxy, &ActivityProxy::exportFinished);
    proxy.exportCsv(path);
    return QTest::qWaitFor([&] { return !finished.isEmpty(); }, 5000) && finished.first().first().toBool();
}

void Wait(Model* model)
{
    QVERIFY2(QTest::qWaitFor([&] { return !model->loading(); }, 5000), "activity worker did not finish");
}

struct Fixture {
    execution::ThreadPool pool;
    ActivityWallet* state;
    std::unique_ptr<WalletQmlModel> wallet;
    Fixture()
    {
        auto backend = std::make_unique<ActivityWallet>();
        state = backend.get();
        auto session = WalletSession::Create(pool, std::move(backend));
        wallet = std::make_unique<WalletQmlModel>(std::move(session));
        QTRY_COMPARE(wallet->balanceSatoshi(), 10 * COIN);
        QTRY_VERIFY(!wallet->receiveRequestReconciliationPending());
        // Scope the thread assertion to activity operations, after the existing
        // address-book model has loaded during wallet construction.
        state->blocking_read_on_gui = false;
    }
    ~Fixture()
    {
        if (!wallet) return;
        QSignalSpy drained{wallet.get(), &WalletQmlModel::shutdownFinished};
        wallet->beginShutdown();
        if (drained.empty()) QVERIFY(drained.wait(10000));
    }
    Model* model() { auto* result = wallet->transactionActivityModel(); Wait(result); return result; }
    void request(const QmlRecentRequestEntry& request) { wallet->receiveRequests()->prependOrReplace(request); }
};

QModelIndex Find(const QAbstractItemModel& model, const QString& txid)
{
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto index = model.index(i, 0);
        if (index.data(Model::TxidRole).toString() == txid) return index;
    }
    return {};
}
} // namespace

class TransactionActivityModelTests : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void historyReadsLeaveTheEventLoopFreeAndDiscardStaleSnapshots();
    void detailReadsDiscardPreviousSelectionsAndHandleMissingTransactions();
    void detailSelectionABClearDiscardsLateAResult();
    void detailSelectionClearBeforeDispatchSettlesLoading();
    void detailSelectionHandlesMissingTxidAndIdempotentClear();
    void detailSelectionRemovedTransactionTransitionsToDetailRemoved();
    void detailSelectionInitialMissingAndRetryableErrorsStayDistinctFromRemoved();
    void detailSelectionSameIdUpdateRefreshesWithoutClearingSelection();
    void pageOwnedDetailsLifecycleAndNoRetainedInstances();
    void largeDetailPreviewDoesNotWaitForInputReads();
    void bumpEligibilityIsOnlyReadForTheSelectedTransaction();
    void deletingWalletDoesNotWaitForActivityReads();
    void rejectedSnapshotClearsLoading();
    void readFailuresCanBeRetried();
    void failedInitialHistoryRetainsWorkAfterNotification_data();
    void failedInitialHistoryRetainsWorkAfterNotification();
    void opensNewTransactionBeforeItsNotification();
    void confirmationUpdatesAreBatchedAndPreserveAmountCaches();
    void copiesRawTransactionAndPublicPaymentRequest();
    void formatsDisplayAmountsForLocale();
    void exposesParentsAndActionsWithoutAllocatingFees();
    void savesBatchRecipientNotesWhenSending_data();
    void savesBatchRecipientNotesWhenSending();
    void filtersWholeTransactionsAndExportsParentImpact();
    void exportsBatchActionsWithoutDuplicatingFees();
    void groupsPendingMonthsAndDaysAndCountsParents();
    void groupsTransactionsInPendingUntilFirstConfirmation();
    void totalsPendingWalletImpactWithoutRequests();
    void movesReplacedBatchToHistoryAndKeepsReplacementPending();
    void associatesRequestsPerOutputAndUpdatesLive();
    void usesPrivateRequestNotesWithoutChangingStoredData();
    void restoresRequestsOnConflictAbandonmentReplacementAndDeletion();
    void sharesAddressAssociationsWithoutDuplicatingParents();
    void preservesStatusWhenBusyAndRetries();
    void refreshesOnWalletTipAndSameHeightReorg();
    void queuesWalletNotificationsAndRetainsStableIndexes();
    void handlesInternalAndMinedTypes();
    void recognizesSelfSendToPaymentRequest_data();
    void recognizesSelfSendToPaymentRequest();
    void loadsFlowLazilyAndRefreshesOutputAssociations();
    void incomingPaymentWithoutRequestUsesAddressBookLabel();
    void evictedUnconfirmedPaymentBecomesInactiveAndRestoresRequest();
    void rebroadcastEligibilityTracksTransitionsAndAgreesWithDetails();
    void rebroadcastEligibilityPreservesKnownStatusWhenBusyAndRetries();
    void rebroadcastEligibilitySkipsImpossibleCandidatesAndAllowsMissingMempool();
    void rebroadcastEligibilityHidesReplacedOriginalWhileReplacementIsActive();
    void unchangedInactiveTransactionPollsDoNotRebuildRows();
    void feeBumpEligibilityRevalidatesWithoutPollingOrFlowReload();
    void labelChangeWhileInactiveResolvesLazilyOnReactivation();
    void cancelledRefreshWhileActiveStillRevalidatesOnReactivation();
    void previewActionsCapInlineRowsWhilePreservingFullActionsAndSearch();
    void coalescesFragmentedReceiveRequestSyncIntoSingleRebuild();
};

void TransactionActivityModelTests::formatsDisplayAmountsForLocale()
{
    const QLocale previous_locale;
    const auto restore_locale = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    QLocale::setDefault(QLocale{"de_DE"});

    Fixture f;
    const auto batch = MakeTx({{120'000, true}}, {{60'000, false}, {40'000, false, false, 2}, {19'000, true, true, 3}});
    CMutableTransaction parent;
    parent.vout.emplace_back(120'000, batch.tx->vout[2].scriptPubKey);
    f.state->flow_parents[batch.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    f.state->put(batch);
    auto* model = f.model();

    auto row = Find(*model, Id(batch));
    QCOMPARE(row.data(Model::AmountRole).toString(), QString("0,00101000 BTC"));

    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(Id(batch));
    QCOMPARE(details.amount(), QString("0,00101000 BTC"));

    f.wallet->setDisplayUnit(3);
    row = Find(*model, Id(batch));
    QCOMPARE(row.data(Model::AmountRole).toString(), QString("101.000 sats"));
    QCOMPARE(row.data(Model::ActionsRole).toList()[0].toMap().value("amount").toString(), QString("60.000 sats"));
    QCOMPARE(details.amount(), QString("101.000 sats"));

    QTRY_COMPARE(details.detailsLoading(), false);
    const auto flow = details.flow();
    QCOMPARE(flow.value("inputs").toList()[0].toMap().value("amount").toString(), QString("120.000 sats"));
    QCOMPARE(flow.value("outputs").toList()[0].toMap().value("amount").toString(), QString("60.000 sats"));
    QCOMPARE(flow.value("feeAmount").toString(), QString("1.000 sats"));
}
void TransactionActivityModelTests::historyReadsLeaveTheEventLoopFreeAndDiscardStaleSnapshots()
{
    Fixture f;
    const auto old_tx = MakeTx({{50'000, false}}, {{49'000, true}});
    const auto new_tx = MakeTx({{60'000, false}}, {{59'000, true}});
    f.state->put(old_tx);
    auto gate = std::make_shared<ReadGate>();
    f.state->history_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    // Construction schedules work; it must not enter the wallet synchronously.
    auto* model = f.wallet->transactionActivityModel();
    QVERIFY(model->loading());
    QCOMPARE(model->rowCount(), 0);
    QTRY_VERIFY(gate->entered.available() > 0);
    bool heartbeat{false};
    QTimer::singleShot(0, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(model->loading());
    QVERIFY(f.wallet->walletSession()->post([state = f.state, new_tx](interfaces::Wallet&) {
        state->transactions.clear();
        state->put(new_tx);
    }));
    model->reload();
    bool inserted_stale{false};
    connect(model, &Model::rowsInserted, model, [&] {
        inserted_stale |= Find(*model, Id(old_tx)).isValid();
        QCOMPARE(QThread::currentThread(), qApp->thread());
    });
    gate->release.release();
    Wait(model);
    QVERIFY(!inserted_stale);
    QVERIFY(Find(*model, Id(new_tx)).isValid());
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::detailReadsDiscardPreviousSelectionsAndHandleMissingTransactions()
{
    Fixture f;
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto b = MakeTx({{60'000, true}}, {{59'000, false}});
    f.state->put(a);
    f.state->put(b);
    auto* model = f.model();
    auto gate = std::make_shared<ReadGate>();
    f.state->parent_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(Id(a));
    QTRY_VERIFY(gate->entered.available() > 0);
    details.setTxid(Id(b));
    QVERIFY(details.detailsLoading());
    QCOMPARE(details.flow().value("outputs").toList().first().toMap().value("amountSat").toLongLong(), 59'000);
    QVERIFY(!details.flow().value("complete").toBool());
    QVERIFY(details.rawTransaction().isEmpty());
    bool showed_stale{false};
    connect(&details, &TransactionActivityDetails::rawTransactionChanged, &details, [&] {
        if (!details.rawTransaction().isEmpty())
            showed_stale |= details.rawTransaction() != QString::fromStdString(EncodeHexTx(*b.tx));
    });
    gate->release.release();
    QTRY_COMPARE(details.detailsLoading(), false);
    f.state->parent_gate.reset();
    QVERIFY(!showed_stale);
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*b.tx)));
    // Removing a previously resolved detail transitions to DetailRemoved with an error,
    // and retrying after it reappears still resolves the full flow.
    f.state->transactions.erase(b.tx->GetHash());
    Q_EMIT f.wallet->transactionChanged(Id(b), CT_DELETED);
    QTRY_COMPARE(details.detailStatus(), TransactionActivityDetails::DetailRemoved);
    QVERIFY(!details.detailsError().isEmpty());
    Wait(model);
    f.state->put(b);
    details.retry();
    QVERIFY(details.detailsLoading());
    QTRY_COMPARE(details.detailsLoading(), false);
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QVERIFY(details.detailsError().isEmpty());
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*b.tx)));
    details.setTxid(QString(64, '0'));
    QTRY_COMPARE(details.detailStatus(), TransactionActivityDetails::DetailMissing);
    QVERIFY(!details.detailsError().isEmpty());
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::detailSelectionABClearDiscardsLateAResult()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto b = MakeTx({{60'000, true}}, {{59'000, false, false, 2}});
    state->put(a);
    state->put(b);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();
    QCOMPARE(model->rowCount(), 2);

    TransactionActivityDetails details;
    details.setActivityModel(model);
    QCOMPARE(details.txid(), QString{});

    const int parent_reads_before = state->parent_reads.load();
    details.setTxid(Id(a));
    QCOMPARE(details.txid(), Id(a));
    QVERIFY(details.detailsLoading());
    // Worker runs A, but its GUI finish callback stays queued.
    QVERIFY(executor.step());
    QCOMPARE(state->parent_reads.load(), parent_reads_before + 1);

    // Switch A -> B -> clear before A's late result reaches the GUI thread.
    details.setTxid(Id(b));
    QCOMPARE(details.txid(), Id(b));
    QVERIFY(details.detailsLoading());
    QVERIFY(details.rawTransaction().isEmpty());

    details.setTxid(QString{});
    QCOMPARE(details.txid(), QString{});
    QVERIFY(!details.hasDetails());

    QSignalSpy txid_changed{&details, &TransactionActivityDetails::txidChanged};
    QSignalSpy status_changed{&details, &TransactionActivityDetails::detailStatusChanged};
    QSignalSpy raw_changed{&details, &TransactionActivityDetails::rawTransactionChanged};
    QSignalSpy flow_changed{&details, &TransactionActivityDetails::flowChanged};

    // Deliver late A result; it must be discarded with no spurious signals or follow-up B read.
    flush_all();
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QCOMPARE(txid_changed.count(), 0);
    QCOMPARE(status_changed.count(), 0);
    QCOMPARE(raw_changed.count(), 0);
    QCOMPARE(flow_changed.count(), 0);
    QCOMPARE(state->parent_reads.load(), parent_reads_before + 1);
    QVERIFY(details.rawTransaction().isEmpty());
    QVERIFY(details.flow().isEmpty());
}

void TransactionActivityModelTests::detailSelectionClearBeforeDispatchSettlesLoading()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto b = MakeTx({{60'000, true}}, {{59'000, false, false, 2}});
    state->put(a);
    state->put(b);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();
    QVERIFY(!model->loading());
    QCOMPARE(executor.pending(), size_t{0});

    TransactionActivityDetails details;
    details.setActivityModel(model);

    // 1. Request A then immediately clear before delivery settles detailsLoading cleanly.
    QSignalSpy details_loading_changed{&details, &TransactionActivityDetails::detailsLoadingChanged};
    const int parent_reads_before = state->parent_reads.load();
    details.setTxid(Id(a));
    QVERIFY(details.detailsLoading());
    QCOMPARE(details_loading_changed.count(), 1);
    QVERIFY(!model->loading());

    details.setTxid(QString{});
    QVERIFY(!details.detailsLoading());
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QCOMPARE(details_loading_changed.count(), 2);

    // Flushing the cancelled job produces no spurious signals or completed data.
    flush_all();
    QCOMPARE(executor.pending(), size_t{0});
    QVERIFY(!details.detailsLoading());
    QCOMPARE(details_loading_changed.count(), 2);
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QVERIFY(details.rawTransaction().isEmpty());
    QCOMPARE(state->parent_reads.load(), parent_reads_before);

    // 2. Preserve model loading when another read is already running in the executor.
    model->reload();
    QVERIFY(model->loading());
    QCoreApplication::processEvents(); // Dispatches reload to ManualExecutor.
    QVERIFY(executor.pending() >= size_t{1});
    details.setTxid(Id(a));
    details.setTxid(QString{});
    QVERIFY(model->loading());
    QVERIFY(!details.detailsLoading());
    flush_all();
    QVERIFY(!model->loading());
    QCOMPARE(state->parent_reads.load(), parent_reads_before);

    // 3. Preserve model loading when other pending (undispatched) work remains.
    const int status_reads_before = state->status_reads.load();
    model->refreshStatuses();
    details.setTxid(Id(a));
    details.setTxid(QString{});
    QVERIFY(model->loading());
    flush_all();
    QVERIFY(!model->loading());
    QVERIFY(state->status_reads.load() > status_reads_before);
    QCOMPARE(state->parent_reads.load(), parent_reads_before);

    // 4. Request A -> clear -> request B before dispatch still runs B and settles cleanly.
    details.setTxid(Id(a));
    QVERIFY(details.detailsLoading());
    details.setTxid(QString{});
    QVERIFY(!details.detailsLoading());
    details.setTxid(Id(b));
    QVERIFY(details.detailsLoading());
    flush_all();
    QVERIFY(!details.detailsLoading());
    QCOMPARE(details.txid(), Id(b));
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*b.tx)));
    QCOMPARE(state->parent_reads.load(), parent_reads_before + 1);
}

void TransactionActivityModelTests::detailSelectionHandlesMissingTxidAndIdempotentClear()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    state->put(a);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();

    TransactionActivityDetails details;
    details.setActivityModel(model);
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QVERIFY(!details.hasDetails());

    // Clearing an already-empty target is a no-op.
    QSignalSpy txid_changed{&details, &TransactionActivityDetails::txidChanged};
    QSignalSpy status_changed{&details, &TransactionActivityDetails::detailStatusChanged};
    QSignalSpy loading_changed{&details, &TransactionActivityDetails::detailsLoadingChanged};
    details.setTxid(QString{});
    QCOMPARE(txid_changed.count(), 0);
    QCOMPARE(status_changed.count(), 0);
    QCOMPARE(loading_changed.count(), 0);

    // Selecting a missing txid reports DetailLoading, then DetailMissing (not DetailRemoved).
    const QString missing_txid(64, QLatin1Char('a'));
    QStringList signal_order;
    connect(&details, &TransactionActivityDetails::txidChanged, &details, [&] { signal_order.append(QStringLiteral("txid")); });
    connect(&details, &TransactionActivityDetails::detailStatusChanged, &details, [&] { signal_order.append(QStringLiteral("status")); });

    details.setTxid(missing_txid);
    QCOMPARE(details.txid(), missing_txid);
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    QCOMPARE(signal_order, (QStringList{QStringLiteral("txid"), QStringLiteral("status")}));
    QVERIFY(details.detailsLoading());
    QVERIFY(details.detailsError().isEmpty());

    flush_all();
    QCOMPARE(details.txid(), missing_txid);
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailMissing);
    QVERIFY(!model->hasTransaction(missing_txid));
    QCOMPARE(details.detailsLoading(), false);
    QVERIFY(!details.detailsError().isEmpty());

    // Explicit clear emits txidChanged before detailStatusChanged.
    signal_order.clear();
    details.setTxid(QString{});
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QCOMPARE(signal_order, (QStringList{QStringLiteral("txid"), QStringLiteral("status")}));
    QVERIFY(!details.hasDetails());

    // Setting an existing txid then clearing drops flow and returns to DetailNone.
    details.setTxid(Id(a));
    flush_all();
    QCOMPARE(details.txid(), Id(a));
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    details.setTxid(QString{});
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);
    QVERIFY(details.flow().isEmpty());
}

void TransactionActivityModelTests::detailSelectionRemovedTransactionTransitionsToDetailRemoved()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto b = MakeTx({{60'000, true}}, {{59'000, false, false, 2}});
    const auto c = MakeTx({{70'000, true}}, {{69'000, false, false, 3}});
    state->put(a);
    state->put(b);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();

    TransactionActivityDetails details;
    details.setActivityModel(model);

    // 1. Load A -> remove A from wallet -> reload() transitions DetailReady -> DetailRemoved.
    details.setTxid(Id(a));
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QCOMPARE(details.txid(), Id(a));
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*a.tx)));

    QSignalSpy status_changed{&details, &TransactionActivityDetails::detailStatusChanged};
    state->transactions.erase(a.tx->GetHash());
    model->reload();
    flush_all();
    flush_all();

    QCOMPARE(details.txid(), Id(a));
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailRemoved);
    QCOMPARE(status_changed.count(), 1);
    QVERIFY(!model->hasTransaction(Id(a)));
    QCOMPARE(details.detailsLoading(), false);
    QVERIFY(!details.detailsError().isEmpty());

    details.setTxid(QString{});
    QCOMPARE(details.txid(), QString{});
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailNone);

    // 2. Load B -> remove B -> CT_DELETED notification also transitions DetailReady -> DetailRemoved.
    details.setTxid(Id(b));
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    status_changed.clear();
    state->transactions.erase(b.tx->GetHash());
    Q_EMIT wallet.transactionChanged(Id(b), CT_DELETED);
    flush_all();
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailRemoved);
    QCOMPARE(status_changed.count(), 1);
    details.setTxid(QString{});

    // 3. Transaction opened before its notification (DetailLoading -> DetailReady) still
    //    transitions to DetailRemoved if it later disappears on refresh.
    state->put(c);
    details.setTxid(Id(c));
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    status_changed.clear();
    state->transactions.erase(c.tx->GetHash());
    model->reload();
    flush_all();
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailRemoved);
    QCOMPARE(status_changed.count(), 1);
}

void TransactionActivityModelTests::detailSelectionInitialMissingAndRetryableErrorsStayDistinctFromRemoved()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto b = MakeTx({{60'000, true}}, {{59'000, false, false, 2}});
    state->put(a);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();

    TransactionActivityDetails details;
    details.setActivityModel(model);

    // 1. Initial lookup of a never-present txid stays DetailLoading -> DetailMissing, never DetailRemoved.
    const QString missing_txid(64, QLatin1Char('b'));
    details.setTxid(missing_txid);
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailMissing);
    QVERIFY(!details.detailsError().isEmpty());
    // Retrying an initial missing ID goes back to DetailLoading -> DetailMissing.
    details.retry();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailMissing);
    details.setTxid(QString{});

    // 2. Retryable read failure during initial lookup -> DetailError (not DetailRemoved or DetailMissing).
    state->put(b);
    state->fail_tx_read = true;
    details.setTxid(Id(b));
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailError);
    QVERIFY(!details.detailsError().isEmpty());
    QCOMPARE(details.detailsLoading(), false);
    // Retrying once the read succeeds resolves to DetailReady.
    state->fail_tx_read = false;
    details.retry();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailLoading);
    QVERIFY(details.detailsError().isEmpty());
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QVERIFY(details.detailsError().isEmpty());
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*b.tx)));

    // 3. Retryable read failure on an already-loaded transaction -> DetailError (not DetailRemoved)
    //    while preserving cached data, and retry recovers cleanly.
    state->fail_history = true;
    model->reload();
    flush_all();
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailError);
    QVERIFY(!details.detailsError().isEmpty());
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*b.tx)));

    state->fail_history = false;
    details.retry();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QVERIFY(details.detailsLoading());
    QVERIFY(details.detailsError().isEmpty());
    flush_all();
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QCOMPARE(details.detailsLoading(), false);
    QVERIFY(details.detailsError().isEmpty());
}

void TransactionActivityModelTests::detailSelectionSameIdUpdateRefreshesWithoutClearingSelection()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto a = MakeTx({{50'000, true}}, {{49'000, false}});
    state->put(a, 0);
    state->can_bump_default = true;
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();

    TransactionActivityDetails selected;
    selected.setActivityModel(model);
    selected.setTxid(Id(a));
    QVERIFY(selected.hasDetails());
    QVERIFY(selected.detailsLoading());
    flush_all();
    QCOMPARE(selected.detailStatus(), TransactionActivityDetails::DetailReady);
    QVERIFY(selected.hasDetails());
    QCOMPARE(selected.detailsLoading(), false);
    QCOMPARE(selected.depth(), 0);
    QCOMPARE(selected.canBump(), true);
    QCOMPARE(selected.rawTransaction(), QString::fromStdString(EncodeHexTx(*a.tx)));

    QSignalSpy depth_changed{&selected, &TransactionActivityDetails::depthChanged};
    QSignalSpy can_bump_changed{&selected, &TransactionActivityDetails::canBumpChanged};
    QSignalSpy raw_tx_changed{&selected, &TransactionActivityDetails::rawTransactionChanged};
    QSignalSpy amount_changed{&selected, &TransactionActivityDetails::amountChanged};
    QSignalSpy flow_changed{&selected, &TransactionActivityDetails::flowChanged};
    QSignalSpy loading_changed{&selected, &TransactionActivityDetails::detailsLoadingChanged};

    // Retry preserves cached resolved details and bump eligibility while refreshing.
    selected.retry();
    QCOMPARE(selected.detailsLoading(), true);
    QCOMPARE(selected.canBump(), true);
    QCOMPARE(selected.rawTransaction(), QString::fromStdString(EncodeHexTx(*a.tx)));
    QCOMPARE(loading_changed.count(), 1);
    QCOMPARE(raw_tx_changed.count(), 0);
    QCOMPARE(amount_changed.count(), 0);
    flush_all();
    QCOMPARE(selected.detailsLoading(), false);
    QCOMPARE(loading_changed.count(), 2);

    // Same-ID wallet update refreshes confirmation depth, label, and bump eligibility in place.
    state->statuses[a.tx->GetHash()].depth_in_main_chain = 2;
    state->statuses[a.tx->GetHash()].is_in_main_chain = true;
    state->labels[Address(a, 0).toStdString()] = "Updated recipient";
    Q_EMIT wallet.transactionChanged(Id(a), CT_UPDATED);
    flush_all();
    // Drain the follow-up resolveDetail queued when detailSourceUpdated fires.
    flush_all();

    QCOMPARE(selected.detailStatus(), TransactionActivityDetails::DetailReady);
    QCOMPARE(selected.depth(), 2);
    QCOMPARE(selected.canBump(), false);
    QCOMPARE(selected.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Updated recipient"));
    // Verify per-property NOTIFY accuracy: unchanged fields do not emit.
    QCOMPARE(depth_changed.count(), 1);
    QCOMPARE(can_bump_changed.count(), 1);
    QCOMPARE(flow_changed.count(), 1);
    QCOMPARE(raw_tx_changed.count(), 0);
    QCOMPARE(amount_changed.count(), 0);
}

void TransactionActivityModelTests::pageOwnedDetailsLifecycleAndNoRetainedInstances()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto tx_a = MakeTx({{50'000, true}}, {{49'000, false}});
    const auto tx_b = MakeTx({{60'000, true}}, {{59'000, false, false, 2}});
    state->put(tx_a, 0);
    state->put(tx_b, 3);
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel wallet{session};
    const auto cleanup = qScopeGuard([&] {
        wallet.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    });
    auto* model = wallet.transactionActivityModel();
    const auto flush_all = [&] {
        executor.drainWithGui();
    };
    flush_all();

    // 1. A -> B where A's page is destroyed before A's async worker completes.
    {
        auto page_a = std::make_unique<TransactionActivityDetails>();
        QPointer<TransactionActivityDetails> page_a_ptr = page_a.get();
        QSignalSpy page_a_destroyed{page_a.get(), &QObject::destroyed};
        page_a->setActivityModel(model);
        page_a->setTxid(Id(tx_a));
        QVERIFY(page_a_ptr);
        QVERIFY(page_a->hasDetails());
        QVERIFY(page_a->detailsLoading());

        auto page_b = std::make_unique<TransactionActivityDetails>();
        QPointer<TransactionActivityDetails> page_b_ptr = page_b.get();
        QSignalSpy page_b_destroyed{page_b.get(), &QObject::destroyed};
        page_b->setActivityModel(model);
        page_b->setTxid(Id(tx_b));
        QVERIFY(page_b_ptr);

        // Destroy A before draining its queued worker result.
        page_a.reset();
        QVERIFY(!page_a_ptr);
        QCOMPARE(page_a_destroyed.count(), 1);

        flush_all();
        QVERIFY(page_b_ptr);
        QCOMPARE(page_b->txid(), Id(tx_b));
        QCOMPARE(page_b->detailStatus(), TransactionActivityDetails::DetailReady);
        QCOMPARE(page_b->rawTransaction(), QString::fromStdString(EncodeHexTx(*tx_b.tx)));
        QCOMPARE(page_b->depth(), 3);
        page_b.reset();
        QVERIFY(!page_b_ptr);
        QCOMPARE(page_b_destroyed.count(), 1);
    }

    // 2. Request superseded on the same object before completion ignores stale A result.
    {
        TransactionActivityDetails page;
        page.setActivityModel(model);
        page.setTxid(Id(tx_a));
        QVERIFY(executor.step()); // A finishes on worker, GUI callback still queued.
        page.setTxid(Id(tx_b));   // Supersedes A before A's GUI callback runs.
        flush_all();
        QCOMPARE(page.txid(), Id(tx_b));
        QCOMPARE(page.rawTransaction(), QString::fromStdString(EncodeHexTx(*tx_b.tx)));
    }

    // 3. Removing a previously displayed transaction transitions to DetailRemoved.
    {
        TransactionActivityDetails page;
        page.setActivityModel(model);
        page.setTxid(Id(tx_a));
        flush_all();
        QCOMPARE(page.detailStatus(), TransactionActivityDetails::DetailReady);
        state->transactions.erase(tx_a.tx->GetHash());
        Q_EMIT wallet.transactionChanged(Id(tx_a), CT_DELETED);
        flush_all();
        QCOMPARE(page.detailStatus(), TransactionActivityDetails::DetailRemoved);
        QVERIFY(!page.detailsError().isEmpty());
    }

    // 4. Wallet unload / stop settles loading while keeping cached preview intact.
    {
        TransactionActivityDetails page;
        page.setActivityModel(model);
        page.setTxid(Id(tx_b));
        QVERIFY(page.detailsLoading());
        model->stop();
        QCOMPARE(page.detailsLoading(), false);
        QVERIFY(page.hasDetails());
        QCOMPARE(page.depth(), 3);
    }

    // 5. Browse 100 distinct transactions and confirm zero retained instances.
    ManualExecutor bench_executor;
    auto bench_wallet_impl = std::make_unique<ActivityWallet>();
    auto* bench_state = bench_wallet_impl.get();
    QStringList bench_txids;
    bench_txids.reserve(100);
    for (int i = 0; i < 100; ++i) {
        const auto tx = MakeTx({{100'000 + i, true}}, {{99'000 + i, false}});
        CMutableTransaction parent;
        parent.vout.emplace_back(100'000 + i, tx.tx->vout[0].scriptPubKey);
        bench_state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
        bench_state->put(tx, i % 10);
        bench_txids.append(Id(tx));
    }
    std::vector<std::pair<CAmount, bool>> many_inputs;
    many_inputs.reserve(50);
    for (int i = 0; i < 50; ++i) many_inputs.emplace_back(10'000 + i, true);
    const auto heavy_tx = MakeTx(many_inputs, {{490'000, false}});
    for (const auto& input : heavy_tx.tx->vin) {
        CMutableTransaction parent;
        parent.vout.emplace_back(10'000, heavy_tx.tx->vout[0].scriptPubKey);
        bench_state->flow_parents[input.prevout.hash] = MakeTransactionRef(parent);
    }
    bench_state->put(heavy_tx, 1);

    auto bench_session = WalletSession::Create(bench_executor, std::move(bench_wallet_impl));
    WalletQmlModel bench_wallet{bench_session};
    const auto bench_cleanup = qScopeGuard([&] {
        bench_wallet.beginShutdown();
        bench_executor.drain();
        QCoreApplication::processEvents();
    });
    auto* bench_model = bench_wallet.transactionActivityModel();
    const auto flush_bench = [&] {
        QCoreApplication::processEvents();
        bench_executor.drain();
        QCoreApplication::processEvents();
    };
    flush_bench();

    const auto read_rss_kb = []() -> qint64 {
        QFile statm(QStringLiteral("/proc/self/statm"));
        if (!statm.open(QIODevice::ReadOnly)) return -1;
        const auto parts = statm.readAll().trimmed().split(' ');
        return parts.size() >= 2 ? parts[1].toLongLong() * 4 : -1;
    };

    const auto measure_open = [&](const QString& label, const QString& txid) {
        QElapsedTimer timer;
        timer.start();
        TransactionActivityDetails page;
        page.setActivityModel(bench_model);
        page.setTxid(txid);
        const qint64 preview_us = timer.nsecsElapsed() / 1000;
        flush_bench();
        const qint64 resolved_us = timer.nsecsElapsed() / 1000;
        QCOMPARE(page.detailStatus(), TransactionActivityDetails::DetailReady);
        QVERIFY(!page.rawTransaction().isEmpty());
        qInfo() << label << "preview_us=" << preview_us << "resolved_us=" << resolved_us;
    };

    measure_open(QStringLiteral("typical-tx-open"), bench_txids.first());
    measure_open(QStringLiteral("typical-tx-reopen"), bench_txids.first());
    measure_open(QStringLiteral("many-input-50-open"), Id(heavy_tx));
    measure_open(QStringLiteral("many-input-50-reopen"), Id(heavy_tx));

    const qint64 rss_before_kb = read_rss_kb();
    QList<QPointer<TransactionActivityDetails>> opened;
    opened.reserve(bench_txids.size());
    for (const auto& id : bench_txids) {
        auto page = std::make_unique<TransactionActivityDetails>();
        opened.append(page.get());
        page->setActivityModel(bench_model);
        page->setTxid(id);
        flush_bench();
        QCOMPARE(page->detailStatus(), TransactionActivityDetails::DetailReady);
    }
    const qint64 rss_after_kb = read_rss_kb();
    int live_instances = 0;
    for (const auto& ptr : opened) {
        if (ptr) ++live_instances;
    }
    QCOMPARE(live_instances, 0);
    qInfo() << "after-100-txs live_instances=" << live_instances
            << "rss_before_kb=" << rss_before_kb << "rss_after_kb=" << rss_after_kb;
}

void TransactionActivityModelTests::largeDetailPreviewDoesNotWaitForInputReads()
{
    Fixture f;
    std::vector<Output> outputs(1001, {1'000, false});
    outputs[500] = {2'000, true, false, 2};
    const auto tx = MakeTx({{1'003'000, false}}, outputs);
    CMutableTransaction parent;
    parent.vout.emplace_back(1'003'000, tx.tx->vout[0].scriptPubKey);
    f.state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    f.state->put(tx);
    auto request = Request(91, Address(tx, 500), "Invoice", 2'000);
    request.recipient.noteSelf = "My payment";
    f.request(request);
    auto* model = f.model();
    const auto label_reads = f.state->label_reads;
    auto gate = std::make_shared<ReadGate>();
    f.state->parent_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(Id(tx));
    const auto flow = details.flow();
    const auto shown = flow.value("outputs").toList();
    QVERIFY(details.detailsLoading());
    QCOMPARE(f.state->label_reads, label_reads);
    // The background read may already have started. Only a read on this thread is wrong.
    QVERIFY(!f.state->blocking_read_on_gui);
    QCOMPARE(flow.value("outputCount").toInt(), 1001);
    QCOMPARE(shown.size(), 2);
    QCOMPARE(shown[0].toMap().value("kind").toString(), QString("output-group"));
    QCOMPARE(shown[0].toMap().value("outputCount").toInt(), 1000);
    QCOMPARE(shown[0].toMap().value("amountSat").toLongLong(), 1'000'000);
    QCOMPARE(shown[1].toMap().value("id").toString(), QString("output:500"));
    QCOMPARE(shown[1].toMap().value("address").toString(), Address(tx, 500));
    QCOMPARE(shown[1].toMap().value("label").toString(), QString("My payment"));
    QCOMPARE(shown[1].toMap().value("paymentRequests").toList().size(), 1);
    QVERIFY(!flow.value("inputs").toList().first().toMap().value("amountKnown").toBool());
    QVERIFY(!flow.value("feeKnown").toBool());
    QTRY_VERIFY(gate->entered.available() > 0);
    bool heartbeat{false};
    QTimer::singleShot(0, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(details.detailsLoading());
    gate->release.release();
    QTRY_COMPARE(details.detailsLoading(), false);
    const auto resolved = details.flow();
    QCOMPARE(resolved.value("outputs").toList().size(), 1001);
    QCOMPARE(resolved.value("outputs").toList()[500].toMap().value("label").toString(), QString("My payment"));
    QVERIFY(resolved.value("complete").toBool());
    QCOMPARE(resolved.value("feeSat").toLongLong(), 1'000);
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::bumpEligibilityIsOnlyReadForTheSelectedTransaction()
{
    Fixture f;
    for (int i = 0; i < 100; ++i) f.state->put(MakeTx({{100'000, true}}, {{99'000 - i, false}}), 0);
    auto* model = f.model();
    model->refreshStatuses();
    Wait(model);
    QCOMPARE(f.state->bump_reads, 0);
    const auto txid = model->index(0).data(Model::TxidRole).toString();
    auto gate = std::make_shared<ReadGate>();
    f.state->bump_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(txid);
    QTRY_VERIFY(gate->entered.available() > 0);
    QVERIFY(details.detailsLoading());
    QVERIFY(!details.canBump());
    gate->release.release();
    QTRY_COMPARE(details.detailsLoading(), false);
    QCOMPARE(f.state->bump_reads, 1);
    QVERIFY(details.canBump());
    details.setTxid(QString{});
    model->refreshStatuses();
    Wait(model);
    QCOMPARE(f.state->bump_reads, 1);
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::deletingWalletDoesNotWaitForActivityReads()
{
    Fixture f;
    auto gate = std::make_shared<ReadGate>();
    f.state->history_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    const std::weak_ptr<WalletSession> lifetime = f.wallet->walletSession();
    auto* model = f.wallet->transactionActivityModel();
    QTRY_VERIFY(gate->entered.available() > 0);
    QSignalSpy changes(model, &Model::countChanged);
    Q_EMIT f.wallet->walletUnloaded();
    QVERIFY(!model->loading());
    // A synchronous join here would deadlock: release happens after deletion.
    // The WalletSession QObject is destroyed immediately on the GUI thread while
    // its private State keeps the wallet handle alive until the read finishes.
    f.wallet.reset();
    QVERIFY(lifetime.expired());
    gate->release.release();
    QCOMPARE(changes.count(), 0);
}

void TransactionActivityModelTests::opensNewTransactionBeforeItsNotification()
{
    Fixture f;
    auto* model = f.model();
    const auto tx = MakeTx({{50'000, true}}, {{49'000, false}});
    f.state->put(tx, 0);
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(Id(tx));
    QCOMPARE(model->rowCount(), 0);
    QVERIFY(details.detailsLoading());
    QTRY_COMPARE(details.detailStatus(), TransactionActivityDetails::DetailReady);
    QTRY_COMPARE(details.detailsLoading(), false);
    QVERIFY(details.hasDetails());
    QVERIFY(!details.flow().isEmpty());
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*tx.tx)));
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::rejectedSnapshotClearsLoading()
{
    ManualExecutor executor;
    auto session = WalletSession::Create(executor, std::make_unique<MockWallet>());
    WalletQmlModel wallet{session};
    auto* model = wallet.transactionActivityModel();
    const QString txid = Id(MakeTx({{50'000, false}}, {{49'000, true}}));

    // The wallet closes before scheduling the detail lookup or submitting the history read.
    session->close();
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(txid);
    QCOMPARE(details.detailsLoading(), false);
    QVERIFY(!details.detailsError().isEmpty());
    QCOMPARE(details.detailStatus(), TransactionActivityDetails::DetailError);
    QCoreApplication::processEvents();
    QVERIFY(!model->loading());
    QVERIFY(!model->loadError().isEmpty());

    wallet.beginShutdown();
    executor.drain();
    QCoreApplication::processEvents();
}

void TransactionActivityModelTests::readFailuresCanBeRetried()
{
    Fixture f;
    f.state->fail_history = true;
    auto* model = f.model();
    QVERIFY(!model->loadError().isEmpty());
    f.state->fail_history = false;
    f.state->put(MakeTx({{50'000, false}}, {{49'000, true}}));
    model->reload();
    Wait(model);
    QVERIFY(model->loadError().isEmpty());
    QCOMPARE(model->rowCount(), 1);
}

void TransactionActivityModelTests::failedInitialHistoryRetainsWorkAfterNotification_data()
{
    QTest::addColumn<bool>("retry_fails");
    QTest::newRow("retry-succeeds") << false;
    QTest::newRow("retry-fails") << true;
}

void TransactionActivityModelTests::failedInitialHistoryRetainsWorkAfterNotification()
{
    QFETCH(bool, retry_fails);
    Fixture f;
    const auto old_tx = MakeTx({{50'000, false}}, {{49'000, true}});
    const auto new_tx = MakeTx({{60'000, false}}, {{59'000, true}});
    f.state->put(old_tx);
    f.state->fail_history = true;
    auto gate = std::make_shared<ReadGate>();
    f.state->history_gate = gate;
    const auto release = qScopeGuard([&] { gate->release.release(); });
    auto* model = f.wallet->transactionActivityModel();
    QTRY_VERIFY(gate->entered.available() > 0);
    QVERIFY(f.wallet->walletSession()->post([state = f.state, new_tx, retry_fails](interfaces::Wallet&) {
        state->put(new_tx);
        state->fail_history = retry_fails;
    }));
    Q_EMIT f.wallet->transactionChanged(Id(new_tx), CT_NEW);
    gate->release.release();
    Wait(model);
    if (retry_fails) {
        QVERIFY(!model->loadError().isEmpty());
        QCOMPARE(model->rowCount(), 0);
        f.state->fail_history = false;
        model->reload();
        Wait(model);
    }
    QVERIFY(model->loadError().isEmpty());
    QCOMPARE(model->rowCount(), 2);
    QVERIFY(Find(*model, Id(old_tx)).isValid());
    QVERIFY(Find(*model, Id(new_tx)).isValid());
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::confirmationUpdatesAreBatchedAndPreserveAmountCaches()
{
    Fixture f;
    for (int i = 0; i < 2000; ++i) f.state->put(MakeTx({{100'000, true}}, {{99'000 - i, false}}), 6);
    auto* source = f.model();
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    QSignalSpy changes(source, &Model::dataChanged);
    QSignalSpy pending(&proxy, &ActivityProxy::pendingBalanceChanged);
    QSignalSpy maximum(&proxy, &ActivityProxy::availableMaxAmountChanged);
    const auto before = proxy.availableMaxAmount();
    for (auto& [id, status] : f.state->statuses) ++status.depth_in_main_chain;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(changes.size(), 1);
    QCOMPARE(changes.first().at(2).value<QList<int>>(), QList<int>{Model::DepthRole});
    QCOMPARE(pending.size(), 0);
    QCOMPARE(maximum.size(), 0);
    QCOMPARE(proxy.availableMaxAmount(), before);
    QCOMPARE(proxy.pendingBalanceSat(), 0);
}

void TransactionActivityModelTests::copiesRawTransactionAndPublicPaymentRequest()
{
    Fixture f;
    const auto tx = MakeTx({{100'000, true}}, {{99'000, false}});
    f.state->put(tx);
    auto request = Request(1, Address(tx), "Public label", 10'000);
    request.recipient.message = "Public message";
    request.recipient.noteSelf = "Private note";
    f.request(request);
    const auto* model = f.model();
    QCOMPARE(model->rawTransaction(Id(tx)), QString::fromStdString(EncodeHexTx(*tx.tx)));
    QVERIFY(model->rawTransaction("missing").isEmpty());
    const auto uri = model->paymentRequestUri("1");
    QCOMPARE(uri, ReceiveRequestHistoryModel::BuildBitcoinUri(Address(tx), 10'000, "Public label", "Public message"));
    QVERIFY(!uri.contains("Private"));
    QVERIFY(model->paymentRequestUri("missing").isEmpty());
}

void TransactionActivityModelTests::loadsFlowLazilyAndRefreshesOutputAssociations()
{
    Fixture f;
    const auto tx = MakeTx({{100'000, true}}, {{70'000, false}, {29'000, true, true, 2}});
    CMutableTransaction parent;
    parent.vout.emplace_back(100'000, tx.tx->vout[1].scriptPubKey);
    f.state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    const QString input_address = Address(tx, 1);
    f.state->labels[input_address.toStdString()] = "Savings";
    f.state->put(tx, 2);
    f.state->statuses[tx.tx->GetHash()].block_height = 100;
    auto* model = f.model();
    QCOMPARE(f.state->parent_reads, 0);
    TransactionActivityDetails details;
    details.setActivityModel(model);
    details.setTxid(Id(tx));
    QTRY_COMPARE(details.detailsLoading(), false);
    QCOMPARE(f.state->parent_reads, 1);
    QCOMPARE(details.rawTransaction(), QString::fromStdString(EncodeHexTx(*tx.tx)));
    QCOMPARE(details.blockHeightKnown(), true);
    QCOMPARE(details.blockHeight(), 100);
    QCOMPARE(details.feeKnown(), true);
    QCOMPARE(details.feeSat(), qint64{1'000});
    QVERIFY(details.feeRateKnown() && details.feeRateSatPerVb() > 0);
    QCOMPARE(details.size(), qint64(GetSerializeSize(TX_WITH_WITNESS(*tx.tx))));
    QCOMPARE(details.version(), qint64(tx.tx->version));
    QCOMPARE(details.lockTime(), qint64(tx.tx->nLockTime));
    QCOMPARE(details.weight(), details.flow().value("weight").toLongLong());
    QVERIFY(details.weight() > 0);
    QCOMPARE(details.flow().value("outputs").toList().size(), 2);
    const auto input = details.flow().value("inputs").toList()[0].toMap();
    QCOMPARE(input.value("address").toString(), input_address);
    QCOMPARE(input.value("label").toString(), QString("Savings"));
    QVERIFY(input.value("paymentRequests").toList().isEmpty());
    QCOMPARE(Find(*model, Id(tx)).data(Model::ActionsRole).toList().size(), 1);
    model->refreshStatuses();
    Wait(model);
    QCOMPARE(f.state->parent_reads, 1);

    // Address edits refresh the input title on the open details object.
    QSignalSpy input_changed(&details, &TransactionActivityDetails::flowChanged);
    f.state->labels[input_address.toStdString()] = "Long-term savings";
    Q_EMIT f.wallet->addressListChanged();
    Wait(f.wallet->transactionActivityModel());
    QTRY_VERIFY(!input_changed.isEmpty());
    QCOMPARE(details.flow().value("inputs").toList()[0].toMap().value("label").toString(),
        QString("Long-term savings"));
    f.state->labels[input_address.toStdString()].clear();
    Q_EMIT f.wallet->addressListChanged();
    Wait(f.wallet->transactionActivityModel());
    QTRY_VERIFY(details.flow().value("inputs").toList()[0].toMap().value("label").toString().isEmpty());

    auto request = Request(91, Address(tx, 1), "Public name");
    request.recipient.noteSelf = "Private note";
    const int parents_after_labels = f.state->parent_reads.load();
    QSignalSpy changed(&details, &TransactionActivityDetails::flowChanged);
    f.request(request);
    QCOMPARE(changed.count(), 1);
    auto output = details.flow().value("outputs").toList()[1].toMap();
    QCOMPARE(output.value("label").toString(), QString("Private note"));
    QCOMPARE(output.value("paymentRequests").toList().size(), 1);
    request.recipient.noteSelf.clear();
    f.request(request);
    f.wallet->setDisplayUnit(3);
    output = details.flow().value("outputs").toList()[1].toMap();
    QVERIFY(output.value("label").toString().isEmpty());
    QVERIFY(output.value("amount").toString().endsWith(" sats"));
    QCOMPARE(f.state->parent_reads.load(), parents_after_labels);
    QCOMPARE(f.state->address_writes, 0);
    f.state->notify(tx, CT_UPDATED);
    QTRY_COMPARE(f.state->parent_reads.load(), parents_after_labels + 1);
    details.setTxid(QStringLiteral("not a txid"));
    QTRY_COMPARE(details.detailStatus(), TransactionActivityDetails::DetailMissing);
}

void TransactionActivityModelTests::exposesParentsAndActionsWithoutAllocatingFees()
{
    Fixture f;
    const auto batch = MakeTx({{120'000, true}}, {{60'000, false}, {40'000, false, false, 2}, {19'000, true, true, 3}});
    f.state->put(batch);
    f.state->labels[Address(batch).toStdString()] = "Robert";
    f.state->labels[Address(batch, 1).toStdString()] = "Elisabeth";
    auto* source = f.model();
    QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QCOMPARE(source->rowCount(), 1);
    QCOMPARE(source->transactionCount(), 1);
    QCOMPARE(source->requestCount(), 0);
    const auto row = source->index(0);
    QCOMPARE(row.data(Model::ActivityTypeRole).toInt(), int(Model::Multiple));
    QCOMPARE(row.data(Model::NetAmountSatRole).toLongLong(), -101'000);
    QCOMPARE(row.data(Model::FeeSatRole).toLongLong(), 1'000);
    QVERIFY(row.data(Model::FeeKnownRole).toBool());
    QCOMPARE(row.data(Model::AmountRole).toString(), QString("0.00101000 BTC"));
    QVERIFY(row.data(Model::AddressRole).toString().isEmpty());
    const auto actions = row.data(Model::ActionsRole).toList();
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions[0].toMap().value("label").toString(), QString("Robert"));
    QVERIFY(actions[0].toMap().value("amountKnown").toBool());
    QCOMPARE(actions[0].toMap().value("amountSat").toLongLong(), 60'000);
    QVERIFY(actions[1].toMap().value("amountKnown").toBool());
    QCOMPARE(actions[1].toMap().value("amountSat").toLongLong(), 40'000);
    QCOMPARE(actions[1].toMap().value("outputIndex").toInt(), 1);
    QVERIFY(actions[0].toMap().value("actionId") != actions[1].toMap().value("actionId"));

    const int reads = f.state->status_reads + f.state->label_reads + f.state->snapshots;
    for (auto role : source->roleNames().keys()) source->data(row, role);
    QCOMPARE(f.state->status_reads + f.state->label_reads + f.state->snapshots, reads);
    f.wallet->setDisplayUnit(3);
    QVERIFY(row.data(Model::AmountRole).toString().endsWith(" sats"));
    QVERIFY(row.data(Model::ActionsRole).toList()[0].toMap().value("amount").toString().endsWith(" sats"));
    QCOMPARE(row.data(Model::NetAmountSatRole).toLongLong(), -101'000);
}

void TransactionActivityModelTests::savesBatchRecipientNotesWhenSending_data()
{
    QTest::addColumn<bool>("externalSigner");
    QTest::newRow("local-signing") << false;
    QTest::newRow("external-signing") << true;
}

void TransactionActivityModelTests::savesBatchRecipientNotesWhenSending()
{
    QFETCH(bool, externalSigner);
    Fixture f;
    auto batch = MakeTx({{130'000, true}},
        {{60'000, false}, {40'000, false, false, 2}, {10'000, false, false, 3}, {19'000, true, true, 4}});
    CMutableTransaction previous;
    previous.vout.emplace_back(130'000, CScript{} << OP_DROP << OP_TRUE);
    f.state->previous_tx = MakeTransactionRef(previous);
    CMutableTransaction spending{*batch.tx};
    spending.vin[0].prevout = COutPoint{f.state->previous_tx->GetHash(), 0};
    batch.tx = MakeTransactionRef(spending);
    f.state->send_draft = batch;
    f.state->external_signer = externalSigner;
    const auto second_address = Address(batch, 1).toStdString();
    f.state->labels[second_address] = "Previous label";
    f.state->purposes[second_address] = wallet::AddressPurpose::RECEIVE;
    auto request = Request(1, Address(batch, 1), "Public request name");
    request.recipient.noteSelf = "Private request note";
    f.request(request);

    auto* source = f.model();
    auto* recipients = f.wallet->sendRecipientList();
    const QStringList notes{QStringLiteral("Robert · September"), QStringLiteral("Elisabeth · September"), QString{}};
    for (int i = 0; i < notes.size(); ++i) {
        if (i > 0) recipients->add();
        auto* recipient = recipients->currentRecipient();
        recipient->setAddress(Address(batch, i));
        recipient->setLabel(notes[i]);
        recipient->amount()->setSatoshi(batch.tx->vout[i].nValue);
    }
    {
        QSignalSpy prep_spy(f.wallet->payment(), &WalletPayment::prepareTransactionFinished);
        QVERIFY2(f.wallet->prepareTransaction(), qPrintable(f.wallet->payment()->transactionError()));
        QTRY_COMPARE(prep_spy.count(), 1);
        QVERIFY2(prep_spy.last().at(0).toBool(), qPrintable(f.wallet->payment()->transactionError()));
    }
    QCOMPARE(f.state->address_writes, 0); // Reviewing/cancelling must not save notes.
    if (externalSigner) {
        QSignalSpy approved(f.wallet->payment(), &WalletPayment::externalSignerApprovalSucceeded);
        f.wallet->payment()->approveExternalSignerTransaction();
        QTRY_COMPARE(approved.count(), 1);
    }
    // The committed notes belong to the reviewed transaction, not a new draft.
    recipients->clear();
    {
        QSignalSpy send_spy(f.wallet->payment(), &WalletPayment::sendTransactionFinished);
        QVERIFY(f.wallet->payment()->sendTransaction());
        QTRY_COMPARE(send_spy.count(), 1);
        QVERIFY(send_spy.last().at(0).toBool());
    }
    QCOMPARE(f.state->commits, 1);
    QCOMPARE(f.state->address_writes, 2);
    QCOMPARE(f.state->labels.at(Address(batch).toStdString()), notes[0].toStdString());
    QCOMPARE(f.state->labels.at(second_address), notes[1].toStdString());
    QCOMPARE(f.state->purposes.at(Address(batch).toStdString()), wallet::AddressPurpose::SEND);
    QCOMPARE(f.state->purposes.at(second_address), wallet::AddressPurpose::RECEIVE);
    QCOMPARE(f.wallet->receiveRequests()->matchingEntriesForAddress(Address(batch, 1)).first().toMap().value("noteSelf").toString(),
             QStringLiteral("Private request note"));

    const QString txid = Id(*f.state->send_draft);
    QTRY_VERIFY(Find(*source, txid).isValid());
    auto actions = Find(*source, txid).data(Model::ActionsRole).toList();
    QCOMPARE(actions.size(), 3);
    for (int i = 0; i < notes.size(); ++i) QCOMPARE(actions[i].toMap().value("label").toString(), notes[i]);
    source->reload();
    Wait(source);
    QCOMPARE(Find(*source, txid).data(Model::ActionsRole).toList(), actions);
}

void TransactionActivityModelTests::filtersWholeTransactionsAndExportsParentImpact()
{
    Fixture f;
    const auto mixed = MakeTx({{100'000, true}, {50'000, false}}, {{120'000, false}, {29'000, true, true, 2}}, Time(8, 12, 22));
    f.state->put(mixed);
    f.state->labels[Address(mixed, 1).toStdString()] = "Savings";
    ActivityProxy proxy;
    proxy.setSourceModel(f.model());
    QAbstractItemModelTester tester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
    proxy.setSearchText("savings");
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(Model::ActionCountRole).toInt(), 2);
    QVERIFY(!proxy.index(0, 0).data(Model::FeeKnownRole).toBool());
    QVERIFY(!proxy.index(0, 0).data(Model::FeeSatRole).isValid());
    const auto actions = proxy.index(0, 0).data(Model::ActionsRole).toList();
    QCOMPARE(actions[0].toMap().value("source").toInt(), int(Model::WalletInputs));
    QCOMPARE(actions[0].toMap().value("inputs").toList().size(), 1);
    QCOMPARE(actions[1].toMap().value("amount").toString(), QString("+0.00029000 BTC"));
    for (auto type : {ActivityProxy::Sent, ActivityProxy::Received, ActivityProxy::Multiple}) {
        proxy.setTypeFilter(type);
        QCOMPARE(proxy.rowCount(), 1);
        QCOMPARE(proxy.index(0, 0).data(Model::ActionsRole).toList(), actions);
    }
    proxy.setTypeFilters({ActivityProxy::Sent, ActivityProxy::Received, ActivityProxy::Multiple});
    QCOMPARE(proxy.rowCount(), 1); // Matching several selected types never duplicates a parent.
    QCOMPARE(proxy.index(0, 0).data(Model::ActionsRole).toList(), actions);
    QVERIFY(proxy.setAmountRange(71'000, 71'000));
    QCOMPARE(proxy.rowCount(), 1); // Use the net parent amount, not a child output.
    QCOMPARE(proxy.index(0, 0).data(Model::ActionsRole).toList(), actions);
    proxy.setMaxAmount(-1);
    proxy.setMinAmount(71'001);
    QCOMPARE(proxy.rowCount(), 0);
    proxy.setMinAmount(71'000);
    QCOMPARE(proxy.rowCount(), 1);
    QVERIFY(proxy.applyCustomRange("2026-08-12", "2026-08-12"));
    QCOMPARE(proxy.rowCount(), 1);
    QTemporaryDir dir;
    const auto path = dir.filePath("activity.csv");
    QVERIFY(ExportCsv(proxy, path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto csv = file.readAll();
    QCOMPARE(csv.count('\n'), 4); // Header, parent wallet impact, and both actions.
    QVERIFY(csv.contains("Action amount (BTC)"));
    QVERIFY(csv.contains("-0.00100000"));
    QVERIFY(csv.contains("0.00029000"));
    QCOMPARE(csv.count("-0.00071000"), 1);
    QVERIFY(csv.contains(Address(mixed, 1).toUtf8()));
    QVERIFY(csv.contains("Multiple actions"));
    QVERIFY(csv.contains("-0.00071000"));
    proxy.setTypeFilter(ActivityProxy::Mined);
    QCOMPARE(proxy.rowCount(), 0);
}

void TransactionActivityModelTests::exportsBatchActionsWithoutDuplicatingFees()
{
    Fixture f;
    const auto batch = MakeTx({{100'000, true}}, {{40'000, false}, {59'000, false, false, 2}}, Time(8, 12));
    f.state->put(batch);
    f.state->labels[Address(batch, 0).toStdString()] = "=Bob";
    f.state->labels[Address(batch, 1).toStdString()] = "Alice, savings";
    ActivityProxy proxy;
    proxy.setSourceModel(f.model());
    proxy.setDisplayUnit(3);
    proxy.setSearchText("Alice"); // Export every action of the matching transaction.
    QTemporaryDir dir;
    const auto path = dir.filePath("batch.csv");
    QVERIFY(ExportCsv(proxy, path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto csv = file.readAll();
    QCOMPARE(csv.count('\n'), 4);
    QVERIFY(csv.contains("Action amount (sat)"));
    QVERIFY(csv.contains("\"'=Bob\""));
    QVERIFY(csv.contains("\"Alice, savings\""));
    QVERIFY(csv.contains(Address(batch, 0).toUtf8()));
    QVERIFY(csv.contains(Address(batch, 1).toUtf8()));
    const auto lines = csv.split('\n');
    // The parent carries the 1,000 sat fee once. Child Amount cells are empty;
    // their separate Action amount cells contain only the recipient amounts.
    QVERIFY(lines[1].contains("\"-100000\""));
    QVERIFY(lines[2].endsWith("\"-40000\""));
    QVERIFY(lines[3].endsWith("\"-59000\""));
    const QByteArray empty_amount_and_id = "\",\"\",\"" + Id(batch).toUtf8();
    QVERIFY(lines[2].contains(empty_amount_and_id));
    QVERIFY(lines[3].contains(empty_amount_and_id));
}

void TransactionActivityModelTests::groupsPendingMonthsAndDaysAndCountsParents()
{
    Fixture f;
    const auto incoming = MakeTx({{50'000, false}}, {{49'000, true}}, Time(8, 12));
    const auto august = MakeTx({{90'000, true}}, {{40'000, false}, {49'000, false, false, 2}}, Time(8, 13));
    const auto september = MakeTx({{30'000, true}}, {{29'000, false}}, Time(9, 14));
    f.state->put(incoming, 0);
    f.state->put(august);
    f.state->put(september, 0);
    f.request(Request(1, "unpaid-address"));
    ActivityProxy proxy;
    proxy.setSourceModel(f.model());
    QCOMPARE(proxy.count(), 4);
    QCOMPARE(proxy.transactionCount(), 3);
    QCOMPARE(proxy.requestCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));
    QCOMPARE(proxy.index(1, 0).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));
    QCOMPARE(proxy.index(2, 0).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));
    QCOMPARE(proxy.index(0, 0).data(Model::TxidRole).toString(), Id(september));
    QCOMPARE(proxy.index(3, 0).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-08"));
    proxy.setGroupBy(ActivityProxy::Day);
    QCOMPARE(Find(proxy, Id(august)).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-08-13"));
    QCOMPARE(Find(proxy, Id(august)).data(ActivityProxy::DateTimeLabelRole).toString(), QLocale().toString(QDateTime::fromSecsSinceEpoch(august.time), QLocale().timeFormat(QLocale::ShortFormat)));
    QCOMPARE(Find(proxy, Id(incoming)).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));
    QVERIFY(Find(proxy, Id(incoming)).data(ActivityProxy::DateTimeLabelRole).toString().contains("12"));
    f.state->statuses[incoming.tx->GetHash()].depth_in_main_chain = 1;
    f.model()->refreshStatuses();
    Wait(f.model());
    QCOMPARE(Find(proxy, Id(incoming)).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-08-12"));
    QCOMPARE(proxy.index(0, 0).data(Model::TxidRole).toString(), Id(september));
    proxy.setTypeFilter(ActivityProxy::Sent);
    QCOMPARE(proxy.transactionCount(), 2);
    QCOMPARE(proxy.requestCount(), 0);
    QCOMPARE(proxy.count(), 2); // The batch's two children count as one.
}

void TransactionActivityModelTests::groupsTransactionsInPendingUntilFirstConfirmation()
{
    Fixture f;
    const std::vector<interfaces::WalletTx> transactions{
        MakeTx({{100'000, false}}, {{99'000, true, false, 5}}, Time(9, 15)), // Receive.
        MakeTx({{100'000, true}}, {{99'000, false}}, Time(9, 15)), // Single send.
        MakeTx({{120'000, true}}, {{60'000, false}, {40'000, false, false, 2}, {19'000, true, true, 3}}, Time(9, 15)), // Batch.
        MakeTx({{50'000, true}, {50'000, true}}, {{99'000, true}}, Time(9, 15)), // Consolidation.
        MakeTx({{100'000, true}}, {{49'000, true}, {50'000, true, false, 2}}, Time(9, 15)), // Split.
        MakeTx({{100'000, true}}, {{99'000, true, false, 4}}, Time(9, 15)), // Internal transfer.
    };
    for (const auto& tx : transactions) f.state->put(tx, 0);
    auto* source = f.model();
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    QCOMPARE(proxy.transactionCount(), int(transactions.size()));

    for (const int depth : {0, 1, 2, 5, 6, 0}) {
        for (const auto& tx : transactions) f.state->statuses[tx.tx->GetHash()].depth_in_main_chain = depth;
        source->refreshStatuses();
        Wait(source);
        for (const auto& tx : transactions) {
            const auto row = Find(proxy, Id(tx));
            QCOMPARE(row.data(Model::IsPendingRole).toBool(), depth == 0);
            QCOMPARE(row.data(ActivityProxy::SectionKeyRole).toString(), depth == 0 ? QString("pending") : QString("2026-09"));
        }
    }
}

void TransactionActivityModelTests::totalsPendingWalletImpactWithoutRequests()
{
    Fixture f;
    const auto receive = MakeTx({{50'000, false}}, {{49'000, true}}, Time(9, 15));
    const auto batch = MakeTx({{120'000, true}},
        {{60'000, false}, {40'000, false, false, 2}, {19'000, true, true, 3}}, Time(9, 15));
    const auto confirmed = MakeTx({{20'000, false}}, {{19'000, true, false, 4}}, Time(9, 15));
    f.state->put(receive, 0);
    f.state->put(batch, 0);
    f.state->put(confirmed, 1);
    f.request(Request(1, "unpaid-address", "Invoice", 1'000'000));
    auto* source = f.model();
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    QSignalSpy changed(&proxy, &ActivityProxy::pendingBalanceChanged);
    QCOMPARE(proxy.pendingBalanceSat(), -52'000); // Includes the batch fee, once.
    proxy.setDisplayUnit(3);
    QCOMPARE(proxy.pendingBalance(), QLocale().toString(qint64{-52'000}) + " sats");
    QVERIFY(!changed.empty());

    proxy.setTypeFilter(ActivityProxy::Received);
    QCOMPARE(proxy.pendingBalanceSat(), 49'000);
    QCOMPARE(proxy.pendingBalance(), QLocale().positiveSign() + QLocale().toString(qint64{49'000}) + " sats");
    proxy.setTypeFilter(ActivityProxy::PaymentRequest);
    QCOMPARE(proxy.pendingBalanceSat(), 0);
    proxy.setTypeFilter(ActivityProxy::TypeAll);
    QCOMPARE(proxy.pendingBalanceSat(), -52'000);

    changed.clear();
    f.state->statuses[batch.tx->GetHash()].depth_in_main_chain = 1;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(proxy.pendingBalanceSat(), 49'000);
    QVERIFY(!changed.empty());
    f.state->statuses[receive.tx->GetHash()].depth_in_main_chain = 1;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(proxy.pendingBalanceSat(), 0);

    // A same-height reorg returns the outgoing impact to pending.
    f.state->statuses[batch.tx->GetHash()].depth_in_main_chain = 0;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(proxy.pendingBalanceSat(), -101'000);
    proxy.setSourceModel(nullptr);
    QCOMPARE(proxy.pendingBalanceSat(), 0);
}

void TransactionActivityModelTests::movesReplacedBatchToHistoryAndKeepsReplacementPending()
{
    Fixture f;
    auto original = MakeTx({{120'000, true}},
        {{60'000, false}, {40'000, false, false, 2}, {19'000, true, true, 3}}, Time(9, 15));
    auto replacement = MakeTx({{120'000, true}},
        {{60'000, false}, {40'000, false, false, 2}, {18'000, true, true, 3}}, Time(9, 15, 13));
    f.state->put(original, 0);
    auto* source = f.model();
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    QCOMPARE(Find(proxy, Id(original)).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));

    original.replaced_by_txid = Txid::FromHex(Id(replacement).toStdString());
    replacement.replaces_txid = Txid::FromHex(Id(original).toStdString());
    f.state->put(original, 0);
    f.state->notify(original, CT_UPDATED);
    f.state->put(replacement, 0);
    f.state->notify(replacement, CT_NEW);
    QTRY_COMPARE(proxy.transactionCount(), 2);
    QVERIFY(Find(proxy, Id(original)).data(Model::IsInactiveRole).toBool());
    QVERIFY(!Find(proxy, Id(original)).data(Model::IsPendingRole).toBool());
    QCOMPARE(Find(proxy, Id(original)).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-09"));
    QCOMPARE(Find(proxy, Id(replacement)).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));
    QCOMPARE(proxy.index(0, 0).data(Model::TxidRole).toString(), Id(replacement));
    QCOMPARE(Find(proxy, Id(replacement)).data(Model::ActionCountRole).toInt(), 2);
    proxy.setGroupBy(ActivityProxy::Day);
    QCOMPARE(Find(proxy, Id(original)).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-09-15"));
    QCOMPARE(Find(proxy, Id(replacement)).data(ActivityProxy::SectionKeyRole).toString(), QString("pending"));

    QTemporaryDir dir;
    const auto path = dir.filePath("replaced.csv");
    proxy.setDisplayUnit(3);
    QVERIFY(ExportCsv(proxy, path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto csv = file.readAll();
    QVERIFY(csv.contains("\"Status\""));
    const QByteArray original_parent = "\"0\",\"" + Id(original).toUtf8() + "\",\"Transaction\",\"\",\"Replaced\"";
    const QByteArray replacement_parent = "\"-102000\",\"" + Id(replacement).toUtf8() + "\",\"Transaction\",\"\",\"Unconfirmed\"";
    QVERIFY(csv.contains(original_parent));
    QVERIFY(csv.contains(replacement_parent));
    QCOMPARE(csv.count("\"Replaced\""), 3); // Parent and both historical actions.
    QVERIFY(csv.contains("\"Replaced\",\"-60000\""));
    QVERIFY(!csv.contains("\"-101000\""));
    file.close();

    f.state->statuses[replacement.tx->GetHash()].depth_in_main_chain = 1;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(Find(proxy, Id(replacement)).data(ActivityProxy::SectionKeyRole).toString(), QString("2026-09-15"));

    // An original that confirms must not be zeroed by stale replacement metadata.
    f.state->statuses[original.tx->GetHash()].depth_in_main_chain = 6;
    source->refreshStatuses();
    Wait(source);
    QVERIFY(ExportCsv(proxy, path));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto confirmed_csv = file.readAll();
    const QByteArray confirmed_parent = "\"-101000\",\"" + Id(original).toUtf8() + "\",\"Transaction\",\"\",\"Confirmed\"";
    QVERIFY(confirmed_csv.contains(confirmed_parent));
    QVERIFY(!confirmed_csv.contains("\"Replaced\""));
}

void TransactionActivityModelTests::associatesRequestsPerOutputAndUpdatesLive()
{
    Fixture f;
    const auto tx = MakeTx({{120'000, false}}, {{50'000, true}, {69'000, true, false, 2}});
    auto request = Request(1, Address(tx), "Public name");
    request.recipient.noteSelf = "Rent";
    f.request(request);
    auto* source = f.model();
    QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QCOMPARE(source->requestCount(), 1);
    f.state->put(tx, 0);
    f.state->notify(tx, CT_NEW);
    QTRY_COMPARE(source->transactionCount(), 1);
    QCOMPARE(source->requestCount(), 0);
    auto actions = Find(*source, Id(tx)).data(Model::ActionsRole).toList();
    QCOMPARE(actions[0].toMap().value("paymentRequests").toList().size(), 1);
    QVERIFY(actions[1].toMap().value("paymentRequests").toList().isEmpty());
    QCOMPARE(actions[0].toMap().value("label").toString(), QString("Rent"));
    QCOMPARE(Find(*source, Id(tx)).data(Model::PaymentRequestsRole).toList().size(), 1);
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    proxy.setTypeFilter(ActivityProxy::PaymentRequest);
    QCOMPARE(proxy.rowCount(), 1); // Paid request is represented by its transaction.
    request.recipient.noteSelf = "September rent";
    f.request(request);
    proxy.setSearchText("September rent");
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(Find(*source, Id(tx)).data(Model::ActionsRole).toList()[0].toMap().value("label").toString(), QString("September rent"));
    QVERIFY(f.wallet->receiveRequests()->removeByRequestId("1"));
    QCOMPARE(proxy.rowCount(), 0);
    QVERIFY(!Find(*source, Id(tx)).data(Model::HasPaymentRequestRole).toBool());
    QCOMPARE(source->rowCount(), 1);
}

void TransactionActivityModelTests::usesPrivateRequestNotesWithoutChangingStoredData()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->labels[Address(tx).toStdString()] = "Address book name";
    auto request = Request(1, Address(tx), "Public request name");
    f.request(request);
    auto* source = f.model();
    QVERIFY(source->index(0).data(Model::LabelRole).toString().isEmpty());

    request.recipient.noteSelf = "Private September rent";
    f.request(request);
    QCOMPARE(source->index(0).data(Model::LabelRole).toString(), QString("Private September rent"));
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    proxy.setSearchText("Private September");
    QCOMPARE(proxy.rowCount(), 1);

    f.state->put(tx);
    source->reload();
    Wait(source);
    QCOMPARE(source->requestCount(), 0);
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(Find(*source, Id(tx)).data(Model::LabelRole).toString(), QString("Private September rent"));

    // Clearing a note must not revive the public name or address-book label.
    request.recipient.noteSelf.clear();
    f.request(request);
    QCOMPARE(proxy.rowCount(), 0);
    const auto row = Find(*source, Id(tx));
    QVERIFY(row.data(Model::LabelRole).toString().isEmpty());
    QVERIFY(row.data(Model::ActionsRole).toList()[0].toMap().value("label").toString().isEmpty());
    source->refreshStatuses();
    Wait(source);
    source->reload();
    Wait(source);
    const auto stored = f.wallet->receiveRequests()->entryById("1");
    QVERIFY(stored.has_value());
    QVERIFY(stored->recipient.noteSelf.empty());
    QCOMPARE(stored->recipient.label, std::string("Public request name"));
    QCOMPARE(f.state->labels.at(Address(tx).toStdString()), std::string("Address book name"));
    proxy.setSearchText("Public request name");
    QCOMPARE(proxy.rowCount(), 1); // Public metadata remains searchable.

    Fixture unnamed;
    unnamed.state->put(tx);
    unnamed.state->labels[Address(tx).toStdString()] = "Public address name";
    QCOMPARE(Find(*unnamed.model(), Id(tx)).data(Model::LabelRole).toString(), QStringLiteral("Public address name"));
}

void TransactionActivityModelTests::restoresRequestsOnConflictAbandonmentReplacementAndDeletion()
{
    Fixture f;
    auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 0);
    f.request(Request(1, Address(tx)));
    auto* source = f.model();
    QCOMPARE(source->requestCount(), 0);
    auto& status = f.state->statuses[tx.tx->GetHash()];
    status.depth_in_main_chain = -1;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(source->requestCount(), 1);
    QVERIFY(Find(*source, Id(tx)).data(Model::IsInactiveRole).toBool());
    QVERIFY(!Find(*source, Id(tx)).data(Model::IsPendingRole).toBool());
    status.depth_in_main_chain = 0;
    status.is_abandoned = true;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(source->requestCount(), 1);
    QCOMPARE(Find(*source, Id(tx)).data(Model::StatusRole).toInt(), int(Transaction::Abandoned));
    status.is_abandoned = false;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(source->requestCount(), 0);

    auto replacement = MakeTx({{50'000, false}}, {{48'000, true}});
    tx.replaced_by_txid = Txid::FromHex(Id(replacement).toStdString());
    f.state->put(tx, 0);
    f.state->notify(tx, CT_UPDATED);
    QTRY_COMPARE(source->requestCount(), 1);
    QCOMPARE(Find(*source, Id(tx)).data(Model::ReplacedByTxidRole).toString(), Id(replacement));
    replacement.replaces_txid = Txid::FromHex(Id(tx).toStdString());
    f.state->put(replacement, 0);
    f.state->notify(replacement, CT_NEW);
    QTRY_COMPARE(source->transactionCount(), 2);
    QCOMPARE(source->requestCount(), 0);
    QCOMPARE(Find(*source, Id(replacement)).data(Model::ReplacesTxidRole).toString(), Id(tx));
    f.state->transactions.erase(replacement.tx->GetHash());
    f.state->statuses.erase(replacement.tx->GetHash());
    f.state->notify(replacement, CT_DELETED);
    QTRY_COMPARE(source->transactionCount(), 1);
    QCOMPARE(source->requestCount(), 1);
    source->reload();
    Wait(source);
    QCOMPARE(source->requestCount(), 1);
    // The original can win a race (or confirm after a reorg). Historical RBF
    // metadata must not override its current confirmed state.
    f.state->statuses[tx.tx->GetHash()].depth_in_main_chain = 1;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(source->requestCount(), 0);
    QVERIFY(!Find(*source, Id(tx)).data(Model::IsInactiveRole).toBool());
}

void TransactionActivityModelTests::sharesAddressAssociationsWithoutDuplicatingParents()
{
    Fixture f;
    const auto tx = MakeTx({{100'000, false}}, {{50'000, true}, {49'000, true}});
    f.state->put(tx);
    f.request(Request(1, Address(tx), "First"));
    f.request(Request(2, Address(tx), "Second", 0));
    auto* source = f.model();
    QCOMPARE(source->rowCount(), 1);
    QCOMPARE(Find(*source, Id(tx)).data(Model::PaymentRequestsRole).toList().size(), 2);
    for (const auto& action : source->index(0).data(Model::ActionsRole).toList()) {
        QCOMPARE(action.toMap().value("paymentRequests").toList().size(), 2);
    }
    // Match policy is address-based, including partial/unspecified amounts and
    // several requests for a reused address; it makes no one-to-one claim.
    f.wallet->receiveRequests()->setEntries({Request(3, "another-address", "New request", 100)});
    QCOMPARE(source->requestCount(), 1);
    QVERIFY(!Find(*source, Id(tx)).data(Model::HasPaymentRequestRole).toBool());
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    proxy.setTypeFilter(ActivityProxy::PaymentRequest);
    proxy.setMinAmount(101);
    QCOMPARE(proxy.rowCount(), 0);
    proxy.setMinAmount(100);
    QCOMPARE(proxy.rowCount(), 1);
}

void TransactionActivityModelTests::preservesStatusWhenBusyAndRetries()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 2);
    f.request(Request(1, Address(tx)));
    auto* source = f.model();
    const QPersistentModelIndex row{Find(*source, Id(tx))};
    f.state->busy = true;
    source->refreshStatuses();
    Wait(source);
    source->reload();
    Wait(source);
    QCOMPARE(row.data(Model::DepthRole).toInt(), 2);
    QCOMPARE(row.data(Model::StatusRole).toInt(), int(Transaction::Confirming));
    QCOMPARE(source->requestCount(), 0);
    f.state->statuses[tx.tx->GetHash()].depth_in_main_chain = 6;
    f.state->busy = false;
    QTRY_COMPARE(row.data(Model::DepthRole).toInt(), 6);
    QVERIFY(!row.data(Model::IsPendingRole).toBool());

    Fixture unknown;
    unknown.state->put(tx);
    unknown.state->busy = true;
    auto* uninitialized = unknown.model();
    QVERIFY(!uninitialized->index(0).data(Model::StatusKnownRole).toBool());
    QVERIFY(!uninitialized->index(0).data(Model::IsInactiveRole).toBool());
    unknown.state->busy = false;
    QTRY_VERIFY(uninitialized->index(0).data(Model::StatusKnownRole).toBool());
}

void TransactionActivityModelTests::refreshesOnWalletTipAndSameHeightReorg()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 5);
    auto* source = f.model();
    f.state->statuses[tx.tx->GetHash()].depth_in_main_chain = 6;
    QTRY_COMPARE(source->index(0).data(Model::DepthRole).toInt(), 6);
    f.state->statuses[tx.tx->GetHash()].depth_in_main_chain = 0;
    f.state->tip = uint256{2}; // Same height, different wallet-processed block.
    QTRY_COMPARE(source->index(0).data(Model::DepthRole).toInt(), 0);
    QVERIFY(source->index(0).data(Model::IsPendingRole).toBool());
}

void TransactionActivityModelTests::queuesWalletNotificationsAndRetainsStableIndexes()
{
    Fixture f;
    auto* source = f.model();
    QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::QtTest);
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 2);
    std::thread notify([&] { f.state->notify(tx, CT_NEW); });
    notify.join();
    QCOMPARE(source->rowCount(), 0);
    QTRY_COMPARE(source->rowCount(), 1);
    QVERIFY(f.state->snapshot_on_worker);
    const QPersistentModelIndex row{source->index(0)};
    const auto id = row.data(Model::IdRole);
    QSignalSpy resets(source, &QAbstractItemModel::modelReset);
    QSignalSpy changes(source, &QAbstractItemModel::dataChanged);
    source->reload();
    Wait(source);
    QCOMPARE(resets.count(), 0);
    QCOMPARE(changes.count(), 0);
    f.state->labels[Address(tx).toStdString()] = "Updated label";
    Q_EMIT f.wallet->addressListChanged();
    Wait(f.wallet->transactionActivityModel());
    QCOMPARE(row.data(Model::LabelRole).toString(), QStringLiteral("Updated label"));
    QVERIFY(row.data(Model::SearchTextRole).toString().contains("Updated label"));
    QVERIFY(changes.count() > 0);
    QCOMPARE(row.data(Model::IdRole), id);
    f.request(Request(1, "unpaid-address"));
    QVERIFY(row.isValid());
    QCOMPARE(row.data(Model::IdRole), id);
    source->reload();
    Wait(source);
    QCOMPARE(source->rowCount(), 2);
    f.state->transactions.clear();
    f.state->statuses.clear();
    source->reload();
    Wait(source);
    QVERIFY(!row.isValid());
    QCOMPARE(source->requestCount(), 1);
}

void TransactionActivityModelTests::recognizesSelfSendToPaymentRequest_data()
{
    QTest::addColumn<bool>("multiple_inputs");
    QTest::newRow("single-input") << false;
    QTest::newRow("multiple-inputs") << true;
}

void TransactionActivityModelTests::recognizesSelfSendToPaymentRequest()
{
    QFETCH(bool, multiple_inputs);
    Fixture f;
    const std::vector<std::pair<CAmount, bool>> inputs = multiple_inputs
        ? std::vector<std::pair<CAmount, bool>>{{60'000, true}, {40'000, true}}
        : std::vector<std::pair<CAmount, bool>>{{100'000, true}};
    const auto tx = MakeTx(inputs, {{39'000, true, true}, {60'000, true, false, 2}});
    auto request = Request(1, Address(tx, 1), "Public label", 60'000);
    request.recipient.noteSelf = "Personal savings";
    f.request(request);
    f.state->put(tx);
    auto* model = f.model();
    const auto row = Find(*model, Id(tx));
    QVERIFY(row.isValid());
    QCOMPARE(row.data(Model::ActivityTypeRole).toInt(), int(Model::InternalTransfer));
    QCOMPARE(row.data(Model::TypeRole).toInt(), int(Transaction::SendToSelf));
    QCOMPARE(row.data(Model::NetAmountSatRole).toLongLong(), -1'000);
    QCOMPARE(row.data(Model::LabelRole).toString(), QString("Personal savings"));
    QCOMPARE(row.data(Model::AddressRole).toString(), Address(tx, 1));
    QCOMPARE(model->requestCount(), 0);
    QVERIFY(row.data(Model::HasPaymentRequestRole).toBool());
    const auto actions = row.data(Model::ActionsRole).toList();
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].toMap().value("outputIndex").toInt(), 1);
    QCOMPARE(actions[0].toMap().value("amountSat").toLongLong(), 60'000);
    QCOMPARE(actions[0].toMap().value("direction").toInt(), int(Model::InternalAction));
    QVERIFY(actions[0].toMap().value("hasPaymentRequest").toBool());
    ActivityProxy proxy;
    proxy.setSourceModel(model);
    proxy.setTypeFilter(ActivityProxy::Split);
    QCOMPARE(proxy.rowCount(), 0);
    proxy.setTypeFilter(ActivityProxy::Consolidation);
    QCOMPARE(proxy.rowCount(), 0);
    proxy.setTypeFilter(ActivityProxy::SentToSelf);
    QCOMPARE(proxy.rowCount(), 1);
}

void TransactionActivityModelTests::handlesInternalAndMinedTypes()
{
    Fixture f;
    const auto consolidation = MakeTx({{50'000, true}, {50'000, true}}, {{99'000, true}});
    const auto split = MakeTx({{100'000, true}}, {{50'000, true}, {49'000, true, false, 2}});
    const auto internal = MakeTx({{60'000, true}}, {{59'000, true}});
    auto mined = MakeTx({{0, false}}, {{312'500'000, true}});
    mined.is_coinbase = true;
    for (const auto& tx : {consolidation, split, internal, mined}) f.state->put(tx);
    f.state->statuses[mined.tx->GetHash()].blocks_to_maturity = 94;
    ActivityProxy proxy;
    proxy.setSourceModel(f.model());
    proxy.setTypeFilter(ActivityProxy::SentToSelf);
    QCOMPARE(proxy.rowCount(), 3);
    QVERIFY(Find(proxy, Id(consolidation)).isValid());
    QVERIFY(Find(proxy, Id(split)).isValid());
    QVERIFY(Find(proxy, Id(internal)).isValid());
    QVERIFY(!Find(proxy, Id(mined)).isValid());
    proxy.setTypeFilter(ActivityProxy::Consolidation);
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(Model::NetAmountSatRole).toLongLong(), -1'000);
    QCOMPARE(proxy.index(0, 0).data(Model::ActionsRole).toList()[0].toMap().value("amountSat").toLongLong(), 99'000);
    QVERIFY(proxy.index(0, 0).data(Model::LabelRole).toString().isEmpty());
    proxy.setTypeFilter(ActivityProxy::Split);
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(Model::ActionCountRole).toInt(), 2);
    QVERIFY(proxy.index(0, 0).data(Model::LabelRole).toString().isEmpty());
    proxy.setTypeFilter(ActivityProxy::Mined);
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(Model::StatusRole).toInt(), int(Transaction::Immature));
    QCOMPARE(proxy.index(0, 0).data(Model::BlocksToMaturityRole).toInt(), 94);
    f.state->statuses[mined.tx->GetHash()].is_in_main_chain = false;
    f.model()->refreshStatuses();
    Wait(f.model());
    QCOMPARE(proxy.index(0, 0).data(Model::StatusRole).toInt(), int(Transaction::NotAccepted));
    QVERIFY(proxy.index(0, 0).data(Model::IsInactiveRole).toBool());
}

void TransactionActivityModelTests::incomingPaymentWithoutRequestUsesAddressBookLabel()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 1);
    f.state->labels[Address(tx).toStdString()] = "Rent Alice";
    auto* source = f.model();
    QCOMPARE(source->rowCount(), 1);
    QCOMPARE(source->index(0).data(Model::LabelRole).toString(), QStringLiteral("Rent Alice"));
    QVERIFY(!source->index(0).data(Model::HasPaymentRequestRole).toBool());

    TransactionActivityDetails details;
    details.setActivityModel(source);
    details.setTxid(Id(tx));
    QTRY_COMPARE(details.detailsLoading(), false);
    const auto outputs = details.flow().value("outputs").toList();
    QVERIFY(!outputs.isEmpty());
    QCOMPARE(outputs[0].toMap().value("label").toString(), QStringLiteral("Rent Alice"));
}

void TransactionActivityModelTests::evictedUnconfirmedPaymentBecomesInactiveAndRestoresRequest()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, false}}, {{49'000, true}});
    f.state->put(tx, 0);
    f.state->in_mempool[tx.tx->GetHash()] = true;
    f.request(Request(1, Address(tx), "Invoice 1"));

    auto* source = f.model();
    ActivityProxy proxy;
    proxy.setSourceModel(source);
    QCOMPARE(source->requestCount(), 0);
    QCOMPARE(proxy.pendingBalanceSat(), qint64{49'000});
    const auto row = Find(*source, Id(tx));
    QVERIFY(row.isValid());
    QCOMPARE(row.data(Model::StatusRole).toInt(), int(Transaction::Unconfirmed));
    QVERIFY(row.data(Model::IsPendingRole).toBool());

    // Evict from mempool without changing chain tip; periodic polling must reconcile it.
    f.state->in_mempool[tx.tx->GetHash()] = false;
    QTRY_COMPARE(Find(*source, Id(tx)).data(Model::StatusRole).toInt(), int(Transaction::NotAccepted));
    const auto updated = Find(*source, Id(tx));
    QVERIFY(updated.data(Model::IsInactiveRole).toBool());
    QVERIFY(!updated.data(Model::IsPendingRole).toBool());
    QCOMPARE(proxy.pendingBalanceSat(), qint64{0});
    QCOMPARE(source->requestCount(), 1);
}

void TransactionActivityModelTests::rebroadcastEligibilityTracksTransitionsAndAgreesWithDetails()
{
    Fixture f;
    f.state->can_bump_default = false;
    const auto outgoing = MakeTx({{50'000, true}}, {{49'000, false}}, Time(9, 15));
    const auto incoming = MakeTx({{60'000, false}}, {{59'000, true, false, 2}}, Time(9, 16));
    f.state->put(outgoing, 0);
    f.state->put(incoming, 0);
    f.state->can_rebroadcast[outgoing.tx->GetHash()] = false;
    f.state->can_rebroadcast[incoming.tx->GetHash()] = true;
    f.request(Request(1, "unpaid-rebroadcast-address"));

    auto* source = f.model();
    QVERIFY(!f.state->blocking_read_on_gui);
    TransactionActivityDetails outgoing_details;
    outgoing_details.setActivityModel(source);
    outgoing_details.setTxid(Id(outgoing));
    TransactionActivityDetails incoming_details;
    incoming_details.setActivityModel(source);
    incoming_details.setTxid(Id(incoming));
    QTRY_COMPARE(outgoing_details.detailsLoading(), false);
    QTRY_COMPARE(incoming_details.detailsLoading(), false);
    QCOMPARE(Find(*source, Id(outgoing)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(outgoing_details.canRebroadcast(), false);
    QCOMPARE(Find(*source, Id(incoming)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(incoming_details.canRebroadcast(), true);
    // Payment requests are never rebroadcastable.
    bool saw_request{false};
    for (int i = 0; i < source->rowCount(); ++i) {
        if (source->index(i).data(Model::IsPendingRequestRole).toBool()) {
            saw_request = true;
            QCOMPARE(source->index(i).data(Model::CanRebroadcastRole).toBool(), false);
        }
    }
    QVERIFY(saw_request);

    // Transition false -> true -> false on outgoing, and verify CanRebroadcastRole notification.
    QSignalSpy changed{source, &QAbstractItemModel::dataChanged};
    f.state->can_rebroadcast[outgoing.tx->GetHash()] = true;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(Find(*source, Id(outgoing)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(outgoing_details.canRebroadcast(), true);
    QCOMPARE(outgoing_details.canBump(), false);
    QVERIFY(std::any_of(changed.cbegin(), changed.cend(), [](const QVariantList& args) {
        return args.at(2).value<QList<int>>().contains(Model::CanRebroadcastRole);
    }));

    // Disabled wallet broadcasting clears eligibility across both incoming and outgoing.
    changed.clear();
    f.state->broadcast_enabled = false;
    source->refreshStatuses();
    Wait(source);
    QCOMPARE(Find(*source, Id(outgoing)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(outgoing_details.canRebroadcast(), false);
    QCOMPARE(Find(*source, Id(incoming)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(incoming_details.canRebroadcast(), false);
    QVERIFY(!f.state->blocking_read_on_gui);
}

void TransactionActivityModelTests::rebroadcastEligibilityPreservesKnownStatusWhenBusyAndRetries()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, true}}, {{49'000, false}}, Time(9, 15));
    f.state->put(tx, 0);
    f.state->can_rebroadcast[tx.tx->GetHash()] = true;
    auto* source = f.model();
    QCOMPARE(Find(*source, Id(tx)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(source->canRebroadcastTransaction(Id(tx)), true);

    // A transiently busy wallet / failed tryGetTxStatus must preserve the cached
    // status snapshot (including rebroadcast eligibility) and schedule a retry,
    // without transiently hiding the action or emitting spurious row updates.
    QSignalSpy data_changed{source, &QAbstractItemModel::dataChanged};
    f.state->busy = true;
    source->refreshStatuses();
    Wait(source);
    source->reload();
    Wait(source);
    QCOMPARE(Find(*source, Id(tx)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(source->canRebroadcastTransaction(Id(tx)), true);
    QCOMPARE(data_changed.count(), 0);

    // A periodic poll hitting a busy wallet must neither clear eligibility nor
    // emit spurious updates, and opening transaction details afterward still
    // exposes rebroadcast eligibility.
    QSignalSpy details_changed{source, &Model::detailSourceUpdated};
    const int reads_before_poll = f.state->status_reads.load();
    QVERIFY2(QTest::qWaitFor([&] { return f.state->status_reads.load() > reads_before_poll; }, 5000),
        "busy periodic poll did not attempt tryGetTxStatus");
    Wait(source);
    QCOMPARE(data_changed.count(), 0);
    QCOMPARE(details_changed.count(), 0);
    TransactionActivityDetails details;
    details.setActivityModel(source);
    details.setTxid(Id(tx));
    QTRY_COMPARE(details.detailsLoading(), false);
    QCOMPARE(details.canRebroadcast(), true);

    // Once the wallet responds again, periodic retry picks up real changes.
    f.state->can_rebroadcast[tx.tx->GetHash()] = false;
    f.state->busy = false;
    QTRY_COMPARE(Find(*source, Id(tx)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(source->canRebroadcastTransaction(Id(tx)), false);
    QTRY_COMPARE(details.canRebroadcast(), false);

    // A brand-new transaction whose initial tryGetTxStatus fails keeps eligibility
    // false while status is unknown, then resolves once the retry succeeds.
    Fixture unknown;
    unknown.state->put(tx, 0);
    unknown.state->can_rebroadcast[tx.tx->GetHash()] = true;
    unknown.state->busy = true;
    auto* uninitialized = unknown.model();
    TransactionActivityDetails unknown_details;
    unknown_details.setActivityModel(uninitialized);
    unknown_details.setTxid(Id(tx));
    QVERIFY(!Find(*uninitialized, Id(tx)).data(Model::StatusKnownRole).toBool());
    QCOMPARE(Find(*uninitialized, Id(tx)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(uninitialized->canRebroadcastTransaction(Id(tx)), false);
    QCOMPARE(unknown_details.canRebroadcast(), false);

    unknown.state->busy = false;
    QTRY_COMPARE(Find(*uninitialized, Id(tx)).data(Model::CanRebroadcastRole).toBool(), true);
    QVERIFY(Find(*uninitialized, Id(tx)).data(Model::StatusKnownRole).toBool());
    QCOMPARE(uninitialized->canRebroadcastTransaction(Id(tx)), true);
    QTRY_COMPARE(unknown_details.canRebroadcast(), true);
}

void TransactionActivityModelTests::rebroadcastEligibilitySkipsImpossibleCandidatesAndAllowsMissingMempool()
{
    Fixture f;
    const auto confirmed = MakeTx({{50'000, true}}, {{49'000, false, false, 1}}, Time(9, 10));
    const auto conflicted = MakeTx({{50'000, true}}, {{49'000, false, false, 2}}, Time(9, 11));
    const auto abandoned = MakeTx({{50'000, true}}, {{49'000, false, false, 3}}, Time(9, 12));
    auto coinbase = MakeTx({}, {{3'125'000, true, false, 4}}, Time(9, 13));
    coinbase.is_coinbase = true;
    const auto not_in_mempool = MakeTx({{50'000, true}}, {{49'000, false, false, 5}}, Time(9, 14));

    f.state->put(confirmed, 1);
    f.state->put(conflicted, -1);
    f.state->put(abandoned, 0);
    f.state->statuses[abandoned.tx->GetHash()].is_abandoned = true;
    f.state->put(coinbase, 0);
    f.state->put(not_in_mempool, 0);
    f.state->in_mempool[not_in_mempool.tx->GetHash()] = false;

    for (const auto& tx : {confirmed, conflicted, abandoned, coinbase, not_in_mempool}) {
        f.state->can_rebroadcast[tx.tx->GetHash()] = true;
    }

    auto* source = f.model();
    // Only the depth-0 non-abandoned non-coinbase transaction should have queried Core.
    QCOMPARE(f.state->rebroadcast_reads.load(), 1);
    QCOMPARE(Find(*source, Id(confirmed)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(Find(*source, Id(conflicted)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(Find(*source, Id(abandoned)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(Find(*source, Id(coinbase)).data(Model::CanRebroadcastRole).toBool(), false);

    // Depth-0 NotAccepted (missing from mempool) is inactive yet still rebroadcastable.
    const auto evicted_row = Find(*source, Id(not_in_mempool));
    QCOMPARE(evicted_row.data(Model::StatusRole).toInt(), int(Transaction::NotAccepted));
    QVERIFY(evicted_row.data(Model::IsInactiveRole).toBool());
    QCOMPARE(evicted_row.data(Model::CanRebroadcastRole).toBool(), true);
    TransactionActivityDetails evicted_details;
    evicted_details.setActivityModel(source);
    evicted_details.setTxid(Id(not_in_mempool));
    QCOMPARE(evicted_details.canRebroadcast(), true);
}

void TransactionActivityModelTests::rebroadcastEligibilityHidesReplacedOriginalWhileReplacementIsActive()
{
    Fixture f;
    auto original = MakeTx({{100'000, true}}, {{99'000, false, false, 1}}, Time(9, 15));
    auto replacement = MakeTx({{100'000, true}}, {{98'000, false, false, 1}}, Time(9, 15, 13));
    original.replaced_by_txid = Txid::FromHex(Id(replacement).toStdString());
    replacement.replaces_txid = Txid::FromHex(Id(original).toStdString());

    f.state->put(original, 0);
    f.state->put(replacement, 0);
    // Core's predicate may still report true for the replaced original; UI policy hides it.
    f.state->can_rebroadcast[original.tx->GetHash()] = true;
    f.state->can_rebroadcast[replacement.tx->GetHash()] = true;

    auto* source = f.model();
    TransactionActivityDetails original_details;
    original_details.setActivityModel(source);
    original_details.setTxid(Id(original));
    TransactionActivityDetails replacement_details;
    replacement_details.setActivityModel(source);
    replacement_details.setTxid(Id(replacement));
    QCOMPARE(Find(*source, Id(original)).data(Model::CanRebroadcastRole).toBool(), false);
    QCOMPARE(original_details.canRebroadcast(), false);
    QVERIFY(source->hasTransaction(Id(original)));
    QCOMPARE(source->canRebroadcastTransaction(Id(original)), false);
    QCOMPARE(Find(*source, Id(replacement)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(replacement_details.canRebroadcast(), true);
    QVERIFY(source->hasTransaction(Id(replacement)));
    QCOMPARE(source->canRebroadcastTransaction(Id(replacement)), true);
    QVERIFY(!source->hasTransaction(QStringLiteral("unknown-txid")));
    QCOMPARE(source->canRebroadcastTransaction(QStringLiteral("unknown-txid")), false);
}

void TransactionActivityModelTests::unchangedInactiveTransactionPollsDoNotRebuildRows()
{
    Fixture f;
    const auto evicted = MakeTx({{50'000, true}}, {{49'000, false, false, 1}}, Time(9, 14));
    auto replaced = MakeTx({{100'000, true}}, {{99'000, false, false, 2}}, Time(9, 15));
    const auto replacement = MakeTx({{100'000, true}}, {{98'000, false, false, 2}}, Time(9, 15, 13));
    replaced.replaced_by_txid = Txid::FromHex(Id(replacement).toStdString());

    f.state->put(evicted, 0);
    f.state->in_mempool[evicted.tx->GetHash()] = false;
    f.state->can_rebroadcast[evicted.tx->GetHash()] = true;

    f.state->put(replaced, 0);
    f.state->in_mempool[replaced.tx->GetHash()] = false;
    f.state->can_rebroadcast[replaced.tx->GetHash()] = true;

    f.state->put(replacement, 1);

    auto* source = f.model();
    QCOMPARE(Find(*source, Id(evicted)).data(Model::StatusRole).toInt(), int(Transaction::NotAccepted));
    QCOMPARE(Find(*source, Id(evicted)).data(Model::CanRebroadcastRole).toBool(), true);
    QCOMPARE(Find(*source, Id(replaced)).data(Model::StatusRole).toInt(), int(Transaction::NotAccepted));
    QCOMPARE(Find(*source, Id(replaced)).data(Model::CanRebroadcastRole).toBool(), false);

    QSignalSpy data_changed{source, &QAbstractItemModel::dataChanged};
    QSignalSpy model_reset{source, &QAbstractItemModel::modelReset};
    QSignalSpy rows_inserted{source, &QAbstractItemModel::rowsInserted};
    QSignalSpy rows_removed{source, &QAbstractItemModel::rowsRemoved};
    QSignalSpy details_changed{source, &Model::detailSourceUpdated};

    const int reads_after_load = f.state->rebroadcast_reads.load();
    // Wait for multiple periodic poll cycles (past the initial baseline-tip poll) to inspect the evicted transaction.
    QVERIFY2(QTest::qWaitFor([&] { return f.state->rebroadcast_reads.load() >= reads_after_load + 3; }, 5000),
        "evicted transaction was not polled");
    Wait(source);

    // Unchanged status/eligibility polls must not rebuild rows or emit model change signals.
    QCOMPARE(data_changed.count(), 0);
    QCOMPARE(model_reset.count(), 0);
    QCOMPARE(rows_inserted.count(), 0);
    QCOMPARE(rows_removed.count(), 0);
    QCOMPARE(details_changed.count(), 0);

    // Once eligibility actually changes, the next poll updates the row.
    f.state->can_rebroadcast[evicted.tx->GetHash()] = false;
    QTRY_COMPARE(Find(*source, Id(evicted)).data(Model::CanRebroadcastRole).toBool(), false);
    QVERIFY(!data_changed.isEmpty());
}

void TransactionActivityModelTests::feeBumpEligibilityRevalidatesWithoutPollingOrFlowReload()
{
    Fixture f;
    const auto tx = MakeTx({{50'000, true}}, {{49'000, false, false, 1}}, Time(9, 15));
    CMutableTransaction parent;
    parent.vout.emplace_back(50'000, tx.tx->vout[0].scriptPubKey);
    f.state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    f.state->put(tx, 0);
    f.state->in_mempool[tx.tx->GetHash()] = true;
    f.state->can_rebroadcast[tx.tx->GetHash()] = true;
    f.state->can_bump_default = true;

    auto* source = f.model();
    TransactionActivityDetails selected;
    selected.setActivityModel(source);
    selected.setTxid(Id(tx));
    QTRY_COMPARE(selected.detailStatus(), TransactionActivityDetails::DetailReady);
    QTRY_COMPARE(selected.detailsLoading(), false);
    QCOMPARE(selected.canBump(), true);
    QVERIFY(!selected.rawTransaction().isEmpty());

    QSignalSpy data_changed{source, &QAbstractItemModel::dataChanged};
    QSignalSpy model_reset{source, &QAbstractItemModel::modelReset};
    QSignalSpy details_changed{source, &Model::detailSourceUpdated};
    QSignalSpy can_bump_changed{&selected, &TransactionActivityDetails::canBumpChanged};
    QSignalSpy flow_changed{&selected, &TransactionActivityDetails::flowChanged};
    QSignalSpy raw_tx_changed{&selected, &TransactionActivityDetails::rawTransactionChanged};
    QSignalSpy status_changed{&selected, &TransactionActivityDetails::detailStatusChanged};
    QSignalSpy has_details_changed{&selected, &TransactionActivityDetails::hasDetailsChanged};
    QSignalSpy amount_changed{&selected, &TransactionActivityDetails::amountChanged};

    // An external mempool descendant changes canBump with no parent row change.
    // Even after a real periodic status poll tick, no periodic bump check or
    // flow reload runs while the detail view sits open.
    const int status_reads_after_load = f.state->status_reads.load();
    const int bump_reads_after_load = f.state->bump_reads.load();
    const int parent_reads_after_load = f.state->parent_reads.load();
    f.state->can_bump_default = false;
    QTRY_VERIFY_WITH_TIMEOUT(f.state->status_reads.load() > status_reads_after_load, 3000);
    Wait(source);
    QCOMPARE(selected.canBump(), true);
    QCOMPARE(f.state->bump_reads.load(), bump_reads_after_load);
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load);
    QCOMPARE(data_changed.count(), 0);
    QCOMPARE(model_reset.count(), 0);
    QCOMPARE(details_changed.count(), 0);
    QCOMPARE(can_bump_changed.count(), 0);

    // Speed Up rejection / explicit revalidation checks bump eligibility on the
    // wallet strand and updates canBump without reloading the full flow.
    selected.refreshBumpEligibility();
    QTRY_COMPARE(selected.canBump(), false);
    QCOMPARE(f.state->bump_reads.load(), bump_reads_after_load + 1);
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load);
    QCOMPARE(can_bump_changed.count(), 1);
    QCOMPARE(flow_changed.count(), 0);
    QCOMPARE(raw_tx_changed.count(), 0);
    QCOMPARE(status_changed.count(), 0);
    QCOMPARE(has_details_changed.count(), 0);
    QCOMPARE(amount_changed.count(), 0);
    QCOMPARE(details_changed.count(), 0);
    QCOMPARE(data_changed.count(), 0);
    QCOMPARE(model_reset.count(), 0);

    // Reactivating the page also revalidates eligibility without reloading the full flow.
    f.state->can_bump_default = true;
    selected.setActive(false);
    selected.setActive(true);
    QTRY_COMPARE(selected.canBump(), true);
    QCOMPARE(f.state->bump_reads.load(), bump_reads_after_load + 2);
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load);
    QCOMPARE(can_bump_changed.count(), 2);
    QCOMPARE(flow_changed.count(), 0);
    QCOMPARE(raw_tx_changed.count(), 0);

    // Unchanged revalidation emits zero signals.
    selected.refreshBumpEligibility();
    QTRY_COMPARE(f.state->bump_reads.load(), bump_reads_after_load + 3);
    QCOMPARE(can_bump_changed.count(), 2);
    QCOMPARE(flow_changed.count(), 0);
    QCOMPARE(raw_tx_changed.count(), 0);
}

void TransactionActivityModelTests::labelChangeWhileInactiveResolvesLazilyOnReactivation()
{
    Fixture f;
    const auto tx = MakeTx({{100'000, true}}, {{70'000, false}, {29'000, true, true, 2}}, Time(9, 15));
    CMutableTransaction parent;
    parent.vout.emplace_back(100'000, tx.tx->vout[1].scriptPubKey);
    f.state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    const QString output_address = Address(tx, 0);
    const QString input_address = Address(tx, 1);
    f.state->labels[output_address.toStdString()] = "Initial recipient";
    f.state->labels[input_address.toStdString()] = "Initial funding";
    f.state->put(tx, 0);
    f.state->in_mempool[tx.tx->GetHash()] = true;
    f.state->can_bump_default = true;

    auto* source = f.model();
    TransactionActivityDetails selected;
    selected.setActivityModel(source);
    selected.setTxid(Id(tx));
    QTRY_COMPARE(selected.detailStatus(), TransactionActivityDetails::DetailReady);
    QTRY_COMPARE(selected.detailsLoading(), false);
    QCOMPARE(selected.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Initial recipient"));
    QCOMPARE(selected.flow().value("inputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Initial funding"));

    const int parent_reads_after_load = f.state->parent_reads.load();
    const int bump_reads_after_load = f.state->bump_reads.load();

    // Navigate away from Activity and edit both address labels while hidden.
    selected.setActive(false);
    f.state->labels[output_address.toStdString()] = "Renamed recipient";
    f.state->labels[input_address.toStdString()] = "Renamed funding";
    Q_EMIT f.wallet->addressListChanged();
    Wait(source);

    // No detail resolve runs while hidden; displayed data stays stable.
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load);
    QCOMPARE(selected.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Initial recipient"));
    QCOMPARE(selected.flow().value("inputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Initial funding"));

    // Returning to Activity resolves the invalidated details lazily and updates labels.
    selected.setActive(true);
    QTRY_COMPARE(selected.detailsLoading(), false);
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load + 1);
    QCOMPARE(selected.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Renamed recipient"));
    QCOMPARE(selected.flow().value("inputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Renamed funding"));

    // A subsequent hide/show with no relevant source change keeps the lightweight
    // eligibility-only refresh without reloading the full flow.
    const int bump_reads_after_label_resolve = f.state->bump_reads.load();
    QVERIFY(bump_reads_after_label_resolve > bump_reads_after_load);
    f.state->can_bump_default = false;
    selected.setActive(false);
    selected.setActive(true);
    QTRY_COMPARE(selected.canBump(), false);
    QCOMPARE(f.state->parent_reads.load(), parent_reads_after_load + 1);
    QCOMPARE(f.state->bump_reads.load(), bump_reads_after_label_resolve + 1);
}

void TransactionActivityModelTests::cancelledRefreshWhileActiveStillRevalidatesOnReactivation()
{
    ManualExecutor executor;
    auto wallet_impl = std::make_unique<ActivityWallet>();
    auto* state = wallet_impl.get();
    const auto tx = MakeTx({{100'000, true}}, {{70'000, false}, {29'000, true, true, 2}}, Time(9, 15));
    CMutableTransaction parent;
    parent.vout.emplace_back(100'000, tx.tx->vout[1].scriptPubKey);
    const QString output_address = Address(tx, 0);
    const QString input_address = Address(tx, 1);
    state->flow_parents[tx.tx->vin[0].prevout.hash] = MakeTransactionRef(parent);
    state->labels[output_address.toStdString()] = "Before cancel";
    state->labels[input_address.toStdString()] = "Input before cancel";
    state->put(tx, 0);
    state->in_mempool[tx.tx->GetHash()] = true;
    state->can_bump_default = true;
    auto session = WalletSession::Create(executor, std::move(wallet_impl));
    WalletQmlModel manual_wallet{session};
    const auto cleanup = qScopeGuard([&] {
        manual_wallet.beginShutdown();
        executor.drainWithGui();
    });
    auto* manual_model = manual_wallet.transactionActivityModel();
    executor.drainWithGui();

    TransactionActivityDetails manual_details;
    manual_details.setActivityModel(manual_model);
    manual_details.setTxid(Id(tx));
    executor.drainWithGui();
    QCOMPARE(manual_details.detailsLoading(), false);
    QCOMPARE(manual_details.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Before cancel"));

    // Label changes while active: step only until the model's label reload emits
    // detailSourceUpdated and queues the detail resolve, leaving that resolve pending.
    state->labels[output_address.toStdString()] = "After cancel";
    state->labels[input_address.toStdString()] = "Input after cancel";
    Q_EMIT manual_wallet.addressListChanged();
    QCoreApplication::processEvents();
    while (!manual_details.detailsLoading() && executor.step()) {
        QCoreApplication::processEvents();
    }
    QVERIFY(manual_details.detailsLoading());
    QVERIFY(executor.pending() >= size_t{1});

    const int manual_parents_before_cancel = state->parent_reads.load();
    manual_details.setActive(false);
    QCOMPARE(manual_details.detailsLoading(), false);
    executor.drainWithGui();
    QCOMPARE(state->parent_reads.load(), manual_parents_before_cancel);
    QCOMPARE(manual_details.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Before cancel"));

    // Reactivating must still resolve the invalidated details and display the new labels.
    manual_details.setActive(true);
    QVERIFY(manual_details.detailsLoading());
    executor.drainWithGui();
    QCOMPARE(manual_details.detailsLoading(), false);
    QCOMPARE(state->parent_reads.load(), manual_parents_before_cancel + 1);
    QCOMPARE(manual_details.flow().value("outputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("After cancel"));
    QCOMPARE(manual_details.flow().value("inputs").toList()[0].toMap().value("label").toString(),
             QStringLiteral("Input after cancel"));

    // Subsequent reactivation with no new change does not re-read parents.
    manual_details.setActive(false);
    manual_details.setActive(true);
    executor.drainWithGui();
    QCOMPARE(state->parent_reads.load(), manual_parents_before_cancel + 1);
}

void TransactionActivityModelTests::previewActionsCapInlineRowsWhilePreservingFullActionsAndSearch()
{
    Fixture f;
    std::vector<Output> large_outputs;
    large_outputs.reserve(10);
    for (int i = 0; i < 10; ++i) {
        large_outputs.push_back(Output{10'000 + i * 1'000, false, false, static_cast<unsigned char>(100 + i)});
    }
    const auto large_batch = MakeTx({{500'000, true}}, large_outputs, Time(10, 0));
    const auto small_batch = MakeTx({{100'000, true}}, {{30'000, false, false, 200}, {40'000, false, false, 201}}, Time(9, 0));

    f.state->put(large_batch, 2);
    f.state->put(small_batch, 2);
    f.state->labels[Address(large_batch, 9).toStdString()] = "Tenth recipient";

    auto* source = f.model();
    const auto large_row = Find(*source, Id(large_batch));
    QVERIFY(large_row.isValid());

    const auto full_actions = large_row.data(Model::ActionsRole).toList();
    const auto preview_actions = large_row.data(Model::PreviewActionsRole).toList();
    QCOMPARE(full_actions.size(), 10);
    QCOMPARE(large_row.data(Model::ActionCountRole).toInt(), 10);
    QCOMPARE(preview_actions.size(), Model::kMaxInlineActions);
    for (int i = 0; i < Model::kMaxInlineActions; ++i) {
        QCOMPARE(preview_actions.at(i), full_actions.at(i));
    }
    // Hidden actions remain searchable and visible to filtering/CSV export.
    QVERIFY(large_row.data(Model::SearchTextRole).toString().contains(QStringLiteral("Tenth recipient")));

    const auto small_row = Find(*source, Id(small_batch));
    QVERIFY(small_row.isValid());
    QCOMPARE(small_row.data(Model::ActionCountRole).toInt(), 2);
    QCOMPARE(small_row.data(Model::PreviewActionsRole).toList(), small_row.data(Model::ActionsRole).toList());
}

void TransactionActivityModelTests::coalescesFragmentedReceiveRequestSyncIntoSingleRebuild()
{
    Fixture f;
    const auto tx = MakeTx({{100'000, false}}, {{50'000, true}});
    f.state->put(tx);
    auto* requests = f.wallet->receiveRequests();

    const QString tx_addr = Address(tx);
    auto r1 = Request(1, tx_addr, "r1", 100);
    r1.date = QDateTime::fromSecsSinceEpoch(1'700'000'001);
    auto r2 = Request(2, "addr-2", "r2", 200);
    r2.date = QDateTime::fromSecsSinceEpoch(1'700'000'002);
    auto r3 = Request(3, "addr-3", "r3", 300);
    r3.date = QDateTime::fromSecsSinceEpoch(1'700'000'003);
    auto r4 = Request(4, "addr-4", "r4", 400);
    r4.date = QDateTime::fromSecsSinceEpoch(1'700'000'004);
    auto r5 = Request(5, "addr-5", "r5", 500);
    r5.date = QDateTime::fromSecsSinceEpoch(1'700'000'005);
    requests->setEntries({r1, r2, r3, r4, r5});

    auto* source = f.model();
    QVERIFY(Find(*source, Id(tx)).data(Model::HasPaymentRequestRole).toBool());

    QSignalSpy remove_spy{requests, &QAbstractItemModel::rowsRemoved};
    QSignalSpy insert_spy{requests, &QAbstractItemModel::rowsInserted};
    QSignalSpy layout_spy{requests, &QAbstractItemModel::layoutChanged};
    QSignalSpy changed_spy{requests, &QAbstractItemModel::dataChanged};
    QSignalSpy rebuild_spy{source, &Model::detailSourceUpdated};

    // Scattered removals (2, 4), reorder (r3 before r5), update (r1 detached from tx_addr),
    // and scattered inserts (6, 7).
    auto r1_upd = Request(1, "addr-1-moved", "r1-upd", 111);
    r1_upd.date = QDateTime::fromSecsSinceEpoch(1'700'000'050);
    auto r3_keep = r3;
    r3_keep.date = QDateTime::fromSecsSinceEpoch(1'700'000'040);
    auto r5_keep = r5;
    r5_keep.date = QDateTime::fromSecsSinceEpoch(1'700'000'010);
    auto r6_new = Request(6, "addr-6", "r6", 600);
    r6_new.date = QDateTime::fromSecsSinceEpoch(1'700'000'060);
    auto r7_new = Request(7, tx_addr, "r7-tx", 700);
    r7_new.date = QDateTime::fromSecsSinceEpoch(1'700'000'025);

    requests->setEntries({r1_upd, r3_keep, r5_keep, r6_new, r7_new});

    QVERIFY(remove_spy.count() >= 2);
    QCOMPARE(layout_spy.count(), 1);
    QVERIFY(insert_spy.count() >= 2);
    QVERIFY(changed_spy.count() >= 1);
    QCOMPARE(rebuild_spy.count(), 1);
    QVERIFY(Find(*source, Id(tx)).data(Model::HasPaymentRequestRole).toBool());
    const auto payment_requests = Find(*source, Id(tx)).data(Model::PaymentRequestsRole).toList();
    QCOMPARE(payment_requests.size(), 1);
    QCOMPARE(payment_requests.first().toMap().value("requestId").toString(),
             QStringLiteral("7"));

    // Identical reload triggers zero rebuilds.
    rebuild_spy.clear();
    requests->setEntries({r1_upd, r3_keep, r5_keep, r6_new, r7_new});
    QCOMPARE(rebuild_spy.count(), 0);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(TransactionActivityModelTests)
#else
QTEST_MAIN(TransactionActivityModelTests)
#endif
#include "test_transactionactivitymodel.moc"
