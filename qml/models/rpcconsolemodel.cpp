// Copyright (c) 2022-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/rpcconsolemodel.h>

#include <interfaces/node.h>
#include <qml/models/rpccommandexecutor.h>
#include <univalue.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QScopeGuard>
#include <QString>
#include <QStringList>

static constexpr int HISTORY_MAX = 50;

// ---------------------------------------------------------------------------
// RpcOutputListModel
// ---------------------------------------------------------------------------

RpcOutputListModel::RpcOutputListModel(execution::Executor* drop_executor, QObject* parent)
    : QAbstractListModel(parent), m_drop_executor(drop_executor)
{
}

RpcOutputListModel::~RpcOutputListModel()
{
    if (m_drop_executor && !m_rows.isEmpty()) {
        execution::DropOffGui(*m_drop_executor, std::move(m_rows));
    }
}

int RpcOutputListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant RpcOutputListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
    const Row& r = m_rows.at(index.row());
    switch (role) {
    case TimestampRole:    return r.timestamp;
    case ContentRole:      return r.contentHtml;
    case PlainContentRole: return r.contentPlain;
    case CategoryRole:     return r.category;
    case EntryRole:        return r.entry;
    case CommandRole:      return r.command;
    case WalletNameRole:   return r.walletName;
    }
    return {};
}

QHash<int, QByteArray> RpcOutputListModel::roleNames() const
{
    return {
        {TimestampRole,    "timestamp"},
        {ContentRole,      "content"},
        {PlainContentRole, "plainContent"},
        {CategoryRole,     "category"},
        {EntryRole,        "entry"},
        {CommandRole,      "command"},
        {WalletNameRole,   "walletName"},
    };
}

QVariantMap RpcOutputListModel::get(int row) const
{
    if (row < 0 || row >= m_rows.size()) return {};
    const Row& r = m_rows.at(row);
    return QVariantMap{
        {QStringLiteral("timestamp"),    r.timestamp},
        {QStringLiteral("content"),      r.contentHtml},
        {QStringLiteral("plainContent"), r.contentPlain},
        {QStringLiteral("category"),     r.category},
        {QStringLiteral("entry"),        r.entry},
        {QStringLiteral("command"),      r.command},
        {QStringLiteral("walletName"),   r.walletName},
    };
}

QString RpcOutputListModel::plainTextAt(int row) const
{
    if (row < 0 || row >= m_rows.size()) return {};
    return m_rows.at(row).contentPlain;
}

const RpcOutputListModel::Row* RpcOutputListModel::rowAt(int row) const
{
    if (row < 0 || row >= m_rows.size()) return nullptr;
    return &m_rows.at(row);
}

void RpcOutputListModel::appendLines(const QString& timestamp,
                                     const QVector<OutputLine>& lines,
                                     int category,
                                     const QString& command,
                                     const QString& wallet_name)
{
    if (lines.isEmpty()) return;

    // A single reply can exceed the cap on its own; keep only its tail.
    const int keep = std::min<int>(lines.size(), kMaxRows);
    const int skipped = lines.size() - keep;

    if (m_rows.size() + keep > kMaxRows) {
        int to_remove = m_rows.size() + keep - kMaxRows;
        // Drop the rest of an entry the cut runs through, so no entry is left
        // without its first rows.
        while (to_remove < m_rows.size() && m_rows.at(to_remove).entry == m_rows.at(to_remove - 1).entry) {
            ++to_remove;
        }
        beginRemoveRows({}, 0, to_remove - 1);
        m_rows.remove(0, to_remove);
        endRemoveRows();
    }

    // One insert signal for the whole block, not one per line.
    const int first = m_rows.size();
    const int entry = m_next_entry++;
    beginInsertRows({}, first, first + keep - 1);
    m_rows.reserve(first + keep);
    for (int i = skipped; i < lines.size(); ++i) {
        m_rows.append(Row{i == skipped ? timestamp : QString{},
                          lines.at(i).html, lines.at(i).plain, category, entry,
                          command, wallet_name});
    }
    endInsertRows();
    Q_EMIT countChanged();
}

void RpcOutputListModel::resetAll()
{
    if (m_rows.isEmpty()) return;
    beginResetModel();
    QVector<Row> dropped;
    dropped.swap(m_rows);
    endResetModel();
    if (m_drop_executor) {
        execution::DropOffGui(*m_drop_executor, std::move(dropped));
    }
    Q_EMIT countChanged();
}

