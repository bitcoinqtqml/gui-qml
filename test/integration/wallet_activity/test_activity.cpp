// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/integration/runner/test_cases.h>
#include <test/integration/fixture/test_wallet.h>
#include <common/args.h>
#include <qml/models/activityfilterproxymodel.h>
#include <qt/bitcoinunits.h>
#include <util/fs.h>

#include <QDate>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <initializer_list>
#include <optional>

namespace {
bool SelectActivityTypes(BitcoinQmlApplication& app, std::initializer_list<const char*> types)
{
    if (!qmltest::Click(app, "activityTypeFilterButton")) {
        qWarning() << "SelectActivityTypes: failed to click activityTypeFilterButton";
        return false;
    }
    if (!qmltest::Click(app, "activityTypeAll")) {
        qWarning() << "SelectActivityTypes: failed to click activityTypeAll";
        return false;
    }
    for (const auto* type : types) {
        if (!qmltest::Click(app, type)) {
            qWarning() << "SelectActivityTypes: failed to click type filter" << type;
            return false;
        }
    }
    auto* popup = qmltest::FindVisible(app, "activityTypeFilterPopup");
    if (!popup) {
        qWarning() << "SelectActivityTypes: activityTypeFilterPopup not found";
        return false;
    }
    if (!QMetaObject::invokeMethod(popup, "close")) {
        qWarning() << "SelectActivityTypes: failed to close activityTypeFilterPopup";
        return false;
    }
    if (!QTest::qWaitFor([&] { return !popup->property("visible").toBool(); })) {
        qWarning() << "SelectActivityTypes: activityTypeFilterPopup remained visible";
        return false;
    }
    return true;
}

bool ClearActivityFilters(BitcoinQmlApplication& app)
{
    if (!qmltest::Click(app, "activityActiveFiltersButton")) {
        qWarning() << "ClearActivityFilters: failed to click activityActiveFiltersButton";
        return false;
    }
    if (!qmltest::Click(app, "activityClearFiltersAction")) {
        qWarning() << "ClearActivityFilters: failed to click activityClearFiltersAction";
        return false;
    }
    if (!QTest::qWaitFor([&] {
            auto* page = qmltest::FindVisible(app, "activityPage");
            return page && page->property("activeFilterCount").toInt() == 0;
        })) {
        auto* page = qmltest::FindVisible(app, "activityPage");
        qWarning() << "ClearActivityFilters: activeFilterCount did not reset to 0"
                   << (page ? page->property("activeFilterCount") : QVariant{});
        return false;
    }
    return true;
}

bool ExportActivityCsv(BitcoinQmlApplication& app, const QString& path, QString& csv)
{
    auto* path_field = qmltest::Find(app, "activityExportPathField");
    if (!path_field || !path_field->setProperty("text", path)) {
        qWarning() << "ExportActivityCsv: failed to set activityExportPathField to" << path << "field:" << path_field;
        return false;
    }
    if (!qmltest::Click(app, "activityMoreButton")) {
        qWarning() << "ExportActivityCsv: failed to click activityMoreButton";
        return false;
    }
    if (!qmltest::Click(app, "activityExportButton")) {
        qWarning() << "ExportActivityCsv: failed to click activityExportButton";
        return false;
    }

    auto* result_title = qmltest::WaitForVisible(app, "activityExportResultTitle");
    if (!result_title || result_title->property("text").toString() != "Export complete") {
        qWarning() << "ExportActivityCsv: unexpected activityExportResultTitle"
                   << (result_title ? result_title->property("text").toString() : QStringLiteral("<null>"));
        return false;
    }
    auto* result_description = qmltest::FindVisible(app, "activityExportResultDescription");
    if (!result_description || result_description->property("text").toString() != "Your Activity CSV has been saved.") {
        qWarning() << "ExportActivityCsv: unexpected activityExportResultDescription"
                   << (result_description ? result_description->property("text").toString() : QStringLiteral("<null>"));
        return false;
    }

    QFile file{path};
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "ExportActivityCsv: failed to open exported CSV" << path << file.errorString();
        return false;
    }
    csv = QString::fromUtf8(file.readAll());
    if (!qmltest::Click(app, "activityExportResultCloseButton")) {
        qWarning() << "ExportActivityCsv: failed to click activityExportResultCloseButton";
        return false;
    }
    return true;
}

QString ActivityCsvHeader(const QString& unit)
{
    return QStringLiteral("\"Confirmed\",\"Date\",\"Type\",\"Label\",\"Address\","
                          "\"Amount (%1)\",\"ID\",\"Record\",\"Action ID\",\"Status\","
                          "\"Action amount (%1)\"\n").arg(unit);
}
} // namespace

