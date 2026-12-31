// Copyright (c) 2024 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Tests for RpcConsoleModel history navigation logic.
//
// RpcConsoleModel::browseHistory(), resetHistoryNavigation(), and the history
// append logic in submitCommand() do not use the node interface at all.  The
// worker-thread dispatch in submitCommand() is a QueuedConnection invoke, so
// with no Qt event loop running the worker's execute() slot is never called
// and executeRpc() is never reached.  A minimal RpcTestStubNode that compiles is
// therefore sufficient.

#include <coins.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/testsession.h>
#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <qml/models/rpccommandexecutor.h>
#include <qml/models/rpcconsolemodel.h>
#include <test/mocks/testdrain.h>
#include <test/mocks/stubnode.h>
#include <univalue.h>
#include <util/result.h>
#include <util/translation.h>

#include <QMutex>
#include <QScopeGuard>
#include <QTimer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTextDocument>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using RpcTestStubNode = StubNode;

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------
// RpcTestStubNode subclass that returns a large result from executeRpc, used to test
// the output-truncation logic in RpcConsoleWorker::execute().
class LargeResultNode : public RpcTestStubNode
{
public:
    UniValue executeRpc(const std::string&, const UniValue&, const std::string&) override
    {
        // Return a 100,000-character string — well above the 50,000-char cap.
        return UniValue(std::string(100'000, 'x'));
    }
};

// RpcTestStubNode that returns a JSON object with a string value containing ": ",
// used to exercise the JSON reply formatter's structural key detection.
class JsonReplyNode : public RpcTestStubNode
{
public:
    UniValue executeRpc(const std::string&, const UniValue&, const std::string&) override
    {
        UniValue obj(UniValue::VOBJ);
        obj.pushKV("key1", "value1");
        obj.pushKV("note", "see section:");
        obj.pushKV("key3", "value3");
        return obj;
    }
};

class StructuredReplyNode : public RpcTestStubNode
{
public:
    explicit StructuredReplyNode(UniValue reply) : m_reply(std::move(reply)) {}
    UniValue executeRpc(const std::string&, const UniValue&, const std::string&) override { return m_reply; }

private:
    UniValue m_reply;
};

// RpcTestStubNode that provides a known command list for autocomplete tests.
class CommandListNode : public RpcTestStubNode
{
public:
    std::vector<std::string> listRpcCommands() override
    {
        return {"getblockcount", "getblock", "help"};
    }
};

// RpcTestStubNode whose executeRpc() blocks the worker thread until the test
// releases it, so the model stays in the executing state deterministically.
// A timeout backstops the wait so a forgotten release() can never hang the suite.
class BlockingNode : public RpcTestStubNode
{
public:
    UniValue executeRpc(const std::string&, const UniValue&, const std::string&) override
    {
        m_gate.tryAcquire(1, 5000);
        return {};
    }
    void release() { m_gate.release(); }

private:
    QSemaphore m_gate{0};
};

// RpcTestStubNode that records the URI executeRpc() is invoked with, so tests can
// assert that a wallet name is translated into a /wallet/<name> endpoint.
class UriCapturingNode : public RpcTestStubNode
{
public:
    UniValue executeRpc(const std::string&, const UniValue&, const std::string& uri) override
    {
        QMutexLocker lock(&m_mutex);
        m_last_uri = QString::fromStdString(uri);
        return {};
    }
    QString lastUri()
    {
        QMutexLocker lock(&m_mutex);
        return m_last_uri;
    }

private:
    QMutex m_mutex;
    QString m_last_uri;
};

// RpcTestStubNode that models long console scans. A scan blocks the console
// strand until its matching abort releases it (or the test does), then returns
// a partial result. Every call is recorded with its endpoint.
class ScanNode : public RpcTestStubNode
{
public:
    struct Call {
        std::string method;
        std::string first_param;
        std::string uri;
    };

    UniValue executeRpc(const std::string& method, const UniValue& params, const std::string& uri) override
    {
        const std::string first = params.isArray() && !params.empty() && params[0].isStr() ? params[0].get_str() : std::string{};
        {
            QMutexLocker lock(&m_mutex);
            m_calls.push_back(Call{method, first, uri});
        }
        const bool scan = method == "rescanblockchain" || method == "importdescriptors" ||
                          ((method == "scantxoutset" || method == "scanblocks") && first == "start");
        if (scan) {
            scan_entered.release();
            m_timed_out = !m_scan_gate.tryAcquire(1, 5000);
            return UniValue{std::string{"partial-result"}};
        }
        const bool abort = method == "abortrescan" ||
                           ((method == "scantxoutset" || method == "scanblocks") && first == "abort");
        if (abort) {
            const bool succeeds = abort_succeeds.load();
            if (succeeds) m_scan_gate.release();
            return UniValue{succeeds};
        }
        return {};
    }

    void release() { m_scan_gate.release(); }

    std::vector<Call> calls()
    {
        QMutexLocker lock(&m_mutex);
        return m_calls;
    }

    int count(const std::string& method, const std::string& first_param = {})
    {
        int n{0};
        for (const auto& call : calls()) {
            if (call.method == method && (first_param.empty() || call.first_param == first_param)) ++n;
        }
        return n;
    }

    QSemaphore scan_entered;
    std::atomic_bool abort_succeeds{true};
    std::atomic_bool m_timed_out{false};

private:
    QSemaphore m_scan_gate{0};
    QMutex m_mutex;
    std::vector<Call> m_calls;
};

static bool HasOutputRow(RpcOutputListModel* output, const QString& plain)
{
    for (int i = 0; i < output->rowCount(); ++i) {
        if (output->plainTextAt(i) == plain) return true;
    }
    return false;
}

static int OutputRowIndex(RpcOutputListModel* output, const QString& plain)
{
    for (int i = 0; i < output->rowCount(); ++i) {
        if (output->plainTextAt(i) == plain) return i;
    }
    return -1;
}

// submitCommand() now refuses a new command while one is in flight (matching Qt
// Widgets), so the asynchronous worker round-trip must complete before the next
// submit. The stub node's executeRpc() returns instantly, so this settles on the
// first event-loop pass; a rejected/idle command leaves executing() false and the
// wait returns immediately.
static void submitAndSettle(RpcConsoleModel& model, const QString& command)
{
    model.submitCommand(command);
    QTRY_VERIFY(!model.executing());
}

static int roleForName(QAbstractItemModel* model, const QByteArray& name)
{
    const auto roles = model->roleNames();
    for (auto it = roles.constBegin(); it != roles.constEnd(); ++it) {
        if (it.value() == name) return it.key();
    }
    return -1;
}

class RpcConsoleModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void historyNavigationOldestToNewest();
    void historyNavigationRestoresPendingText();
    void historyDeduplicatesConsecutiveDuplicates();
    void historyTruncatesAtMax();
    void resetHistoryNavigationClearsState();
    void submitRefusedWhileExecuting();
    void parseStandaloneCallAcceptsOnlyOneOutermostCall();
    void standaloneStopRequestsQuitSilently_data();
    void standaloneStopRequestsQuitSilently();
    void stopRequestsQuitWhileCommandRuns();
    void stopWithArgumentsOrOtherSpellingUsesRpc_data();
    void stopWithArgumentsOrOtherSpellingUsesRpc();
    void scanAbortRunsWhileScanBlocks_data();
    void scanAbortRunsWhileScanBlocks();
    void scanAbortDeclinedForWrongTargets();
    void scanAbortCanBeRetriedWhileScanContinues();
    void queuedAbortSkipsCoreAfterScanFinishes();
    void blockedRpcDrainsBeforeSessionCloses();
    void walletNameScopesRpcToWalletUri();
    void outputRowsExposeCategoryAndRawTimestamp();
    void clearRemovesOutput();
    void outputTruncatedWhenResultTooLong();
    void jsonReplyKeyColoringSkipsStringsContainingColons();
    void jsonReplyPreservesNestedFormatting_data();
    void jsonReplyPreservesNestedFormatting();
    void oversizedUtf8ReplyTruncatesOnCharacterBoundary();
    void oversizedReplyDoesNotSplitSurrogatePairAtCutoff();
    void renderedTextMatchesPlainContent();
    void rowsOfOneReplyShareAnEntry();
    void commandRowsCarryTheFilteredCommand();
    void trimmingDropsWholeEntries();
    void oversizedBlockKeepsItsTimestamp();
    void plainTextAtReadsThePlainContentRole();
    void availableCommandsIncludesHelpVariants();
    void sensitiveCommandsStayRedactedInOutputAndHistoryAfterClear();
    void historyRecallRefusedOnceWhenWalletTargetChanged();
    void recallCommandRowGuardsWalletTargetChange();
    void historyNavigationPreservesRecalledWalletConfirmation();
};

void RpcConsoleModelTests::historyNavigationOldestToNewest()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    // Each command must settle before the next, since submitCommand() refuses a
    // new command while one is executing.
    submitAndSettle(model, "cmd_a");
    submitAndSettle(model, "cmd_b");
    submitAndSettle(model, "cmd_c");

