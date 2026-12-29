// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_DEBUGLOGREADER_H
#define BITCOIN_QML_MODELS_DEBUGLOGREADER_H

#include <util/fs.h>

#include <QByteArray>
#include <QList>
#include <QString>

#include <atomic>
#include <functional>

// Stateful file reader. All reads for an instance are serialized by a single-flight AsyncTask.
class DebugLogReader
{
public:
    using ChunkReadHook = std::function<void(const std::atomic_bool&)>;
    //! Hard ceiling on loadLimit to protect against unbounded memory growth.
    static constexpr int kMaxLoadLimit = 50'000;

    //! Individual physical log lines larger than this are omitted from the
    //! in-app viewer. The debug.log file itself is never modified.
    static constexpr qsizetype kMaxLogLineBytes = 1024 * 1024;

    struct LogLine {
        QString message;
        QString timestamp;
        qint64  source_offset{-1}; // byte offset in debug.log (stable across appends)
        bool is_error{false};
        bool is_warning{false};

        bool operator==(const LogLine& o) const
        {
            return source_offset == o.source_offset
                && message == o.message
                && timestamp == o.timestamp
                && is_error == o.is_error
                && is_warning == o.is_warning;
        }
    };

    struct ReadResult {
        bool file_opened{false};
        QString error_message;
        //! A full snapshot is newest-first and contains at most loadLimit
        //! entries. A delta contains only newly completed lines, newest-first.
        QList<LogLine> lines;
        bool full_snapshot{true};
        bool continuity_lost{false};
        bool has_more_lines{false};
    };

    explicit DebugLogReader(const fs::path& path) : m_path(path) {}

    // A changed revision forces a bounded tail read even if subsequent
    // notifications replaced the original request in the coalescing task.
    ReadResult read(int load_limit,
                    quint64 revision,
                    const std::atomic_bool& cancelled,
                    const ChunkReadHook& on_chunk_read = {});

private:
    struct Cursor {
        qint64 file_size{-1};
        QByteArray trailing_partial;
        //! True after an unfinished line exceeds kMaxLogLineBytes. Subsequent
        //! bytes are ignored until its terminating newline restores framing.
        bool discarding_oversized_line{false};
        QByteArray file_anchor;
    };

    ReadResult readDelta(int load_limit,
                         Cursor& next,
                         const std::atomic_bool& cancelled,
                         const ChunkReadHook& on_chunk_read) const;
    ReadResult readTail(int load_limit,
                        Cursor& next,
                        const std::atomic_bool& cancelled,
                        const ChunkReadHook& on_chunk_read) const;

    //! Parse complete newline-terminated records, returning newest first.
    static QList<LogLine> ParseCompleteLines(const QByteArray& bytes,
                                             qint64 base_offset,
                                             int max_filtered_lines,
                                             const std::atomic_bool& cancelled);

    static void PopulateParsedFields(LogLine& entry, const QString& raw_message);
    static QString FormatTime(const QString& utc_seconds);

    const fs::path m_path;
    Cursor m_cursor;
    quint64 m_revision{0};
};

#endif // BITCOIN_QML_MODELS_DEBUGLOGREADER_H
