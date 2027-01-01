// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/filepaths.h>
#include <qml/models/activityfilterproxymodel.h>

#include <qml/applocale.h>
#include <qml/bitcoinunits.h>
#include <qml/localeformat.h>
#include <qml/models/transaction.h>
#include <qml/models/transactionactivitymodel.h>
#include <qml/datelocale.h>

#include <algorithm>
#include <utility>

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QEvent>
#include <QPointer>
#include <QSaveFile>
#include <QStringList>
#include <QTextStream>

namespace {
void WriteCsvValue(QTextStream& stream, QString value)
{
    value.replace('"', "\"\"");
    stream << '"' << value << '"';
}

// Sender- and address-book-controlled text cells must not execute as
// formulas when the exported file is opened in a spreadsheet: neutralize
// a leading =, +, -, @, tab, CR or LF with a single-quote prefix. Only
// text columns go through this, so numeric cells keep their minus sign.
QString GuardedCsvText(QString value)
{
    static const QString dangerous_leads{QStringLiteral("=+-@\t\r\n")};
    static const QString formula_leads{QStringLiteral("=+-@")};
    if (value.isEmpty()) return value;
    if (dangerous_leads.contains(value.at(0))) {
        value.prepend(QLatin1Char('\''));
        return value;
    }
    qsizetype i{0};
    while (i < value.size() && value.at(i).isSpace()) ++i;
    if (i < value.size() && formula_leads.contains(value.at(i))) {
        value.prepend(QLatin1Char('\''));
    }
    return value;
}

void WriteCsvRow(QTextStream& stream, const QStringList& values)
{
    for (int i = 0; i < values.size(); ++i) {
        if (i > 0) stream << ',';
        WriteCsvValue(stream, values.at(i));
    }
    stream << '\n';
}

// Step forward past any skipped local civil day (e.g. Pacific/Apia 2011-12-30)
// so a custom or relative date bound never becomes an invalid QDateTime.
QDateTime StartOfFirstExistingDay(QDate date)
{
    for (int step = 0; step <= 7; ++step) {
        const QDateTime dt = date.addDays(step).startOfDay();
        if (dt.isValid()) return dt;
    }
    return date.startOfDay();
}

QDateTime StartOfNextExistingDay(QDate date)
{
    return StartOfFirstExistingDay(date.addDays(1));
}
} // namespace

ActivityFilterProxyModel::ActivityFilterProxyModel(QObject* parent)
    : QSortFilterProxyModel(parent)
{
    // The source lists pending rows first, then the newest. Without a sort
    // column this keeps its order.
    setDynamicSortFilter(true);
    // Translator changes send LanguageChange to the application object only.
    if (QCoreApplication::instance()) QCoreApplication::instance()->installEventFilter(this);

    connect(this, &QAbstractItemModel::rowsInserted, this, &ActivityFilterProxyModel::countChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &ActivityFilterProxyModel::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &ActivityFilterProxyModel::countChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &ActivityFilterProxyModel::countChanged);
    connect(this, &ActivityFilterProxyModel::countChanged, this, &ActivityFilterProxyModel::invalidatePendingBalance);
    connect(this, &QAbstractItemModel::dataChanged, this,
        [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
            if (roles.isEmpty() || roles.contains(TransactionActivityModel::IsPendingRole)
                || roles.contains(TransactionActivityModel::NetAmountSatRole) || roles.contains(TransactionActivityModel::IsPendingRequestRole)) invalidatePendingBalance();
        });
    connect(this, &ActivityFilterProxyModel::displayUnitChanged, this, &ActivityFilterProxyModel::pendingBalanceChanged);
    m_midnight_timer.setSingleShot(true);
    connect(&m_midnight_timer, &QTimer::timeout, this, &ActivityFilterProxyModel::refreshRelativeDateFilter);
    connect(&LocaleFormat::instance(), &LocaleFormat::localeChanged, this, [this] {
        refreshDateLabels();
    });
}