    // Navigate backward (direction=1 → older)
    QCOMPARE(model.browseHistory(1, ""), QString("cmd_c"));
    QCOMPARE(model.browseHistory(1, ""), QString("cmd_b"));
    QCOMPARE(model.browseHistory(1, ""), QString("cmd_a"));

    // Clamped at oldest — should stay at cmd_a
    QCOMPARE(model.browseHistory(1, ""), QString("cmd_a"));

    // Navigate forward (direction=-1 → newer)
    QCOMPARE(model.browseHistory(-1, ""), QString("cmd_b"));
    QCOMPARE(model.browseHistory(-1, ""), QString("cmd_c"));

    // Past the newest end → restore pending text (empty string we passed in)
    QCOMPARE(model.browseHistory(-1, ""), QString(""));
}

void RpcConsoleModelTests::historyNavigationRestoresPendingText()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    submitAndSettle(model, "getblockcount");
    submitAndSettle(model, "help");

    const QString pending = "getblock";
    QCOMPARE(model.browseHistory(1, pending), QString("help"));
    QCOMPARE(model.browseHistory(1, pending), QString("getblockcount"));
    // Navigate back past newest → pending text is restored
    QCOMPARE(model.browseHistory(-1, pending), QString("help"));
    QCOMPARE(model.browseHistory(-1, pending), QString("getblock"));
}

void RpcConsoleModelTests::historyDeduplicatesConsecutiveDuplicates()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    submitAndSettle(model, "getblockcount");
    submitAndSettle(model, "getblockcount"); // duplicate — should not be added
    submitAndSettle(model, "getblockcount"); // duplicate — should not be added
    submitAndSettle(model, "help");

    // History should be: [getblockcount, help]
    QCOMPARE(model.browseHistory(1, ""), QString("help"));
    QCOMPARE(model.browseHistory(1, ""), QString("getblockcount"));
    // No more entries
    QCOMPARE(model.browseHistory(1, ""), QString("getblockcount"));
}

void RpcConsoleModelTests::historyTruncatesAtMax()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    // Submit 51 unique commands — only the last 50 should be kept.
    for (int i = 0; i < 51; ++i) {
        submitAndSettle(model, QString("cmd_%1").arg(i));
    }

    // Navigate to oldest: should be cmd_1 (cmd_0 was evicted), newest cmd_50.
    // Walk all the way back to the oldest.
    QString last;
    for (int i = 0; i < 50; ++i) {
        last = model.browseHistory(1, "");
    }
    QCOMPARE(last, QString("cmd_1")); // cmd_0 was evicted
}

void RpcConsoleModelTests::resetHistoryNavigationClearsState()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    submitAndSettle(model, "getblockcount");
    submitAndSettle(model, "help");

    // Start navigating
    QCOMPARE(model.browseHistory(1, "typing..."), QString("help"));

    // Reset — next browseHistory should restart from the top
    model.resetHistoryNavigation();
    QCOMPARE(model.browseHistory(1, ""), QString("help"));
}

void RpcConsoleModelTests::submitRefusedWhileExecuting()
{
    StructuredReplyNode mock{UniValue{}};
    ManualExecutor executor;
    NodeSession session{executor, mock};
    RpcConsoleModel model{session};
    executor.drainWithGui();

    QVERIFY(model.submitCommand("waitfornewblock"));
    QVERIFY(model.executing());

    // A second, non-"stop" command must be refused while one is in flight, so
    // keyboard Enter cannot queue commands behind the disabled Run button.
    QVERIFY(!model.submitCommand("getblockcount"));

    executor.drainWithGui();
    QVERIFY(!model.executing());

    // The refused command never entered history — only the first remains.
    QCOMPARE(model.browseHistory(1, ""), QString("waitfornewblock"));
    QCOMPARE(model.browseHistory(1, ""), QString("waitfornewblock")); // clamped: no 2nd entry
}