// ---------------------------------------------------------------------------
// Reply formatting helpers
// ---------------------------------------------------------------------------

namespace {

using OutputLine = RpcOutputListModel::OutputLine;

bool IsCollapsible(QChar c) { return c.isSpace() && c != QChar::Nbsp; }

/**
 * Accumulates output a line at a time, in two representations: HTML for the
 * delegate, and the plain text that HTML renders to. Recording the plain text
 * here beats deriving it later by stripping tags, which would have to reproduce
 * Qt's HTML-to-document mapping exactly for search offsets to line up.
 */
class LineSink
{
public:
    /** Tags, which render to nothing. */
    void markup(const QString& html) { m_html += html; }

    /** Characters needing no escaping, e.g. JSON punctuation. */
    void raw(QLatin1String chars) { m_html += chars; m_plain += chars; }
    void raw(QChar c) { m_html += c; m_plain += c; }

    /**
     * Arbitrary text, escaped in the markup. The renderer collapses each run
     * of whitespace to one space, so all but the last of a run are emitted as
     * &nbsp; (the whole run at the start of a line, where it is indentation).
     */
    void text(const QString& t)
    {
        int i = 0;
        while (i < t.size()) {
            int j = i;
            if (IsCollapsible(t.at(i))) {
                while (j < t.size() && IsCollapsible(t.at(j))) ++j;
                const bool at_line_start = m_plain.isEmpty();
                indent(j - i - (at_line_start ? 0 : 1));
                if (!at_line_start) raw(QLatin1Char(' '));
            } else {
                while (j < t.size() && !IsCollapsible(t.at(j))) ++j;
                const QString chunk = t.mid(i, j - i);
                m_html += chunk.toHtmlEscaped();
                m_plain += QString{chunk}.replace(QChar::Nbsp, QLatin1Char(' '));
            }
            i = j;
        }
    }

    void indent(int count)
    {
        for (int i = 0; i < count; ++i) {
            m_html += QStringLiteral("&nbsp;");
            m_plain += QLatin1Char(' ');
        }
    }

    void newLine()
    {
        m_lines.append(OutputLine{m_html, m_plain});
        m_html.clear();
        m_plain.clear();
    }

    QVector<OutputLine> take()
    {
        newLine();
        return std::move(m_lines);
    }

private:
    QString m_html;
    QString m_plain;
    QVector<OutputLine> m_lines;
};

QVector<OutputLine> EscapeToLines(const QString& text)
{
    LineSink out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        out.text(lines.at(i));
        if (i + 1 < lines.size()) out.newLine();
    }
    return out.take();
}

void AppendValue(LineSink& out, const UniValue& value)
{
    struct Frame {
        const UniValue* value;
        size_t next{0};
    };
    std::vector<Frame> stack{{&value}};
    while (!stack.empty()) {
        auto& frame{stack.back()};
        const auto& current{*frame.value};
        const bool object{current.isObject()};
        if (object || current.isArray()) {
            if (frame.next == 0) {
                if (current.empty()) {
                    out.raw(object ? QLatin1String("{}") : QLatin1String("[]"));
                    stack.pop_back();
                    continue;
                }
                out.raw(object ? QLatin1Char('{') : QLatin1Char('['));
                out.newLine();
            } else {
                if (frame.next < current.size()) out.raw(QLatin1Char(','));
                out.newLine();
            }
            if (frame.next == current.size()) {
                out.indent(static_cast<int>(stack.size() - 1) * 2);
                out.raw(object ? QLatin1Char('}') : QLatin1Char(']'));
                stack.pop_back();
                continue;
            }
            out.indent(static_cast<int>(stack.size()) * 2);
            if (object) {
                out.markup(QStringLiteral("<span class='rpc-key'>"));
                out.raw(QLatin1Char('"'));
                out.text(QString::fromStdString(current.getKeys()[frame.next]));
                out.raw(QLatin1Char('"'));
                out.markup(QStringLiteral("</span>"));
                out.raw(QLatin1String(": "));
            }
            const auto* child{&current.getValues()[frame.next++]};
            stack.push_back({child});
            continue;
        }
        switch (current.getType()) {
        case UniValue::VSTR:
            out.raw(QLatin1Char('"'));
            out.text(QString::fromStdString(current.get_str()));
            out.raw(QLatin1Char('"'));
            break;
        case UniValue::VNUM:
            out.text(QString::fromStdString(current.getValStr()));
            break;
        case UniValue::VBOOL:
            out.raw(current.get_bool() ? QLatin1String("true") : QLatin1String("false"));
            break;
        case UniValue::VNULL:
            out.raw(QLatin1String("null"));
            break;
        case UniValue::VOBJ:
        case UniValue::VARR:
            break; // Containers are handled above.
        }
        stack.pop_back();
    }
}