ActivityFilterProxyModel::ActivityFilterProxyModel(execution::Executor& executor, QObject* parent)
    : ActivityFilterProxyModel(parent)
{
    initExportTask(executor);
}

void ActivityFilterProxyModel::initExportTask(execution::Executor& executor)
{
    m_export_task.emplace(executor, execution::SingleFlightPolicy::RejectIfBusy, [this] { Q_EMIT exportPendingChanged(); });
}

QHash<int, QByteArray> ActivityFilterProxyModel::roleNames() const
{
    auto roles = sourceModel() ? sourceModel()->roleNames() : QHash<int, QByteArray>{};
    roles.insert(SectionKeyRole, "sectionKey");
    roles.insert(SectionLabelRole, "sectionLabel");
    roles.insert(DateTimeLabelRole, "dateTimeLabel");
    return roles;
}

QVariant ActivityFilterProxyModel::data(const QModelIndex& index, int role) const
{
    if (index.isValid() && index.model() == this &&
        (role == SectionKeyRole || role == SectionLabelRole || role == DateTimeLabelRole)) {
        const bool pending = QSortFilterProxyModel::data(index, TransactionActivityModel::IsPendingRole).toBool();
        const auto date = QDateTime::fromSecsSinceEpoch(QSortFilterProxyModel::data(index, TransactionActivityModel::TimestampRole).toLongLong());
        if (role == DateTimeLabelRole) {
            if (m_group_by == Day && !pending) {
                const QLocale regional;
                return LocaleFormat::latinDigits(regional.toString(date, regional.timeFormat(QLocale::ShortFormat)), regional);
            }
            return LocaleFormat::formatShortDateTime(date);
        }
        if (role == SectionKeyRole) return pending ? QStringLiteral("pending") : date.toString(m_group_by == Day ? "yyyy-MM-dd" : "yyyy-MM");
        if (pending) return tr("Pending");
        const QLocale names = LocaleFormat::instance().hasLanguage()
            ? LocaleFormat::locale()
            : QmlUtil::GregorianLocale(QmlNamesLocale());
        return LocaleFormat::latinDigits(
            names.toString(date.date(), QmlWordDateFormat(m_group_by == Month ? QmlWordDate::MonthYear : QmlWordDate::Long, names)),
            names);
    }
    return QSortFilterProxyModel::data(index, role);
}

void ActivityFilterProxyModel::setGroupBy(GroupBy group_by)
{
    if (m_group_by == group_by) return;
    m_group_by = group_by;
    refreshDateLabels();
    Q_EMIT groupByChanged();
}

bool ActivityFilterProxyModel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == QCoreApplication::instance() && event->type() == QEvent::LanguageChange) {
        refreshDateLabels();
    }
    return QSortFilterProxyModel::eventFilter(watched, event);
}

void ActivityFilterProxyModel::refreshDateLabels()
{
    if (rowCount()) Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0), {SectionKeyRole, SectionLabelRole, DateTimeLabelRole});
}

void ActivityFilterProxyModel::setSourceModel(QAbstractItemModel* source_model)
{
    if (sourceModel() == source_model) return;

    for (const auto& connection : m_source_connections) disconnect(connection);
    m_source_connections.clear();
    QSortFilterProxyModel::setSourceModel(source_model);
    if (source_model) {
        m_source_connections << connect(source_model, &QAbstractItemModel::modelReset, this, &ActivityFilterProxyModel::updateAvailableMaxAmount);
        m_source_connections << connect(source_model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex&, int first, int last) {
            setAvailableMaxAmount(std::max(m_available_max_amount, largestAmount(first, last)));
        });
        m_source_connections << connect(source_model, &QAbstractItemModel::rowsRemoved, this, &ActivityFilterProxyModel::updateAvailableMaxAmount);
        m_source_connections << connect(source_model, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                if (roles.isEmpty() || roles.contains(TransactionActivityModel::NetAmountSatRole) || roles.contains(TransactionActivityModel::IsPendingRequestRole)) updateAvailableMaxAmount();
                // Notify views when source changes affect the proxy's derived
                // section and date roles.
                const auto changed = [&roles](int role) { return roles.isEmpty() || roles.contains(role); };
                if (changed(TransactionActivityModel::TimestampRole) || changed(TransactionActivityModel::IsPendingRole)) refreshDateLabels();
            });
        m_source_connections << connect(source_model, &QObject::destroyed, this, [this] {
            m_available_max_amount = 0;
            Q_EMIT availableMaxAmountChanged();
        });
    }
    updateAvailableMaxAmount();
    Q_EMIT countChanged();
}