void RpcConsoleModelTests::parseStandaloneCallAcceptsOnlyOneOutermostCall()
{
    const auto standard = RpcCommandExecutor::ParseStandaloneCall("scanblocks abort");
    QVERIFY(standard);
    QCOMPARE(standard->method, std::string{"scanblocks"});
    QCOMPARE(standard->args, (std::vector<std::string>{"abort"}));

    const auto parenthesized = RpcCommandExecutor::ParseStandaloneCall("scantxoutset(\"abort\")");
    QVERIFY(parenthesized);
    QCOMPARE(parenthesized->method, std::string{"scantxoutset"});
    QCOMPARE(parenthesized->args, (std::vector<std::string>{"abort"}));

    const auto stop = RpcCommandExecutor::ParseStandaloneCall("stop()");
    QVERIFY(stop);
    QCOMPARE(stop->method, std::string{"stop"});
    QVERIFY(stop->args.empty());

    // An argument named like a method is not a call.
    const auto help = RpcCommandExecutor::ParseStandaloneCall("help(stop)");
    QVERIFY(help);
    QCOMPARE(help->method, std::string{"help"});

    QVERIFY(!RpcCommandExecutor::ParseStandaloneCall(""));
    QVERIFY(!RpcCommandExecutor::ParseStandaloneCall("help(stop())"));
    QVERIFY(!RpcCommandExecutor::ParseStandaloneCall("getblock(getblockhash(0))"));
    QVERIFY(!RpcCommandExecutor::ParseStandaloneCall("scanblocks(abort)[0]"));
    QVERIFY(!RpcCommandExecutor::ParseStandaloneCall("abortrescan \"unbalanced"));
}

void RpcConsoleModelTests::standaloneStopRequestsQuitSilently_data()
{
    QTest::addColumn<QString>("command");
    QTest::newRow("bare") << QStringLiteral("stop");
    QTest::newRow("parenthesized") << QStringLiteral("stop()");
    QTest::newRow("padded") << QStringLiteral("  stop  ");
    QTest::newRow("spaced-parens") << QStringLiteral("stop( )");
}

void RpcConsoleModelTests::standaloneStopRequestsQuitSilently()
{
    QFETCH(QString, command);
    ScanNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    QSignalSpy quit{&model, &RpcConsoleModel::quitRequested};

    QVERIFY(model.submitCommand(command));
    QCOMPARE(quit.count(), 1);
    QVERIFY(!model.executing());
    // Silent: no output row and no history entry.
    QCOMPARE(model.outputModel()->rowCount(), 0);
    QCOMPARE(model.browseHistory(1, QStringLiteral("draft")), QStringLiteral("draft"));
    QVERIFY(testutil::DrainExecutor(ts.session.consoleExecutor()));
    QCOMPARE(mock.count("stop"), 0);
}

void RpcConsoleModelTests::stopRequestsQuitWhileCommandRuns()
{
    ScanNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    QSignalSpy quit{&model, &RpcConsoleModel::quitRequested};

    QVERIFY(model.submitCommand(QStringLiteral("rescanblockchain"), QStringLiteral("w1")));
    QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
    const int rows = model.outputModel()->rowCount();

    QVERIFY(model.submitCommand(QStringLiteral("stop")));
    QCOMPARE(quit.count(), 1);
    QCOMPARE(model.outputModel()->rowCount(), rows);
    QVERIFY(model.executing());

    mock.release();
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.count("stop"), 0);
    QCOMPARE(model.browseHistory(1, {}), QStringLiteral("rescanblockchain"));
    QCOMPARE(model.browseHistory(1, {}), QStringLiteral("rescanblockchain"));
}

void RpcConsoleModelTests::stopWithArgumentsOrOtherSpellingUsesRpc_data()
{
    QTest::addColumn<QString>("command");
    QTest::addColumn<QString>("method");
    QTest::newRow("argument") << QStringLiteral("stop 1000") << QStringLiteral("stop");
    QTest::newRow("parenthesized-argument") << QStringLiteral("stop(1000)") << QStringLiteral("stop");
    QTest::newRow("capitalized") << QStringLiteral("Stop") << QStringLiteral("Stop");
    QTest::newRow("upper-parens") << QStringLiteral("STOP()") << QStringLiteral("STOP");
}

void RpcConsoleModelTests::stopWithArgumentsOrOtherSpellingUsesRpc()
{
    QFETCH(QString, command);
    QFETCH(QString, method);
    ScanNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    QSignalSpy quit{&model, &RpcConsoleModel::quitRequested};

    QVERIFY(model.submitCommand(command));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(quit.count(), 0);
    QCOMPARE(mock.count(method.toStdString()), 1);
    QCOMPARE(model.browseHistory(1, {}), command);
}

void RpcConsoleModelTests::scanAbortRunsWhileScanBlocks_data()
{
    QTest::addColumn<QString>("scan");
    QTest::addColumn<QString>("abort");
    QTest::addColumn<QString>("abort_method");
    QTest::addColumn<QString>("abort_uri");
    QTest::newRow("rescan") << QStringLiteral("rescanblockchain") << QStringLiteral("abortrescan")
                            << QStringLiteral("abortrescan") << QStringLiteral("/wallet/w1");
    QTest::newRow("rescan-parens") << QStringLiteral("rescanblockchain(100)") << QStringLiteral("abortrescan()")
                                   << QStringLiteral("abortrescan") << QStringLiteral("/wallet/w1");
    QTest::newRow("utxo") << QStringLiteral("scantxoutset start []") << QStringLiteral("scantxoutset abort")
                          << QStringLiteral("scantxoutset") << QString{};
    QTest::newRow("utxo-parens") << QStringLiteral("scantxoutset(start, [])") << QStringLiteral("scantxoutset(abort)")
                                 << QStringLiteral("scantxoutset") << QString{};
    QTest::newRow("blocks") << QStringLiteral("scanblocks start []") << QStringLiteral("scanblocks abort")
                            << QStringLiteral("scanblocks") << QString{};
    QTest::newRow("blocks-parens") << QStringLiteral("scanblocks(start,[])") << QStringLiteral("scanblocks(\"abort\")")
                                   << QStringLiteral("scanblocks") << QString{};
}

