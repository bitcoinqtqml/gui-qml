// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/debuglogmodel.h>

#include <qml/urlopener.h>

#include <algorithm>
#include <utility>

#include <QFileInfo>
#include <QTimer>

DebugLogModel::DebugLogModel(execution::Executor& executor, const fs::path& log_path, const UrlOpener& url_opener, bool log_to_file, QObject* parent)
    : QAbstractListModel(parent)
    , m_log_path(log_path)
    , m_log_to_file(log_to_file)
    , m_url_opener(url_opener)
    , m_executor(executor)
    , m_reader(std::make_shared<DebugLogReader>(log_path))
    , m_read_task(m_executor, execution::SingleFlightPolicy::Coalesce)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(500);
    connect(&m_debounce, &QTimer::timeout, this, [this]() { refresh(); });

    connectFileWatcher();

    // The reader never runs without a log file, so the reason is stated up
    // front rather than reported as a missing file.
    if (!m_log_to_file) {
        m_open_error = tr("Writing the debug log to a file is turned off.");
        m_log_available = false;
    }
}

DebugLogModel::~DebugLogModel()
{
    stop();
    if (!m_all_lines.isEmpty()) {
        execution::DropOffGui(m_executor, std::move(m_all_lines));
    }
    if (!m_display_lines.isEmpty()) {
        execution::DropOffGui(m_executor, std::move(m_display_lines));
    }
}

int DebugLogModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return m_display_lines.size();
}

QVariant DebugLogModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_display_lines.size())
        return {};

    const LogLine& line = m_display_lines.at(index.row());
    switch (role) {
    case MessageRole:   return line.message;
    case TimestampRole: return line.timestamp;
    case IsErrorRole:   return line.is_error;
    case IsWarningRole: return line.is_warning;
    }
    return {};
}

QHash<int, QByteArray> DebugLogModel::roleNames() const
{
    return {
        {MessageRole,   "message"},
        {TimestampRole, "timestamp"},
        {IsErrorRole,   "isError"},
        {IsWarningRole, "isWarning"},
    };
}

void DebugLogModel::setLoadLimit(int limit)
{
    limit = std::clamp(limit, 1, kMaxLoadLimit);
    if (m_load_limit == limit) return;
    const int previous_limit = m_load_limit;
    m_load_limit = limit;
    Q_EMIT loadLimitChanged();

    if (m_all_lines.size() > m_load_limit) {
        QList<LogLine> retained = m_all_lines.last(m_load_limit);
        applyLines(std::move(retained), /*force_reset=*/false);
        const bool has_more = m_load_limit < kMaxLoadLimit;
        if (m_has_more_lines != has_more) {
            m_has_more_lines = has_more;
            Q_EMIT hasMoreLinesChanged();
        }
    }

    if (m_load_limit > previous_limit) refresh(/*full_load=*/true);
}

void DebugLogModel::setActive(bool active)
{
    if (m_active == active || m_stopping) return;

    m_active = active;
    Q_EMIT activeChanged();

    if (m_active) {
        watchLogPath();
        refresh();
        return;
    }

    // A completed read may have advanced the cursor before its GUI callback.
    // Rebuild the tail on reactivation if we discard that result.
    if (m_read_task.busy()) {
        ++m_tail_revision;
        m_read_task.cancel();
    }
    stopWatching();
}

void DebugLogModel::setFilter(const QString& filter)
{
    if (m_filter == filter) return;
    m_filter = filter;
    Q_EMIT filterChanged();
    // Cached rows remain observable while inactive, so keep the display
    // projection in sync even when the page is currently unloaded.
    buildDisplayLines(/*force_reset=*/true);
}

void DebugLogModel::setWarningsAndErrorsOnly(bool warnings_and_errors_only)
{
    if (m_warnings_and_errors_only == warnings_and_errors_only) return;
    m_warnings_and_errors_only = warnings_and_errors_only;
    Q_EMIT warningsAndErrorsOnlyChanged();
    buildDisplayLines(/*force_reset=*/true);
}

