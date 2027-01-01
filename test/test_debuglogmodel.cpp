// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>
#include <qml/threadpool.h>

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <qml/models/debuglogmodel.h>
#include <test/mocks/fakeurlopener.h>
#include <test/mocks/manualexecutor.h>

#include <util/fs.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace {
QByteArray Record(const QByteArray& message)
{
    return QByteArray{"2026-06-19T10:00:00Z "} + message + '\n';
}

bool WriteBytes(const QString& path, const QByteArray& bytes,
                QIODevice::OpenMode mode = QIODevice::WriteOnly)
{
    QFile file(path);
    if (!file.open(mode)) return false;
    return file.write(bytes) == bytes.size();
}

QByteArray NumberedRecords(int first, int count)
{
    QByteArray bytes;
    for (int i = first; i < first + count; ++i) {
        bytes += Record("line " + QByteArray::number(i));
    }
    return bytes;
}

QByteArray OversizedLine(char fill)
{
    return QByteArray(DebugLogModel::kMaxLogLineBytes + 1, fill);
}

QString ContentAt(const DebugLogModel& model, int row)
{
    return model.data(model.index(row, 0), DebugLogModel::MessageRole).toString();
}
} // namespace

class DebugLogModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void inactiveModel_ignoresRefreshUntilActivated();
    void parsedRoles_extractStructuredLogLines();
    void initialLoad_isSingleBatchAndDetectsHasMore();
    void initialLoad_handlesBlankLinesAtBlockBoundaries();
    void initialLoad_discardsOversizedPartialAndResynchronizes();
    void initialLoad_skipsOversizedCompleteLine();
    void deltaAfterEmptyLoad_preservesHasMoreSentinel();
    void liveRefresh_appendsWithoutResetAndPrunesHead();
    void liveRefresh_canFullyDisplaceCacheWithoutReset();
    void liveRefresh_handlesDuplicateRecordsAndPartialWrites();
    void liveRefresh_discardsOversizedPartialUntilNewline();
    void liveRefresh_skipsOversizedCompleteLine();
    void loadMore_insertsOlderRowsAtTop();
    void refreshBurst_continuesFromCompletedCursor();
    void pendingFullRead_survivesRefreshBurst();
    void reactivation_recoversUndeliveredDelta();
    void stop_discardsQueuedRefresh();
    void filter_updatesIncrementallyAndWhileInactive();
    void rotation_fallsBackToFullSnapshot();
    void loadLimit_changesKeepRetainedCacheBounded();
    void openErrorEmptyByDefault();
    void openErrorPersistsAcrossSuccessfulRead();
    void clearOpenErrorClearsOnlyWhenSet();
    void openMissingFileIsLeftToTheReader();
    void deletedLogAfterReadReplacesExternalOpenErrorWithReadError();
    void logAvailableTracksReadFailures();
    void fileLoggingOff_readsNothingAndSaysWhy();
    void coalescedRefresh_runsSingleTrailingRead();
    void coalescedRefresh_preservesFullReloadPriority();
    void stopDuringMultiChunkRead_observesCancellationSkipsRemainingChunksAndDeliversNoResult();
    void destroyDuringMultiChunkRead_cancelsWorkerSkipsRemainingChunksAndDoesNotCrash();

private: // NOLINT(readability-redundant-access-specifiers)
    FakeUrlOpener m_url_opener;
};