void RpcConsoleModelTests::scanAbortRunsWhileScanBlocks()
{
    QFETCH(QString, scan);
    QFETCH(QString, abort);
    QFETCH(QString, abort_method);
    QFETCH(QString, abort_uri);
    ScanNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    auto* output = model.outputModel();

    QVERIFY(model.submitCommand(scan, QStringLiteral("w1")));
    QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
    QVERIFY(model.executing());

    // An ordinary command is still refused while the scan runs.
    QVERIFY(!model.submitCommand(QStringLiteral("getblockcount"), QStringLiteral("w1")));

    QVERIFY(model.submitCommand(abort, QStringLiteral("w1")));
    QTRY_VERIFY(!model.executing());
    QVERIFY(!mock.m_timed_out.load());

    std::optional<ScanNode::Call> abort_call;
    for (const auto& call : mock.calls()) {
        if (call.method == abort_method.toStdString() && (call.method == "abortrescan" || call.first_param == "abort")) {
            abort_call = call;
        }
    }
    QVERIFY(abort_call);
    QCOMPARE(QString::fromStdString(abort_call->uri), abort_uri);

    // The abort reply and the scan's partial result are separate rows.
    const int abort_reply = OutputRowIndex(output, QStringLiteral("true"));
    const int scan_reply = OutputRowIndex(output, QStringLiteral("partial-result"));
    QVERIFY(abort_reply >= 0);
    QVERIFY(scan_reply >= 0);
    QVERIFY(abort_reply != scan_reply);
    QVERIFY(HasOutputRow(output, abort));
    QCOMPARE(model.browseHistory(1, {}), abort);
    QCOMPARE(model.browseHistory(1, {}), scan);

    // The node stays usable for ordinary commands.
    QVERIFY(model.submitCommand(QStringLiteral("getblockcount"), QStringLiteral("w1")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.count("getblockcount"), 1);
}

void RpcConsoleModelTests::scanAbortDeclinedForWrongTargets()
{
    {
        // A wallet abort must name the rescan's wallet.
        ScanNode mock;
        TestNodeSession ts{mock};
        RpcConsoleModel model{ts.session};
        QVERIFY(model.submitCommand(QStringLiteral("rescanblockchain"), QStringLiteral("w1")));
        QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
        QVERIFY(!model.submitCommand(QStringLiteral("abortrescan"), QStringLiteral("w2")));
        QVERIFY(model.recallWarning().contains(QStringLiteral("\"w1\"")));
        QVERIFY(!model.submitCommand(QStringLiteral("abortrescan"), QString{}));
        QVERIFY(!model.submitCommand(QStringLiteral("abortrescan 1"), QStringLiteral("w1")));
        QVERIFY(!model.submitCommand(QStringLiteral("scanblocks abort"), QStringLiteral("w1")));
        QVERIFY(!model.submitCommand(QStringLiteral("echo(abortrescan())"), QStringLiteral("w1")));
        mock.release();
        QTRY_VERIFY(!model.executing());
        QCOMPARE(mock.count("abortrescan"), 0);
        QCOMPARE(mock.count("scanblocks"), 0);
    }
    {
        // Without a selected wallet the rescan's target is ambiguous.
        ScanNode mock;
        TestNodeSession ts{mock};
        RpcConsoleModel model{ts.session};
        QVERIFY(model.submitCommand(QStringLiteral("rescanblockchain"), QString{}));
        QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
        QVERIFY(!model.submitCommand(QStringLiteral("abortrescan"), QString{}));
        QVERIFY(!model.recallWarning().isEmpty());
        mock.release();
        QTRY_VERIFY(!model.executing());
        QCOMPARE(mock.count("abortrescan"), 0);
    }
    {
        // Mismatched pairs and result queries are refused.
        ScanNode mock;
        TestNodeSession ts{mock};
        RpcConsoleModel model{ts.session};
        QVERIFY(model.submitCommand(QStringLiteral("scantxoutset start []")));
        QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
        QVERIFY(!model.submitCommand(QStringLiteral("scanblocks abort")));
        QVERIFY(!model.submitCommand(QStringLiteral("abortrescan"), QStringLiteral("w1")));
        QVERIFY(!model.submitCommand(QStringLiteral("scantxoutset(abort)[0]")));
        QVERIFY(!model.submitCommand(QStringLiteral("scantxoutset status")));
        mock.release();
        QTRY_VERIFY(!model.executing());
        QCOMPARE(mock.count("scantxoutset", "abort"), 0);
        QCOMPARE(mock.count("scanblocks"), 0);
    }
    {
        // Rescans run by importdescriptors or inside nested expressions keep
        // the ordinary path and cannot be aborted from the console.
        for (const auto* command : {"importdescriptors []", "echo(rescanblockchain())"}) {
            ScanNode mock;
            TestNodeSession ts{mock};
            RpcConsoleModel model{ts.session};
            QVERIFY(model.submitCommand(QString::fromLatin1(command), QStringLiteral("w1")));
            QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
            QVERIFY(!model.submitCommand(QStringLiteral("abortrescan"), QStringLiteral("w1")));
            mock.release();
            QTRY_VERIFY(!model.executing());
            QCOMPARE(mock.count("abortrescan"), 0);
        }
    }
}

void RpcConsoleModelTests::scanAbortCanBeRetriedWhileScanContinues()
{
    ScanNode mock;
    mock.abort_succeeds = false;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    auto* output = model.outputModel();

    QVERIFY(model.submitCommand(QStringLiteral("scanblocks start []")));
    QVERIFY(mock.scan_entered.tryAcquire(1, 5000));
    QVERIFY(model.submitCommand(QStringLiteral("scanblocks abort")));
    // One abort at a time.
    QVERIFY(!model.submitCommand(QStringLiteral("scanblocks abort")));
    QTRY_VERIFY(HasOutputRow(output, QStringLiteral("false")));
    QVERIFY(model.executing());

    mock.abort_succeeds = true;
    QVERIFY(model.submitCommand(QStringLiteral("scanblocks abort")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.count("scanblocks", "abort"), 2);
    QVERIFY(HasOutputRow(output, QStringLiteral("partial-result")));
}

void RpcConsoleModelTests::queuedAbortSkipsCoreAfterScanFinishes()
{
    ScanNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    auto* output = model.outputModel();

    QVERIFY(model.submitCommand(QStringLiteral("scantxoutset start []")));
    QVERIFY(mock.scan_entered.tryAcquire(1, 5000));

    // Hold the normal node strand so the abort queues behind other node work.
    QSemaphore entered, release;
    const auto unblock = qScopeGuard([&] { release.release(); });
    QVERIFY(ts.session.normalExecutor().post([&] {
        entered.release();
        release.tryAcquire(1, 5000);
    }));
    QVERIFY(entered.tryAcquire(1, 5000));
    QVERIFY(model.submitCommand(QStringLiteral("scantxoutset abort")));

    // The scan finishes on its own first; the reply arrives, but the console
    // keeps waiting for the queued abort.
    mock.release();
    QTRY_VERIFY(HasOutputRow(output, QStringLiteral("partial-result")));
    QVERIFY(model.executing());

    release.release();
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.count("scantxoutset", "abort"), 0);
    QVERIFY(HasOutputRow(output, QStringLiteral("The scan already finished.")));
}

void RpcConsoleModelTests::blockedRpcDrainsBeforeSessionCloses()
{
    BlockingNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    QSignalSpy closed{&ts.session, &NodeSession::closed};
    const auto unblock = qScopeGuard([&] { mock.release(); });

    QVERIFY(model.submitCommand(QStringLiteral("waitfornewblock")));
    model.beginShutdown();
    ts.session.close();
    bool heartbeat{false};
    QTimer::singleShot(0, &model, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QCOMPARE(closed.count(), 0);

    mock.release();
    QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, 5000);
}

void RpcConsoleModelTests::walletNameScopesRpcToWalletUri()
{
    UriCapturingNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    // A non-empty wallet name is percent-encoded into a /wallet/<name> endpoint.
    model.submitCommand("getwalletinfo", "my wallet");
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QString("/wallet/my%20wallet"));

    // An empty wallet name runs the command without a wallet endpoint.
    model.submitCommand("getblockcount", "");
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QString());
}