void DebugLogModel::refresh(bool full_load)
{
    // Keep a wider tail request across deactivation and coalesced notifications.
    if (full_load) ++m_tail_revision;
    if (!m_active || m_stopping || !m_log_to_file) return;

    // Coalesced best-effort read; rejected only when stopped or closing.
    (void)m_read_task.run(
        [reader = m_reader, limit = m_load_limit, revision = m_tail_revision, on_chunk_read = m_on_chunk_read](const std::atomic_bool& cancelled) {
            return reader->read(limit, revision, cancelled, on_chunk_read);
        },
        [this](const ReadResult& result) { onReadCompleted(result); });
}

void DebugLogModel::loadMore()
{
    if (m_load_limit >= kMaxLoadLimit) {
        if (m_has_more_lines) {
            m_has_more_lines = false;
            Q_EMIT hasMoreLinesChanged();
        }
        return;
    }
    m_load_limit = std::min(m_load_limit + 1000, kMaxLoadLimit);
    Q_EMIT loadLimitChanged();
    refresh(true);
}

bool DebugLogModel::openLogFile()
{
    const QString path_str = QString::fromStdString(m_log_path.utf8string());
    // Avoid synchronous filesystem I/O on the GUI thread: wait for at least
    // one background read and rely on m_log_available. With file logging off,
    // a stale file at the path must not be handed out either.
    if (!canOpenLogFile()) return false;
    const bool ok = m_url_opener.openLocalPath(path_str);
    if (!ok) {
        m_external_open_error = tr("Could not open debug log file. "
                                   "No application is associated with this file type.");
        Q_EMIT openErrorChanged();
        // Reconcile log availability asynchronously in case the file disappeared.
        refresh(/*full_load=*/false);
        return false;
    }
    if (!m_external_open_error.isEmpty()) {
        m_external_open_error.clear();
        Q_EMIT openErrorChanged();
    }
    return true;
}

void DebugLogModel::clearOpenError()
{
    if (m_external_open_error.isEmpty()) return;
    m_external_open_error.clear();
    Q_EMIT openErrorChanged();
}

void DebugLogModel::stop()
{
    if (m_stopping) return;

    m_stopping = true;
    stopWatching();
    m_read_task.stop();
}

// ── Private ──────────────────────────────────────────────────────────────────

void DebugLogModel::onReadCompleted(const ReadResult& result)
{
    if (!m_active || m_stopping) return;

    const bool was_can_open = canOpenLogFile();
    m_has_read_log = true;
    // Propagate open-error state from the background read.
    if (m_log_available != result.file_opened) {
        m_log_available = result.file_opened;
        Q_EMIT logAvailableChanged();
    }
    if (canOpenLogFile() != was_can_open) {
        Q_EMIT canOpenLogFileChanged();
    }
    if (!result.file_opened) {
        // If the log itself cannot be opened, drop any stale external-open
        // error (such as "no associated application") so the reader's missing
        // or unreadable log error is shown instead.
        const bool cleared_external = !m_external_open_error.isEmpty();
        if (cleared_external) m_external_open_error.clear();
        if (cleared_external || m_open_error != result.error_message) {
            m_open_error = result.error_message;
            Q_EMIT openErrorChanged();
        }
        watchLogPath();
        return;
    }
    if (!m_open_error.isEmpty()) {
        m_open_error.clear();
        Q_EMIT openErrorChanged();
    }
    // The file may have appeared since the watcher was registered.
    watchLogPath();

    int newly_completed{0};
    bool next_has_more{m_has_more_lines};
    bool force_reset{result.continuity_lost};

    if (result.full_snapshot) {
        QList<LogLine> next_lines = result.lines;
        if (next_lines.size() > m_load_limit) next_lines.resize(m_load_limit);
        // File reads are newest-first so the bounded tail can stop early;
        // the Debug Log V2 presentation is chronological.
        std::reverse(next_lines.begin(), next_lines.end());
        next_has_more = (result.has_more_lines || result.lines.size() > m_load_limit)
            && m_load_limit < kMaxLoadLimit;
        force_reset = force_reset || m_all_lines.isEmpty();
        applyLines(std::move(next_lines), force_reset);
    } else {
        newly_completed = result.lines.size();
        const bool pruned = applyDelta(result.lines);
        next_has_more = (m_has_more_lines || result.has_more_lines || pruned)
            && m_load_limit < kMaxLoadLimit;
    }

    if (m_has_more_lines != next_has_more) {
        m_has_more_lines = next_has_more;
        Q_EMIT hasMoreLinesChanged();
    }
    if (newly_completed > 0) {
        Q_EMIT newLinesAdded(std::min(newly_completed, m_load_limit));
    }

    if (!m_read_task.busy()) Q_EMIT refreshFinished();
}