void DebugLogModelTests::inactiveModel_ignoresRefreshUntilActivated()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, Record("line one")));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    QVERIFY(!model.active());

    model.refresh(/*full_load=*/true);
    QTest::qWait(50);
    QCOMPARE(model.rowCount(), 0);

    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 1);

    model.setActive(false);
    QVERIFY(WriteBytes(log_path, Record("line two"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh(/*full_load=*/true);
    QTest::qWait(50);
    QCOMPARE(model.rowCount(), 1);

    // Reactivation paints the retained row immediately, then catches up from
    // the saved byte offset without requiring another full tail read.
    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    model.setActive(true);
    QTRY_COMPARE(ContentAt(model, 1), QStringLiteral("line two"));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(reset_spy.count(), 0);
}

void DebugLogModelTests::parsedRoles_extractStructuredLogLines()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");

    QByteArray records;
    records += "2026-06-19T10:00:00.123456Z [net] Bound to 127.0.0.1\n";
    records += "2026-06-19T10:00:01Z [rpc:error] boom <bad>\n";
    records += "2026-06-19T10:00:02Z [mempool] Imported transactions\n";
    records += "2026-06-19T10:00:02Z [bench] benchmark completed\n";
    records += "2026-06-19T10:00:02Z [net:warning] peer is slow\n";
    records += "2026-06-19T10:00:03Z ERROR: legacy failure\n";
    records += "continuation without metadata\n";
    QVERIFY(WriteBytes(log_path, records));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 7);

    const QModelIndex network = model.index(0, 0);
    QCOMPARE(model.data(network, DebugLogModel::MessageRole).toString(), QStringLiteral("Bound to 127.0.0.1"));
    QCOMPARE(model.data(network, DebugLogModel::IsErrorRole).toBool(), false);
    QCOMPARE(model.data(network, DebugLogModel::IsWarningRole).toBool(), false);
    const QDateTime utc_time = QDateTime::fromString(
        QStringLiteral("2026-06-19T10:00:00Z"), Qt::ISODate);
    const QString expected_local_time = utc_time.toLocalTime().toString(
        QStringLiteral("HH:mm:ss"));
    QCOMPARE(model.data(network, DebugLogModel::TimestampRole).toString(), expected_local_time);

    const QModelIndex rpc_error = model.index(1, 0);
    QCOMPARE(model.data(rpc_error, DebugLogModel::MessageRole).toString(), QStringLiteral("boom <bad>"));
    QCOMPARE(model.data(rpc_error, DebugLogModel::IsErrorRole).toBool(), true);
    QCOMPARE(model.data(rpc_error, DebugLogModel::IsWarningRole).toBool(), false);

    const QModelIndex mempool = model.index(2, 0);
    QCOMPARE(model.data(mempool, DebugLogModel::MessageRole).toString(), QStringLiteral("Imported transactions"));
    QCOMPARE(model.data(mempool, DebugLogModel::IsErrorRole).toBool(), false);

    const QModelIndex bench = model.index(3, 0);
    QCOMPARE(model.data(bench, DebugLogModel::MessageRole).toString(), QStringLiteral("benchmark completed"));

    const QModelIndex warning = model.index(4, 0);
    QCOMPARE(model.data(warning, DebugLogModel::MessageRole).toString(), QStringLiteral("peer is slow"));
    QCOMPARE(model.data(warning, DebugLogModel::IsErrorRole).toBool(), false);
    QCOMPARE(model.data(warning, DebugLogModel::IsWarningRole).toBool(), true);

    const QModelIndex legacy_error = model.index(5, 0);
    QCOMPARE(model.data(legacy_error, DebugLogModel::MessageRole).toString(), QStringLiteral("legacy failure"));
    QCOMPARE(model.data(legacy_error, DebugLogModel::IsErrorRole).toBool(), true);
    QCOMPARE(model.data(legacy_error, DebugLogModel::IsWarningRole).toBool(), false);

    const QModelIndex continuation = model.index(6, 0);
    QCOMPARE(model.data(continuation, DebugLogModel::TimestampRole).toString(), QString{});

    model.setWarningsAndErrorsOnly(true);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("boom <bad>"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("peer is slow"));
    QCOMPARE(ContentAt(model, 2), QStringLiteral("legacy failure"));
}

void DebugLogModelTests::initialLoad_isSingleBatchAndDetectsHasMore()
{
    QTemporaryDir exact_dir;
    QVERIFY(exact_dir.isValid());
    const QString exact_path = exact_dir.filePath("debug.log");
    QVERIFY(WriteBytes(exact_path, NumberedRecords(0, 1000)));

    execution::ThreadPool test_pool;

    DebugLogModel exact_model(test_pool, fs::PathFromString(exact_path.toStdString()), m_url_opener);
    QSignalSpy exact_reset_spy(&exact_model, &QAbstractItemModel::modelReset);
    QSignalSpy exact_insert_spy(&exact_model, &QAbstractItemModel::rowsInserted);
    exact_model.setActive(true);
    QTRY_COMPARE(exact_model.rowCount(), 1000);
    QVERIFY(!exact_model.hasMoreLines());
    QCOMPARE(exact_reset_spy.count(), 1);
    QCOMPARE(exact_insert_spy.count(), 0);

    QTemporaryDir extra_dir;
    QVERIFY(extra_dir.isValid());
    const QString extra_path = extra_dir.filePath("debug.log");
    QVERIFY(WriteBytes(extra_path, NumberedRecords(0, 1001)));

    DebugLogModel extra_model(test_pool, fs::PathFromString(extra_path.toStdString()), m_url_opener);
    QSignalSpy reset_spy(&extra_model, &QAbstractItemModel::modelReset);
    extra_model.setActive(true);
    QTRY_COMPARE(extra_model.rowCount(), 1000);
    QTRY_VERIFY(extra_model.hasMoreLines());
    QCOMPARE(reset_spy.count(), 1);
    QCOMPARE(ContentAt(extra_model, 0), QStringLiteral("line 1"));
    QCOMPARE(ContentAt(extra_model, 999), QStringLiteral("line 1000"));
}