void RpcConsoleModelTests::outputRowsExposeCategoryAndRawTimestamp()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
    QVERIFY(out != nullptr);
    const int timestamp_role = roleForName(out, "timestamp");
    const int content_role = roleForName(out, "content");
    const int category_role = roleForName(out, "category");
    QVERIFY(timestamp_role != -1);
    QVERIFY(content_role != -1);
    QVERIFY(category_role != -1);

    QVERIFY(model.submitCommand("getblockcount"));
    QCOMPARE(out->rowCount(), 1);

    const QModelIndex request_index = out->index(0, 0);
    const QString timestamp = out->data(request_index, timestamp_role).toString();
    QCOMPARE(timestamp.size(), 8);
    QVERIFY(!timestamp.startsWith("["));
    QVERIFY(!timestamp.endsWith("]"));
    QCOMPARE(out->data(request_index, category_role).toInt(), int(RpcConsoleModel::CMD_REQUEST));

    const QString request_html = out->data(request_index, content_role).toString();
    QVERIFY(request_html.contains("getblockcount"));
    QVERIFY(!request_html.contains("&gt;&gt;"));

    QTRY_VERIFY(!model.executing());
    QCOMPARE(out->rowCount(), 2);
    QCOMPARE(out->data(out->index(1, 0), category_role).toInt(), int(RpcConsoleModel::CMD_REPLY));
}

void RpcConsoleModelTests::clearRemovesOutput()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
    QVERIFY(out != nullptr);
    submitAndSettle(model, "getblockcount");
    QVERIFY(out->rowCount() > 0);

    model.clear();
    QCOMPARE(out->rowCount(), 0);
}

void RpcConsoleModelTests::outputTruncatedWhenResultTooLong()
{
    LargeResultNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
    QVERIFY(out != nullptr);
    QSignalSpy spy{out, &QAbstractItemModel::rowsInserted};

    // submitCommand inserts the CMD_REQUEST row synchronously, then dispatches
    // the execute() slot to the worker thread via QueuedConnection.
    model.submitCommand("getblockcount");
    QCOMPARE(out->rowCount(), 1); // CMD_REQUEST arrived synchronously

    // Process events until the worker thread's CMD_REPLY rows are inserted
    // (or until the 5-second safety timeout expires).
    QVERIFY(spy.wait(5000));
    // The reply is a 50,000-'x' line plus the truncation notice on its own line.
    QCOMPARE(out->rowCount(), 3);

    // Look up the content role dynamically — the model's roleNames map
    // "content" to the ContentRole integer.
    int content_role = roleForName(out, "content");
    QVERIFY(content_role != -1);

    const auto joinRows = [](QAbstractItemModel* m, int role, int first) {
        QStringList parts;
        for (int row = first; row < m->rowCount(); ++row) {
            parts << m->data(m->index(row, 0), role).toString();
        }
        return parts.join(QLatin1Char('\n'));
    };

    const QString reply_html = joinRows(out, content_role, 1);

    // Formatted reply must be well below the raw 100,000-character input.
    QVERIFY2(reply_html.size() < 100'000,
             qPrintable(QString("reply_html size was %1").arg(reply_html.size())));
    // The truncation notice must appear in the output.
    QVERIFY2(reply_html.contains("truncated"),
             "Expected truncation notice in output");

    // Only the first row of a block is stamped.
    const int timestamp_role = roleForName(out, "timestamp");
    QVERIFY(timestamp_role != -1);
    QCOMPARE(out->data(out->index(1, 0), timestamp_role).toString().size(), 8);
    QVERIFY(out->data(out->index(2, 0), timestamp_role).toString().isEmpty());
}

void RpcConsoleModelTests::jsonReplyKeyColoringSkipsStringsContainingColons()
{
    JsonReplyNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
    QVERIFY(out != nullptr);
    QSignalSpy spy{out, &QAbstractItemModel::rowsInserted};

    model.submitCommand("getsomething");
    QCOMPARE(out->rowCount(), 1); // CMD_REQUEST arrived synchronously
    QVERIFY(spy.wait(5000));
    // One row per line: `{`, three key lines, `}`, after the request row.
    QCOMPARE(out->rowCount(), 6);

    int content_role = roleForName(out, "content");
    QVERIFY(content_role != -1);

    QStringList parts;
    for (int row = 1; row < out->rowCount(); ++row) {
        parts << out->data(out->index(row, 0), content_role).toString();
    }
    const QString html = parts.join(QLatin1Char('\n'));

    // Real keys are wrapped in a key-colour span that closes immediately
    // after the quoted key — the structural formatter produces literally
    // `"key1"</span>` at the boundary.
    QVERIFY2(html.contains(QStringLiteral("\"key1\"</span>")),
             qPrintable("Missing coloured wrap for key1 in:\n" + html));
    QVERIFY2(html.contains(QStringLiteral("\"note\"</span>")),
             qPrintable("Missing coloured wrap for note in:\n" + html));
    QVERIFY2(html.contains(QStringLiteral("\"key3\"</span>")),
             qPrintable("Missing coloured wrap for key3 in:\n" + html));

    // The string value `"see section:"` must NOT close a key-colour span.
    // The old regex-based formatter incorrectly treated this as a key.
    QVERIFY2(!html.contains(QStringLiteral("\"see section\"</span>")),
             qPrintable("String value was mis-coloured as a key in:\n" + html));
}

