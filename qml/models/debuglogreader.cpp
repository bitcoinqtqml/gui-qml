// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/debuglogreader.h>

#include <logging.h>

#include <algorithm>
#include <utility>

#include <QDateTime>
#include <QFile>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

static const QRegularExpression TIMESTAMP_RX(
    QStringLiteral(R"(^(?:\[\*\]\s*)?(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2})(\.\d+)?Z\s*(.*)$)"));
static const QRegularExpression BRACKET_PREFIX_RX(
    QStringLiteral(R"(^\[([^\]]+)\]\s*)"));
static const QRegularExpression LEGACY_LEVEL_RX(
    QStringLiteral(R"(^(ERROR|WARNING):\s*(.*)$)"),
    QRegularExpression::CaseInsensitiveOption);

namespace {
constexpr qint64 TAIL_READ_BLOCK_SIZE{64 * 1024};
constexpr qint64 FILE_ANCHOR_SIZE{256};
constexpr qint64 MAX_DELTA_BYTES{8 * 1024 * 1024};

QByteArray ReadAnchor(QFile& file, qint64 file_size)
{
    const qint64 anchor_size = std::min(file_size, FILE_ANCHOR_SIZE);
    if (anchor_size <= 0 || !file.seek(file_size - anchor_size)) return {};
    return file.read(anchor_size);
}

bool IsLogLevel(const QString& value)
{
    static const QSet<QString> levels{
        QStringLiteral("trace"),
        QStringLiteral("debug"),
        QStringLiteral("info"),
        QStringLiteral("warning"),
        QStringLiteral("error"),
    };
    return levels.contains(value);
}

bool IsLogCategory(const QString& value)
{
    static const QSet<QString> categories = [] {
        QSet<QString> result{QStringLiteral("all")};
        for (const LogCategory& category : LogInstance().LogCategoriesList()) {
            result.insert(QString::fromStdString(category.category));
        }
        return result;
    }();
    return categories.contains(value);
}

} // namespace

DebugLogReader::ReadResult DebugLogReader::read(int load_limit,
                                                quint64 revision,
                                                const std::atomic_bool& cancelled,
                                                const ChunkReadHook& on_chunk_read)
{
    if (cancelled.load(std::memory_order_acquire)) return {};
    Cursor next;
    auto result = m_cursor.file_size < 0 || revision != m_revision
        ? readTail(load_limit, next, cancelled, on_chunk_read)
        : readDelta(load_limit, next, cancelled, on_chunk_read);
    if (result.file_opened && !cancelled.load(std::memory_order_acquire)) {
        m_cursor = std::move(next);
        m_revision = revision;
    }
    return result;
}

DebugLogReader::ReadResult DebugLogReader::readDelta(int load_limit,
                                                     Cursor& next,
                                                     const std::atomic_bool& cancelled,
                                                     const ChunkReadHook& on_chunk_read) const
{
    const QString path_str = QString::fromStdString(m_path.utf8string());
    QFile file(path_str);
    ReadResult result;
    if (!file.open(QIODevice::ReadOnly)) {
        result.error_message = fs::exists(m_path)
            ? QObject::tr("Could not open debug log file: %1").arg(path_str)
            : QObject::tr("Debug log file not found: %1").arg(path_str);
        return result;
    }
    result.file_opened = true;

    // Validate bytes at the old end-of-file before trusting the saved offset.
    // This detects truncation and the common rotate-and-recreate case without
    // relying on platform-specific inode APIs. On failure, rebuild from a
    // bounded tail snapshot.
    const qint64 snapshot_size = file.size();
    bool continuity_valid = snapshot_size >= m_cursor.file_size
        && m_cursor.trailing_partial.size() <= m_cursor.file_size;
    if (continuity_valid && m_cursor.file_size > 0) {
        continuity_valid = !m_cursor.file_anchor.isEmpty()
            && file.seek(m_cursor.file_size - m_cursor.file_anchor.size())
            && file.read(m_cursor.file_anchor.size()) == m_cursor.file_anchor;
    }
    if (!continuity_valid) {
        file.close();
        result = readTail(load_limit, next, cancelled, on_chunk_read);
        result.continuity_lost = result.file_opened;
        return result;
    }

    const qint64 appended_size = snapshot_size - m_cursor.file_size;
    if (appended_size > MAX_DELTA_BYTES
        || m_cursor.trailing_partial.size() > MAX_DELTA_BYTES - appended_size) {
        file.close();
        return readTail(load_limit, next, cancelled, on_chunk_read);
    }

    if (cancelled.load(std::memory_order_acquire)
        || !file.seek(m_cursor.file_size)) {
        return {};
    }
    const QByteArray appended = file.read(appended_size);
    if (appended.size() != appended_size) {
        file.close();
        result = readTail(load_limit, next, cancelled, on_chunk_read);
        result.continuity_lost = result.file_opened;
        return result;
    }

    QByteArray combined;
    qint64 combined_offset{m_cursor.file_size - m_cursor.trailing_partial.size()};
    if (m_cursor.discarding_oversized_line) {
        const qsizetype newline = appended.indexOf('\n');
        if (newline < 0) {
            result.full_snapshot = false;
            next.file_size = snapshot_size;
            next.file_anchor = ReadAnchor(file, snapshot_size);
            next.discarding_oversized_line = true;
            return result;
        }
        combined = appended.mid(newline + 1);
        combined_offset = m_cursor.file_size + newline + 1;
    } else {
        combined = m_cursor.trailing_partial + appended;
    }

    const qsizetype last_newline = combined.lastIndexOf('\n');
    result.full_snapshot = false;
    next.file_size = snapshot_size;
    next.file_anchor = ReadAnchor(file, snapshot_size);
    if (last_newline < 0) {
        if (combined.size() <= kMaxLogLineBytes) {
            next.trailing_partial = combined;
        } else {
            next.discarding_oversized_line = true;
        }
        return result;
    }

    const qsizetype complete_size = last_newline + 1;
    next.trailing_partial = combined.mid(complete_size);
    if (next.trailing_partial.size() > kMaxLogLineBytes) {
        next.trailing_partial.clear();
        next.discarding_oversized_line = true;
    }
    result.lines = ParseCompleteLines(
        combined.first(complete_size),
        combined_offset,
        std::min(load_limit, kMaxLoadLimit) + 1,
        cancelled);
    result.has_more_lines = result.lines.size() > load_limit;
    return result;
}

