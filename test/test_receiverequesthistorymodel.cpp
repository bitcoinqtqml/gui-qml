// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/models/receiverequestentry.h>
#include <qml/models/receiverequesthistorymodel.h>

#include <chainparams.h>
#include <chainparamsbase.h>
#include <consensus/amount.h>
#include <streams.h>
#include <util/chaintype.h>

#include <string>
#include <vector>

#include <QAbstractItemModelTester>
#include <QDateTime>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QVariantList>
#include <QVariantMap>

namespace {
QmlRecentRequestEntry MakeEntry(int64_t id, const std::string& address, CAmount amount,
                                const std::string& label = {}, const std::string& message = {},
                                const std::string& note_self = {})
{
    QmlRecentRequestEntry entry;
    entry.id = id;
    entry.date = QDateTime::fromSecsSinceEpoch(1'700'000'000 + id);
    entry.recipient.address = address;
    entry.recipient.amount = amount;
    entry.recipient.label = label;
    entry.recipient.message = message;
    entry.recipient.noteSelf = note_self;
    return entry;
}

struct QtWidgetsSendCoinsRecipient
{
    static constexpr int CURRENT_VERSION{1};
    int nVersion{CURRENT_VERSION};
    std::string address;
    std::string label;
    CAmount amount{0};
    std::string message;
    std::string sPaymentRequest;
    std::string authenticatedMerchant;

    SERIALIZE_METHODS(QtWidgetsSendCoinsRecipient, obj)
    {
        READWRITE(obj.nVersion, obj.address, obj.label, obj.amount, obj.message, obj.sPaymentRequest, obj.authenticatedMerchant);
    }
};

struct QtWidgetsRecentRequestEntry
{
    static constexpr int CURRENT_VERSION{1};
    int nVersion{CURRENT_VERSION};
    int64_t id{0};
    QDateTime date;
    QtWidgetsSendCoinsRecipient recipient;

    SERIALIZE_METHODS(QtWidgetsRecentRequestEntry, obj)
    {
        unsigned int date_timet;
        SER_WRITE(obj, date_timet = static_cast<unsigned int>(obj.date.toSecsSinceEpoch()));
        READWRITE(obj.nVersion, obj.id, date_timet, obj.recipient);
        SER_READ(obj, obj.date = QDateTime::fromSecsSinceEpoch(date_timet));
    }
};
} // namespace

class ReceiveRequestHistoryModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void buildUriEmptyAddress();
    void buildUriPlainAddress();
    void buildUriWithAmountLabelMessage();
    void buildUriPreservesBech32Case();
    void buildUriUrlEncodesParams();
    void serializeRoundTripWithQmlExtension();
    void serializePaymentReceivedExtension();
    void serializeBaseEntryMatchesQtWidgetsFormat();
    void serializeQmlExtensionDoesNotBreakQtWidgetsFormat();
    void deserializeSkipsMalformed();
    void modelRolesMatchEntry();
    void setEntriesOrdersSameSecondRequestsById();
    void setEntriesSyncsIncrementallyWithModelTester();
    void setEntriesBatchesIndexRebuildsOnFragmentedUpdate();
    void prependInsertsNewRow();
    void removeByRequestIdRemovesRow();
    void entryByIdLookup();
    void matchingEntriesForAddressReturnsAllMatches();
    void maxIdReturnsHighest();
    void deserializeTruncatedBlob();
    void formatAmountBtcEdgeCases();
    void deserializeQtWidgetsRecipientBlob();
};

void ReceiveRequestHistoryModelTests::initTestCase()
{
    SelectBaseParams(ChainType::MAIN);
    SelectParams(ChainType::MAIN);
}

void ReceiveRequestHistoryModelTests::buildUriEmptyAddress()
{
    QCOMPARE(ReceiveRequestHistoryModel::BuildBitcoinUri("", 0, "", ""), QString{});
}

void ReceiveRequestHistoryModelTests::buildUriPlainAddress()
{
    const QString addr = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    QCOMPARE(ReceiveRequestHistoryModel::BuildBitcoinUri(addr, 0, "", ""),
             QStringLiteral("bitcoin:") + addr);
}

void ReceiveRequestHistoryModelTests::buildUriWithAmountLabelMessage()
{
    const QString addr = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    const QString uri = ReceiveRequestHistoryModel::BuildBitcoinUri(addr, 10000, "Alice", "pizza");
    QCOMPARE(uri, QStringLiteral("bitcoin:1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2?amount=0.00010000&label=Alice&message=pizza"));
}