class ActivityIntegrationTests : public QObject
{
    Q_OBJECT
    BitcoinQmlApplication& m_app;
    WalletQmlModel* m_wallet{nullptr};
    ActivityFilterProxyModel* m_filter{nullptr};
    QString m_request_address;
    QString m_request_id;
    QString m_reward_txid;

    QString mineBlockToAddress(const QString& address)
    {
        UniValue params{UniValue::VARR};
        params.push_back(1);
        params.push_back(address.toStdString());
        const auto blocks = qmltest::Rpc(m_app, "generatetoaddress", params);
        UniValue block_params{UniValue::VARR};
        block_params.push_back(blocks[0].get_str());
        return QString::fromStdString(qmltest::Rpc(m_app, "getblock", block_params).find_value("tx")[0].get_str());
    }

    bool createPendingRequestAndMiningReward()
    {
        auto* request = m_wallet->currentPaymentRequest();
        request->amount()->setSatoshi(10'000);
        request->setLabel("Alice");
        request->setMessage("pizza");
        request->setNoteSelf("Lunch payment");
        QSignalSpy committed{m_wallet, &WalletQmlModel::paymentRequestCommitted};
        if (!m_wallet->commitPaymentRequest()) {
            qWarning() << "createPendingRequestAndMiningReward: commitPaymentRequest failed";
            return false;
        }
        if (!QTest::qWaitFor([&] { return committed.count() >= 1; }, 30'000) || !committed.at(0).at(0).toBool()) {
            qWarning() << "createPendingRequestAndMiningReward: paymentRequestCommitted did not succeed";
            return false;
        }
        m_request_address = request->address();
        m_request_id = request->id();

        // A reward to another address leaves the payment request pending.
        UniValue params{UniValue::VARR};
        params.push_back("Mining reward");
        const auto reward_address = QString::fromStdString(qmltest::Rpc(m_app, "getnewaddress", params, m_wallet->name()).get_str());
        m_reward_txid = mineBlockToAddress(reward_address);
        if (m_request_id.isEmpty() || m_request_address.isEmpty() || reward_address == m_request_address) {
            qWarning() << "createPendingRequestAndMiningReward: invalid request/reward addresses"
                       << m_request_id << m_request_address << reward_address;
            return false;
        }
        if (!QTest::qWaitFor([&] { return m_filter->rowCount() == 2; }, 30'000)) {
            qWarning() << "createPendingRequestAndMiningReward: expected 2 Activity rows, got" << m_filter->rowCount();
            return false;
        }
        return true;
    }

public:
    explicit ActivityIntegrationTests(BitcoinQmlApplication& app) : m_app{app} {}

private Q_SLOTS:
    void init()
    {
        m_wallet = qmltest::CreateWallet(m_app);
        QVERIFY(m_wallet);
        QVERIFY(qmltest::Click(m_app, "activityTabButton"));
        m_filter = qobject_cast<ActivityFilterProxyModel*>(qmltest::Find(m_app, "activityFilterProxyModel"));
        QVERIFY(m_filter);
    }

    void emptyWalletShowsSourceEmptyState()
    {
        QTRY_VERIFY(!m_wallet->transactionActivityModel()->loading());
        QCOMPARE(m_filter->rowCount(), 0);
        QVERIFY(qmltest::WaitForVisible(m_app, "activityEmptyState"));
        auto* title_item = qmltest::FindVisible(m_app, "activityEmptyStateTitle");
        auto* description_item = qmltest::FindVisible(m_app, "activityEmptyStateDescription");
        QVERIFY(title_item && description_item);
        const auto title = title_item->property("text").toString();
        const auto description = description_item->property("text").toString();
        QVERIFY(title == "No activity yet" || title == QString::fromUtf8("Syncing wallet activity…"));
        QCOMPARE(description, title == "No activity yet" ? QStringLiteral("Your transactions and payment requests will appear here.")
                                                       : QStringLiteral("Transactions may appear as your wallet catches up."));
    }

    void searchAndTypeFiltersExportOnlyMatchingLiveRows()
    {
        QVERIFY(createPendingRequestAndMiningReward());

        // Search isolates the pending request, then clearing it restores both rows.
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", m_request_address));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QCOMPARE(m_filter->index(0, 0).data(TransactionActivityModel::RequestIdRole).toString(), m_request_id);
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", ""));
        QTRY_COMPARE(m_filter->rowCount(), 2);

        // Export only today's mining reward.
        QVERIFY(qmltest::Click(m_app, "activityDateFilterButton"));
        QVERIFY(qmltest::Click(m_app, "activityDateToday"));
        QCOMPARE(m_filter->dateFilter(), ActivityFilterProxyModel::Today);
        QVERIFY(SelectActivityTypes(m_app, {"activityTypeMined"}));
        QTRY_COMPARE(m_filter->rowCount(), 1);

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString csv;
        QVERIFY(ExportActivityCsv(m_app, directory.filePath("mined.csv"), csv));
        QVERIFY(csv.startsWith(ActivityCsvHeader("BTC")));
        QVERIFY(csv.contains("\"Mined\""));
        QVERIFY(csv.contains("\"Immature\""));
        QVERIFY(csv.contains("\"50.00000000\""));
        QVERIFY(csv.contains(m_reward_txid));
        QVERIFY(!csv.contains("\"Payment request\""));

        // Type selections combine, and label search still finds the request.
        QVERIFY(SelectActivityTypes(m_app, {"activityTypeMined", "activityTypePaymentRequest"}));
        QTRY_COMPARE(m_filter->rowCount(), 2);
        auto* type_mined = qmltest::Find(m_app, "activityTypeMined");
        auto* type_request = qmltest::Find(m_app, "activityTypePaymentRequest");
        QVERIFY(type_mined && type_request);
        QVERIFY(type_mined->property("selected").toBool());
        QVERIFY(type_request->property("selected").toBool());
        QVERIFY(SelectActivityTypes(m_app, {"activityTypePaymentRequest"}));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", "Alice"));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QCOMPARE(m_filter->index(0, 0).data(TransactionActivityModel::RequestIdRole).toString(), m_request_id);
    }

    void displayUnitFlowsFromSettingsToExportAndDetails()
    {
        QVERIFY(createPendingRequestAndMiningReward());
        QVERIFY(SelectActivityTypes(m_app, {"activityTypePaymentRequest"}));
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", "Alice"));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QVERIFY(qmltest::Click(m_app, "activityDateFilterButton"));
        QVERIFY(qmltest::Click(m_app, "activityDateToday"));
        auto* date_popup = qmltest::Find(m_app, "activityDateFilterPopup");
        QVERIFY(date_popup);
        QTRY_VERIFY(!date_popup->property("visible").toBool());
        QVERIFY(qmltest::SelectSettings(m_app, "display"));
        QVERIFY(qmltest::Click(m_app, "displayUnitPickerButton"));
        QVERIFY(qmltest::Click(m_app, "displayUnitSAT"));
        QVERIFY(qmltest::Click(m_app, "activityTabButton"));

        // Changing the unit keeps the active search and filters.
        QTRY_COMPARE(m_filter->displayUnit(), static_cast<int>(BitcoinUnits::Unit::SAT));
        QCOMPARE(m_filter->searchText(), QStringLiteral("Alice"));
        QCOMPARE(m_filter->typeFilters(), QList<int>{ActivityFilterProxyModel::PaymentRequest});
        QCOMPARE(m_filter->dateFilter(), ActivityFilterProxyModel::Today);
        QTRY_COMPARE(m_filter->rowCount(), 1);

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString csv;
        QVERIFY(ExportActivityCsv(m_app, directory.filePath("request.csv"), csv));
        QVERIFY(csv.startsWith(ActivityCsvHeader("sat")));
        QVERIFY(csv.contains("\"Payment request\""));
        QVERIFY(csv.contains("\"Lunch payment\""));
        QVERIFY(csv.contains('"' + m_request_address + '"'));
        QVERIFY(csv.contains("\"10000\""));
        QVERIFY(!csv.contains("\"Mined\""));

        // The list and transaction details must use the same display unit.
        QVERIFY(SelectActivityTypes(m_app, {}));
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", m_reward_txid));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        auto* row = qmltest::WaitForVisible(m_app, qPrintable("activityItem_" + m_reward_txid));
        QVERIFY(row);
        QTRY_COMPARE(row->property("amount").toString(), m_filter->index(0, 0).data(TransactionActivityModel::AmountRole).toString());
        const auto amount = row->property("amount").toString();
        QVERIFY(!amount.isEmpty());
        QVERIFY(qmltest::Click(qmltest::FindVisible(row, "activityRowOpenButton")));
        auto* details = qmltest::WaitForVisible(m_app, "activityDetailsPage");
        QVERIFY(details);
        QTRY_COMPARE(details->property("amount").toString(), amount);
    }

    void clearingFiltersPreservesSearchAndRestoresRows()
    {
        QVERIFY(createPendingRequestAndMiningReward());
        QVERIFY(SelectActivityTypes(m_app, {"activityTypePaymentRequest"}));
        QVERIFY(qmltest::Click(m_app, "activityDateFilterButton"));
        QVERIFY(qmltest::Click(m_app, "activityDateToday"));
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", "not-present"));
        QTRY_COMPARE(m_filter->rowCount(), 0);
        QVERIFY(qmltest::WaitForVisible(m_app, "activityEmptyState"));
        auto* title_item = qmltest::FindVisible(m_app, "activityEmptyStateTitle");
        auto* description_item = qmltest::FindVisible(m_app, "activityEmptyStateDescription");
        QVERIFY(title_item && description_item);
        QCOMPARE(title_item->property("text").toString(), QStringLiteral("No activity matches your filters."));
        QCOMPARE(description_item->property("text").toString(), QStringLiteral("Try changing your search, date, type, or amount filters."));

        // Clearing filters keeps the independent search query and its empty result.
        QVERIFY(ClearActivityFilters(m_app));
        QCOMPARE(m_filter->searchText(), QStringLiteral("not-present"));
        QCOMPARE(m_filter->rowCount(), 0);
        QCOMPARE(m_filter->dateFilter(), ActivityFilterProxyModel::DateAll);
        QVERIFY(m_filter->typeFilters().isEmpty());
        auto* type_all = qmltest::Find(m_app, "activityTypeAll");
        QVERIFY(type_all);
        QVERIFY(type_all->property("selected").toBool());

        QVERIFY(qmltest::Click(m_app, "activityClearSearchButton"));
        QTRY_COMPARE(m_filter->searchText(), QString{});
        QTRY_COMPARE(m_filter->rowCount(), 2);
    }

    void amountRangeFiltersLiveRowsAndCsv()
    {
        QVERIFY(createPendingRequestAndMiningReward());

        // The minimum excludes the 10,000 sat request but keeps the mining reward.
        QVERIFY(qmltest::Click(m_app, "activityAmountFilterButton"));
        auto* slider = qmltest::FindVisible(m_app, "activityAmountRangeSlider");
        QVERIFY(slider);
        QVERIFY(slider->setProperty("lowerValue", 100'000));
        QVERIFY(QMetaObject::invokeMethod(qmltest::FindVisible(m_app, "activityPage"), "applyAmountRange"));
        QVERIFY(QMetaObject::invokeMethod(qmltest::FindVisible(m_app, "activityAmountFilterPopup"), "close"));
        QCOMPARE(m_filter->minAmount(), 100'000);
        QTRY_COMPARE(m_filter->rowCount(), 1);

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString csv;
        QVERIFY(ExportActivityCsv(m_app, directory.filePath("minimum.csv"), csv));
        QVERIFY(csv.contains("\"Mined\""));
        QVERIFY(!csv.contains("\"Payment request\""));

        QVERIFY(ClearActivityFilters(m_app));
        QCOMPARE(m_filter->minAmount(), -1);
        QCOMPARE(m_filter->maxAmount(), -1);
        QTRY_COMPARE(m_filter->rowCount(), 2);
    }

    void calendarRangeFiltersAndResetsLiveRows()
    {
        QVERIFY(createPendingRequestAndMiningReward());
        QVERIFY(qmltest::Click(m_app, "activityDateFilterButton"));
        QVERIFY(qmltest::Click(m_app, "activityDateCustomRange"));
        QVERIFY(qmltest::Click(m_app, "calendarPrev"));
        auto* calendar = qmltest::FindVisible(m_app, "activityCalendar");
        QVERIFY(calendar);
        const QDate month{calendar->property("calYear").toInt(), calendar->property("calMonth").toInt() + 1, 1};
        QVERIFY(month.isValid());
        const auto today = QDate::currentDate();
        QVERIFY(month < QDate(today.year(), today.month(), 1));

        // Select a past range so neither of today's records matches it.
        const auto start = month.addDays(9);
        const auto end = month.addDays(19);
        QVERIFY(qmltest::Click(m_app, qPrintable("calendarDay_" + start.toString(Qt::ISODate))));
        QTRY_COMPARE(calendar->property("startIso").toString(), start.toString(Qt::ISODate));
        QVERIFY(qmltest::Click(m_app, qPrintable("calendarDay_" + end.toString(Qt::ISODate))));
        QTRY_COMPARE(calendar->property("endIso").toString(), end.toString(Qt::ISODate));

        auto* apply = qmltest::WaitForVisible(m_app, "activityDateRangeApply");
        QVERIFY(apply);
        QTRY_VERIFY(apply->property("enabled").toBool());
        QVERIFY(qmltest::Click(m_app, "activityDateRangeApply"));
        QCOMPARE(m_filter->dateFilter(), ActivityFilterProxyModel::CustomRange);
        QCOMPARE(m_filter->rangeStart(), start);
        QCOMPARE(m_filter->rangeEnd(), end);
        QTRY_COMPARE(m_filter->rowCount(), 0);

        QVERIFY(qmltest::Click(m_app, "activityDateFilterButton"));
        QVERIFY(qmltest::Click(m_app, "activityDateRangeReset"));
        QCOMPARE(m_filter->dateFilter(), ActivityFilterProxyModel::DateAll);
        QTRY_COMPARE(m_filter->rowCount(), 2);
    }

    void fulfilledRequestBecomesAnAssociatedTransactionWithoutDuplicates()
    {
        QVERIFY(createPendingRequestAndMiningReward());
        QVERIFY(SelectActivityTypes(m_app, {"activityTypePaymentRequest"}));
        QTRY_COMPARE(m_filter->requestCount(), 1);

        // Pay the request and find the new transaction under the mining filter.
        const auto fulfilling_txid = mineBlockToAddress(m_request_address);
        QVERIFY(SelectActivityTypes(m_app, {"activityTypeMined"}));
        QVERIFY(qmltest::SetText(m_app, "activitySearchField", m_request_address));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QCOMPARE(m_filter->index(0, 0).data(TransactionActivityModel::TxidRole).toString(), fulfilling_txid);

        // The request filter finds its transaction instead of a second pending row.
        QVERIFY(SelectActivityTypes(m_app, {"activityTypePaymentRequest"}));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QCOMPARE(m_filter->requestCount(), 0);
        QCOMPARE(m_filter->transactionCount(), 1);
        const auto row = m_filter->index(0, 0);
        QCOMPARE(row.data(TransactionActivityModel::TxidRole).toString(), fulfilling_txid);
        QVERIFY(row.data(TransactionActivityModel::HasPaymentRequestRole).toBool());

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString csv;
        QVERIFY(ExportActivityCsv(m_app, directory.filePath("fulfilled.csv"), csv));
        QVERIFY(csv.contains("\"Mined\""));
        QVERIFY(csv.contains(fulfilling_txid));
        QVERIFY(!csv.contains("\"Payment request\""));
        QVERIFY(csv.contains("\"Lunch payment\""));
        QVERIFY(csv.contains('"' + m_request_address + '"'));

        QVERIFY(qmltest::SetText(m_app, "activitySearchField", ""));
        QVERIFY(SelectActivityTypes(m_app, {}));
        QTRY_COMPARE(m_filter->rowCount(), 2);
        QCOMPARE(m_filter->transactionCount(), 2);
        QCOMPARE(m_filter->requestCount(), 0);
    }

    void manualRebroadcastTriggersCoreWalletAndHidesAfterConfirmation()
    {
        const auto funding_address = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", {}, m_wallet->name()).get_str());
        UniValue gen_params{UniValue::VARR};
        gen_params.push_back(101);
        gen_params.push_back(funding_address.toStdString());
        qmltest::Rpc(m_app, "generatetoaddress", gen_params);

        const auto recipient_address = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", {}, m_wallet->name()).get_str());
        UniValue send_params{UniValue::VOBJ};
        send_params.pushKV("address", recipient_address.toStdString());
        send_params.pushKV("amount", 0.25);
        send_params.pushKV("fee_rate", 1);
        const auto txid = QString::fromStdString(
            qmltest::Rpc(m_app, "sendtoaddress", send_params, m_wallet->name()).get_str());

        UniValue gettx_params{UniValue::VARR};
        gettx_params.push_back(txid.toStdString());
        const auto tx_info = qmltest::Rpc(m_app, "gettransaction", gettx_params, m_wallet->name());
        QCOMPARE(tx_info.find_value("confirmations").getInt<int>(), 0);

        const auto mempool = qmltest::Rpc(m_app, "getrawmempool");
        bool in_mempool{false};
        for (const auto& entry : mempool.getValues()) {
            if (entry.get_str() == txid.toStdString()) {
                in_mempool = true;
                break;
            }
        }
        QVERIFY(in_mempool);

        UniValue list_params{UniValue::VARR};
        list_params.push_back("*");
        list_params.push_back(500);
        const auto tx_count_before = qmltest::Rpc(m_app, "listtransactions", list_params, m_wallet->name()).size();

        QVERIFY(qmltest::SetText(m_app, "activitySearchField", txid));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        const QByteArray row_name = QByteArray{"activityItem_"} + txid.toLatin1();
        QVERIFY(qmltest::WaitForVisible(m_app, row_name.constData()));

        const QString debug_log_path = QString::fromStdString(fs::PathToString(gArgs.GetDataDirNet() / "debug.log"));
        qint64 log_offset{0};
        if (QFile log_file{debug_log_path}; log_file.exists()) {
            log_offset = log_file.size();
        }

        // Trigger manual rebroadcast via the real Activity right-click menu.
        QSignalSpy rebroadcast_finished{m_wallet, &WalletQmlModel::transactionRebroadcastFinished};
        QVERIFY(qmltest::RightClick(m_app, row_name.constData()));
        auto* row_menu = qmltest::WaitForVisible(m_app, "activityRowContextMenu");
        QVERIFY(row_menu);
        QTRY_VERIFY(row_menu->property("opened").toBool());
        auto* row_rebroadcast = qmltest::WaitForVisible(m_app, "activityRebroadcastTransaction");
        QVERIFY(row_rebroadcast);
        QTRY_VERIFY(row_rebroadcast->property("enabled").toBool());
        QVERIFY(qmltest::Click(row_rebroadcast));
        QTRY_VERIFY(!row_menu->property("visible").toBool());

        QTRY_COMPARE(rebroadcast_finished.count(), 1);
        QCOMPARE(rebroadcast_finished.at(0).at(0).toString(), txid);
        QCOMPARE(rebroadcast_finished.at(0).at(1).toString(), QString{});

        auto* toast = qmltest::WaitForVisible(m_app, "activityRebroadcastToast");
        QVERIFY(toast);
        auto* toast_text = qmltest::Find(m_app, "activityRebroadcastToastText");
        QVERIFY(toast_text);
        QTRY_COMPARE(toast_text->property("text").toString(), QStringLiteral("Transaction submitted for rebroadcast."));

        const QByteArray expected_log =
            QByteArray{"Submitting wtx "} + txid.toLatin1() + " to mempool and for broadcast to peers";
        QTRY_VERIFY([&] {
            QFile log_file{debug_log_path};
            if (!log_file.open(QIODevice::ReadOnly)) return false;
            log_file.seek(log_offset);
            return log_file.readAll().contains(expected_log);
        }());

        const auto tx_count_after = qmltest::Rpc(m_app, "listtransactions", list_params, m_wallet->name()).size();
        QCOMPARE(tx_count_after, tx_count_before);

        // Verify the action is also visible in TransactionDetail while unconfirmed.
        auto* row = qmltest::WaitForVisible(m_app, row_name.constData());
        QVERIFY(row);
        QVERIFY(qmltest::Click(qmltest::FindVisible(row, "activityRowOpenButton")));
        auto* details = qmltest::WaitForVisible(m_app, "activityDetailsPage");
        QVERIFY(details);
        QTRY_VERIFY(!details->property("detailsLoading").toBool());
        QVERIFY(qmltest::Click(m_app, "transactionDetailMoreButton"));
        auto* detail_menu = qmltest::WaitForVisible(m_app, "transactionDetailMoreMenu");
        QVERIFY(detail_menu);
        QTRY_VERIFY(detail_menu->property("opened").toBool());
        auto* detail_rebroadcast = qmltest::Find(m_app, "transactionRebroadcastTransaction");
        QVERIFY(detail_rebroadcast);
        QVERIFY(detail_rebroadcast->property("visible").toBool());
        QVERIFY(detail_rebroadcast->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(detail_menu, "close"));
        QTRY_VERIFY(!detail_menu->property("visible").toBool());

        // Confirm the transaction and verify the action disappears in both views.
        mineBlockToAddress(funding_address);
        auto* status_pill = qmltest::Find(m_app, "transactionConfirmationPill");
        QVERIFY(status_pill);
        QTRY_COMPARE(status_pill->property("text").toString(), QStringLiteral("1 confirmation"));

        QVERIFY(qmltest::Click(m_app, "transactionDetailMoreButton"));
        QTRY_VERIFY(detail_menu->property("opened").toBool());
        QVERIFY(!detail_rebroadcast->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(detail_menu, "close"));
        QTRY_VERIFY(!detail_menu->property("visible").toBool());

        QVERIFY(qmltest::Click(m_app, "activityDetailsBackButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, row_name.constData()));
        QVERIFY(qmltest::RightClick(m_app, row_name.constData()));
        QTRY_VERIFY(row_menu->property("opened").toBool());
        QVERIFY(!row_rebroadcast->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(row_menu, "close"));
        QTRY_VERIFY(!row_menu->property("visible").toBool());

        // A replaced unconfirmed transaction hides rebroadcast while its unconfirmed replacement stays eligible.
        const auto orig_txid = QString::fromStdString(
            qmltest::Rpc(m_app, "sendtoaddress", send_params, m_wallet->name()).get_str());
        UniValue bump_params{UniValue::VARR};
        bump_params.push_back(orig_txid.toStdString());
        const auto bump_result = qmltest::Rpc(m_app, "bumpfee", bump_params, m_wallet->name());
        const auto replacement_txid = QString::fromStdString(bump_result.find_value("txid").get_str());

        QVERIFY(qmltest::SetText(m_app, "activitySearchField", orig_txid));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QTRY_VERIFY(!m_filter->index(0, 0).data(TransactionActivityModel::ReplacedByTxidRole).toString().isEmpty());
        const QByteArray orig_row_name = QByteArray{"activityItem_"} + orig_txid.toLatin1();
        QVERIFY(qmltest::WaitForVisible(m_app, orig_row_name.constData()));
        QVERIFY(qmltest::RightClick(m_app, orig_row_name.constData()));
        QTRY_VERIFY(row_menu->property("opened").toBool());
        QVERIFY(!row_rebroadcast->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(row_menu, "close"));
        QTRY_VERIFY(!row_menu->property("visible").toBool());

        QVERIFY(qmltest::SetText(m_app, "activitySearchField", replacement_txid));
        QTRY_COMPARE(m_filter->rowCount(), 1);
        QTRY_VERIFY(m_filter->index(0, 0).data(TransactionActivityModel::StatusKnownRole).toBool());
        const QByteArray repl_row_name = QByteArray{"activityItem_"} + replacement_txid.toLatin1();
        QVERIFY(qmltest::WaitForVisible(m_app, repl_row_name.constData()));
        QVERIFY(qmltest::RightClick(m_app, repl_row_name.constData()));
        QTRY_VERIFY(row_menu->property("opened").toBool());
        QVERIFY(row_rebroadcast->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(row_menu, "close"));
        QTRY_VERIFY(!row_menu->property("visible").toBool());
    }

    void activityListScrollPreservesPositionAcrossLivePaymentsAndTopPinning()
    {
        // Restore default Month grouping even if an assertion exits early.
        const auto restore_grouping = qScopeGuard([&] {
            if (m_filter && m_filter->groupBy() != ActivityFilterProxyModel::Month) {
                if (qmltest::Click(m_app, "activityMoreButton")) {
                    qmltest::Click(m_app, "activityGroupMonth");
                }
            }
        });

        const auto funding_address = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", {}, m_wallet->name()).get_str());
        UniValue gen_params{UniValue::VARR};
        gen_params.push_back(101);
        gen_params.push_back(funding_address.toStdString());
        qmltest::Rpc(m_app, "generatetoaddress", gen_params);

        QTRY_VERIFY_WITH_TIMEOUT(m_filter->rowCount() >= 101, 30'000);
        auto* list = qobject_cast<QQuickItem*>(qmltest::WaitForVisible(m_app, "activityListView"));
        QVERIFY(list);
        QTRY_VERIFY(!list->property("pendingScrollRestore").toBool());
        QVERIFY(QMetaObject::invokeMethod(list, "forceLayout"));
        QTRY_VERIFY(list->property("contentHeight").toReal() > list->height() + 500.0);

        const auto top_visible_section_y = [](QQuickItem* view) -> std::optional<qreal> {
            std::optional<qreal> top_y;
            for (auto* item : view->findChildren<QQuickItem*>(QStringLiteral("activitySectionTitle"))) {
                if (!item->isVisible() || item->height() <= 0.0) continue;
                const qreal y = item->mapToItem(view, QPointF{0, 0}).y();
                if (!top_y || y < *top_y) top_y = y;
            }
            return top_y;
        };

        // Initial population stays pinned at originY with the first section header unclipped.
        QTRY_VERIFY(list->property("atYBeginning").toBool());
        QTRY_VERIFY(qAbs(list->property("contentY").toReal() - list->property("originY").toReal()) < 1.0);
        const auto initial_section_y = top_visible_section_y(list);
        QVERIFY(initial_section_y.has_value());
        QVERIFY(*initial_section_y >= 0.0);

        // Scroll past the cache buffer and record a visible transaction row's viewport Y.
        const qreal origin_before = list->property("originY").toReal();
        QVERIFY(list->setProperty("contentY", origin_before + 500.0));
        QTRY_VERIFY(!list->property("atYBeginning").toBool());
        QVERIFY(QMetaObject::invokeMethod(list, "forceLayout"));
        QTest::qWait(50);

        QString anchor_name;
        qreal anchor_y_before{-1.0};
        for (int row_idx = 0; row_idx < m_filter->rowCount(); ++row_idx) {
            const QString txid = m_filter->index(row_idx, 0).data(TransactionActivityModel::TxidRole).toString();
            if (txid.isEmpty()) continue;
            const QString candidate_name = QStringLiteral("activityItem_") + txid;
            auto* item = qobject_cast<QQuickItem*>(qmltest::FindVisible(list, candidate_name));
            if (!item || item->height() <= 0.0) continue;
            const qreal y = item->mapToItem(list, QPointF{0, 0}).y();
            if (y >= 0.0 && y + item->height() <= list->height()) {
                anchor_name = candidate_name;
                anchor_y_before = y;
                break;
            }
        }
        QVERIFY(!anchor_name.isEmpty());

        // Real unconfirmed payments inserted at the top must keep the visible transaction stationary.
        const auto recipient_address = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", {}, m_wallet->name()).get_str());
        const int count_before = m_filter->rowCount();
        for (int i = 1; i <= 3; ++i) {
            UniValue send_params{UniValue::VOBJ};
            send_params.pushKV("address", recipient_address.toStdString());
            send_params.pushKV("amount", 0.01);
            send_params.pushKV("fee_rate", 1);
            qmltest::Rpc(m_app, "sendtoaddress", send_params, m_wallet->name());
            QTRY_COMPARE_WITH_TIMEOUT(m_filter->rowCount(), count_before + i, 30'000);
            QTest::qWait(50);
            QVERIFY(!list->property("atYBeginning").toBool());
            auto* anchor_after = qobject_cast<QQuickItem*>(qmltest::FindVisible(list, anchor_name));
            QVERIFY(anchor_after);
            QVERIFY2(qAbs(anchor_after->mapToItem(list, QPointF{0, 0}).y() - anchor_y_before) < 1.0,
                     qPrintable(QStringLiteral("anchor shifted from %1 to %2 on payment %3")
                                    .arg(anchor_y_before)
                                    .arg(anchor_after->mapToItem(list, QPointF{0, 0}).y())
                                    .arg(i)));
        }

        // Switching grouping scrolls back to the top without clipping the top section header.
        QVERIFY(qmltest::Click(m_app, "activityMoreButton"));
        QVERIFY(qmltest::Click(m_app, "activityGroupDay"));
        QTRY_COMPARE(m_filter->groupBy(), ActivityFilterProxyModel::Day);
        QTRY_VERIFY(list->property("atYBeginning").toBool());
        QTRY_VERIFY(qAbs(list->property("contentY").toReal() - list->property("originY").toReal()) < 1.0);
        const auto day_section_y = top_visible_section_y(list);
        QVERIFY(day_section_y.has_value());
        QVERIFY(*day_section_y >= 0.0);

        // When already at the top, a new live payment stays pinned at the top.
        UniValue top_send_params{UniValue::VOBJ};
        top_send_params.pushKV("address", recipient_address.toStdString());
        top_send_params.pushKV("amount", 0.02);
        top_send_params.pushKV("fee_rate", 1);
        const auto top_txid = QString::fromStdString(
            qmltest::Rpc(m_app, "sendtoaddress", top_send_params, m_wallet->name()).get_str());
        QTRY_COMPARE_WITH_TIMEOUT(m_filter->rowCount(), count_before + 4, 30'000);
        QTest::qWait(50);
        QTRY_VERIFY(list->property("atYBeginning").toBool());
        QTRY_VERIFY(qAbs(list->property("contentY").toReal() - list->property("originY").toReal()) < 1.0);
        auto* top_row = qobject_cast<QQuickItem*>(qmltest::WaitForVisible(m_app, qPrintable(QStringLiteral("activityItem_") + top_txid)));
        QVERIFY(top_row);
        QVERIFY(top_row->mapToItem(list, QPointF{0, 0}).y() >= 0.0);
    }
};

std::unique_ptr<QObject> CreateActivityTests(BitcoinQmlApplication& app, WalletMode)
{
    return std::make_unique<ActivityIntegrationTests>(app);
}

#include <test_activity.moc>