DebugLogReader::ReadResult DebugLogReader::readTail(int load_limit,
                                                    Cursor& next,
                                                    const std::atomic_bool& cancelled,
                                                    const ChunkReadHook& on_chunk_read) const
{
    ReadResult result;
    if (cancelled.load(std::memory_order_acquire)) return result;

    const QString path_str = QString::fromStdString(m_path.utf8string());
    QFile file(path_str);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error_message = fs::exists(m_path)
            ? QObject::tr("Could not open debug log file: %1").arg(path_str)
            : QObject::tr("Debug log file not found: %1").arg(path_str);
        return result;
    }

    result.file_opened = true;
    result.full_snapshot = true;
    next.file_size = file.size();
    next.file_anchor = ReadAnchor(file, next.file_size);

    // Find the final newline without accumulating the unfinished suffix on
    // every backward step. Bitcoin Core normally writes newline-terminated
    // entries, but the viewer can observe an in-progress or interrupted write.
    qint64 complete_end{-1};
    qint64 cursor = next.file_size;
    while (cursor > 0) {
        if (cancelled.load(std::memory_order_acquire)) return {};
        const qint64 start = std::max(qint64{0}, cursor - TAIL_READ_BLOCK_SIZE);
        if (!file.seek(start)) return {};
        const QByteArray chunk = file.read(cursor - start);
        if (chunk.size() != cursor - start) return {};
        if (cancelled.load(std::memory_order_acquire)) return {};
        const qsizetype last_newline = chunk.lastIndexOf('\n');
        if (last_newline >= 0) {
            complete_end = start + last_newline + 1;
            break;
        }
        cursor = start;
    }

    const qint64 partial_start = std::max(qint64{0}, complete_end);
    const qint64 partial_size = next.file_size - partial_start;
    if (partial_size > kMaxLogLineBytes) {
        next.discarding_oversized_line = true;
    } else if (partial_size > 0) {
        if (!file.seek(partial_start)) return {};
        next.trailing_partial = file.read(partial_size);
        if (next.trailing_partial.size() != partial_size) return {};
    }
    if (complete_end < 0) {
        return result;
    }

    const int target = std::min(load_limit, kMaxLoadLimit) + 1;
    QList<LogLine> newest_first;
    newest_first.reserve(target);
    QByteArray carry;
    bool discarding_oversized_line{false};
    cursor = complete_end;

    // Process complete lines from newest to oldest. At most one boundary-
    // spanning line is carried. If it exceeds the viewer limit, discard its
    // remaining prefix until the preceding newline restores framing.
    while (cursor > 0 && newest_first.size() < target) {
        if (cancelled.load(std::memory_order_acquire)) return {};
        const qint64 start = std::max(qint64{0}, cursor - TAIL_READ_BLOCK_SIZE);
        if (!file.seek(start)) return {};
        const QByteArray chunk = file.read(cursor - start);
        if (chunk.size() != cursor - start) return {};
        if (on_chunk_read) on_chunk_read(cancelled);
        if (cancelled.load(std::memory_order_acquire)) return {};

        QByteArray data;
        if (discarding_oversized_line) {
            const qsizetype preceding_newline = chunk.lastIndexOf('\n');
            if (preceding_newline < 0) {
                cursor = start;
                continue;
            }
            data = chunk.first(preceding_newline + 1);
            discarding_oversized_line = false;
        } else {
            data = chunk + carry;
        }

        QByteArray complete_segment;
        qint64 segment_offset{start};
        if (start == 0) {
            complete_segment = data;
            carry.clear();
        } else {
            const qsizetype first_newline = data.indexOf('\n');
            if (first_newline < 0) {
                if (data.size() > kMaxLogLineBytes) {
                    carry.clear();
                    discarding_oversized_line = true;
                } else {
                    carry = data;
                }
                cursor = start;
                continue;
            }
            complete_segment = data.mid(first_newline + 1);
            segment_offset = start + first_newline + 1;
            carry = data.first(first_newline + 1);
            if (carry.size() > kMaxLogLineBytes) {
                carry.clear();
                discarding_oversized_line = true;
            }
        }

        QList<LogLine> parsed = ParseCompleteLines(
            complete_segment,
            segment_offset,
            target - newest_first.size(),
            cancelled);
        if (cancelled.load(std::memory_order_acquire)) return {};
        newest_first.append(std::move(parsed));
        cursor = start;
    }

    result.has_more_lines = newest_first.size() > load_limit;
    if (newest_first.size() > load_limit) newest_first.removeLast();
    result.lines = std::move(newest_first);
    return result;
}