void DebugLogModelTests::initialLoad_handlesBlankLinesAtBlockBoundaries()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");

    QByteArray bytes;
    // More than one 64 KiB read block, with empty records around and across
    // block boundaries. Empty lines must neither hang parsing nor consume the
    // requested nonblank-line budget.
    for (int i = 0; i < 1400; ++i) {
        bytes += (i % 3 == 0) ? QByteArray{"\n"} : Record("payload " + QByteArray::number(i) + QByteArray(90, 'x'));
    }
    bytes += Record("very long " + QByteArray(70 * 1024, 'y'));
    QVERIFY(bytes.size() > 64 * 1024);
    QVERIFY(WriteBytes(log_path, bytes));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setLoadLimit(400);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 400);
    QVERIFY(model.hasMoreLines());
    QVERIFY(ContentAt(model, 399).startsWith(QStringLiteral("very long y")));
    QVERIFY(ContentAt(model, 399).size() > 64 * 1024);
}

void DebugLogModelTests::initialLoad_discardsOversizedPartialAndResynchronizes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path,
                       Record("older one") + Record("older two") + OversizedLine('x')));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("older one"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("older two"));

    // The newline completes the discarded physical line. Parsing resumes with
    // the first normal record after it instead of exposing a tail fragment.
    QVERIFY(WriteBytes(log_path, QByteArray{"\n"} + Record("after oversized"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 1), QStringLiteral("older two"));
    QCOMPARE(ContentAt(model, 2), QStringLiteral("after oversized"));
}

void DebugLogModelTests::initialLoad_skipsOversizedCompleteLine()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path,
                       Record("older") + OversizedLine('x') + '\n' + Record("newer")));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("older"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("newer"));
}

void DebugLogModelTests::deltaAfterEmptyLoad_preservesHasMoreSentinel()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, {}));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    model.setActive(true);
    QTRY_COMPARE(reset_spy.count(), 1);
    QCOMPARE(model.rowCount(), 0);

    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 1001),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 1000);
    QTRY_VERIFY(model.hasMoreLines());
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 1"));
    QCOMPARE(ContentAt(model, 999), QStringLiteral("line 1000"));
    QCOMPARE(reset_spy.count(), 1);

    model.loadMore();
    QTRY_COMPARE(model.rowCount(), 1001);
    QVERIFY(!model.hasMoreLines());
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 0"));
}