QString ActivityFilterProxyModel::searchText() const
{
    return m_search_text;
}

void ActivityFilterProxyModel::setSearchText(const QString& search_text)
{
    if (m_search_text == search_text) return;

    m_search_text = search_text;
    m_search = search_text.trimmed();
    m_compact_search = m_search;
    m_compact_search.removeIf([](QChar ch) { return ch.isSpace(); });
    refilter();
    Q_EMIT searchTextChanged();
}

ActivityFilterProxyModel::DateFilter ActivityFilterProxyModel::dateFilter() const
{
    return m_date_filter;
}

void ActivityFilterProxyModel::setDateFilter(DateFilter date_filter)
{
    if (m_date_filter == date_filter) return;

    m_date_filter = date_filter;
    updateDateBounds();
    refilter();
    scheduleMidnightRefresh();
    Q_EMIT dateFilterChanged();
}

ActivityFilterProxyModel::TypeFilter ActivityFilterProxyModel::typeFilter() const
{
    return m_type_filters.isEmpty() ? TypeAll : static_cast<TypeFilter>(m_type_filters.first());
}

void ActivityFilterProxyModel::setTypeFilter(TypeFilter type_filter)
{
    setTypeFilters(type_filter == TypeAll ? QList<int>{} : QList<int>{type_filter});
}

void ActivityFilterProxyModel::setTypeFilters(const QList<int>& types)
{
    QList<int> normalized;
    for (int type : types) {
        if (type > TypeAll && type <= Split && !normalized.contains(type)) normalized.append(type);
    }
    std::sort(normalized.begin(), normalized.end());
    if (m_type_filters == normalized) return;

    m_type_filters = normalized;
    refilter();
    Q_EMIT typeFilterChanged();
    Q_EMIT typeFiltersChanged();
}

int ActivityFilterProxyModel::displayUnit() const
{
    return m_display_unit;
}

void ActivityFilterProxyModel::setDisplayUnit(int display_unit)
{
    if (m_display_unit == display_unit) return;

    m_display_unit = display_unit;
    Q_EMIT displayUnitChanged();
}

CAmount ActivityFilterProxyModel::minAmount() const
{
    return m_min_amount;
}

void ActivityFilterProxyModel::setMinAmount(CAmount min_amount)
{
    setAmountRange(min_amount, m_max_amount);
}

void ActivityFilterProxyModel::setMaxAmount(CAmount max_amount)
{
    setAmountRange(m_min_amount, max_amount);
}

bool ActivityFilterProxyModel::setAmountRange(qint64 minimum, qint64 maximum)
{
    // Negative bounds are unset; an inverted range must not hide all activity.
    minimum = minimum < 0 ? -1 : minimum;
    maximum = maximum < 0 ? -1 : maximum;
    if (minimum >= 0 && maximum >= 0 && minimum > maximum) return false;
    const bool min_changed = m_min_amount != minimum;
    const bool max_changed = m_max_amount != maximum;
    if (!min_changed && !max_changed) return true;
    m_min_amount = minimum;
    m_max_amount = maximum;
    refilter();
    if (min_changed) Q_EMIT minAmountChanged();
    if (max_changed) Q_EMIT maxAmountChanged();
    return true;
}

CAmount ActivityFilterProxyModel::largestAmount(int first, int last) const
{
    CAmount largest{0};
    for (int row = first; row <= last; ++row) {
        largest = std::max(largest, CAmount(qAbs(sourceModel()->index(row, 0).data(TransactionActivityModel::NetAmountSatRole).toLongLong())));
    }
    return largest;
}