QList<DebugLogReader::LogLine> DebugLogReader::ParseCompleteLines(
    const QByteArray& bytes,
    qint64 base_offset,
    int max_filtered_lines,
    const std::atomic_bool& cancelled)
{
    QList<LogLine> result;
    result.reserve(std::min<int>(max_filtered_lines, 1024));
    qsizetype scan_end = bytes.size();
    while (scan_end > 0 && result.size() < max_filtered_lines) {
        if (cancelled.load(std::memory_order_acquire)) return {};
        const qsizetype terminator = bytes.at(scan_end - 1) == '\n'
            ? scan_end - 1
            : scan_end;
        const qsizetype previous_newline = terminator > 0
            ? bytes.lastIndexOf('\n', terminator - 1)
            : -1;
        const qsizetype start = previous_newline + 1;
        const qsizetype line_size = terminator - start;
        if (line_size <= kMaxLogLineBytes) {
            QByteArray raw = bytes.mid(start, line_size);
            if (raw.endsWith('\r')) raw.chop(1);

            LogLine entry;
            entry.source_offset = base_offset + start;
            QString raw_message;
            const QString line = QString::fromUtf8(raw);
            const QRegularExpressionMatch match = TIMESTAMP_RX.match(line);
            if (match.hasMatch()) {
                entry.timestamp = FormatTime(match.captured(1));
                raw_message = match.captured(3);
                if (line.startsWith(QLatin1String("[*]"))) {
                    raw_message.prepend(QStringLiteral("[*] "));
                }
            } else {
                raw_message = line;
            }
            PopulateParsedFields(entry, raw_message);
            if (!entry.message.isEmpty() || !entry.timestamp.isEmpty()) {
                result.append(std::move(entry));
            }
        }

        if (previous_newline < 0) break;
        scan_end = previous_newline + 1;
    }
    return result;
}

void DebugLogReader::PopulateParsedFields(LogLine& entry, const QString& raw_message)
{
    QString remaining = raw_message.trimmed();
    QStringList preserved_prefixes;
    entry.is_error = false;
    entry.is_warning = false;

    while (true) {
        const QRegularExpressionMatch prefix_match = BRACKET_PREFIX_RX.match(remaining);
        if (!prefix_match.hasMatch()) break;

        const QString original = QStringLiteral("[%1]").arg(prefix_match.captured(1));
        const QString value = prefix_match.captured(1).trimmed().toLower();
        bool recognised{false};

        if (IsLogLevel(value)) {
            entry.is_error = value == QLatin1String("error");
            entry.is_warning = value == QLatin1String("warning");
            recognised = true;
        } else {
            const qsizetype separator = value.indexOf(QLatin1Char(':'));
            if (separator > 0 && value.indexOf(QLatin1Char(':'), separator + 1) < 0) {
                const QString category = value.first(separator);
                const QString level = value.sliced(separator + 1);
                if (IsLogCategory(category) && IsLogLevel(level)) {
                    entry.is_error = level == QLatin1String("error");
                    entry.is_warning = level == QLatin1String("warning");
                    recognised = true;
                }
            } else if (IsLogCategory(value)) {
                recognised = true;
            }
        }

        if (!recognised) preserved_prefixes.append(original);
        remaining.remove(0, prefix_match.capturedLength());
        remaining = remaining.trimmed();
    }

    const QRegularExpressionMatch legacy_match = LEGACY_LEVEL_RX.match(remaining);
    if (legacy_match.hasMatch()) {
        entry.is_error = legacy_match.captured(1).compare(QLatin1String("ERROR"), Qt::CaseInsensitive) == 0;
        entry.is_warning = !entry.is_error;
        remaining = legacy_match.captured(2).trimmed();
    }

    if (!preserved_prefixes.isEmpty()) {
        remaining.prepend(preserved_prefixes.join(QLatin1Char(' ')) + QLatin1Char(' '));
    }
    entry.message = remaining.trimmed();
}

QString DebugLogReader::FormatTime(const QString& utc_seconds)
{
    const QDateTime utc_time = QDateTime::fromString(
        utc_seconds + QLatin1Char('Z'), Qt::ISODate);
    return utc_time.isValid()
        ? utc_time.toLocalTime().toString(QStringLiteral("HH:mm:ss"))
        : utc_seconds.right(8);
}
