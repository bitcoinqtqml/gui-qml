// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_DEBUGLOGMODEL_H
#define BITCOIN_QML_MODELS_DEBUGLOGMODEL_H

#include <qml/asynctask.h>
#include <qml/models/debuglogreader.h>
#include <util/fs.h>

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QList>
#include <QString>
#include <QTimer>

#include <memory>

class UrlOpener;

//! List model for the in-app debug.log viewer.
//!
//! Exposes structured log records for the Debug Log V2 table:
//!   - MessageRole    — the message with recognised logging metadata removed
//!   - TimestampRole  — local wall-clock time preserving the file's precision
//!   - IsErrorRole    — true only for error-level records
//!   - IsWarningRole  — true only for warning-level records
//!
//! Pagination: only the most recent `loadLimit` lines are kept in memory.
//! Call loadMore() to increase the limit by 1000, up to kMaxLoadLimit.
//!
//! File watching: the model only watches the log while active and coalesces
//! rapid writes with a 500 ms debounce timer before calling refresh(). Reads
//! run on the shared thread pool through a single-flight AsyncTask, and only
//! the reader owns the file cursor.
class DebugLogModel : public QAbstractListModel
{
    Q_OBJECT

    Q_PROPERTY(bool hasMoreLines READ hasMoreLines NOTIFY hasMoreLinesChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(int  loadLimit   READ loadLimit    WRITE setLoadLimit   NOTIFY loadLimitChanged)
    Q_PROPERTY(QString filter   READ filter       WRITE setFilter      NOTIFY filterChanged)
    Q_PROPERTY(bool warningsAndErrorsOnly READ warningsAndErrorsOnly WRITE setWarningsAndErrorsOnly NOTIFY warningsAndErrorsOnlyChanged)
    Q_PROPERTY(QString openError READ openError   NOTIFY openErrorChanged)
    Q_PROPERTY(bool logAvailable READ logAvailable NOTIFY logAvailableChanged)
    Q_PROPERTY(bool canOpenLogFile READ canOpenLogFile NOTIFY canOpenLogFileChanged)
    Q_PROPERTY(bool fileLoggingEnabled READ fileLoggingEnabled CONSTANT)

public:
    enum Role {
        MessageRole = Qt::UserRole + 1,
        TimestampRole,
        IsErrorRole,
        IsWarningRole,
    };
    Q_ENUM(Role)

    static constexpr int kMaxLoadLimit = DebugLogReader::kMaxLoadLimit;
    static constexpr qsizetype kMaxLogLineBytes = DebugLogReader::kMaxLogLineBytes;

    //! log_path is the file the node writes to. Pass log_to_file = false when
    //! the node writes no log file (-nodebuglogfile): the model then reads
    //! nothing, since any file at log_path is left over from an earlier run.
    explicit DebugLogModel(execution::Executor& executor, const fs::path& log_path, const UrlOpener& url_opener, bool log_to_file = true, QObject* parent = nullptr);
    ~DebugLogModel() override;

    // QAbstractListModel interface
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool hasMoreLines() const { return m_has_more_lines; }

    bool active() const { return m_active; }
    void setActive(bool active);

    int loadLimit() const { return m_load_limit; }
    void setLoadLimit(int limit);

    QString filter() const { return m_filter; }
    void setFilter(const QString& filter);

    bool warningsAndErrorsOnly() const { return m_warnings_and_errors_only; }
    void setWarningsAndErrorsOnly(bool warnings_and_errors_only);

    //! Two failures can be pending, and they have deliberately different
    //! lifetimes.
    //!
    //! m_external_open_error is the outcome of a single user action (handing
    //! the log to another application). It is transient: it clears on a later
    //! successful openLogFile(), and on clearOpenError() when the page is
    //! re-entered, so a stale click failure does not follow the user around.
    //!
    //! m_open_error describes the state of the log itself (missing or
    //! unreadable). That state outlives any one visit, so it must survive
    //! navigation and is owned solely by the background reader.
    //!
    //! The action error wins while it is set, because it answers the question
    //! the user just asked.
    QString openError() const { return m_external_open_error.isEmpty() ? m_open_error : m_external_open_error; }

    //! False while the log cannot be read. Controls that only make sense
    //! against readable log content (searching and filtering) are disabled on this.
    bool logAvailable() const { return m_log_available; }

    //! True once a background read has confirmed the log file can be opened.
    //! Keeps the "Open debug.log" action disabled until availability is verified
    //! without flashing search/filter disabled on initial page entry.
    bool canOpenLogFile() const { return m_log_to_file && m_has_read_log && m_log_available; }

    //! False when the node writes no log file. That is the user's own setting,
    //! not a failure, so the page reports it as information.
    bool fileLoggingEnabled() const { return m_log_to_file; }

    Q_INVOKABLE void refresh(bool full_load = false);
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE bool openLogFile();
    //! Clear the external-open error. Called when re-entering the page so a
    //! stale openLogFile() failure does not persist across navigation; the
    //! banner reflects the last open attempt, not the log content.
    Q_INVOKABLE void clearOpenError();
    void stop();

Q_SIGNALS:
    void hasMoreLinesChanged();
    void activeChanged();
    void loadLimitChanged();
    void filterChanged();
    void warningsAndErrorsOnlyChanged();
    void openErrorChanged();
    void logAvailableChanged();
    void canOpenLogFileChanged();
    //! Emitted when new lines are appended during an auto-refresh.
    void newLinesAdded(int count);
    void refreshFinished();

private:
    friend class DebugLogModelTests;
    using LogLine = DebugLogReader::LogLine;
    using ReadResult = DebugLogReader::ReadResult;
    using ChunkReadHook = DebugLogReader::ChunkReadHook;

    void onReadCompleted(const ReadResult& result);
    void connectFileWatcher();
    void stopWatching();
    void watchLogPath();
    void buildDisplayLines(bool force_reset = false);
    void applyLines(QList<LogLine> lines, bool force_reset);
    bool applyDelta(QList<LogLine> lines);
    void applyDisplayLines(QList<LogLine> lines, bool force_reset);
    QList<LogLine> filteredLines(const QList<LogLine>& lines) const;

    fs::path m_log_path;
    bool m_log_to_file{true};

    //! All loaded lines stored chronologically (index 0 = oldest loaded).
    QList<LogLine> m_all_lines;

    //! Filtered subset of m_all_lines, also chronological.
    QList<LogLine> m_display_lines;

    QString m_filter;
    bool m_warnings_and_errors_only{false};
    int  m_load_limit{1000};
    bool m_has_more_lines{false};
    QString m_open_error;
    //! Failure from openLogFile() (open the log in an external application),
    //! kept separate from m_open_error, which the background reader owns and
    //! clears on any successful read.
    QString m_external_open_error;

    //! Whether the last background read could open the log. Starts true so the
    //! page does not flash a disabled state before the first read lands.
    bool m_log_available{true};
    //! True once at least one background read has completed, so openLogFile()
    //! waits for reader-confirmed availability without GUI-thread I/O.
    bool m_has_read_log{false};

    const UrlOpener& m_url_opener;

    execution::Executor& m_executor;
    std::shared_ptr<DebugLogReader> m_reader;
    execution::AsyncTask m_read_task;
    quint64 m_tail_revision{0};
    ChunkReadHook m_on_chunk_read;

    QFileSystemWatcher m_watcher;
    QTimer m_debounce;

    bool m_active{false};
    bool m_stopping{false};
};

#endif // BITCOIN_QML_MODELS_DEBUGLOGMODEL_H