void DebugLogModelTests::liveRefresh_appendsWithoutResetAndPrunesHead()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 3)));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setLoadLimit(3);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 3);

    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy remove_spy(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy new_lines_spy(&model, &DebugLogModel::newLinesAdded);

    QVERIFY(WriteBytes(log_path, NumberedRecords(3, 2),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();

    QTRY_COMPARE(ContentAt(model, 2), QStringLiteral("line 4"));
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 2"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("line 3"));
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(insert_spy.at(0).at(1).toInt(), 1);
    QCOMPARE(insert_spy.at(0).at(2).toInt(), 2);
    QCOMPARE(remove_spy.count(), 1);
    QCOMPARE(remove_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(remove_spy.at(0).at(2).toInt(), 1);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(new_lines_spy.count(), 1);
    QCOMPARE(new_lines_spy.at(0).at(0).toInt(), 2);
    QVERIFY(model.hasMoreLines());

    model.refresh();
    QTest::qWait(50);
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(reset_spy.count(), 0);
}

void DebugLogModelTests::liveRefresh_canFullyDisplaceCacheWithoutReset()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 3)));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setLoadLimit(3);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 3);

    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy remove_spy(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QVERIFY(WriteBytes(log_path, NumberedRecords(3, 4),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();

    QTRY_COMPARE(ContentAt(model, 2), QStringLiteral("line 6"));
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 4"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("line 5"));
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(insert_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(insert_spy.at(0).at(2).toInt(), 2);
    QCOMPARE(remove_spy.count(), 1);
    QCOMPARE(remove_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(remove_spy.at(0).at(2).toInt(), 2);
    QCOMPARE(reset_spy.count(), 0);
    QVERIFY(model.hasMoreLines());
}

void DebugLogModelTests::liveRefresh_handlesDuplicateRecordsAndPartialWrites()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    const QByteArray duplicate = Record("identical");
    QVERIFY(WriteBytes(log_path, duplicate + duplicate));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);

    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QVERIFY(WriteBytes(log_path, duplicate, QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 3);
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(reset_spy.count(), 0);

    // The incomplete record is retained off-model until its newline arrives.
    QSignalSpy refresh_spy(&model, &DebugLogModel::refreshFinished);
    QVERIFY(WriteBytes(log_path, QByteArray{"2026-06-19T10:00:00Z split"},
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(refresh_spy.count(), 1, 5'000);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(insert_spy.count(), 1);

    QVERIFY(WriteBytes(log_path, QByteArray{" record\n"},
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 4);
    QCOMPARE(ContentAt(model, 3), QStringLiteral("split record"));
    QCOMPARE(insert_spy.count(), 2);
    QCOMPARE(reset_spy.count(), 0);
}

void DebugLogModelTests::liveRefresh_discardsOversizedPartialUntilNewline()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, Record("baseline")));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 1);

    QSignalSpy refresh_spy(&model, &DebugLogModel::refreshFinished);
    QVERIFY(WriteBytes(log_path,
                       QByteArray(DebugLogModel::kMaxLogLineBytes - 16, 'x'),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(refresh_spy.count(), 1, 5'000);
    QCOMPARE(model.rowCount(), 1);

    // Cross the limit in a later watcher read, then verify further fragments
    // remain discarded until the record boundary arrives.
    QVERIFY(WriteBytes(log_path, QByteArray(32, 'y'),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(refresh_spy.count(), 2, 5'000);
    QVERIFY(WriteBytes(log_path, QByteArray{"ignored tail"},
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(refresh_spy.count(), 3, 5'000);
    QCOMPARE(model.rowCount(), 1);

    QVERIFY(WriteBytes(log_path, QByteArray{"\n"} + Record("after oversized"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("baseline"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("after oversized"));
}

void DebugLogModelTests::liveRefresh_skipsOversizedCompleteLine()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, Record("baseline")));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 1);

    QVERIFY(WriteBytes(log_path,
                       Record("before oversized") + OversizedLine('x') + '\n'
                           + Record("after oversized"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("baseline"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("before oversized"));
    QCOMPARE(ContentAt(model, 2), QStringLiteral("after oversized"));
}

void DebugLogModelTests::loadMore_insertsOlderRowsAtTop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 1200)));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 1000);
    QVERIFY(model.hasMoreLines());

    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    model.loadMore();

    QTRY_COMPARE(model.rowCount(), 1200);
    QCOMPARE(model.loadLimit(), 2000);
    QVERIFY(!model.hasMoreLines());
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 0"));
    QCOMPARE(ContentAt(model, 199), QStringLiteral("line 199"));
    QCOMPARE(ContentAt(model, 200), QStringLiteral("line 200"));
    QCOMPARE(ContentAt(model, 1199), QStringLiteral("line 1199"));
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(insert_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(insert_spy.at(0).at(2).toInt(), 199);
    QCOMPARE(reset_spy.count(), 0);
}

void DebugLogModelTests::refreshBurst_continuesFromCompletedCursor()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, Record("one") + "partial"));

    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(path.toStdString()), m_url_opener);
    QSignalSpy finished(&model, &DebugLogModel::refreshFinished);
    QSignalSpy appended(&model, &DebugLogModel::newLinesAdded);
    model.setActive(true);
    QVERIFY(executor.step());
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(WriteBytes(path, " line\n" + Record("three"), QIODevice::WriteOnly | QIODevice::Append));
    for (int i = 0; i < 10; ++i) model.refresh();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(finished.count(), 0);

    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 1), QStringLiteral("partial line"));
    QCOMPARE(ContentAt(model, 2), QStringLiteral("three"));
    QCOMPARE(appended.count(), 1);
    QCOMPARE(appended.first().first().toInt(), 2);
    QCOMPARE(finished.count(), 1);
    QVERIFY(!executor.step());
}

void DebugLogModelTests::pendingFullRead_survivesRefreshBurst()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, NumberedRecords(0, 2500)));

    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(path.toStdString()), m_url_opener);
    model.setActive(true);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 1000);

    model.loadMore();
    model.loadMore();
    model.refresh(); // This ordinary refresh must retain the wider request.
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 2000);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.loadLimit(), 3000);
    QCOMPARE(model.rowCount(), 2500);
    QVERIFY(!model.hasMoreLines());
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 0"));
    QCOMPARE(ContentAt(model, 2499), QStringLiteral("line 2499"));
    QVERIFY(!executor.step());
}