void RpcConsoleModelTests::jsonReplyPreservesNestedFormatting_data()
{
    QTest::addColumn<QString>("json");
    QTest::addColumn<QString>("expected");
    QTest::newRow("empty-object") << QStringLiteral("{}") << QStringLiteral("{}");
    QTest::newRow("empty-array") << QStringLiteral("[]") << QStringLiteral("[]");
    const QString indent{QStringLiteral("&nbsp;&nbsp;")};
    const QString key{QStringLiteral("<span class='rpc-key'>\"")};
    QTest::newRow("mixed-containers") << QStringLiteral(R"({"a":[1,{"b":[]}],"z":{}})")
        << "{\n" + indent + key + "a\"</span>: [\n" + indent.repeated(2) + "1,\n" +
           indent.repeated(2) + "{\n" + indent.repeated(3) + key + "b\"</span>: []\n" +
           indent.repeated(2) + "}\n" + indent + "],\n" + indent + key + "z\"</span>: {}\n}";
    QTest::newRow("scalar-values") << QStringLiteral(R"([null,true,false,12,"<>&"])")
        << "[\n" + indent + "null,\n" + indent + "true,\n" + indent + "false,\n" +
           indent + "12,\n" + indent + "\"&lt;&gt;&amp;\"\n]";
    constexpr int depth{64};
    QString expected;
    for (int level{0}; level < depth; ++level) expected += "[\n" + indent.repeated(level + 1);
    expected += "null";
    for (int level{depth - 1}; level >= 0; --level) expected += "\n" + indent.repeated(level) + "]";
    QTest::newRow("deep-array") << QString(depth, '[') + "null" + QString(depth, ']') << expected;
}

void RpcConsoleModelTests::jsonReplyPreservesNestedFormatting()
{
    QFETCH(QString, json);
    QFETCH(QString, expected);
    UniValue reply;
    QVERIFY(reply.read(json.toStdString()));
    StructuredReplyNode mock{std::move(reply)};
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    submitAndSettle(model, "getsomething");
    auto* out{model.outputModel()};
    const int content_role{roleForName(out, "content")};
    QVERIFY(content_role != -1);
    QStringList lines;
    for (int row{1}; row < out->rowCount(); ++row) {
        lines << out->data(out->index(row, 0), content_role).toString();
    }
    QCOMPARE(lines.join(QLatin1Char('\n')), expected);
}

// Search offsets and copied text come from plainContent, so it must be exactly
// what the rich text renders to, whitespace runs included.
void RpcConsoleModelTests::renderedTextMatchesPlainContent()
{
    UniValue arr(UniValue::VARR);
    arr.push_back("  two  spaces  ");
    arr.push_back("tab\there");
    UniValue obj(UniValue::VOBJ);
    obj.pushKV("needle", "two  spaces needle");
    obj.pushKV("key  with  spaces", "value");
    obj.pushKV("escaped", "<b>&amp;</b> \"quoted\"");
    obj.pushKV("breaks", "line\nbreak\r\nend");
    obj.pushKV("nbsp", "a\xc2\xa0 b");
    obj.pushKV("edges", " lead trail ");
    obj.pushKV("array", arr);

    const std::vector<UniValue> replies{
        obj,
        UniValue{"col1    col2\n    indented  text\t\ttabs \nlast"},
    };
    for (const UniValue& reply : replies) {
        StructuredReplyNode mock{reply};
        TestNodeSession ts{mock};
        RpcConsoleModel model{ts.session};
        auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
        QVERIFY(out != nullptr);
        submitAndSettle(model, "getsomething  with   spaces");
        QVERIFY(out->rowCount() > 2);

        const int content_role = roleForName(out, "content");
        const int plain_role = roleForName(out, "plainContent");
        QVERIFY(content_role != -1);
        QVERIFY(plain_role != -1);
        QTextDocument doc;
        for (int row = 0; row < out->rowCount(); ++row) {
            const QModelIndex index = out->index(row, 0);
            const QString html = out->data(index, content_role).toString();
            doc.setHtml(html);
            QVERIFY2(doc.toPlainText() == out->data(index, plain_role).toString(),
                     qPrintable(QString("row %1 renders as '%2' from '%3'")
                                    .arg(row).arg(doc.toPlainText(), html)));
        }
    }

    StructuredReplyNode mock{obj};
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    submitAndSettle(model, "getsomething");
    auto* out = model.outputModel();
    QStringList plain_lines;
    const int plain_role = roleForName(out, "plainContent");
    for (int row = 1; row < out->rowCount(); ++row) {
        plain_lines << out->data(out->index(row, 0), plain_role).toString();
    }
    QVERIFY(plain_lines.join(QLatin1Char('\n')).contains(QStringLiteral("\"two  spaces needle\"")));
}

void RpcConsoleModelTests::rowsOfOneReplyShareAnEntry()
{
    JsonReplyNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    auto* out = model.outputModel();
    const int entry_role = roleForName(out, "entry");
    QVERIFY(entry_role != -1);
    const auto entry = [&](int row) { return out->data(out->index(row, 0), entry_role).toInt(); };

    submitAndSettle(model, "getsomething");
    submitAndSettle(model, "getsomething");
    // Per command: the request row, then `{`, three key lines and `}`.
    QCOMPARE(out->rowCount(), 12);
    for (int row = 2; row < 6; ++row) QCOMPARE(entry(row), entry(1));
    QVERIFY(entry(1) != entry(0));
    QVERIFY(entry(6) != entry(1));
    QVERIFY(entry(7) != entry(6));
    QCOMPARE(entry(11), entry(7));
}

void RpcConsoleModelTests::commandRowsCarryTheFilteredCommand()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    auto* out = model.outputModel();
    const int command_role = roleForName(out, "command");
    const int content_role = roleForName(out, "plainContent");
    QVERIFY(command_role != -1);
    const auto value = [&](int row, int role) { return out->data(out->index(row, 0), role); };

    QVERIFY(model.submitCommand("getblockcount", "w1"));
    QTRY_VERIFY(!model.executing());
    // The wallet notice, the echoed command, then the reply.
    QCOMPARE(out->rowCount(), 3);
    QCOMPARE(value(0, command_role).toString(), QString{});
    QCOMPARE(value(1, command_role).toString(), QStringLiteral("getblockcount"));
    QCOMPARE(value(2, command_role).toString(), QString{});

    QVERIFY(model.submitCommand("walletpassphrase hunter2 60", "w1"));
    QTRY_VERIFY(!model.executing());
    const int echo = 3;
    QVERIFY(!value(echo, content_role).toString().contains("hunter2"));
    QVERIFY(!value(echo, command_role).toString().contains("hunter2"));
    QVERIFY(value(echo, command_role).toString().startsWith("walletpassphrase"));
}