void DebugLogModel::stopWatching()
{
    m_debounce.stop();
    const auto watched_files = m_watcher.files();
    if (!watched_files.isEmpty()) {
        m_watcher.removePaths(watched_files);
    }
    const auto watched_directories = m_watcher.directories();
    if (!watched_directories.isEmpty()) {
        m_watcher.removePaths(watched_directories);
    }
}

void DebugLogModel::connectFileWatcher()
{
    connect(&m_watcher, &QFileSystemWatcher::fileChanged,
            this, [this](const QString&) {
                if (!m_active || m_stopping) return;
                watchLogPath();
                m_debounce.start();
            });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged,
            this, [this](const QString&) {
                if (!m_active || m_stopping) return;
                watchLogPath();
                m_debounce.start();
            });
}

void DebugLogModel::watchLogPath()
{
    if (!m_active || m_stopping || !m_log_to_file) return;

    const QString path = QString::fromStdString(m_log_path.utf8string());
    if (path.isEmpty()) return;

    // Registration itself tells us if the file can be watched. Fall back
    // to its parent until creation or rotation makes it available again.
    if (m_watcher.files().contains(path) || m_watcher.addPath(path)) {
        const auto directories = m_watcher.directories();
        if (!directories.isEmpty()) m_watcher.removePaths(directories);
        return;
    }

    const QString parent_path = QFileInfo(path).absolutePath();
    if (!parent_path.isEmpty() && !m_watcher.directories().contains(parent_path)) {
        m_watcher.addPath(parent_path);
    }
}

QList<DebugLogModel::LogLine> DebugLogModel::filteredLines(
    const QList<LogLine>& lines) const
{
    QList<LogLine> filtered;
    filtered.reserve(lines.size());
    for (const LogLine& line : lines) {
        if (m_warnings_and_errors_only && !line.is_error && !line.is_warning) continue;
        if (!m_filter.isEmpty()) {
            const QString searchable = line.timestamp + QLatin1Char(' ')
                + (line.is_error ? QStringLiteral("error ")
                    : line.is_warning ? QStringLiteral("warning ")
                                      : QStringLiteral("regular "))
                + line.message;
            if (!searchable.contains(m_filter, Qt::CaseInsensitive)) continue;
        }
        filtered.append(line);
    }
    return filtered;
}

void DebugLogModel::applyLines(QList<LogLine> lines, bool force_reset)
{
    QList<LogLine> display = filteredLines(lines);
    if (force_reset) {
        beginResetModel();
        m_all_lines = std::move(lines);
        m_display_lines = std::move(display);
        endResetModel();
        return;
    }

    m_all_lines = std::move(lines);
    applyDisplayLines(std::move(display), /*force_reset=*/false);
}

bool DebugLogModel::applyDelta(QList<LogLine> lines)
{
    if (lines.isEmpty()) return false;

    const bool omitted_new_lines = lines.size() > m_load_limit;
    if (omitted_new_lines) lines.resize(m_load_limit);
    std::reverse(lines.begin(), lines.end());

    const int old_size = static_cast<int>(m_all_lines.size());
    const int new_size = static_cast<int>(lines.size());
    const int old_keep_count = std::min(
        old_size, std::max(0, m_load_limit - new_size));
    const int old_remove_count = old_size - old_keep_count;

    const int display_remove_count = old_remove_count > 0
        ? filteredLines(m_all_lines.first(old_remove_count)).size()
        : 0;

    QList<LogLine> display_insert = filteredLines(lines);
    if (display_remove_count > 0) {
        beginRemoveRows(QModelIndex{}, 0, display_remove_count - 1);
        m_display_lines.erase(m_display_lines.begin(),
                              m_display_lines.begin() + display_remove_count);
        endRemoveRows();
    }
    if (!display_insert.isEmpty()) {
        const int first = m_display_lines.size();
        beginInsertRows(QModelIndex{}, first, first + display_insert.size() - 1);
        m_display_lines.append(display_insert);
        endInsertRows();
    }

    QList<LogLine> retained = m_all_lines.mid(old_remove_count, old_keep_count);
    retained.reserve(retained.size() + lines.size());
    retained.append(lines);
    m_all_lines = std::move(retained);
    return omitted_new_lines || old_remove_count > 0;
}