void DebugLogModelTests::reactivation_recoversUndeliveredDelta()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, NumberedRecords(0, 1200)));

    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(path.toStdString()), m_url_opener);
    model.setActive(true);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 1000);

    QVERIFY(WriteBytes(path, Record("late"), QIODevice::WriteOnly | QIODevice::Append));
    model.refresh();
    QVERIFY(executor.step()); // Reader advanced, but the model has not received the delta.
    model.setActive(false);
    model.setActive(true);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(ContentAt(model, 999), QStringLiteral("line 1199"));
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(ContentAt(model, 999), QStringLiteral("late"));

    model.loadMore();
    model.setActive(false);
    model.setActive(true);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model.rowCount(), 1201);
    QCOMPARE(model.loadLimit(), 2000);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 0"));
}

void DebugLogModelTests::stop_discardsQueuedRefresh()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, Record("one")));
    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(path.toStdString()), m_url_opener);
    QSignalSpy finished(&model, &DebugLogModel::refreshFinished);
    model.setActive(true);
    model.refresh();
    model.stop();
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(finished.count(), 0);
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(!executor.step());
}

void DebugLogModelTests::filter_updatesIncrementallyAndWhileInactive()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, Record("keep old") + Record("drop old")));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);
    model.setFilter(QStringLiteral("keep"));
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("keep old"));

    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QVERIFY(WriteBytes(log_path, Record("keep new") + Record("drop new"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("keep old"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("keep new"));
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(reset_spy.count(), 0);

    model.setActive(false);
    model.setFilter(QStringLiteral("drop"));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("drop old"));
    QVERIFY(WriteBytes(log_path, Record("drop while inactive"),
                       QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QTest::qWait(50);
    QCOMPARE(model.rowCount(), 2);

    QSignalSpy reactivate_reset_spy(&model, &QAbstractItemModel::modelReset);
    model.setActive(true);
    QTRY_COMPARE(ContentAt(model, 2), QStringLiteral("drop while inactive"));
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(reactivate_reset_spy.count(), 0);
}

void DebugLogModelTests::rotation_fallsBackToFullSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 5)));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 5);

    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QVERIFY(WriteBytes(log_path, Record("rotated one") + Record("rotated two")));
    model.refresh();
    QTRY_COMPARE(model.rowCount(), 2);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("rotated one"));
    QCOMPARE(ContentAt(model, 1), QStringLiteral("rotated two"));
    QCOMPARE(reset_spy.count(), 1);
}

void DebugLogModelTests::loadLimit_changesKeepRetainedCacheBounded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, NumberedRecords(0, 5)));

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setLoadLimit(5);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 5);
    model.setActive(false);

    model.setLoadLimit(2);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(model.hasMoreLines());

    // Raising the cap while inactive forces a wider bounded tail read on the
    // next activation; older rows are prepended at the top.
    QSignalSpy insert_spy(&model, &QAbstractItemModel::rowsInserted);
    model.setLoadLimit(4);
    QCOMPARE(model.rowCount(), 2);
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 4);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 1"));
    QCOMPARE(ContentAt(model, 3), QStringLiteral("line 4"));
    QCOMPARE(insert_spy.count(), 1);
    QCOMPARE(insert_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(insert_spy.at(0).at(2).toInt(), 1);
}

void DebugLogModelTests::openErrorEmptyByDefault()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const fs::path log_path = fs::PathFromString(temp_dir.filePath("debug.log").toStdString());

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, log_path, m_url_opener);
    QVERIFY(model.openError().isEmpty());
}

// The action error (this click failed) and the state error (the log itself
// cannot be read) have different lifetimes, so they cannot share a field: the
// background reader clears its own error on every successful read, which would
// wipe the click failure on the next auto-refresh tick.
void DebugLogModelTests::openErrorPersistsAcrossSuccessfulRead()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path = temp_dir.filePath("debug.log");
    const fs::path log_path = fs::PathFromString(path.toStdString());
    QVERIFY(WriteBytes(path, NumberedRecords(0, 2)));

    // The log exists and is readable; only the hand-off to another application
    // fails, which is the one thing openLogFile() still reports itself.
    execution::ThreadPool test_pool;
    FakeUrlOpener url_opener{/*open_result=*/false};
    DebugLogModel model(test_pool, log_path, url_opener);
    // openLogFile() waits for at least one background read before handing out
    // the path without GUI-thread filesystem checks.
    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);
    QVERIFY(!model.openLogFile());
    QCOMPARE(url_opener.openedUrls().size(), 1);
    QCOMPARE(url_opener.lastOpenedUrl().toLocalFile(), path);
    const QString action_error = model.openError();
    QVERIFY(!action_error.isEmpty());

    // Wait for a subsequent background read to succeed (triggered by open failure).
    QSignalSpy refresh_spy(&model, &DebugLogModel::refreshFinished);
    model.refresh(/*full_load=*/true);
    QTRY_VERIFY(refresh_spy.count() >= 1);
    QCOMPARE(model.rowCount(), 2);

    // The read succeeded, but the click failure must still be reported.
    QCOMPARE(model.openError(), action_error);
}