QVector<OutputLine> FormatJsonReply(const std::string& raw)
{
    UniValue v;
    if (!v.read(raw) ||
        (v.getType() != UniValue::VOBJ && v.getType() != UniValue::VARR)) {
        return EscapeToLines(QString::fromStdString(raw));
    }
    LineSink out;
    AppendValue(out, v);
    return out.take();
}

struct RpcExecutionResult {
    int category{RpcConsoleModel::CMD_REPLY};
    QVector<OutputLine> lines;
};

RpcExecutionResult ExecuteAndFormatRpc(interfaces::Node& node,
                                       const QString& command,
                                       const QString& wallet_name)
{
    try {
        std::string executable_command = command.toStdString() + "\n";

        if (command.trimmed().compare(QLatin1String("help-console"), Qt::CaseInsensitive) == 0) {
            const QString help = RpcConsoleModel::tr(
                "\n"
                "This console accepts RPC commands using the standard syntax.\n"
                "   example:    getblockhash 0\n\n"
                "This console can also accept RPC commands using the parenthesized syntax.\n"
                "   example:    getblockhash(0)\n\n"
                "Commands may be nested when specified with the parenthesized syntax.\n"
                "   example:    getblock(getblockhash(0) 1)\n\n"
                "A space or a comma can be used to delimit arguments for either syntax.\n"
                "   example:    getblockhash 0\n"
                "               getblockhash,0\n\n"
                "Named results can be queried with a non-quoted key string in brackets.\n"
                "   example:    getblock(getblockhash(0) 1)[tx]\n\n"
                "Results without keys can be queried with an integer in brackets.\n"
                "   example:    getblock(getblockhash(0),1)[tx][0]\n\n");
            return {RpcConsoleModel::CMD_REPLY, EscapeToLines(help)};
        }

        std::string result;
        if (!RpcCommandExecutor::RPCExecuteCommandLine(node, result, executable_command, nullptr, wallet_name)) {
            return {RpcConsoleModel::CMD_ERROR,
                    EscapeToLines(RpcConsoleModel::tr("Parse error: unbalanced ' or \""))};
        }
        static constexpr size_t MAX_RESULT_CHARS = 50'000;
        if (result.size() > MAX_RESULT_CHARS) {
            size_t slice_end = result.size();
            if (slice_end > MAX_RESULT_CHARS * 4) {
                slice_end = MAX_RESULT_CHARS * 4;
                // Back up over UTF-8 continuation bytes so we never split a code point.
                while (slice_end > 0 && (static_cast<unsigned char>(result[slice_end]) & 0xC0) == 0x80) {
                    --slice_end;
                }
            }
            const QString prefix = QString::fromUtf8(result.data(), static_cast<qsizetype>(slice_end));
            if (result.size() > MAX_RESULT_CHARS * 4 || prefix.size() > static_cast<qsizetype>(MAX_RESULT_CHARS)) {
                qsizetype cut = std::min(prefix.size(), static_cast<qsizetype>(MAX_RESULT_CHARS));
                if (cut > 0 && prefix.at(cut - 1).isHighSurrogate()) {
                    --cut;
                }
                QString truncated = prefix.left(cut);
                truncated += QLatin1Char('\n') + RpcConsoleModel::tr(
                    "[Output truncated at %1 characters. Use bitcoin-cli for the full result.]").arg(MAX_RESULT_CHARS);
                return {RpcConsoleModel::CMD_REPLY, EscapeToLines(truncated)};
            }
        }
        return {RpcConsoleModel::CMD_REPLY, FormatJsonReply(result)};
    } catch (UniValue& obj_error) {
        try {
            const int code = obj_error.find_value("code").getInt<int>();
            const std::string message = obj_error.find_value("message").get_str();
            const QString msg = QString::fromStdString(message) + QStringLiteral(" (code ") + QString::number(code) + QLatin1Char(')');
            return {RpcConsoleModel::CMD_ERROR, EscapeToLines(msg)};
        } catch (const std::runtime_error&) {
            return {RpcConsoleModel::CMD_ERROR, EscapeToLines(QString::fromStdString(obj_error.write()))};
        }
    } catch (const std::exception& e) {
        return {RpcConsoleModel::CMD_ERROR,
                EscapeToLines(RpcConsoleModel::tr("Error: %1").arg(QString::fromStdString(e.what())))};
    }
}