void ActivityFilterProxyModel::setAvailableMaxAmount(CAmount maximum)
{
    if (std::exchange(m_available_max_amount, maximum) != maximum) Q_EMIT availableMaxAmountChanged();
}

void ActivityFilterProxyModel::updateAvailableMaxAmount()
{
    setAvailableMaxAmount(sourceModel() ? largestAmount(0, sourceModel()->rowCount() - 1) : 0);
}

QDate ActivityFilterProxyModel::rangeStart() const
{
    return m_range_start;
}

QDate ActivityFilterProxyModel::rangeEnd() const
{
    return m_range_end;
}

bool ActivityFilterProxyModel::applyCustomRange(const QString& start_iso, const QString& end_iso)
{
    const QDate start = QDate::fromString(start_iso, Qt::ISODate);
    const QDate end = QDate::fromString(end_iso, Qt::ISODate);
    // Reject a half-picked or inverted range outright: filtering on one would
    // silently show nothing, which reads as a broken filter rather than a
    // rejected input.
    if (!start.isValid() || !end.isValid() || start > end) return false;

    const bool range_changed = start != m_range_start || end != m_range_end;
    const bool filter_changed = m_date_filter != CustomRange;
    if (!range_changed && !filter_changed) return true;

    m_range_start = start;
    m_range_end = end;
    m_date_filter = CustomRange;
    updateDateBounds();
    refilter();

    // Both dates and the date filter move together, so the view refilters once
    // instead of passing through the intermediate half-applied ranges two
    // separate setters would have published.
    if (range_changed) Q_EMIT rangeChanged();
    if (filter_changed) Q_EMIT dateFilterChanged();
    return true;
}

int ActivityFilterProxyModel::count() const
{
    return rowCount();
}

int ActivityFilterProxyModel::requestCount() const
{
    int requests{0};
    for (int row = 0; row < rowCount(); ++row) {
        const auto item = index(row, 0);
        if (!item.data(TransactionActivityModel::IsPendingRole).toBool()) break; // all pending rows come first
        requests += item.data(TransactionActivityModel::IsPendingRequestRole).toBool();
    }
    return requests;
}

int ActivityFilterProxyModel::transactionCount() const
{
    return rowCount() - requestCount();
}

void ActivityFilterProxyModel::invalidatePendingBalance()
{
    m_pending_balance.reset();
    Q_EMIT pendingBalanceChanged();
}

CAmount ActivityFilterProxyModel::pendingBalanceSat() const
{
    if (m_pending_balance) return *m_pending_balance;
    CAmount total{0};
    for (int row = 0; row < rowCount(); ++row) {
        const auto item = index(row, 0);
        if (!item.data(TransactionActivityModel::IsPendingRole).toBool()) break; // all pending rows come first
        if (!item.data(TransactionActivityModel::IsPendingRequestRole).toBool()) {
            total += item.data(TransactionActivityModel::NetAmountSatRole).toLongLong();
        }
    }
    m_pending_balance = total;
    return total;
}

QString ActivityFilterProxyModel::pendingBalance() const
{
    const auto amount = pendingBalanceSat();
    const auto unit = QmlBitcoinUnits::fromDisplayUnit(m_display_unit);
    return QmlBitcoinUnits::formatForDisplay(unit, amount, true) + QLatin1Char(' ')
        + QmlBitcoinUnits::label(unit, amount);
}