// clearOpenError() drops the action error (the page calls it when re-entered so
// a stale click failure does not survive navigation) and is a no-op when
// nothing is pending.
void DebugLogModelTests::clearOpenErrorClearsOnlyWhenSet()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path = temp_dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, NumberedRecords(0, 1)));

    execution::ThreadPool test_pool;
    FakeUrlOpener url_opener{/*open_result=*/false};
    DebugLogModel model(test_pool, fs::PathFromString(path.toStdString()), url_opener);
    QSignalSpy error_spy(&model, &DebugLogModel::openErrorChanged);

    // No pending error: no change, no signal.
    model.clearOpenError();
    QCOMPARE(error_spy.count(), 0);

    // Starts optimistic so controls do not flash disabled, yet canOpenLogFile()
    // stays false and openLogFile() skips before the first background read completes.
    QSignalSpy can_open_spy(&model, &DebugLogModel::canOpenLogFileChanged);
    QVERIFY(model.logAvailable());
    QVERIFY(!model.canOpenLogFile());
    QVERIFY(!model.openLogFile());
    QCOMPARE(url_opener.openedUrls().size(), 0);

    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 1);
    QVERIFY(model.canOpenLogFile());
    QCOMPARE(can_open_spy.count(), 1);

    QVERIFY(!model.openLogFile());
    QCOMPARE(url_opener.openedUrls().size(), 1);
    QVERIFY(!model.openError().isEmpty());
    QCOMPARE(error_spy.count(), 1);

    model.clearOpenError();
    QVERIFY(model.openError().isEmpty());
    QCOMPARE(error_spy.count(), 2);
}

// A missing log is a state of the log, not the outcome of one click, so
// openLogFile() must not record it as an action error: doing so would let the
// page clear it on re-entry while the file is still missing. The reader owns
// that message and keeps it for as long as the condition holds.
void DebugLogModelTests::openMissingFileIsLeftToTheReader()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const fs::path missing = fs::PathFromString(temp_dir.filePath("does-not-exist.log").toStdString());

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, missing, m_url_opener);
    QSignalSpy error_spy(&model, &DebugLogModel::openErrorChanged);

    QVERIFY(!model.openLogFile());
    QVERIFY(model.openError().isEmpty());
    QCOMPARE(error_spy.count(), 0);

    // The reader reports it instead, and clearing on page entry does not drop
    // it, because the log is still missing.
    model.setActive(true);
    QTRY_VERIFY(!model.openError().isEmpty());
    model.clearOpenError();
    QVERIFY(!model.openError().isEmpty());
}

// If the log disappears after a successful read and openLogFile() fails, the
// follow-up background read must replace the transient external-open error
// ("no application associated") with the reader's missing-file error.
void DebugLogModelTests::deletedLogAfterReadReplacesExternalOpenErrorWithReadError()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path = temp_dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, NumberedRecords(0, 2)));

    execution::ThreadPool test_pool;
    FakeUrlOpener url_opener{/*open_result=*/false};
    DebugLogModel model(test_pool, fs::PathFromString(path.toStdString()), url_opener);

    model.setActive(true);
    QTRY_COMPARE(model.rowCount(), 2);
    QVERIFY(model.logAvailable());

    QVERIFY(QFile::remove(path));
    QVERIFY(!model.openLogFile());
    QTRY_VERIFY(!model.logAvailable());
    QVERIFY(!model.canOpenLogFile());
    QVERIFY(!model.openError().isEmpty());
    QVERIFY(!model.openError().contains(QStringLiteral("No application is associated")));

    // Owned by the reader now, so clearOpenError() does not drop it.
    model.clearOpenError();
    QVERIFY(!model.openError().isEmpty());
}

// logAvailable drives the controls that only make sense against readable log
// content, so it has to follow the reader in both directions.
void DebugLogModelTests::logAvailableTracksReadFailures()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path = temp_dir.filePath("debug.log");
    const fs::path log_path = fs::PathFromString(path.toStdString());

    execution::ThreadPool test_pool;

    DebugLogModel model(test_pool, log_path, m_url_opener);
    QSignalSpy available_spy(&model, &DebugLogModel::logAvailableChanged);

    // Starts optimistic so the page does not flash a disabled state.
    QVERIFY(model.logAvailable());

    model.setActive(true);
    QTRY_VERIFY(!model.logAvailable());
    QCOMPARE(available_spy.count(), 1);
    QVERIFY(!model.openError().isEmpty());

    // The log appears and a refresh picks it up.
    QVERIFY(WriteBytes(path, NumberedRecords(0, 2)));
    model.refresh(true);
    QTRY_VERIFY(model.logAvailable());
    QCOMPARE(available_spy.count(), 2);
    QVERIFY(model.openError().isEmpty());
}