static QVector<RpcOutputListModel::OutputLine> NumberedLines(int count, const QString& prefix)
{
    QVector<RpcOutputListModel::OutputLine> lines;
    lines.reserve(count);
    for (int i = 0; i < count; ++i) {
        const QString text = prefix + QString::number(i);
        lines.append({text, text});
    }
    return lines;
}

void RpcConsoleModelTests::trimmingDropsWholeEntries()
{
    constexpr int max_rows = RpcOutputListModel::kMaxRows;
    RpcOutputListModel out;
    const int timestamp_role = roleForName(&out, "timestamp");
    const int plain_role = roleForName(&out, "plainContent");
    const int entry_role = roleForName(&out, "entry");
    const auto value = [&](int row, int role) { return out.data(out.index(row, 0), role); };

    out.appendLines("10:00:00", NumberedLines(3, "old "), RpcConsoleModel::CMD_REPLY);
    out.appendLines("10:00:01", NumberedLines(max_rows - 3, "kept "), RpcConsoleModel::CMD_REPLY);
    QCOMPARE(out.rowCount(), max_rows);

    // One new row only needs one old row gone, but the rest of its entry goes too.
    out.appendLines("10:00:02", NumberedLines(1, "new "), RpcConsoleModel::CMD_REPLY);
    QCOMPARE(out.rowCount(), max_rows - 2);
    QCOMPARE(value(0, plain_role).toString(), QStringLiteral("kept 0"));
    QCOMPARE(value(0, timestamp_role).toString(), QStringLiteral("10:00:01"));
    QCOMPARE(value(0, entry_role), value(max_rows - 4, entry_role));
    QCOMPARE(value(max_rows - 3, plain_role).toString(), QStringLiteral("new 0"));
}

void RpcConsoleModelTests::oversizedBlockKeepsItsTimestamp()
{
    constexpr int max_rows = RpcOutputListModel::kMaxRows;
    RpcOutputListModel out;
    const int timestamp_role = roleForName(&out, "timestamp");
    const int plain_role = roleForName(&out, "plainContent");
    const auto value = [&](int row, int role) { return out.data(out.index(row, 0), role); };

    out.appendLines("10:00:00", NumberedLines(max_rows + 5, "line "), RpcConsoleModel::CMD_REPLY);
    QCOMPARE(out.rowCount(), max_rows);
    QCOMPARE(value(0, plain_role).toString(), QStringLiteral("line 5"));
    QCOMPARE(value(0, timestamp_role).toString(), QStringLiteral("10:00:00"));
    QCOMPARE(value(1, timestamp_role).toString(), QString{});
}

void RpcConsoleModelTests::plainTextAtReadsThePlainContentRole()
{
    RpcOutputListModel out;
    out.appendLines("10:00:00", {{"<b>a&amp;b</b>", "a&b"}, {"c", "c"}}, RpcConsoleModel::CMD_REPLY);
    QCOMPARE(out.plainTextAt(0), QStringLiteral("a&b"));
    QCOMPARE(out.plainTextAt(1), out.get(1).value("plainContent").toString());
    QCOMPARE(out.plainTextAt(-1), QString{});
    QCOMPARE(out.plainTextAt(2), QString{});
}

void RpcConsoleModelTests::availableCommandsIncludesHelpVariants()
{
    CommandListNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    // Populate availableCommands via the public slot (loaded off-GUI).
    model.onNodeInitialized();
    QTRY_VERIFY(!model.availableCommands().isEmpty());

    QStringList cmds = model.availableCommands();

    // Original commands present
    QVERIFY(cmds.contains("getblockcount"));
    QVERIFY(cmds.contains("getblock"));
    QVERIFY(cmds.contains("help"));

    // "help <cmd>" variants present
    QVERIFY(cmds.contains("help getblockcount"));
    QVERIFY(cmds.contains("help getblock"));
    QVERIFY(cmds.contains("help help"));

    // "help-console" present
    QVERIFY(cmds.contains("help-console"));

    // List is sorted (case-insensitive)
    for (int i = 1; i < cmds.size(); ++i) {
        QVERIFY2(cmds[i - 1].compare(cmds[i], Qt::CaseInsensitive) <= 0,
                 qPrintable(QString("Not sorted: '%1' > '%2'").arg(cmds[i - 1], cmds[i])));
    }

    // No duplicates
    QStringList deduped = cmds;
    deduped.removeDuplicates();
    QCOMPARE(cmds.size(), deduped.size());
}

void RpcConsoleModelTests::sensitiveCommandsStayRedactedInOutputAndHistoryAfterClear()
{
    RpcTestStubNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    auto* out = qobject_cast<QAbstractListModel*>(model.outputModel());
    QVERIFY(out != nullptr);
    const int content_role = roleForName(out, "content");
    QVERIFY(content_role != -1);

    QVERIFY(model.submitCommand(QStringLiteral("createwallet w false false unique-secret-92")));
    QTRY_VERIFY(!model.executing());
    QVERIFY(out->rowCount() >= 1);
    for (int row = 0; row < out->rowCount(); ++row) {
        const QString text = out->data(out->index(row, 0), content_role).toString();
        QVERIFY2(!text.contains("unique-secret-92"), qPrintable(text));
    }

    model.clear();
    QCOMPARE(out->rowCount(), 0);
    const QString recalled = model.browseHistory(1, {});
    QVERIFY(!recalled.contains("unique-secret-92"));
    QCOMPARE(recalled, QStringLiteral("createwallet") + QString::fromUtf8("(\xe2\x80\xa6)"));
}

void RpcConsoleModelTests::historyRecallRefusedOnceWhenWalletTargetChanged()
{
    UriCapturingNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("alpha")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));

    QCOMPARE(model.browseHistory(1, {}), QStringLiteral("getbalance"));
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QVERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("\"beta\""),
             qPrintable(model.recallWarning()));

    // Second submit proceeds in the current wallet and clears the warning.
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/beta"));
    QVERIFY(model.recallWarning().isEmpty());

    // Recalling the command in beta now runs immediately without warning.
    QCOMPARE(model.browseHistory(1, {}), QStringLiteral("getbalance"));
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/beta"));

    // Recalling a wallet command when no wallet is selected is guarded too.
    QCOMPARE(model.browseHistory(1, {}), QStringLiteral("getbalance"));
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QString{}));
    QVERIFY2(model.recallWarning().contains("no wallet"), qPrintable(model.recallWarning()));
}