void ReceiveRequestHistoryModelTests::buildUriPreservesBech32Case()
{
    const QString addr = "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq";
    const QString uri = ReceiveRequestHistoryModel::BuildBitcoinUri(addr, 0, "", "");
    QCOMPARE(uri, QStringLiteral("bitcoin:bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq"));
}

void ReceiveRequestHistoryModelTests::buildUriUrlEncodesParams()
{
    const QString addr = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    const QString uri = ReceiveRequestHistoryModel::BuildBitcoinUri(addr, 0, "Al ice & Bob", "hi=hello?x");
    QVERIFY(uri.contains("label=Al%20ice%20%26%20Bob"));
    QVERIFY(uri.contains("message=hi%3Dhello%3Fx"));
}

void ReceiveRequestHistoryModelTests::serializeRoundTripWithQmlExtension()
{
    const auto entry_in = MakeEntry(7, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 50000, "Alice", "lunch", "personal note");
    const std::string blob = ReceiveRequestHistoryModel::SerializeEntry(entry_in);
    const auto entries = ReceiveRequestHistoryModel::DeserializeEntries({blob});
    QCOMPARE(entries.size(), std::size_t{1});
    const auto& out = entries[0];
    QCOMPARE(out.id, int64_t{7});
    QCOMPARE(out.recipient.address, std::string{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"});
    QCOMPARE(out.recipient.amount, CAmount{50000});
    QCOMPARE(out.recipient.label, std::string{"Alice"});
    QCOMPARE(out.recipient.message, std::string{"lunch"});
    QCOMPARE(out.recipient.noteSelf, std::string{"personal note"});
    QCOMPARE(out.date.toSecsSinceEpoch(), entry_in.date.toSecsSinceEpoch());
}

void ReceiveRequestHistoryModelTests::serializePaymentReceivedExtension()
{
    for (const std::string& note : {std::string{}, std::string{"Private"}}) {
        auto entry = MakeEntry(7, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 50000, "Alice", "lunch", note);
        entry.payment_received = true;
        const std::string blob = ReceiveRequestHistoryModel::SerializeEntry(entry);
        const auto restored = ReceiveRequestHistoryModel::DeserializeEntries({blob});
        QCOMPARE(restored.size(), size_t{1});
        QVERIFY(restored.front().payment_received);
        QCOMPARE(restored.front().recipient.noteSelf, note);
        std::vector<uint8_t> bytes(blob.begin(), blob.end());
        DataStream stream{bytes};
        QtWidgetsRecentRequestEntry widgets_entry;
        stream >> widgets_entry;
        QCOMPARE(widgets_entry.recipient.amount, entry.recipient.amount);
        QCOMPARE(widgets_entry.recipient.address, entry.recipient.address);
        ReceiveRequestHistoryModel history;
        history.prependOrReplace(restored.front());
        QVERIFY(history.index(0).data(ReceiveRequestHistoryModel::UriRole).toString().isEmpty());
    }
}

void ReceiveRequestHistoryModelTests::serializeBaseEntryMatchesQtWidgetsFormat()
{
    const auto entry_in = MakeEntry(8, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 75000, "Alice", "lunch");
    const std::string blob = ReceiveRequestHistoryModel::SerializeEntry(entry_in);

    // The base record is the shared Qt Widgets contract and must not contain
    // QML-only fields.
    std::vector<uint8_t> data(blob.begin(), blob.end());
    DataStream ss{data};
    QtWidgetsRecentRequestEntry out;
    ss >> out;

    QVERIFY(ss.empty());
    QCOMPARE(out.nVersion, QtWidgetsRecentRequestEntry::CURRENT_VERSION);
    QCOMPARE(out.id, int64_t{8});
    QCOMPARE(out.date.toSecsSinceEpoch(), entry_in.date.toSecsSinceEpoch());
    QCOMPARE(out.recipient.nVersion, QtWidgetsSendCoinsRecipient::CURRENT_VERSION);
    QCOMPARE(out.recipient.address, std::string{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"});
    QCOMPARE(out.recipient.amount, CAmount{75000});
    QCOMPARE(out.recipient.label, std::string{"Alice"});
    QCOMPARE(out.recipient.message, std::string{"lunch"});
}

void ReceiveRequestHistoryModelTests::serializeQmlExtensionDoesNotBreakQtWidgetsFormat()
{
    const auto entry_in = MakeEntry(9, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 80000, "Alice", "lunch", "personal note");
    const std::string blob = ReceiveRequestHistoryModel::SerializeEntry(entry_in);

    // noteSelf is a QML-owned extension after the Qt Widgets prefix. Qt Widgets
    // readers should be able to deserialize the prefix without consuming it.
    std::vector<uint8_t> data(blob.begin(), blob.end());
    DataStream ss{data};
    QtWidgetsRecentRequestEntry out;
    ss >> out;

    QCOMPARE(out.id, int64_t{9});
    QCOMPARE(out.date.toSecsSinceEpoch(), entry_in.date.toSecsSinceEpoch());
    QCOMPARE(out.recipient.address, std::string{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"});
    QCOMPARE(out.recipient.amount, CAmount{80000});
    QCOMPARE(out.recipient.label, std::string{"Alice"});
    QCOMPARE(out.recipient.message, std::string{"lunch"});
    QVERIFY(!ss.empty());

    std::string note_self;
    ss >> note_self;
    QCOMPARE(note_self, std::string{"personal note"});
    QVERIFY(ss.empty());
}

void ReceiveRequestHistoryModelTests::deserializeSkipsMalformed()
{
    const auto good = MakeEntry(1, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000, "ok", "", "");
    const std::string good_blob = ReceiveRequestHistoryModel::SerializeEntry(good);
    const std::string garbage = "\x01\x02\x03garbage";
    const auto entries = ReceiveRequestHistoryModel::DeserializeEntries({garbage, good_blob, std::string{"\x00\xff", 2}});
    QCOMPARE(entries.size(), std::size_t{1});
    QCOMPARE(entries[0].id, int64_t{1});
}

void ReceiveRequestHistoryModelTests::modelRolesMatchEntry()
{
    ReceiveRequestHistoryModel model;
    std::vector<QmlRecentRequestEntry> entries;
    entries.push_back(MakeEntry(3, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 10000, "Alice", "lunch", "self"));
    model.setEntries(std::move(entries));

    QCOMPARE(model.rowCount(), 1);
    const QModelIndex idx = model.index(0);
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::IdRole).toString(), QString{"3"});
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::AddressRole).toString(), QString{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"});
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::LabelRole).toString(), QString{"Alice"});
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::MessageRole).toString(), QString{"lunch"});
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::NoteSelfRole).toString(), QString{"self"});
    QCOMPARE(model.data(idx, ReceiveRequestHistoryModel::AmountSatRole).toLongLong(), qlonglong{10000});
    QVERIFY(model.data(idx, ReceiveRequestHistoryModel::UriRole).toString().startsWith("bitcoin:"));
}