void DebugLogModel::applyDisplayLines(QList<LogLine> lines, bool force_reset)
{
    if (!force_reset && lines == m_display_lines) return;
    if (force_reset) {
        beginResetModel();
        m_display_lines = std::move(lines);
        endResetModel();
        return;
    }

    if (m_display_lines.isEmpty()) {
        if (lines.isEmpty()) return;
        beginInsertRows(QModelIndex{}, 0, lines.size() - 1);
        m_display_lines = std::move(lines);
        endInsertRows();
        return;
    }
    if (lines.isEmpty()) {
        beginRemoveRows(QModelIndex{}, 0, m_display_lines.size() - 1);
        m_display_lines.clear();
        endRemoveRows();
        return;
    }

    // Full snapshots may add older history at the beginning, add newer rows at
    // the end, or trim either side after a capacity change. Preserve the common
    // contiguous run so the virtualized view can retain its visual anchor.
    QHash<qint64, int> new_positions;
    new_positions.reserve(lines.size());
    for (int i = 0; i < lines.size(); ++i) {
        new_positions.insert(lines.at(i).source_offset, i);
    }

    int old_start{-1};
    int new_start{-1};
    int common_count{0};
    for (int i = 0; i < m_display_lines.size(); ++i) {
        const auto position = new_positions.constFind(m_display_lines.at(i).source_offset);
        if (position == new_positions.cend() || !(m_display_lines.at(i) == lines.at(*position))) continue;
        old_start = i;
        new_start = *position;
        while (old_start + common_count < m_display_lines.size()
               && new_start + common_count < lines.size()
               && m_display_lines.at(old_start + common_count) == lines.at(new_start + common_count)) {
            ++common_count;
        }
        break;
    }

    if (common_count == 0) {
        beginRemoveRows(QModelIndex{}, 0, m_display_lines.size() - 1);
        m_display_lines.clear();
        endRemoveRows();
        beginInsertRows(QModelIndex{}, 0, lines.size() - 1);
        m_display_lines = std::move(lines);
        endInsertRows();
        return;
    }

    const int old_suffix_count = m_display_lines.size() - old_start - common_count;
    if (old_suffix_count > 0) {
        const int first = old_start + common_count;
        beginRemoveRows(QModelIndex{}, first, m_display_lines.size() - 1);
        m_display_lines.erase(m_display_lines.begin() + first,
                              m_display_lines.end());
        endRemoveRows();
    }
    if (old_start > 0) {
        beginRemoveRows(QModelIndex{}, 0, old_start - 1);
        m_display_lines.erase(m_display_lines.begin(), m_display_lines.begin() + old_start);
        endRemoveRows();
    }
    if (new_start > 0) {
        beginInsertRows(QModelIndex{}, 0, new_start - 1);
        QList<LogLine> updated;
        updated.reserve(new_start + m_display_lines.size());
        for (int i = 0; i < new_start; ++i) updated.append(lines.at(i));
        for (auto& existing : m_display_lines) updated.append(std::move(existing));
        m_display_lines.swap(updated);
        endInsertRows();
    }
    const int new_suffix_start = new_start + common_count;
    if (new_suffix_start < lines.size()) {
        const int first = m_display_lines.size();
        const int count = lines.size() - new_suffix_start;
        beginInsertRows(QModelIndex{}, first, first + count - 1);
        for (int i = new_suffix_start; i < lines.size(); ++i) {
            m_display_lines.append(lines.at(i));
        }
        endInsertRows();
    }
}

void DebugLogModel::buildDisplayLines(bool force_reset)
{
    applyDisplayLines(filteredLines(m_all_lines), force_reset);
}