using ParsedCall = RpcCommandExecutor::ParsedCall;

bool IsStandaloneStop(const std::optional<ParsedCall>& call)
{
    // Core's method names are case sensitive, and `stop 1000` keeps its
    // ordinary meaning as an RPC call with an argument.
    return call && call->method == "stop" && call->args.empty();
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// RpcConsoleModel
// ---------------------------------------------------------------------------

RpcConsoleModel::RpcConsoleModel(NodeSession& session, QObject* parent)
    : QObject(parent),
      m_session(session),
      m_command_task(session.consoleExecutor(), execution::SingleFlightPolicy::RejectIfBusy),
      // A scan blocks the console strand, so its abort runs on the normal node strand.
      m_abort_task(session.normalExecutor(), execution::SingleFlightPolicy::RejectIfBusy),
      m_commands_list_task(session.consoleExecutor(), execution::SingleFlightPolicy::Coalesce),
      m_output_model(&session.pool())
{
}

RpcConsoleModel::~RpcConsoleModel()
{
    m_command_task.stop();
    m_abort_task.stop();
    m_commands_list_task.stop();
}

void RpcConsoleModel::appendFormattedRow(const QString& time, int category, const QString& rawText,
                                         const QString& command, const QString& wallet_name)
{
    m_output_model.appendLines(time, EscapeToLines(rawText), category, command, wallet_name);
}

void RpcConsoleModel::appendHistory(const QString& filtered_cmd, const QString& wallet_name)
{
    if (m_history.isEmpty() || m_history.last().command != filtered_cmd || m_history.last().wallet_name != wallet_name) {
        m_history.append(HistoryEntry{filtered_cmd, wallet_name});
        if (m_history.size() > HISTORY_MAX) {
            m_history.removeFirst();
        }
    }
    m_history_idx = -1;
    m_pending_text.clear();
}

void RpcConsoleModel::updateExecuting()
{
    // Another ordinary command waits until both the scan and its abort return.
    setExecuting(m_command_running || m_abort_running);
}

bool RpcConsoleModel::submitCommand(const QString& command, const QString& wallet_name)
{
    if (m_stopping) return false;
    const QString trimmed_command = command.trimmed();
    if (trimmed_command.isEmpty()) return false;

    std::string filtered;
    std::string dummy;
    const QString time = QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss"));
    try {
        if (!RpcCommandExecutor::RPCParseCommandLine(nullptr, dummy, trimmed_command.toStdString() + "\n",
                                                     false, &filtered)) {
            appendFormattedRow(time, CMD_ERROR, tr("Parse error: unbalanced ' or \""));
            return true;
        }
    } catch (const std::runtime_error& e) {
        appendFormattedRow(time, CMD_ERROR,
                           tr("Error: %1").arg(QString::fromStdString(e.what())));
        return true;
    }
    const QString filtered_cmd = QString::fromStdString(filtered).trimmed();
    const auto call = RpcCommandExecutor::ParseStandaloneCall(trimmed_command.toStdString());

    // Standalone stop requests the same coordinated shutdown as Quit, even
    // while another command runs. It leaves no output or history.
    if (IsStandaloneStop(call)) {
        Q_EMIT quitRequested();
        return true;
    }

    if (m_executing) {
        // While a scan runs, accept only its matching standalone abort.
        if (!call || !m_command_running || m_abort_running || !m_active_scan) return false;
        const auto aborted_kind = [&] {
            const auto& method = call->method;
            const auto& args = call->args;
            if (method == "abortrescan" && args.empty()) return ScanKind::WalletRescan;
            if (method == "scantxoutset" && args.size() == 1 && args[0] == "abort") return ScanKind::UtxoScan;
            if (method == "scanblocks" && args.size() == 1 && args[0] == "abort") return ScanKind::BlockFilterScan;
            return ScanKind::None;
        }();
        if (aborted_kind == ScanKind::None || aborted_kind != m_active_scan->kind) return false;
        if (aborted_kind == ScanKind::WalletRescan) {
            // Core finds the wallet by endpoint and has no request ID, so the
            // abort must name the same wallet the rescan runs in.
            if (m_active_scan->wallet_name.isEmpty()) {
                setRecallWarning(tr("The running rescan has no selected wallet, so it can't be stopped from here."));
                return false;
            }
            if (wallet_name != m_active_scan->wallet_name) {
                setRecallWarning(tr("The running rescan is in \"%1\". Select that wallet to stop it.")
                                     .arg(m_active_scan->wallet_name));
                return false;
            }
        }
        return submitAbort(aborted_kind, trimmed_command, filtered_cmd, wallet_name, time);
    }

    if (m_pending_wallet_confirmation.has_value()
        && m_pending_wallet_confirmation->command == filtered_cmd
        && m_pending_wallet_confirmation->original_wallet != wallet_name
        && m_pending_wallet_confirmation->warned_target_wallet != wallet_name) {
        const QString previous_wallet = m_pending_wallet_confirmation->original_wallet;
        m_pending_wallet_confirmation->warned_target_wallet = wallet_name;
        if (wallet_name.isEmpty()) {
            setRecallWarning(tr("Recalled command last ran in \"%1\", but no wallet is selected. Press Enter again to run without a wallet.")
                                 .arg(previous_wallet));
        } else if (previous_wallet.isEmpty()) {
            setRecallWarning(tr("Recalled command last ran without a wallet, but \"%1\" is selected. Press Enter again to run in \"%1\".")
                                 .arg(wallet_name));
        } else {
            setRecallWarning(tr("Recalled command last ran in \"%1\", not \"%2\". Press Enter again to run in \"%2\".")
                                 .arg(previous_wallet, wallet_name));
        }
        return false;
    }

    setRecallWarning(QString{});
    m_pending_wallet_confirmation.reset();
    m_pending_draft_wallet_confirmation.reset();

    appendHistory(filtered_cmd, wallet_name);

    if (m_last_wallet_name != wallet_name) {
        if (!wallet_name.isEmpty()) {
            appendFormattedRow(time, CMD_REQUEST,
                               tr("Executing command using \"%1\" wallet").arg(wallet_name));
        } else {
            appendFormattedRow(time, CMD_REQUEST, tr("Executing command without any wallet"));
        }
        m_last_wallet_name = wallet_name;
    }

    appendFormattedRow(time, CMD_REQUEST, filtered_cmd, filtered_cmd, wallet_name);

    // Only standalone calls are abortable. Nested expressions, importdescriptors
    // and restorewallet keep the ordinary path.
    const ScanKind started_kind = [&] {
        if (!call) return ScanKind::None;
        const auto& method = call->method;
        const auto& args = call->args;
        if (method == "rescanblockchain") return ScanKind::WalletRescan;
        if (method == "scantxoutset" && !args.empty() && args[0] == "start") return ScanKind::UtxoScan;
        if (method == "scanblocks" && !args.empty() && args[0] == "start") return ScanKind::BlockFilterScan;
        return ScanKind::None;
    }();
    auto running = std::make_shared<std::atomic_bool>(false);
    if (started_kind != ScanKind::None) {
        m_active_scan = ActiveScan{started_kind, wallet_name, running};
    } else {
        m_active_scan.reset();
    }
    m_command_running = true;
    updateExecuting();

    const auto finish = [this] {
        m_command_running = false;
        m_active_scan.reset();
        updateExecuting();
    };
    const bool accepted = m_session.run(m_command_task,
        [trimmed_command, wallet_name, running](interfaces::Node& node) {
            running->store(true, std::memory_order_release);
            const auto done = qScopeGuard([running] { running->store(false, std::memory_order_release); });
            return ExecuteAndFormatRpc(node, trimmed_command, wallet_name);
        },
        [this, finish](RpcExecutionResult res) {
            if (m_stopping) return;
            const QString reply_time = QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss"));
            // The scan's own reply, including any partial result, stays separate
            // from the abort reply.
            m_output_model.appendLines(reply_time, res.lines, res.category);
            finish();
        },
        [this, finish](std::exception_ptr) {
            if (!m_stopping) finish();
        });
    if (!accepted) {
        finish();
        return false;
    }
    return true;
}

bool RpcConsoleModel::submitAbort(ScanKind kind, const QString& command, const QString& filtered_cmd,
                                  const QString& wallet_name, const QString& time)
{
    // A wallet abort goes to the rescan's pinned wallet; scan aborts are node-wide.
    const QString endpoint = kind == ScanKind::WalletRescan ? m_active_scan->wallet_name : QString{};
    const auto running = m_active_scan->running;
    const bool accepted = m_session.run(m_abort_task,
        [command, endpoint, running](interfaces::Node& node) {
            // The abort may have queued behind other node work. Recheck that the
            // original call is still running before asking Core to abort.
            if (!running->load(std::memory_order_acquire)) {
                return RpcExecutionResult{RpcConsoleModel::CMD_ERROR,
                                          EscapeToLines(RpcConsoleModel::tr("The scan already finished."))};
            }
            return ExecuteAndFormatRpc(node, command, endpoint);
        },
        [this](RpcExecutionResult res) {
            if (m_stopping) return;
            const QString reply_time = QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss"));
            m_output_model.appendLines(reply_time, res.lines, res.category);
            // If the scan continues, another abort may be tried.
            m_abort_running = false;
            updateExecuting();
        },
        [this](std::exception_ptr) {
            if (m_stopping) return;
            m_abort_running = false;
            updateExecuting();
        });
    if (!accepted) return false;

    m_abort_running = true;
    setRecallWarning(QString{});
    appendHistory(filtered_cmd, wallet_name);
    appendFormattedRow(time, CMD_REQUEST, filtered_cmd, filtered_cmd, wallet_name);
    updateExecuting();
    return true;
}

QString RpcConsoleModel::recallCommandRow(int row)
{
    const auto* entry = m_output_model.rowAt(row);
    if (!entry || entry->command.isEmpty()) return {};
    m_history_idx = -1;
    m_pending_text.clear();
    m_pending_draft_wallet_confirmation.reset();
    m_pending_wallet_confirmation = PendingWalletConfirmation{entry->command, entry->walletName, std::nullopt};
    setRecallWarning(QString{});
    return entry->command;
}

QString RpcConsoleModel::browseHistory(int direction, const QString& currentText)
{
    if (m_history.isEmpty()) return currentText;

    if (m_history_idx == -1) {
        m_pending_text = currentText;
        m_pending_draft_wallet_confirmation = m_pending_wallet_confirmation;
    }

    int new_idx = m_history_idx + direction;
    if (new_idx < 0) {
        m_history_idx = -1;
        m_pending_wallet_confirmation = m_pending_draft_wallet_confirmation;
        if (m_pending_wallet_confirmation.has_value()) {
            m_pending_wallet_confirmation->warned_target_wallet.reset();
        }
        m_pending_draft_wallet_confirmation.reset();
        setRecallWarning(QString{});
        return m_pending_text;
    }
    if (new_idx >= m_history.size()) {
        new_idx = m_history.size() - 1;
    }
    m_history_idx = new_idx;
    const HistoryEntry& entry = m_history.at(m_history.size() - 1 - m_history_idx);
    m_pending_wallet_confirmation = PendingWalletConfirmation{entry.command, entry.wallet_name, std::nullopt};
    setRecallWarning(QString{});
    return entry.command;
}

void RpcConsoleModel::resetHistoryNavigation()
{
    m_history_idx = -1;
    m_pending_text.clear();
    m_pending_draft_wallet_confirmation.reset();
    m_pending_wallet_confirmation.reset();
    setRecallWarning(QString{});
}

void RpcConsoleModel::clear()
{
    m_output_model.resetAll();
}

void RpcConsoleModel::onNodeInitialized()
{
    if (m_stopping) return;
    // Best-effort command-completion refresh; rejected only while closing.
    (void)m_session.run(m_commands_list_task,
        [](interfaces::Node& node) {
            std::vector<std::string> cmds = node.listRpcCommands();
            QStringList list;
            list.reserve(static_cast<int>(cmds.size() * 2 + 1));
            for (const auto& c : cmds) {
                const QString q = QString::fromStdString(c);
                list.append(q);
                list.append(QStringLiteral("help ") + q);
            }
            list.append(QStringLiteral("help-console"));
            list.sort(Qt::CaseInsensitive);
            list.removeDuplicates();
            return list;
        },
        [this](QStringList list) {
            if (m_stopping) return;
            m_available_commands = std::move(list);
            Q_EMIT availableCommandsChanged();
        });
}

void RpcConsoleModel::setExecuting(bool executing)
{
    if (m_executing != executing) {
        m_executing = executing;
        Q_EMIT executingChanged();
    }
}

void RpcConsoleModel::setRecallWarning(const QString& warning)
{
    if (m_recall_warning != warning) {
        m_recall_warning = warning;
        Q_EMIT recallWarningChanged();
    }
}

void RpcConsoleModel::beginShutdown()
{
    if (m_stopping) return;
    m_stopping = true;
    m_command_task.stop();
    m_abort_task.stop();
    m_commands_list_task.stop();
}