// With -nodebuglogfile the node writes no log, so a file at the path is left
// over from an earlier run: the model must not show it or hand it out, and it
// says why the log is unavailable instead of reporting a missing file.
void DebugLogModelTests::fileLoggingOff_readsNothingAndSaysWhy()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path = temp_dir.filePath("debug.log");
    QVERIFY(WriteBytes(path, NumberedRecords(0, 3)));

    execution::ThreadPool test_pool;
    FakeUrlOpener url_opener;
    DebugLogModel model(test_pool, fs::PathFromString(path.toStdString()), url_opener, /*log_to_file=*/false);

    QVERIFY(!model.logAvailable());
    QCOMPARE(model.openError(), QStringLiteral("Writing the debug log to a file is turned off."));

    model.setActive(true);
    model.refresh(/*full_load=*/true);
    QTest::qWait(100);
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(!model.logAvailable());

    QVERIFY(!model.openLogFile());
    QVERIFY(url_opener.openedUrls().isEmpty());
    QCOMPARE(model.openError(), QStringLiteral("Writing the debug log to a file is turned off."));
}

void DebugLogModelTests::coalescedRefresh_runsSingleTrailingRead()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");
    QVERIFY(WriteBytes(log_path, Record("line 0")));

    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QCOMPARE(executor.pending(), size_t{1});
    QVERIFY(executor.step());
    QCoreApplication::processEvents();
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(executor.pending(), size_t{0});

    QSignalSpy refresh_spy(&model, &DebugLogModel::refreshFinished);

    // Start one refresh and issue a burst of additional refreshes while it is in flight.
    QVERIFY(WriteBytes(log_path, Record("line 1"), QIODevice::Append | QIODevice::WriteOnly));
    model.refresh();
    QCOMPARE(executor.pending(), size_t{1});

    model.refresh();
    model.refresh();
    model.refresh();
    QCOMPARE(executor.pending(), size_t{1});

    // Complete the first read before appending the final line so the trailing
    // read must actually run to pick it up.
    QVERIFY(executor.step());
    QVERIFY(WriteBytes(log_path, Record("line 2"), QIODevice::Append | QIODevice::WriteOnly));
    QCoreApplication::processEvents();

    // Burst folded into a single trailing read, and refreshFinished waits for it.
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(refresh_spy.count(), 0);
    QCOMPARE(executor.pending(), size_t{1});

    QVERIFY(executor.step());
    QCoreApplication::processEvents();
    QCOMPARE(executor.pending(), size_t{0});
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(ContentAt(model, 2), QStringLiteral("line 2"));
    QCOMPARE(refresh_spy.count(), 1);
}

void DebugLogModelTests::coalescedRefresh_preservesFullReloadPriority()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");

    // Exceed the 256-byte file anchor so editing the first record in place
    // leaves both file size and tail anchor unchanged (invisible to a delta).
    QByteArray initial;
    for (int i = 0; i < 20; ++i) {
        const QByteArray num = QByteArray::number(i).rightJustified(2, '0');
        initial += Record("line " + num + " padding");
    }
    QVERIFY(initial.size() > 512);
    QVERIFY(WriteBytes(log_path, initial));

    ManualExecutor executor;
    DebugLogModel model(executor, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setActive(true);
    QVERIFY(executor.step());
    QCoreApplication::processEvents();
    QCOMPARE(model.rowCount(), 20);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("line 00 padding"));

    // Start an incremental read, then request a full reload followed by incremental
    // refreshes while it is in flight.
    model.refresh(/*full_load=*/false);
    QCOMPARE(executor.pending(), size_t{1});
    model.refresh(/*full_load=*/true);
    model.refresh(/*full_load=*/false);
    model.refresh(/*full_load=*/false);
    QCOMPARE(executor.pending(), size_t{1});

    QVERIFY(executor.step());

    // Rewrite line 00 in place with identical byte length and untouched tail anchor.
    QByteArray rewritten = initial;
    const QByteArray from{"line 00 padding"};
    const QByteArray to{"EDIT 00 padding"};
    QCOMPARE(from.size(), to.size());
    const qsizetype pos = rewritten.indexOf(from);
    QVERIFY(pos >= 0);
    rewritten.replace(pos, from.size(), to);
    QCOMPARE(rewritten.size(), initial.size());
    QVERIFY(WriteBytes(log_path, rewritten));

    QCoreApplication::processEvents();
    QCOMPARE(executor.pending(), size_t{1});

    // Trailing read must run as full_load=true and pick up the in-place edit.
    QVERIFY(executor.step());
    QCoreApplication::processEvents();
    QCOMPARE(executor.pending(), size_t{0});
    QCOMPARE(model.rowCount(), 20);
    QCOMPARE(ContentAt(model, 0), QStringLiteral("EDIT 00 padding"));
}