bool ActivityFilterProxyModel::typeMatches(const QModelIndex& source_index, TypeFilter filter) const
{
    if (filter == TypeAll) return true;
    if (filter == PaymentRequest) return source_index.data(TransactionActivityModel::HasPaymentRequestRole).toBool();
    if (source_index.data(TransactionActivityModel::IsPendingRequestRole).toBool()) return false;

    const auto type = static_cast<TransactionActivityModel::ActivityType>(source_index.data(TransactionActivityModel::ActivityTypeRole).toInt());
    switch (filter) {
    case Multiple: return type == TransactionActivityModel::Multiple;
    case Consolidation: return type == TransactionActivityModel::Consolidation;
    case Split: return type == TransactionActivityModel::Split;
    case SentToSelf: return type == TransactionActivityModel::InternalTransfer || type == TransactionActivityModel::Consolidation || type == TransactionActivityModel::Split;
    case Mined: return type == TransactionActivityModel::Mined;
    case Other: return type == TransactionActivityModel::Other;
    case Received:
    case Sent: {
        if (type == TransactionActivityModel::Mined) return false;
        const int direction = filter == Received ? TransactionActivityModel::ReceiveAction : TransactionActivityModel::SendAction;
        return source_index.data(TransactionActivityModel::ActionDirectionsRole).toInt() & (1 << direction);
    }
    default: return false;
    }
}

bool ActivityFilterProxyModel::filterAcceptsRow(int source_row, const QModelIndex& source_parent) const
{
    if (!sourceModel()) return false;
    if (m_date_filter == DateAll && m_type_filters.isEmpty() && m_min_amount < 0 && m_max_amount < 0 && m_search.isEmpty()) return true;

    const QModelIndex source_index = sourceModel()->index(source_row, 0, source_parent);
    if (!source_index.isValid()) return false;

    if (!dateMatches(source_index.data(TransactionActivityModel::TimestampRole).toLongLong())) {
        return false;
    }

    if (!m_type_filters.isEmpty()) {
        const bool matches = std::any_of(m_type_filters.cbegin(), m_type_filters.cend(), [&](int type) {
            return typeMatches(source_index, static_cast<TypeFilter>(type));
        });
        if (!matches) return false;
    }

    // Parent wallet impact includes the fee. Treat equal sends and receives
    // alike and retain every child when its parent passes the inclusive range.
    const auto amount = qAbs(source_index.data(TransactionActivityModel::NetAmountSatRole).toLongLong());
    if ((m_min_amount >= 0 && amount < m_min_amount) || (m_max_amount >= 0 && amount > m_max_amount)) return false;

    if (m_search.isEmpty()) return true;
    const QString text = source_index.data(TransactionActivityModel::SearchTextRole).toString();
    return text.contains(m_search, Qt::CaseInsensitive)
        || (m_compact_search != m_search && text.contains(m_compact_search, Qt::CaseInsensitive));
}

QDate ActivityFilterProxyModel::currentDate() const
{
    return QDate::currentDate();
}