void RpcConsoleModelTests::recallCommandRowGuardsWalletTargetChange()
{
    UriCapturingNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("alpha")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));

    auto* out = model.outputModel();
    int command_row = -1;
    for (int row = 0; row < out->rowCount(); ++row) {
        if (out->get(row).value(QStringLiteral("command")).toString() == QLatin1String("getbalance")) {
            command_row = row;
            break;
        }
    }
    QVERIFY(command_row >= 0);
    QCOMPARE(out->get(command_row).value(QStringLiteral("walletName")).toString(), QStringLiteral("alpha"));

    // Recalling in the same wallet executes on the first Enter without warning.
    QCOMPARE(model.recallCommandRow(command_row), QStringLiteral("getbalance"));
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("alpha")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));
    QVERIFY(model.recallWarning().isEmpty());

    // Recalling in a different wallet warns on the first Enter and does not execute.
    QCOMPARE(model.recallCommandRow(command_row), QStringLiteral("getbalance"));
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QVERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("\"beta\""),
             qPrintable(model.recallWarning()));

    // Switching to a third wallet gamma while the warning names beta updates
    // the warning for gamma on the first Enter instead of executing.
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("gamma")));
    QVERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/alpha"));
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("\"gamma\""),
             qPrintable(model.recallWarning()));

    // Pressing Enter again in gamma confirms execution in gamma and clears the warning.
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("gamma")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/gamma"));
    QVERIFY(model.recallWarning().isEmpty());

    // Recalling when no wallet is selected is guarded too.
    QCOMPARE(model.recallCommandRow(command_row), QStringLiteral("getbalance"));
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QString{}));
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("no wallet"),
             qPrintable(model.recallWarning()));
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QString{}));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QString{});
}

void RpcConsoleModelTests::historyNavigationPreservesRecalledWalletConfirmation()
{
    UriCapturingNode mock;
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};

    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("alpha")));
    QTRY_VERIFY(!model.executing());
    QVERIFY(model.submitCommand(QStringLiteral("getblockcount"), QStringLiteral("beta")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/beta"));

    auto* out = model.outputModel();
    int alpha_row = -1;
    for (int row = 0; row < out->rowCount(); ++row) {
        if (out->get(row).value(QStringLiteral("command")).toString() == QLatin1String("getbalance")) {
            alpha_row = row;
            break;
        }
    }
    QVERIFY(alpha_row >= 0);

    // Edit command from wallet alpha, then browse Up and back Down to the draft.
    const QString draft = model.recallCommandRow(alpha_row);
    QCOMPARE(draft, QStringLiteral("getbalance"));
    QCOMPARE(model.browseHistory(1, draft), QStringLiteral("getblockcount"));
    QCOMPARE(model.browseHistory(-1, QStringLiteral("getblockcount")), QStringLiteral("getbalance"));

    // Returning to the draft must still require confirmation before running in beta.
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QVERIFY(!model.executing());
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("\"beta\""),
             qPrintable(model.recallWarning()));

    // Pressing Down directly from the warned draft clears the banner and must re-warn.
    QCOMPARE(model.browseHistory(-1, QStringLiteral("getbalance")), QStringLiteral("getbalance"));
    QVERIFY(model.recallWarning().isEmpty());
    QVERIFY(!model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QVERIFY(!model.executing());
    QVERIFY2(model.recallWarning().contains("\"alpha\"") && model.recallWarning().contains("\"beta\""),
             qPrintable(model.recallWarning()));

    // Confirming with a second Enter executes in beta.
    QVERIFY(model.submitCommand(QStringLiteral("getbalance"), QStringLiteral("beta")));
    QTRY_VERIFY(!model.executing());
    QCOMPARE(mock.lastUri(), QStringLiteral("/wallet/beta"));
    QVERIFY(model.recallWarning().isEmpty());
}

void RpcConsoleModelTests::oversizedUtf8ReplyTruncatesOnCharacterBoundary()
{
    // 60,000 4-byte UTF-8 emojis (240,000 bytes > 50,000 * 4 bytes).
    QString emoji = QString::fromUtf8("\xF0\x9F\x9A\x80");
    std::string raw;
    raw.reserve(60'000 * 4);
    for (int i = 0; i < 60'000; ++i) raw.append("\xF0\x9F\x9A\x80", 4);
    StructuredReplyNode mock{UniValue{raw}};
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    submitAndSettle(model, "getemoji");
    auto* out{model.outputModel()};
    QVERIFY(out->rowCount() >= 2);
    const int plain_role{roleForName(out, "plainContent")};
    QStringList lines;
    for (int row{1}; row < out->rowCount(); ++row) {
        lines << out->data(out->index(row, 0), plain_role).toString();
    }
    const QString joined = lines.join(QLatin1Char('\n'));
    QVERIFY(joined.contains(QStringLiteral("[Output truncated at 50000 characters")));
    QVERIFY(!joined.contains(QChar::ReplacementCharacter));
    QVERIFY(joined.contains(emoji));
}

void RpcConsoleModelTests::oversizedReplyDoesNotSplitSurrogatePairAtCutoff()
{
    // 49,999 ASCII chars place the 4-byte emoji's UTF-16 surrogate pair across index 49,999..50,000.
    std::string raw(49'999, 'a');
    raw.append("\xF0\x9F\x98\x80", 4);
    raw.append("xyz");
    StructuredReplyNode mock{UniValue{raw}};
    TestNodeSession ts{mock};
    RpcConsoleModel model{ts.session};
    submitAndSettle(model, "getsurrogate");
    auto* out{model.outputModel()};
    QVERIFY(out->rowCount() >= 2);
    const int plain_role{roleForName(out, "plainContent")};
    const QString first_line = out->data(out->index(1, 0), plain_role).toString();
    QVERIFY(!first_line.isEmpty());
    QVERIFY(!first_line.back().isHighSurrogate());
    QVERIFY(!first_line.contains(QChar::ReplacementCharacter));
    QCOMPARE(first_line.size(), 49'999);
    const QString notice = out->data(out->index(2, 0), plain_role).toString();
    QVERIFY(notice.contains(QStringLiteral("[Output truncated at 50000 characters")));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(RpcConsoleModelTests)
#else
QTEST_MAIN(RpcConsoleModelTests)
#endif
#include "test_rpcconsolemodel.moc"