void DebugLogModelTests::stopDuringMultiChunkRead_observesCancellationSkipsRemainingChunksAndDeliversNoResult()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");

    // Write > 4 x 64 KiB chunks so ReadTail requires multiple chunk reads.
    QByteArray payload;
    for (int i = 0; i < 3200; ++i) {
        payload += Record("chunked line " + QByteArray::number(i) + ' ' + QByteArray(60, 'x'));
    }
    QVERIFY(payload.size() > 4 * 64 * 1024);
    QVERIFY(WriteBytes(log_path, payload));

    struct ChunkGate {
        std::mutex mutex;
        std::condition_variable cv;
        bool entered_first{false};
        bool release{false};
        std::atomic<int> chunks_read{0};
        std::atomic<bool> observed_cancelled{false};
    };
    auto gate = std::make_shared<ChunkGate>();

    execution::ThreadPool test_pool;
    DebugLogModel model(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model.setLoadLimit(4000);
    model.m_on_chunk_read = [gate](const std::atomic_bool& cancelled) {
        if (gate->chunks_read.fetch_add(1, std::memory_order_acq_rel) == 0) {
            std::unique_lock<std::mutex> lock(gate->mutex);
            gate->entered_first = true;
            gate->cv.notify_all();
            gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->release; });
            gate->observed_cancelled.store(cancelled.load(std::memory_order_acquire), std::memory_order_release);
        }
    };

    QSignalSpy reset_spy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy refresh_spy(&model, &DebugLogModel::refreshFinished);

    model.setActive(true);
    {
        std::unique_lock<std::mutex> lock(gate->mutex);
        QVERIFY(gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->entered_first; }));
    }

    model.stop();
    {
        std::lock_guard<std::mutex> lock(gate->mutex);
        gate->release = true;
    }
    gate->cv.notify_all();

    test_pool.stopAndJoin();
    QCoreApplication::processEvents();

    QVERIFY(gate->observed_cancelled.load(std::memory_order_acquire));
    QCOMPARE(gate->chunks_read.load(std::memory_order_acquire), 1);
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(refresh_spy.count(), 0);
}

void DebugLogModelTests::destroyDuringMultiChunkRead_cancelsWorkerSkipsRemainingChunksAndDoesNotCrash()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString log_path = dir.filePath("debug.log");

    QByteArray payload;
    for (int i = 0; i < 3200; ++i) {
        payload += Record("destroy line " + QByteArray::number(i) + ' ' + QByteArray(60, 'y'));
    }
    QVERIFY(payload.size() > 4 * 64 * 1024);
    QVERIFY(WriteBytes(log_path, payload));

    struct ChunkGate {
        std::mutex mutex;
        std::condition_variable cv;
        bool entered_first{false};
        bool release{false};
        std::atomic<int> chunks_read{0};
        std::atomic<bool> observed_cancelled{false};
    };
    auto gate = std::make_shared<ChunkGate>();

    execution::ThreadPool test_pool;
    auto model = std::make_unique<DebugLogModel>(test_pool, fs::PathFromString(log_path.toStdString()), m_url_opener);
    model->setLoadLimit(4000);
    model->m_on_chunk_read = [gate](const std::atomic_bool& cancelled) {
        if (gate->chunks_read.fetch_add(1, std::memory_order_acq_rel) == 0) {
            std::unique_lock<std::mutex> lock(gate->mutex);
            gate->entered_first = true;
            gate->cv.notify_all();
            gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->release; });
            gate->observed_cancelled.store(cancelled.load(std::memory_order_acquire), std::memory_order_release);
        }
    };

    model->setActive(true);
    {
        std::unique_lock<std::mutex> lock(gate->mutex);
        QVERIFY(gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->entered_first; }));
    }

    // Destroy the model while the worker is blocked inside chunk 1.
    model.reset();
    {
        std::lock_guard<std::mutex> lock(gate->mutex);
        gate->release = true;
    }
    gate->cv.notify_all();

    test_pool.stopAndJoin();
    QCoreApplication::processEvents();

    QVERIFY(gate->observed_cancelled.load(std::memory_order_acquire));
    QCOMPARE(gate->chunks_read.load(std::memory_order_acquire), 1);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(DebugLogModelTests)
#else
QTEST_MAIN(DebugLogModelTests)
#endif
#include "test_debuglogmodel.moc"