void ActivityFilterProxyModel::scheduleMidnightRefresh()
{
    const bool relative = m_date_filter == Today || m_date_filter == ThisWeek
        || m_date_filter == ThisMonth || m_date_filter == ThisYear;
    if (!relative) {
        m_midnight_timer.stop();
        return;
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime next_day = StartOfNextExistingDay(now.date());
    qint64 ms = next_day.isValid() ? now.msecsTo(next_day) + 1000 : 60'000;
    if (ms < 1000 || ms > 86'400'000) ms = 60'000;
    m_midnight_timer.start(static_cast<int>(ms));
}

void ActivityFilterProxyModel::refreshRelativeDateFilter()
{
    const bool relative = m_date_filter == Today || m_date_filter == ThisWeek
        || m_date_filter == ThisMonth || m_date_filter == ThisYear;
    if (!relative) return;
    const QDate today = currentDate();
    if (today != m_last_filter_date) {
        updateDateBounds();
        refilter();
    }
    scheduleMidnightRefresh();
}

void ActivityFilterProxyModel::updateDateBounds()
{
    const QDate today = m_last_filter_date = currentDate();
    QDate first, end;
    switch (m_date_filter) {
    case DateAll: break;
    case Today:
        first = today;
        end = today.addDays(1);
        break;
    case ThisWeek:
        first = today.addDays(-(today.dayOfWeek() - 1));
        end = first.addDays(7);
        break;
    case ThisMonth:
        first = QDate(today.year(), today.month(), 1);
        end = first.addMonths(1);
        break;
    case ThisYear:
        first = QDate(today.year(), 1, 1);
        end = first.addYears(1);
        break;
    case CustomRange: // its last day is included
        first = m_range_start;
        end = m_range_end.addDays(1);
        break;
    }
    m_from = first.isValid() ? StartOfFirstExistingDay(first).toSecsSinceEpoch() : 0;
    m_until = end.isValid() ? StartOfFirstExistingDay(end).toSecsSinceEpoch() : 0;
}

bool ActivityFilterProxyModel::dateMatches(qint64 timestamp) const
{
    return m_date_filter == DateAll || (timestamp > 0 && timestamp >= m_from && timestamp < m_until);
}

void ActivityFilterProxyModel::refilter()
{
    // One change for the views. invalidateFilter() announces each run of rows
    // it hides, which is thousands of changes in a long history.
    invalidate();
}

struct ActivityFilterProxyModel::CsvRow {
    qint64 timestamp;
    Transaction::Status status;
    TransactionActivityModel::ActivityType type;
    bool status_known;
    bool replaced;
    bool pending_request;
    CAmount amount;
    QString label;
    QString address;
    QString txid;
    QVariantList actions;
};

QString ActivityFilterProxyModel::exportTypeLabel(const CsvRow& row)
{
    if (row.pending_request) {
        return tr("Payment request");
    }

    switch (row.type) {
    case TransactionActivityModel::Send: return tr("Sent");
    case TransactionActivityModel::Receive: return tr("Received");
    case TransactionActivityModel::Multiple: return tr("Multiple actions");
    case TransactionActivityModel::Consolidation: return tr("Consolidation");
    case TransactionActivityModel::Split: return tr("Split");
    case TransactionActivityModel::InternalTransfer: return tr("Sent to yourself");
    case TransactionActivityModel::Mined: return tr("Mined");
    case TransactionActivityModel::Other: return tr("Other");
    }
    return tr("Other");
}

void ActivityFilterProxyModel::exportCsv(const QString& path)
{
    if (exportPending()) return;
    // QML creates the proxy. Its activity source uses the application pool,
    // so an independent file write never occupies the wallet strand.
    if (!m_export_task) {
        if (auto* model = qobject_cast<TransactionActivityModel*>(sourceModel())) {
            if (auto* executor = model->exportExecutor()) initExportTask(*executor);
        }
    }
    if (!sourceModel() || !m_export_task) {
        Q_EMIT exportFinished(false);
        return;
    }

    // Capture only values in proxy order. No model indexes or wallet access
    // cross the thread boundary, even if the wallet closes during the save.
    using Model = TransactionActivityModel;
    QList<CsvRow> rows;
    rows.reserve(rowCount());
    for (int i = 0, count = rowCount(); i < count; ++i) {
        const auto item = index(i, 0);
        const bool known = item.data(Model::StatusKnownRole).toBool();
        const bool replaced = !item.data(Model::ReplacedByTxidRole).toString().isEmpty()
            && (!known || item.data(Model::DepthRole).toInt() <= 0);
        rows.append(CsvRow{
            .timestamp = item.data(Model::TimestampRole).toLongLong(),
            .status = static_cast<Transaction::Status>(item.data(Model::StatusRole).toInt()),
            .type = static_cast<Model::ActivityType>(item.data(Model::ActivityTypeRole).toInt()),
            .status_known = known,
            .replaced = replaced,
            .pending_request = item.data(Model::IsPendingRequestRole).toBool(),
            .amount = replaced ? 0 : item.data(Model::NetAmountSatRole).toLongLong(),
            .label = item.data(Model::LabelRole).toString(),
            .address = item.data(Model::AddressRole).toString(),
            .txid = item.data(Model::TxidRole).toString(),
            .actions = item.data(Model::ActionsRole).toList(),
        });
    }

    const auto finish = [this, source = QPointer<QAbstractItemModel>(sourceModel())](bool success) {
        if (source && source == sourceModel()) Q_EMIT exportFinished(success);
    };
    if (!m_export_task->run(
            [path, unit = m_display_unit, rows = std::move(rows)] { return writeCsv(path, unit, rows); },
            finish, [finish](std::exception_ptr) { finish(false); })) {
        finish(false);
    }
}

bool ActivityFilterProxyModel::writeCsv(const QString& path, int display_unit, const QList<CsvRow>& rows)
{
    const QString filename = FilePaths::LocalFilePath(path);
    if (filename.isEmpty()) return false;

    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    const auto unit = QmlBitcoinUnits::fromDisplayUnit(display_unit);
    QTextStream stream(&file);
    QStringList header{
        tr("Confirmed"),
        tr("Date"),
        tr("Type"),
        tr("Label"),
        tr("Address"),
        tr("Amount") + QStringLiteral(" (%1)").arg(QmlBitcoinUnits::label(unit)),
        tr("ID"),
    };
    header << tr("Record") << tr("Action ID") << tr("Status")
                        << tr("Action amount") + QStringLiteral(" (%1)").arg(QmlBitcoinUnits::label(unit));
    WriteCsvRow(stream, header);

    for (const auto& row : rows) {
        const auto status = row.status;
        const bool confirmed = status == Transaction::Confirming || status == Transaction::Confirmed;
        const bool pending_request = row.pending_request;

        QString status_label;
        if (pending_request) status_label = tr("Awaiting payment");
        else if (row.replaced) status_label = tr("Replaced");
        else if (!row.status_known) status_label = tr("Unknown");
        else {
            switch (status) {
            case Transaction::Confirmed: status_label = tr("Confirmed"); break;
            case Transaction::Confirming: status_label = tr("Confirming"); break;
            case Transaction::Unconfirmed: status_label = tr("Unconfirmed"); break;
            case Transaction::Conflicted: status_label = tr("Conflicted"); break;
            case Transaction::Abandoned: status_label = tr("Abandoned"); break;
            case Transaction::Immature: status_label = tr("Immature"); break;
            case Transaction::NotAccepted: status_label = tr("Not accepted"); break;
            }
        }

        QStringList values{
            confirmed ? QStringLiteral("true") : QStringLiteral("false"),
            QDateTime::fromSecsSinceEpoch(row.timestamp).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
            exportTypeLabel(row),
            GuardedCsvText(row.label),
            GuardedCsvText(row.address),
            QmlBitcoinUnits::format(unit, row.amount, false, QmlBitcoinUnits::SeparatorStyle::NEVER),
            pending_request ? QString{} : row.txid,
        };
        values << (pending_request ? tr("Payment request") : tr("Transaction")) << QString{} << status_label << QString{};
        WriteCsvRow(stream, values);

        // Keep the wallet impact (including fees) only on the parent. Action
        // amounts describe individual movements and are not wallet balance deltas.
        const auto& actions = row.actions;
        if (pending_request || actions.size() <= 1) continue;
        for (const auto& value : actions) {
            const auto action = value.toMap();
            const int direction = action.value("direction").toInt();
            const CAmount action_amount = action.value("amountSat").toLongLong();
            WriteCsvRow(stream, {
                values[0], values[1],
                direction == TransactionActivityModel::SendAction ? tr("Sent")
                    : direction == TransactionActivityModel::ReceiveAction ? tr("Received") : tr("Internal"),
                GuardedCsvText(action.value("label").toString()),
                GuardedCsvText(action.value("address").toString()),
                QString{}, values[6], tr("Action"), GuardedCsvText(action.value("actionId").toString()), status_label,
                QmlBitcoinUnits::format(unit,
                    direction == TransactionActivityModel::SendAction ? -action_amount : action_amount,
                    false, QmlBitcoinUnits::SeparatorStyle::NEVER),
            });
        }
    }

    stream.flush();
    return stream.status() == QTextStream::Ok && file.commit();
}