void ReceiveRequestHistoryModelTests::setEntriesOrdersSameSecondRequestsById()
{
    ReceiveRequestHistoryModel model;
    std::vector<QmlRecentRequestEntry> entries;
    auto ninth = MakeEntry(9, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 10000);
    auto tenth = MakeEntry(10, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 20000);
    // Two requests created within the same second: the date alone cannot
    // order them, so a reload must fall back to the id to keep the same
    // newest-first order every time.
    tenth.date = ninth.date;
    entries.push_back(std::move(ninth));
    entries.push_back(std::move(tenth));
    model.setEntries(std::move(entries));

    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0), ReceiveRequestHistoryModel::IdRole).toString(), QString{"10"});
    QCOMPARE(model.data(model.index(1), ReceiveRequestHistoryModel::IdRole).toString(), QString{"9"});
}

void ReceiveRequestHistoryModelTests::setEntriesSyncsIncrementallyWithModelTester()
{
    ReceiveRequestHistoryModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy reset_spy{&model, &QAbstractItemModel::modelReset};
    QSignalSpy insert_spy{&model, &QAbstractItemModel::rowsInserted};
    QSignalSpy remove_spy{&model, &QAbstractItemModel::rowsRemoved};
    QSignalSpy layout_spy{&model, &QAbstractItemModel::layoutChanged};
    QSignalSpy changed_spy{&model, &QAbstractItemModel::dataChanged};
    QSignalSpy count_spy{&model, &ReceiveRequestHistoryModel::countChanged};

    // Every listener invoked during incremental signals must see consistent lookup indexes.
    int signal_checks = 0;
    const auto verify_indexes = [&] {
        for (int row = 0; row < model.rowCount(); ++row) {
            const QString id = model.data(model.index(row), ReceiveRequestHistoryModel::IdRole).toString();
            const QString addr = model.data(model.index(row), ReceiveRequestHistoryModel::AddressRole).toString();
            const auto entry = model.entryById(id);
            QVERIFY(entry.has_value());
            QCOMPARE(QString::fromStdString(entry->recipient.address), addr);
            const QVariantList matches = model.matchingEntriesForAddress(addr);
            bool found = false;
            for (const QVariant& item : matches) {
                if (item.toMap().value(QStringLiteral("requestId")).toString() == id) found = true;
            }
            QVERIFY(found);
        }
        ++signal_checks;
    };
    connect(&model, &QAbstractItemModel::rowsInserted, &model, verify_indexes);
    connect(&model, &QAbstractItemModel::rowsRemoved, &model, verify_indexes);
    connect(&model, &QAbstractItemModel::layoutChanged, &model, verify_indexes);
    connect(&model, &QAbstractItemModel::dataChanged, &model, verify_indexes);

    // Empty -> empty emits nothing.
    model.setEntries({});
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(insert_spy.count(), 0);
    QCOMPARE(remove_spy.count(), 0);
    QCOMPARE(count_spy.count(), 0);

    // Empty -> populated inserts incrementally without reset.
    const std::string addr1 = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    const std::string addr2 = "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq";
    const std::string addr3 = "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4";
    model.setEntries({
        MakeEntry(1, addr1, 1000, "one"),
        MakeEntry(2, addr2, 2000, "two"),
        MakeEntry(3, addr3, 3000, "three"),
    });
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(count_spy.count(), 1);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.data(model.index(0), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("3"));
    QCOMPARE(model.data(model.index(1), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("2"));
    QCOMPARE(model.data(model.index(2), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("1"));

    // Identical reload emits no signals.
    insert_spy.clear();
    remove_spy.clear();
    layout_spy.clear();
    changed_spy.clear();
    count_spy.clear();
    model.setEntries({
        MakeEntry(1, addr1, 1000, "one"),
        MakeEntry(2, addr2, 2000, "two"),
        MakeEntry(3, addr3, 3000, "three"),
    });
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(insert_spy.count(), 0);
    QCOMPARE(remove_spy.count(), 0);
    QCOMPARE(layout_spy.count(), 0);
    QCOMPARE(changed_spy.count(), 0);
    QCOMPARE(count_spy.count(), 0);

    // Update address and payment_received on an existing entry: lookup indexes must be fresh inside dataChanged.
    auto updated2 = MakeEntry(2, addr3, 2500, "two-updated");
    updated2.payment_received = true;
    model.setEntries({
        MakeEntry(1, addr1, 1000, "one"),
        updated2,
        MakeEntry(3, addr3, 3000, "three"),
    });
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(changed_spy.count(), 1);
    QCOMPARE(count_spy.count(), 0);
    QCOMPARE(model.matchingEntriesForAddress(QString::fromStdString(addr2)).size(), 0);
    QCOMPARE(model.matchingEntriesForAddress(QString::fromStdString(addr3)).size(), 2);
    QVERIFY(model.data(model.index(1), ReceiveRequestHistoryModel::UriRole).toString().isEmpty());

    // Remove row 3, insert row 4, reorder row 1 ahead of row 2: persistent index for row 2 must track id "2".
    const QPersistentModelIndex idx_two = model.index(1);
    auto reordered1 = MakeEntry(1, addr1, 1000, "one");
    reordered1.date = QDateTime::fromSecsSinceEpoch(1'700'000'100);
    auto inserted4 = MakeEntry(4, addr2, 4000, "four");
    inserted4.date = QDateTime::fromSecsSinceEpoch(1'700'000'200);
    // Include a duplicate id 2 with an older date; newest entry must win.
    auto dup2_older = MakeEntry(2, addr1, 999, "stale-dup");
    dup2_older.date = QDateTime::fromSecsSinceEpoch(1'600'000'000);
    insert_spy.clear();
    remove_spy.clear();
    layout_spy.clear();
    changed_spy.clear();
    count_spy.clear();
    model.setEntries({updated2, dup2_older, reordered1, inserted4});
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(remove_spy.count(), 1);
    QCOMPARE(layout_spy.count(), 1);
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(count_spy.count(), 0);
    QCOMPARE(model.rowCount(), 3);
    QVERIFY(idx_two.isValid());
    QCOMPARE(idx_two.data(ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("2"));
    QCOMPARE(idx_two.data(ReceiveRequestHistoryModel::LabelRole).toString(), QStringLiteral("two-updated"));
    QCOMPARE(idx_two.row(), 2);
    QCOMPARE(model.data(model.index(0), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("4"));
    QCOMPARE(model.data(model.index(1), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("1"));
    QCOMPARE(model.data(model.index(2), ReceiveRequestHistoryModel::IdRole).toString(), QStringLiteral("2"));

    // Clear emits rowsRemoved and countChanged without reset.
    remove_spy.clear();
    count_spy.clear();
    model.setEntries({});
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(remove_spy.count(), 1);
    QCOMPARE(count_spy.count(), 1);
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(signal_checks >= 5);
}

void ReceiveRequestHistoryModelTests::setEntriesBatchesIndexRebuildsOnFragmentedUpdate()
{
    ReceiveRequestHistoryModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy insert_spy{&model, &QAbstractItemModel::rowsInserted};
    QSignalSpy remove_spy{&model, &QAbstractItemModel::rowsRemoved};
    QSignalSpy layout_spy{&model, &QAbstractItemModel::layoutChanged};
    QSignalSpy changed_spy{&model, &QAbstractItemModel::dataChanged};
    QSignalSpy entries_changed_spy{&model, &ReceiveRequestHistoryModel::entriesChanged};

    const std::string addr1 = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    const std::string addr2 = "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq";
    const std::string addr3 = "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4";

    model.setEntries({
        MakeEntry(1, addr1, 1000, "r1"),
        MakeEntry(2, addr2, 2000, "r2"),
        MakeEntry(3, addr3, 3000, "r3"),
        MakeEntry(4, addr1, 4000, "r4"),
        MakeEntry(5, addr2, 5000, "r5"),
        MakeEntry(6, addr3, 6000, "r6"),
    });
    QCOMPARE(model.rowCount(), 6);

    // Phase 1: no synchronous observer queries lookup indexes during SyncRows.
    // Even with scattered removals (2, 5), reorder, scattered inserts (7, 8),
    // and scattered updates (1, 4), the index must rebuild exactly once.
    auto r1 = MakeEntry(1, addr2, 1111, "r1-upd");
    r1.date = QDateTime::fromSecsSinceEpoch(1'700'000'500);
    auto r3 = MakeEntry(3, addr3, 3000, "r3");
    r3.date = QDateTime::fromSecsSinceEpoch(1'700'000'300);
    auto r4 = MakeEntry(4, addr1, 4444, "r4-upd");
    r4.date = QDateTime::fromSecsSinceEpoch(1'700'000'100);
    auto r6 = MakeEntry(6, addr3, 6000, "r6");
    r6.date = QDateTime::fromSecsSinceEpoch(1'700'000'200);
    auto r7 = MakeEntry(7, addr2, 7000, "r7-new");
    r7.date = QDateTime::fromSecsSinceEpoch(1'700'000'600);
    auto r8 = MakeEntry(8, addr1, 8000, "r8-new");
    r8.date = QDateTime::fromSecsSinceEpoch(1'700'000'250);

    insert_spy.clear();
    remove_spy.clear();
    layout_spy.clear();
    changed_spy.clear();
    entries_changed_spy.clear();
    const size_t rebuilds_before = model.m_index_rebuild_count;
    model.setEntries({r1, r3, r4, r6, r7, r8});

    QVERIFY(remove_spy.count() >= 2);
    QCOMPARE(layout_spy.count(), 1);
    QVERIFY(insert_spy.count() >= 2);
    QVERIFY(changed_spy.count() >= 1);
    QCOMPARE(entries_changed_spy.count(), 1);
    QCOMPARE(model.m_index_rebuild_count - rebuilds_before, size_t{1});
    QCOMPARE(model.entryById(QStringLiteral("1"))->recipient.label, std::string{"r1-upd"});
    QCOMPARE(model.entryById(QStringLiteral("4"))->recipient.label, std::string{"r4-upd"});
    QVERIFY(!model.entryById(QStringLiteral("2")).has_value());
    QVERIFY(!model.entryById(QStringLiteral("5")).has_value());

    // Identical reload emits no entriesChanged.
    entries_changed_spy.clear();
    model.setEntries({r1, r3, r4, r6, r7, r8});
    QCOMPARE(entries_changed_spy.count(), 0);

    // Phase 2: attach a synchronous observer that queries indexes inside every
    // signal; lazy rebuild must still return exact lookups on each callback.
    int observer_calls = 0;
    const auto verify_live = [&] {
        for (int row = 0; row < model.rowCount(); ++row) {
            const QString id = model.data(model.index(row), ReceiveRequestHistoryModel::IdRole).toString();
            const QString addr = model.data(model.index(row), ReceiveRequestHistoryModel::AddressRole).toString();
            const auto hit = model.entryById(id);
            QVERIFY(hit.has_value());
            QCOMPARE(QString::fromStdString(hit->recipient.address), addr);
        }
        ++observer_calls;
    };
    connect(&model, &QAbstractItemModel::rowsInserted, &model, verify_live);
    connect(&model, &QAbstractItemModel::rowsRemoved, &model, verify_live);
    connect(&model, &QAbstractItemModel::layoutChanged, &model, verify_live);
    connect(&model, &QAbstractItemModel::dataChanged, &model, verify_live);

    auto r9 = MakeEntry(9, addr1, 9000, "r9-new");
    r9.date = QDateTime::fromSecsSinceEpoch(1'700'000'700);
    auto r10 = MakeEntry(10, addr3, 10000, "r10-new");
    r10.date = QDateTime::fromSecsSinceEpoch(1'700'000'150);
    r1.recipient.address = addr3;
    entries_changed_spy.clear();
    model.setEntries({r1, r4, r7, r9, r10});
    QCOMPARE(entries_changed_spy.count(), 1);
    QVERIFY(observer_calls >= 3);
    QCOMPARE(model.matchingEntriesForAddress(QString::fromStdString(addr3)).size(), 2);

    // Single-row mutations also emit entriesChanged once each.
    entries_changed_spy.clear();
    model.prependOrReplace(MakeEntry(11, addr2, 11000, "r11-new"));
    QCOMPARE(entries_changed_spy.count(), 1);
    entries_changed_spy.clear();
    model.prependOrReplace(MakeEntry(11, addr2, 11500, "r11-upd"));
    QCOMPARE(entries_changed_spy.count(), 1);
    entries_changed_spy.clear();
    QVERIFY(model.removeByRequestId(QStringLiteral("11")));
    QCOMPARE(entries_changed_spy.count(), 1);
    entries_changed_spy.clear();
    QVERIFY(!model.removeByRequestId(QStringLiteral("9999")));
    QCOMPARE(entries_changed_spy.count(), 0);
}

void ReceiveRequestHistoryModelTests::prependInsertsNewRow()
{
    ReceiveRequestHistoryModel model;
    model.setEntries({MakeEntry(1, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000)});
    model.prependOrReplace(MakeEntry(2, "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", 2000));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0), ReceiveRequestHistoryModel::IdRole).toString(), QString{"2"});

    model.prependOrReplace(MakeEntry(2, "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", 3000));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0), ReceiveRequestHistoryModel::AmountSatRole).toLongLong(), qlonglong{3000});
}

void ReceiveRequestHistoryModelTests::removeByRequestIdRemovesRow()
{
    ReceiveRequestHistoryModel model;
    model.setEntries({MakeEntry(1, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000),
                      MakeEntry(2, "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", 2000)});
    QVERIFY(model.removeByRequestId("1"));
    QCOMPARE(model.rowCount(), 1);
    QVERIFY(!model.removeByRequestId("999"));
    QCOMPARE(model.rowCount(), 1);
}

void ReceiveRequestHistoryModelTests::entryByIdLookup()
{
    ReceiveRequestHistoryModel model;
    model.setEntries({MakeEntry(42, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000, "lbl", "msg", "self")});
    const auto hit = model.entryById("42");
    QVERIFY(hit.has_value());
    QCOMPARE(hit->recipient.label, std::string{"lbl"});
    QVERIFY(!model.entryById("nope").has_value());
}

void ReceiveRequestHistoryModelTests::matchingEntriesForAddressReturnsAllMatches()
{
    const std::string target{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"};
    ReceiveRequestHistoryModel model;
    model.setEntries({
        MakeEntry(1, target, 1000, "older"),
        MakeEntry(2, "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", 2000, "other"),
        MakeEntry(3, target, 3000, "newer", "memo", "self"),
    });

    const QVariantList matches = model.matchingEntriesForAddress(QString::fromStdString(target));
    QCOMPARE(matches.size(), 2);

    const QVariantMap first{matches.at(0).toMap()};
    QCOMPARE(first.value(QStringLiteral("requestId")).toString(), QStringLiteral("3"));
    QCOMPARE(first.value(QStringLiteral("label")).toString(), QStringLiteral("newer"));
    QCOMPARE(first.value(QStringLiteral("message")).toString(), QStringLiteral("memo"));
    QCOMPARE(first.value(QStringLiteral("noteSelf")).toString(), QStringLiteral("self"));
    QCOMPARE(first.value(QStringLiteral("amountSat")).toLongLong(), qlonglong{3000});
    QCOMPARE(first.value(QStringLiteral("amountDisplay")).toString(), QStringLiteral("0.00003000"));
    QCOMPARE(first.value(QStringLiteral("address")).toString(), QString::fromStdString(target));

    const QVariantMap second{matches.at(1).toMap()};
    QCOMPARE(second.value(QStringLiteral("requestId")).toString(), QStringLiteral("1"));
    QCOMPARE(second.value(QStringLiteral("label")).toString(), QStringLiteral("older"));
    QVERIFY(model.matchingEntriesForAddress(QStringLiteral("not-this-address")).isEmpty());
}

void ReceiveRequestHistoryModelTests::maxIdReturnsHighest()
{
    ReceiveRequestHistoryModel model;
    QCOMPARE(model.maxId(), int64_t{0});

    model.setEntries({MakeEntry(5, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000),
                      MakeEntry(12, "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq", 2000),
                      MakeEntry(3, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 500)});
    QCOMPARE(model.maxId(), int64_t{12});

    model.prependOrReplace(MakeEntry(20, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 100));
    QCOMPARE(model.maxId(), int64_t{20});
}

void ReceiveRequestHistoryModelTests::deserializeTruncatedBlob()
{
    const auto good = MakeEntry(1, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", 1000);
    const std::string good_blob = ReceiveRequestHistoryModel::SerializeEntry(good);
    const std::string truncated = good_blob.substr(0, good_blob.size() / 2);
    const auto entries = ReceiveRequestHistoryModel::DeserializeEntries({truncated, good_blob});
    QCOMPARE(entries.size(), std::size_t{1});
    QCOMPARE(entries[0].id, int64_t{1});
}

void ReceiveRequestHistoryModelTests::formatAmountBtcEdgeCases()
{
    QCOMPARE(ReceiveRequestHistoryModel::FormatAmountBtc(0), QString{});
    QCOMPARE(ReceiveRequestHistoryModel::FormatAmountBtc(-100), QString{});
    QVERIFY(!ReceiveRequestHistoryModel::FormatAmountBtc(2100000000000000).isEmpty());
    QCOMPARE(ReceiveRequestHistoryModel::FormatAmountBtc(1), QStringLiteral("0.00000001"));
    QCOMPARE(ReceiveRequestHistoryModel::FormatAmountBtc(100000000), QStringLiteral("1.00000000"));
}

void ReceiveRequestHistoryModelTests::deserializeQtWidgetsRecipientBlob()
{
    QtWidgetsRecentRequestEntry entry;
    entry.id = 5;
    entry.date = QDateTime::fromSecsSinceEpoch(1'700'000'005);
    entry.recipient.address = "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2";
    entry.recipient.amount = 25000;
    entry.recipient.label = "v1label";
    entry.recipient.message = "v1msg";

    DataStream ss{};
    ss << entry;
    const std::string blob = ss.str();

    const auto entries = ReceiveRequestHistoryModel::DeserializeEntries({blob});
    QCOMPARE(entries.size(), std::size_t{1});
    QCOMPARE(entries[0].id, int64_t{5});
    QCOMPARE(entries[0].recipient.address, std::string{"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"});
    QCOMPARE(entries[0].recipient.amount, CAmount{25000});
    QCOMPARE(entries[0].recipient.label, std::string{"v1label"});
    QCOMPARE(entries[0].recipient.message, std::string{"v1msg"});
    QCOMPARE(entries[0].recipient.noteSelf, std::string{});
    QCOMPARE(entries[0].date.toSecsSinceEpoch(), qint64{1'700'000'005});
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(ReceiveRequestHistoryModelTests)
#else
QTEST_MAIN(ReceiveRequestHistoryModelTests)
#endif
#include "test_receiverequesthistorymodel.moc"
