// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtQuickTest/quicktest.h>
#include <qml/localeinteger.h>

#include <QAbstractListModel>
#include <QAccessible>
#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QEventLoop>
#include <QFont>
#include <QGuiApplication>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QPixmap>
#include <QPointF>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlIncubationController>
#include <QQueue>
#include <QQuickImageProvider>
#include <QRegularExpression>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <qqml.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <qml/applocale.h>
#include <qml/descriptorhighlighter.h>
#include <qml/bitcoinamount.h>
#include <qml/buttonkeyactivation.h>
#include <qml/components/blockclockdial.h>
#include <qml/controls/linegraph.h>
#include <qml/datelocale.h>
#include <qml/filepaths.h>
#include <qml/models/globalpreferences.h>
#include <qml/models/transactionactivitydetails.h>
#include <qml/localeformat.h>
#include <qml/motionpreference.h>
#include <qml/controllers/paymenturicontroller.h>
#include <qml/controllers/peerselectioncontroller.h>
#include <qml/controllers/postonboardingwalletroutecontroller.h>
#include <qml/controllers/walletnavigationcontroller.h>
#include <qml/paymenturihandler.h>
#include <qml/qmlcachepolicy.h>
#include <qml/qrimageprovider.h>
#include <qml/urlopener.h>

class TestLocale : public QObject
{
    Q_OBJECT
public:
    explicit TestLocale(QObject* parent = nullptr) : QObject(parent) {}
    Q_INVOKABLE void setLanguage(const QString& language) { LocaleFormat::setLanguage(language); }
};

//! Per-engine QML proxy for LocaleFormat::instance() so each QQmlEngine gets
//! its own engine-owned singleton QObject instead of sharing QQmlData across
//! destroyed engines.
class TestLocaleFormat : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString name READ name NOTIFY localeChanged)
    Q_PROPERTY(bool hasLanguage READ hasLanguage NOTIFY localeChanged)
    Q_PROPERTY(QString shortDateTimePattern READ shortDateTimePattern NOTIFY localeChanged)

public:
    explicit TestLocaleFormat(QObject* parent = nullptr) : QObject(parent)
    {
        connect(&LocaleFormat::instance(), &LocaleFormat::localeChanged, this, &TestLocaleFormat::localeChanged);
    }

    bool hasLanguage() const { return LocaleFormat::instance().hasLanguage(); }
    QString name() const { return LocaleFormat::instance().name(); }
    QString shortDateTimePattern() const { return LocaleFormat::instance().shortDateTimePattern(); }

    Q_INVOKABLE QString formatDate(const QDateTime& date_time, const QString& pattern) const
    {
        return LocaleFormat::instance().formatDate(date_time, pattern);
    }
    Q_INVOKABLE QString formatShortDateTime(const QVariant& date_time) const
    {
        return LocaleFormat::instance().formatShortDateTime(date_time);
    }
    Q_INVOKABLE QString latinDigits(const QString& text, const QVariant& locale = {}) const
    {
        return LocaleFormat::instance().latinDigits(text, locale);
    }

Q_SIGNALS:
    void localeChanged();
};

class MockAppMode : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool isDesktop READ isDesktop WRITE setIsDesktop NOTIFY isDesktopChanged)
    Q_PROPERTY(bool walletEnabled READ walletEnabled WRITE setWalletEnabled NOTIFY walletEnabledChanged)
    Q_PROPERTY(QString state READ state WRITE setState NOTIFY stateChanged)

public:
    bool isDesktop() const { return m_is_desktop; }
    bool walletEnabled() const { return m_wallet_enabled; }
    QString state() const { return m_state; }

public Q_SLOTS: // NOLINT(readability-redundant-access-specifiers)
    void setIsDesktop(const bool value)
    {
        if (m_is_desktop == value) return;
        m_is_desktop = value;
        Q_EMIT isDesktopChanged();
    }
    void setWalletEnabled(const bool value)
    {
        if (m_wallet_enabled == value) return;
        m_wallet_enabled = value;
        Q_EMIT walletEnabledChanged();
    }
    void setState(const QString& value)
    {
        if (m_state == value) return;
        m_state = value;
        Q_EMIT stateChanged();
    }

Q_SIGNALS:
    void isDesktopChanged();
    void walletEnabledChanged();
    void stateChanged();

private:
    bool m_is_desktop{true};
    bool m_wallet_enabled{true};
    QString m_state{QStringLiteral("DESKTOP")};
};

class MockBuildInfo : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool isDebug READ isDebug CONSTANT)
    Q_PROPERTY(QString fullClientVersion READ fullClientVersion CONSTANT)
    Q_PROPERTY(bool externalSignerSupported MEMBER m_external_signer_supported NOTIFY externalSignerSupportedChanged)

public:
    bool isDebug() const { return false; }
    QString fullClientVersion() const { return QStringLiteral("v0.0.0-test"); }

Q_SIGNALS:
    void externalSignerSupportedChanged();

private:
    bool m_external_signer_supported{true};
};

class MockPeerDetailsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int nodeId MEMBER m_node_id NOTIFY dataChanged)
    Q_PROPERTY(QString rawAddress MEMBER m_raw_address NOTIFY dataChanged)
    Q_PROPERTY(QString address MEMBER m_address NOTIFY dataChanged)
    Q_PROPERTY(QString addressLocal MEMBER m_address_local NOTIFY dataChanged)
    Q_PROPERTY(QString type MEMBER m_type NOTIFY dataChanged)
    Q_PROPERTY(QString network MEMBER m_network NOTIFY dataChanged)
    Q_PROPERTY(QString transport MEMBER m_transport NOTIFY dataChanged)
    Q_PROPERTY(QString sessionId MEMBER m_session_id NOTIFY dataChanged)
    Q_PROPERTY(QString permission MEMBER m_permission NOTIFY dataChanged)
    Q_PROPERTY(QString version MEMBER m_version NOTIFY dataChanged)
    Q_PROPERTY(QString userAgent MEMBER m_user_agent NOTIFY dataChanged)
    Q_PROPERTY(QString services MEMBER m_services NOTIFY dataChanged)
    Q_PROPERTY(bool transactionRelay MEMBER m_transaction_relay NOTIFY dataChanged)
    Q_PROPERTY(bool addressRelay MEMBER m_address_relay NOTIFY dataChanged)
    Q_PROPERTY(QString highBandwidth MEMBER m_high_bandwidth NOTIFY dataChanged)
    Q_PROPERTY(QString addressesProcessed MEMBER m_addresses_processed NOTIFY dataChanged)
    Q_PROPERTY(QString addressesRateLimited MEMBER m_addresses_rate_limited NOTIFY dataChanged)
    Q_PROPERTY(QString mappedAS MEMBER m_mapped_as NOTIFY dataChanged)
    Q_PROPERTY(QString syncedHeaders MEMBER m_synced_headers NOTIFY dataChanged)
    Q_PROPERTY(QString syncedBlocks MEMBER m_synced_blocks NOTIFY dataChanged)
    Q_PROPERTY(QString direction MEMBER m_direction NOTIFY dataChanged)
    Q_PROPERTY(QString connectionDuration MEMBER m_connection_duration NOTIFY dataChanged)
    Q_PROPERTY(QString lastSend MEMBER m_last_send NOTIFY dataChanged)
    Q_PROPERTY(QString lastReceived MEMBER m_last_received NOTIFY dataChanged)
    Q_PROPERTY(QString bytesSent MEMBER m_bytes_sent NOTIFY dataChanged)
    Q_PROPERTY(QString bytesReceived MEMBER m_bytes_received NOTIFY dataChanged)
    Q_PROPERTY(QString pingTime MEMBER m_ping_time NOTIFY dataChanged)
    Q_PROPERTY(QString pingWait MEMBER m_ping_wait NOTIFY dataChanged)
    Q_PROPERTY(QString pingMin MEMBER m_ping_min NOTIFY dataChanged)
    Q_PROPERTY(QString timeOffset MEMBER m_time_offset NOTIFY dataChanged)

public:
    int m_node_id{7};
    QString m_raw_address{QStringLiteral("127.0.0.1")};
    QString m_address{QStringLiteral("127.0.0.1:8333")};
    QString m_address_local{QStringLiteral("127.0.0.1:18444")};
    QString m_type{QStringLiteral("Outbound Full Relay")};
    QString m_network{QStringLiteral("IPv4")};
    QString m_transport{QStringLiteral("v2")};
    QString m_session_id{QStringLiteral("043604a60a54b3f5")};
    QString m_permission{};
    QString m_version{QStringLiteral("70016")};
    QString m_user_agent{QStringLiteral("/Satoshi:test/")};
    QString m_services{QStringLiteral("NETWORK|WITNESS")};
    bool m_transaction_relay{true};
    bool m_address_relay{false};
    QString m_high_bandwidth{QStringLiteral("To")};
    QString m_addresses_processed{QStringLiteral("1076")};
    QString m_addresses_rate_limited{QStringLiteral("0")};
    QString m_mapped_as{};
    QString m_synced_headers{QStringLiteral("200")};
    QString m_synced_blocks{QStringLiteral("150")};
    QString m_direction{QStringLiteral("Inbound")};
    QString m_connection_duration{QStringLiteral("5 min")};
    QString m_last_send{QStringLiteral("2 s")};
    QString m_last_received{QStringLiteral("3 s")};
    QString m_bytes_sent{QStringLiteral("1.0 MiB")};
    QString m_bytes_received{QStringLiteral("2.0 MiB")};
    QString m_ping_time{QStringLiteral("10 ms")};
    QString m_ping_wait{};
    QString m_ping_min{QStringLiteral("7 ms")};
    QString m_time_offset{QStringLiteral("0 s")};

    Q_INVOKABLE void triggerDisconnected() { Q_EMIT disconnected(); }

Q_SIGNALS:
    void dataChanged();
    void disconnected();
};

class MockBitcoinAmount : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString display READ display WRITE setDisplay NOTIFY displayChanged)
    Q_PROPERTY(Unit unit READ unit WRITE setUnit NOTIFY unitChanged)
    Q_PROPERTY(qint64 satoshi READ satoshi WRITE setSatoshi NOTIFY amountChanged)
    Q_PROPERTY(QString unitLabel READ unitLabel NOTIFY displayChanged)
    Q_PROPERTY(QString displayWithUnit READ displayWithUnit NOTIFY displayChanged)
    Q_PROPERTY(QString localizedDisplay READ localizedDisplay NOTIFY displayChanged)
    Q_PROPERTY(QString localizedDisplayWithUnit READ localizedDisplayWithUnit NOTIFY displayChanged)

public:
    enum Unit {
        BTC,
        mBTC,
        uBTC,
        SAT
    };
    Q_ENUM(Unit)

    QString m_display{QStringLiteral("0.00000000")};
    Unit m_unit{BTC};

    QString display() const { return m_display; }
    Unit unit() const { return m_unit; }
    void setUnit(Unit unit)
    {
        if (m_unit == unit) return;
        const qint64 sats = satoshi();
        m_unit = unit;
        m_display = displayForSatoshi(sats);
        Q_EMIT unitChanged();
        Q_EMIT displayChanged();
    }
    qint64 satoshi() const
    {
        const QString amount_text = m_display.split(u' ').constFirst();
        bool ok{false};
        if (m_unit == SAT) {
            const qint64 value = amount_text.toLongLong(&ok);
            return ok ? value : 0;
        }

        const double value = amount_text.toDouble(&ok);
        const double factor = m_unit == mBTC ? 100000.0 : (m_unit == uBTC ? 100.0 : 100000000.0);
        return ok ? static_cast<qint64>(value * factor + 0.5) : 0;
    }
    QString unitLabel() const
    {
        if (m_unit == BTC) return QStringLiteral("BTC");
        if (m_unit == mBTC) return QStringLiteral("mBTC");
        if (m_unit == uBTC) return QStringLiteral("bits");
        const qint64 sats = satoshi();
        return sats == 1 || sats == -1 ? QStringLiteral("sat") : QStringLiteral("sats");
    }
    void setSatoshi(qint64 sats)
    {
        const QString updated = displayForSatoshi(sats);
        if (m_display == updated) return;
        m_display = updated;
        Q_EMIT displayChanged();
        Q_EMIT amountChanged();
    }
    void setDisplay(const QString& display)
    {
        const QString normalized = normalizedDisplay(display);
        if (m_display == normalized) return;
        m_display = normalized;
        Q_EMIT displayChanged();
        Q_EMIT amountChanged();
    }
    QString displayWithUnit() const { return m_display.isEmpty() ? QString{} : m_display + QStringLiteral(" ") + unitLabel(); }
    QString localizedDisplay() const
    {
        const QString formatted = localizedDisplayWithUnit();
        return formatted.left(formatted.lastIndexOf(QLatin1Char(' ')));
    }
    QString localizedDisplayWithUnit() const
    {
        if (m_display.isEmpty()) return {};
        const QLocale locale;
        if (m_unit == SAT) return locale.toString(satoshi()) + QLatin1Char(' ') + unitLabel();
        const QStringList parts = m_display.split(QLatin1Char('.'));
        QString formatted = locale.toString(parts.first().toLongLong());
        if (parts.size() > 1) formatted += locale.decimalPoint() + parts.at(1);
        const QString label = m_unit == BTC ? QStringLiteral("BTC")
            : m_unit == mBTC ? QStringLiteral("mBTC") : QStringLiteral("bits");
        return formatted + QLatin1Char(' ') + label;
    }
    Q_INVOKABLE void format()
    {
        const QString normalized = normalizedDisplay(m_display);
        if (m_display != normalized) {
            m_display = normalized;
        }
        Q_EMIT displayChanged();
        Q_EMIT amountChanged();
    }
    Q_INVOKABLE void flipUnit()
    {
        setUnit(m_unit == BTC ? SAT : BTC);
    }

Q_SIGNALS:
    void amountChanged();
    void displayChanged();
    void unitChanged();

private:
    QString displayForSatoshi(qint64 sats) const
    {
        if (m_unit == SAT) return QString::number(sats);
        const qint64 whole = sats / 100000000;
        const qint64 fraction = qAbs(sats % 100000000);
        return QStringLiteral("%1.%2").arg(whole).arg(fraction, 8, 10, QLatin1Char('0'));
    }

    QString normalizedDisplay(const QString& display) const
    {
        const QString trimmed = display.trimmed();
        if (trimmed.isEmpty()) return QString{};
        if (m_unit == SAT) {
            QString digits_only = trimmed;
            digits_only.remove(QRegularExpression(QStringLiteral("[^0-9]")));
            return digits_only.isEmpty() ? QString{} : QString::number(digits_only.toLongLong());
        }

        QString sanitized = trimmed;
        sanitized.remove(QRegularExpression(QStringLiteral("[^0-9.]")));
        const QStringList parts = sanitized.split(u'.');
        const qint64 whole = parts.value(0).isEmpty() ? 0 : parts.value(0).toLongLong();
        const QString fraction_text = parts.size() > 1 ? parts.value(1).left(8).leftJustified(8, u'0') : QStringLiteral("00000000");
        const qint64 fraction = fraction_text.toLongLong();
        return QStringLiteral("%1.%2").arg(whole).arg(fraction, 8, 10, QLatin1Char('0'));
    }
};

class MockBitcoinAddress : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    Q_PROPERTY(QString formattedAddress READ formattedAddress NOTIFY formattedAddressChanged)
    Q_PROPERTY(QString ellipsesAddress READ ellipsesAddress NOTIFY ellipsesAddressChanged)

public:
    QString address() const { return m_address; }
    QString formattedAddress() const { return m_address; }
    QString ellipsesAddress() const { return m_address; }
    Q_INVOKABLE int setAddress(const QString& address, int cursorPosition = 0)
    {
        const auto is_address_char = [](const QChar c) {
            const ushort ch = c.unicode();
            return (ch >= '0' && ch <= '9') ||
                   (ch >= 'a' && ch <= 'z') ||
                   (ch >= 'A' && ch <= 'Z' && ch != 'I' && ch != 'O');
        };

        QString sanitized;
        const int address_size = static_cast<int>(address.size());
        sanitized.reserve(std::min(address_size, 90));
        const int input_cursor = std::clamp(cursorPosition, 0, address_size);
        int sanitized_cursor{0};
        for (int i = 0; i < address_size && sanitized.size() < 90; ++i) {
            if (!is_address_char(address.at(i))) continue;
            sanitized += address.at(i);
            if (i < input_cursor) ++sanitized_cursor;
        }

        if (m_address != sanitized) {
            m_address = sanitized;
            Q_EMIT addressChanged();
            Q_EMIT formattedAddressChanged();
            Q_EMIT ellipsesAddressChanged();
        } else if (address != sanitized) {
            Q_EMIT formattedAddressChanged();
        }
        return sanitized_cursor;
    }

Q_SIGNALS:
    void addressChanged();
    void formattedAddressChanged();
    void ellipsesAddressChanged();

private:
    QString m_address;
};

class MockAddressListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(Category category READ category WRITE setCategory NOTIFY categoryChanged)
    Q_PROPERTY(bool showUsed READ showUsed WRITE setShowUsed NOTIFY showUsedChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedAddress READ selectedAddress NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedLabel READ selectedLabel NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedAmount READ selectedAmount NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedHasAmount READ selectedHasAmount NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCategory READ selectedCategory NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedScriptType READ selectedScriptType NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedUsed READ selectedUsed NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedCanEditLabel READ selectedCanEditLabel NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedCanCreatePaymentRequest READ selectedCanCreatePaymentRequest NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedHasPaymentRequest READ selectedHasPaymentRequest NOTIFY selectionChanged)
    Q_PROPERTY(bool setAddressLabelSucceeds MEMBER m_set_address_label_succeeds)
    Q_PROPERTY(bool holdLabelSaves MEMBER m_hold_label_saves)

public:
    enum Category {
        SingleUse,
        Change
    };
    Q_ENUM(Category)

    enum AddressRoles {
        AddressRole = Qt::UserRole + 1,
        FormattedAddressRole,
        EllipsesAddressRole,
        LabelRole,
        PendingLabelRole,
        CategoryRole,
        UsedRole,
        CurrentBalanceRole,
        DisplayAmountRole,
        HasAmountRole,
        ScriptTypeRole,
        CanEditLabelRole,
        CanCreatePaymentRequestRole,
    };

    MockAddressListModel()
    {
        populateRows();
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
    }
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
        const Entry& entry{m_rows.at(index.row())};
        switch (role) {
        case AddressRole:
        case FormattedAddressRole:
        case EllipsesAddressRole:
            return entry.address;
        case LabelRole:
            return entry.label;
        case PendingLabelRole: {
            const auto it = m_pending_notes.constFind(entry.address);
            return it != m_pending_notes.constEnd() ? it.value().text : submittedOrSavedLabel(entry);
        }
        case CategoryRole:
            return entry.category;
        case UsedRole:
            return entry.used;
        case HasAmountRole:
            return entry.has_amount;
        case CurrentBalanceRole:
            return entry.current_balance;
        case DisplayAmountRole:
            return entry.display_amount;
        case ScriptTypeRole:
            return entry.script_type;
        case CanEditLabelRole:
            return entry.can_edit_label;
        case CanCreatePaymentRequestRole:
            return entry.can_create_payment_request;
        }
        return {};
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {AddressRole, "address"},
            {FormattedAddressRole, "formattedAddress"},
            {EllipsesAddressRole, "ellipsesAddress"},
            {LabelRole, "label"},
            {PendingLabelRole, "pendingLabel"},
            {CategoryRole, "category"},
            {UsedRole, "isUsed"},
            {CurrentBalanceRole, "currentBalance"},
            {DisplayAmountRole, "displayAmount"},
            {HasAmountRole, "hasAmount"},
            {ScriptTypeRole, "scriptType"},
            {CanEditLabelRole, "canEditLabel"},
            {CanCreatePaymentRequestRole, "canCreatePaymentRequest"},
        };
    }

    Category category() const { return m_category; }
    bool showUsed() const { return m_show_used; }
    int count() const { return rowCount(); }
    bool hasSelection() const { return m_selected.has_selection; }
    QString selectedAddress() const { return m_selected.address; }
    QString selectedLabel() const { return m_selected.label; }
    QString selectedAmount() const { return m_selected.amount; }
    bool selectedHasAmount() const { return m_selected.has_amount; }
    QString selectedCategory() const { return m_selected.category; }
    QString selectedScriptType() const { return m_selected.script_type; }
    bool selectedUsed() const { return m_selected.used; }
    bool selectedCanEditLabel() const { return m_selected.can_edit_label; }
    bool selectedCanCreatePaymentRequest() const { return m_selected.can_create_payment_request; }
    bool selectedHasPaymentRequest() const { return m_selected.has_payment_request; }

    void setCategory(const Category category)
    {
        if (m_category == category) return;
        m_category = category;
        Q_EMIT categoryChanged();
    }

    void setShowUsed(const bool show_used)
    {
        if (m_show_used == show_used) return;
        m_show_used = show_used;
        Q_EMIT showUsedChanged();
    }

    Q_INVOKABLE void refresh() { reconcileSelection(); }
    Q_INVOKABLE bool setAddressLabel(const QString& address, const QString& label)
    {
        if (!m_set_address_label_succeeds) {
            if (!address.isEmpty()) Q_EMIT labelSaveFailed(address);
            return false;
        }
        if (const Entry* existing = findEntry(address)) {
            const auto flight_it = m_in_flight_labels.find(address);
            if (flight_it != m_in_flight_labels.end()) {
                if (flight_it.value().label == label) {
                    flight_it.value().pending_revision = ensurePendingNoteForCommit(address, label);
                    if (m_selected_address == address) reconcileSelection();
                    return true;
                }
            } else if (existing->label == label) {
                clearPendingNote(address);
                return true;
            }
        }
        const uint64_t submitted_revision = ensurePendingNoteForCommit(address, label);
        const uint64_t request_id = m_next_label_save_id++;
        m_in_flight_labels.insert(address, InFlightLabelSave{.label = label, .request_id = request_id, .pending_revision = submitted_revision});
        notifyLabelRolesChanged(address, {PendingLabelRole});
        if (m_selected_address == address) reconcileSelection();

        QueuedLabelSave save{.address = address, .label = label, .request_id = request_id};
        if (m_hold_label_saves) {
            m_queued_label_saves.push_back(std::move(save));
            return true;
        }
        finishLabelSave(save, true);
        return true;
    }
    Q_INVOKABLE bool completeNextLabelSave(bool succeed)
    {
        if (m_queued_label_saves.empty()) return false;
        const QueuedLabelSave save = m_queued_label_saves.front();
        m_queued_label_saves.erase(m_queued_label_saves.begin());
        finishLabelSave(save, succeed);
        return true;
    }
    Q_INVOKABLE int pendingLabelSaveCount() const
    {
        return static_cast<int>(m_queued_label_saves.size());
    }
    Q_INVOKABLE bool selectAddress(const QString& address)
    {
        if (address.isEmpty() || !findEntry(address)) {
            clearSelection();
            return false;
        }
        m_selected_address = address;
        reconcileSelection();
        return true;
    }
    Q_INVOKABLE void clearSelection()
    {
        if (m_selected_address.isEmpty() && !m_selected.has_selection) return;
        m_selected_address.clear();
        reconcileSelection();
    }
    Q_INVOKABLE QString pendingNote(const QString& address, const QString& fallback = {}) const
    {
        const auto it = m_pending_notes.constFind(address);
        return it != m_pending_notes.constEnd() ? it.value().text : fallback;
    }
    Q_INVOKABLE void setPendingNote(const QString& address, const QString& note)
    {
        if (address.isEmpty()) return;
        if (!m_in_flight_labels.contains(address)) {
            if (const Entry* entry = findEntry(address); entry && entry->label == note) {
                clearPendingNote(address);
                return;
            }
        }
        const auto it = m_pending_notes.constFind(address);
        if (it != m_pending_notes.constEnd() && it.value().text == note) return;
        m_pending_notes.insert(address, PendingNote{.text = note, .revision = m_next_note_revision++});
        notifyLabelRolesChanged(address, {PendingLabelRole});
        Q_EMIT pendingNotesChanged();
        if (m_selected_address == address) reconcileSelection();
    }
    Q_INVOKABLE void clearPendingNote(const QString& address)
    {
        if (m_pending_notes.remove(address) == 0) return;
        notifyLabelRolesChanged(address, {PendingLabelRole});
        Q_EMIT pendingNotesChanged();
        if (m_selected_address == address) reconcileSelection();
    }
    Q_INVOKABLE QString addressAt(int row) const
    {
        return row >= 0 && row < rowCount() ? m_rows.at(row).address : QString{};
    }
    Q_INVOKABLE QString labelAt(int row) const
    {
        return row >= 0 && row < rowCount() ? m_rows.at(row).label : QString{};
    }
    Q_INVOKABLE QString pendingLabelAt(int row) const
    {
        return row >= 0 && row < rowCount() ? data(index(row), PendingLabelRole).toString() : QString{};
    }
    Q_INVOKABLE QVariantMap entryForAddress(const QString& address) const
    {
        const Entry* entry = findEntry(address);
        if (!entry) return {};
        return {{QStringLiteral("address"), entry->address}, {QStringLiteral("isUsed"), entry->used},
                {QStringLiteral("displayAmount"), entry->display_amount}, {QStringLiteral("hasAmount"), entry->has_amount}};
    }
    // Like a payment arriving: the address becomes used, so the rebuilt
    // list hides it while used addresses are not shown.
    Q_INVOKABLE void receivePaymentForTest(const QString& address, const QString& display_amount)
    {
        beginResetModel();
        for (auto it = m_rows.begin(); it != m_rows.end(); ++it) {
            if (it->address != address) continue;
            Entry paid = *it;
            paid.used = true;
            paid.display_amount = display_amount;
            paid.has_amount = true;
            paid.can_create_payment_request = false;
            m_hidden_entries[address] = paid;
            m_rows.erase(it);
            break;
        }
        endResetModel();
        Q_EMIT countChanged();
        reconcileSelection();
    }
    Q_INVOKABLE void removeEntryForTest(const QString& address)
    {
        beginResetModel();
        std::erase_if(m_rows, [&](const Entry& entry) { return entry.address == address; });
        m_hidden_entries.erase(address);
        endResetModel();
        Q_EMIT countChanged();
        reconcileSelection();
    }
    Q_INVOKABLE void setHasPaymentRequestForTest(const QString& address, bool has_request)
    {
        if (has_request) {
            m_request_addresses.insert(address);
        } else {
            m_request_addresses.remove(address);
        }
        reconcileSelection();
    }
    Q_INVOKABLE void resetForTest()
    {
        beginResetModel();
        m_rows.clear();
        m_hidden_entries.clear();
        m_pending_notes.clear();
        m_in_flight_labels.clear();
        m_queued_label_saves.clear();
        m_hold_label_saves = false;
        m_request_addresses.clear();
        m_selected_address.clear();
        m_selected = {};
        populateRows();
        endResetModel();
        Q_EMIT countChanged();
        Q_EMIT selectionChanged();
        Q_EMIT pendingNotesChanged();
    }

Q_SIGNALS:
    void categoryChanged();
    void showUsedChanged();
    void countChanged();
    void selectionChanged();
    void pendingNotesChanged();
    void labelSaveFailed(const QString& address);

private:
    struct Entry {
        QString address;
        QString label;
        QString category{QStringLiteral("single-use")};
        bool used{false};
        QString current_balance{QStringLiteral("0")};
        QString display_amount{QStringLiteral("₿ 0")};
        bool has_amount{false};
        QString script_type{QStringLiteral("P2WPKH")};
        bool can_edit_label{true};
        bool can_create_payment_request{true};
    };

    struct SelectedState {
        bool has_selection{false};
        QString address;
        QString label;
        QString amount;
        bool has_amount{false};
        QString category;
        QString script_type;
        bool used{false};
        bool can_edit_label{false};
        bool can_create_payment_request{false};
        bool has_payment_request{false};

        bool operator==(const SelectedState&) const = default;
    };

    struct PendingNote {
        QString text;
        uint64_t revision{0};
    };

    struct InFlightLabelSave {
        QString label;
        uint64_t request_id{0};
        uint64_t pending_revision{0};
    };

    struct QueuedLabelSave {
        QString address;
        QString label;
        uint64_t request_id{0};
    };

    QString submittedOrSavedLabel(const Entry& entry) const
    {
        const auto flight_it = m_in_flight_labels.constFind(entry.address);
        return flight_it != m_in_flight_labels.constEnd() ? flight_it.value().label : entry.label;
    }

    uint64_t ensurePendingNoteForCommit(const QString& address, const QString& label)
    {
        const auto existing_pending = m_pending_notes.constFind(address);
        if (existing_pending != m_pending_notes.constEnd() && existing_pending.value().text == label) {
            return existing_pending.value().revision;
        }
        const uint64_t revision = m_next_note_revision++;
        m_pending_notes.insert(address, PendingNote{.text = label, .revision = revision});
        notifyLabelRolesChanged(address, {PendingLabelRole});
        Q_EMIT pendingNotesChanged();
        return revision;
    }

    void finishLabelSave(const QueuedLabelSave& save, bool succeed)
    {
        if (!succeed) {
            bool superseded{false};
            if (const auto flight_it = m_in_flight_labels.constFind(save.address);
                flight_it != m_in_flight_labels.constEnd()) {
                if (flight_it.value().request_id == save.request_id) {
                    m_in_flight_labels.erase(flight_it);
                    notifyLabelRolesChanged(save.address, {PendingLabelRole});
                    if (m_selected_address == save.address) reconcileSelection();
                } else {
                    superseded = true;
                }
            }
            if (!superseded) Q_EMIT labelSaveFailed(save.address);
            return;
        }
        for (int row = 0; row < rowCount(); ++row) {
            Entry& entry{m_rows.at(row)};
            if (entry.address != save.address) continue;
            entry.label = save.label;
            Q_EMIT dataChanged(index(row), index(row), {LabelRole});
            break;
        }
        if (const auto flight_it = m_in_flight_labels.constFind(save.address);
            flight_it != m_in_flight_labels.constEnd() && flight_it.value().request_id == save.request_id) {
            const uint64_t matched_revision = flight_it.value().pending_revision;
            m_in_flight_labels.erase(flight_it);
            notifyLabelRolesChanged(save.address, {PendingLabelRole});
            if (const auto it = m_pending_notes.constFind(save.address);
                it != m_pending_notes.constEnd() && it.value().revision == matched_revision) {
                m_pending_notes.erase(it);
                notifyLabelRolesChanged(save.address, {PendingLabelRole});
                Q_EMIT pendingNotesChanged();
            }
        }
        reconcileSelection();
    }

    const Entry* findEntry(const QString& address) const
    {
        if (address.isEmpty()) return nullptr;
        for (const Entry& entry : m_rows) {
            if (entry.address == address) return &entry;
        }
        const auto hidden = m_hidden_entries.find(address);
        if (hidden != m_hidden_entries.end()) return &hidden->second;
        return nullptr;
    }

    void notifyLabelRolesChanged(const QString& address, const QList<int>& roles)
    {
        for (int row = 0; row < rowCount(); ++row) {
            if (m_rows.at(row).address != address) continue;
            const QModelIndex idx = index(row);
            Q_EMIT dataChanged(idx, idx, roles);
            return;
        }
    }

    void reconcileSelection()
    {
        SelectedState next;
        if (const Entry* entry = findEntry(m_selected_address)) {
            next.has_selection = true;
            next.address = entry->address;
            const auto pending_it = m_pending_notes.constFind(entry->address);
            next.label = pending_it != m_pending_notes.constEnd() ? pending_it.value().text : submittedOrSavedLabel(*entry);
            next.amount = entry->display_amount;
            next.has_amount = entry->has_amount;
            next.category = entry->category;
            next.script_type = entry->script_type;
            next.used = entry->used;
            next.can_edit_label = entry->can_edit_label;
            next.can_create_payment_request = entry->can_create_payment_request;
            next.has_payment_request = m_request_addresses.contains(entry->address);
        } else if (!m_selected_address.isEmpty()) {
            m_selected_address.clear();
        }
        if (m_selected == next) return;
        m_selected = std::move(next);
        Q_EMIT selectionChanged();
    }

    void populateRows()
    {
        for (int row = 0; row < 20; ++row) {
            m_rows.push_back({
                QStringLiteral("bcrt1qtestaddress%1").arg(row, 2, 10, QLatin1Char('0')),
                QStringLiteral("Original note %1").arg(row),
            });
        }
    }

    std::vector<Entry> m_rows;
    std::map<QString, Entry> m_hidden_entries;
    QHash<QString, PendingNote> m_pending_notes;
    QHash<QString, InFlightLabelSave> m_in_flight_labels;
    std::vector<QueuedLabelSave> m_queued_label_saves;
    QSet<QString> m_request_addresses;
    QString m_selected_address;
    SelectedState m_selected;
    uint64_t m_next_note_revision{1};
    uint64_t m_next_label_save_id{1};
    Category m_category{SingleUse};
    bool m_show_used{false};
    bool m_set_address_label_succeeds{false};
    bool m_hold_label_saves{false};
};

class MockFileDialog : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString title MEMBER m_title NOTIFY titleChanged)
    Q_PROPERTY(int fileMode MEMBER m_file_mode NOTIFY fileModeChanged)
    Q_PROPERTY(QString defaultSuffix MEMBER m_default_suffix NOTIFY defaultSuffixChanged)
    Q_PROPERTY(QStringList nameFilters MEMBER m_name_filters NOTIFY nameFiltersChanged)
    Q_PROPERTY(QUrl currentFolder MEMBER m_current_folder NOTIFY currentFolderChanged)
    Q_PROPERTY(QUrl currentFile MEMBER m_current_file NOTIFY currentFileChanged)
    Q_PROPERTY(QUrl selectedFile MEMBER m_selected_file NOTIFY selectedFileChanged)
    Q_PROPERTY(bool visible MEMBER m_visible NOTIFY visibleChanged)
    Q_PROPERTY(int openCalls MEMBER m_open_calls NOTIFY openCallsChanged)
    Q_PROPERTY(bool confirmOverwrite MEMBER m_confirm_overwrite NOTIFY confirmOverwriteChanged)

public:
    enum FileMode { OpenFile, SaveFile, Directory };
    Q_ENUM(FileMode)

    QString m_title;
    int m_file_mode{OpenFile};
    QString m_default_suffix;
    QStringList m_name_filters;
    QUrl m_current_folder;
    QUrl m_current_file;
    QUrl m_selected_file;
    bool m_visible{false};
    int m_open_calls{0};
    bool m_confirm_overwrite{true};

    Q_INVOKABLE void open()
    {
        ++m_open_calls;
        m_visible = true;
        Q_EMIT openCallsChanged();
        Q_EMIT visibleChanged();
    }

    Q_INVOKABLE void close()
    {
        m_visible = false;
        Q_EMIT visibleChanged();
    }

    /** Stand in for the user picking a file. */
    Q_INVOKABLE void selectAndAccept(const QUrl& file)
    {
        m_selected_file = file;
        m_visible = false;
        Q_EMIT selectedFileChanged();
        Q_EMIT visibleChanged();
        Q_EMIT accepted();
    }

Q_SIGNALS:
    void confirmOverwriteChanged();
    void titleChanged();
    void fileModeChanged();
    void defaultSuffixChanged();
    void nameFiltersChanged();
    void currentFolderChanged();
    void currentFileChanged();
    void selectedFileChanged();
    void visibleChanged();
    void openCallsChanged();
    void accepted();
    void rejected();
};

class MockPaymentRequest : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString id MEMBER m_id NOTIFY idChanged)
    Q_PROPERTY(QObject* amount READ amount CONSTANT)
    Q_PROPERTY(QString amountError MEMBER m_amount_error NOTIFY amountErrorChanged)
    Q_PROPERTY(QString label MEMBER m_label NOTIFY labelChanged)
    Q_PROPERTY(QString message MEMBER m_message NOTIFY messageChanged)
    Q_PROPERTY(QString noteSelf MEMBER m_note_self NOTIFY noteSelfChanged)
    Q_PROPERTY(QString address MEMBER m_address NOTIFY addressChanged)
    Q_PROPERTY(QString addressFormatted READ addressFormatted NOTIFY addressChanged)
    Q_PROPERTY(QString addressType MEMBER m_address_type NOTIFY addressTypeChanged)
    Q_PROPERTY(bool needsUnlock MEMBER m_needs_unlock NOTIFY needsUnlockChanged)
    Q_PROPERTY(QString unlockError MEMBER m_unlock_error NOTIFY unlockErrorChanged)
    Q_PROPERTY(QString createdIso MEMBER m_created_iso NOTIFY createdIsoChanged)
    Q_PROPERTY(QString qrPayload READ qrPayload NOTIFY addressChanged)
    Q_PROPERTY(bool paymentReceived MEMBER m_payment_received NOTIFY paymentReceivedChanged)
    Q_PROPERTY(qint64 receivedAmountSatoshi MEMBER m_received_amount NOTIFY receivedAmountChanged)
    Q_PROPERTY(bool isEditing MEMBER m_is_editing NOTIFY isEditingChanged)

public:
    MockPaymentRequest()
    {
        QQmlEngine::setObjectOwnership(&m_amount, QQmlEngine::CppOwnership);
    }
    bool m_payment_received{false};
    qint64 m_received_amount{0};
    QString m_id;
    QString m_amount_error;
    QString m_label;
    QString m_message;
    QString m_note_self;
    QString m_address;
    QString m_address_type;
    bool m_needs_unlock{false};
    QString m_unlock_error;
    QString m_created_iso;
    bool m_is_editing{true};
    MockBitcoinAmount m_amount{};

    QObject* amount() { return &m_amount; }
    QString addressFormatted() const { return m_address; }
    QString qrPayload() const { return m_address.isEmpty() || m_payment_received ? QString{} : QStringLiteral("bitcoin:") + m_address; }
    Q_INVOKABLE void clear()
    {
        m_payment_received = false;
        m_received_amount = 0;
        Q_EMIT receivedAmountChanged();
        Q_EMIT paymentReceivedChanged();
        m_id.clear();
        m_amount_error.clear();
        m_label.clear();
        m_message.clear();
        m_note_self.clear();
        m_address.clear();
        m_address_type.clear();
        m_needs_unlock = false;
        m_unlock_error.clear();
        m_created_iso.clear();
        m_is_editing = true;
        m_amount.m_display = QStringLiteral("0.00000000");
        m_amount.m_unit = MockBitcoinAmount::BTC;
        Q_EMIT idChanged();
        Q_EMIT amountErrorChanged();
        Q_EMIT labelChanged();
        Q_EMIT messageChanged();
        Q_EMIT noteSelfChanged();
        Q_EMIT addressChanged();
        Q_EMIT addressTypeChanged();
        Q_EMIT needsUnlockChanged();
        Q_EMIT unlockErrorChanged();
        Q_EMIT createdIsoChanged();
        Q_EMIT isEditingChanged();
        Q_EMIT m_amount.amountChanged();
        Q_EMIT m_amount.displayChanged();
    }
    Q_INVOKABLE void edit()
    {
        if (m_is_editing) return;
        m_is_editing = true;
        Q_EMIT isEditingChanged();
    }

Q_SIGNALS:
    void paymentReceivedChanged();
    void receivedAmountChanged();
    void idChanged();
    void amountErrorChanged();
    void labelChanged();
    void messageChanged();
    void noteSelfChanged();
    void addressChanged();
    void addressTypeChanged();
    void needsUnlockChanged();
    void unlockErrorChanged();
    void createdIsoChanged();
    void isEditingChanged();
    void templateApplied();
};

class MockReceiveRequests : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int count MEMBER m_count NOTIFY countChanged)

public:
    int m_count{0};

    Q_INVOKABLE QVariantList matchingEntriesForAddress(const QString& address) const
    {
        if (address != QStringLiteral("bcrt1qreceiveaddress")) {
            return {};
        }

        return {
            QVariantMap{
                {QStringLiteral("requestId"), QStringLiteral("req-1")},
                {QStringLiteral("label"), QStringLiteral("Alice")},
                {QStringLiteral("amountDisplay"), QStringLiteral("0.00100000 BTC")},
                {QStringLiteral("date"), QStringLiteral("Fri Jan 2 2026")},
            },
        };
    }

Q_SIGNALS:
    void countChanged();
};

class MockTransaction : public QObject
{
    Q_OBJECT

public:
    enum Status {
        Confirmed,
        Unconfirmed,
        Confirming,
        Conflicted,
        Abandoned,
        Immature,
        NotAccepted
    };
    Q_ENUM(Status)

    enum Type {
        Other,
        Generated,
        SendToAddress,
        SendToOther,
        RecvWithAddress,
        RecvFromOther,
        SendToSelf
    };
    Q_ENUM(Type)
};

class MockSendRecipient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* address READ address CONSTANT)
    Q_PROPERTY(QString addressError MEMBER m_address_error NOTIFY addressErrorChanged)
    Q_PROPERTY(QObject* amount READ amount CONSTANT)
    Q_PROPERTY(QString amountError MEMBER m_amount_error NOTIFY amountErrorChanged)
    Q_PROPERTY(QString paymentRequestLabel MEMBER m_request_label NOTIFY paymentRequestChanged)
    Q_PROPERTY(QString message MEMBER m_message NOTIFY paymentRequestChanged)
    Q_PROPERTY(bool hasPaymentRequest MEMBER m_has_request NOTIFY paymentRequestChanged)
    Q_PROPERTY(QString label MEMBER m_label NOTIFY labelChanged)
    Q_PROPERTY(bool isValid MEMBER m_is_valid NOTIFY isValidChanged)

public:
    MockSendRecipient()
    {
        QQmlEngine::setObjectOwnership(&m_address, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_amount, QQmlEngine::CppOwnership);
        m_address.setAddress(QStringLiteral("bcrt1qsendtoaddress"));
    }

    MockBitcoinAddress m_address{};
    QString m_address_error;
    MockBitcoinAmount m_amount{};
    QString m_amount_error;
    QString m_label;
    QString m_request_label, m_message;
    bool m_has_request{false};
    Q_INVOKABLE void applyPaymentRequest(const QString& address, const QString& label, const QString& message) { m_address.setAddress(address); m_request_label = label; m_message = message; m_has_request = true; Q_EMIT paymentRequestChanged(); }
    bool m_is_valid{true};

    QObject* address() { return &m_address; }
    QObject* amount() { return &m_amount; }

Q_SIGNALS:
    void paymentRequestChanged();
    void addressErrorChanged();
    void amountErrorChanged();
    void labelChanged();
    void isValidChanged();
};

class MockRecipientsModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QObject* current READ current NOTIFY currentChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(qint64 totalAmountSatoshi READ totalAmountSatoshi WRITE setTotalAmountSatoshi NOTIFY totalAmountChanged)
    Q_PROPERTY(bool allValid READ allValid WRITE setAllValid NOTIFY validationChanged)
    Q_PROPERTY(QString validationError READ validationError WRITE setValidationError NOTIFY validationChanged)

public:
    enum Roles {
        AddressRole = Qt::UserRole + 1,
        LabelRole,
        AmountRole, RecipientRole
    };

    struct RecipientRow {
        QString address;
        QString label;
        QString amount;
    };

    MockRecipientsModel()
    {
        m_rows.push_back({
            QStringLiteral("bcrt1qsendtoaddress"),
            QStringLiteral("recipient-1"),
            QStringLiteral("0.01000000 BTC"),
        });
    }

    QObject* current() const { return m_current; }
    int currentIndex() const { return m_current_index; } // 1-based, matches QML expectations.
    int count() const { return static_cast<int>(m_rows.size()); }
    qint64 totalAmountSatoshi() const { return m_total_amount_satoshi; }
    bool allValid() const { return m_all_valid; }
    QString validationError() const { return m_validation_error; }

    void setAllValid(bool all_valid)
    {
        if (m_all_valid == all_valid) return;
        m_all_valid = all_valid;
        Q_EMIT validationChanged();
    }

    void setValidationError(const QString& validation_error)
    {
        if (m_validation_error == validation_error) return;
        m_validation_error = validation_error;
        Q_EMIT validationChanged();
    }

    void setTotalAmountSatoshi(qint64 total_amount_satoshi)
    {
        if (m_total_amount_satoshi == total_amount_satoshi) return;
        m_total_amount_satoshi = total_amount_satoshi;
        Q_EMIT totalAmountChanged();
    }

    Q_INVOKABLE void setCurrent(QObject* recipient)
    {
        m_current = recipient;
        Q_EMIT currentChanged();
        Q_EMIT currentRecipientChanged();
    }

    Q_INVOKABLE void setCurrentIndex(int index)
    {
        const int bounded = std::clamp(index + 1, 1, std::max(1, count()));
        if (m_current_index == bounded) return;
        m_current_index = bounded;
        Q_EMIT currentIndexChanged();
    }

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        Q_UNUSED(parent);
        return count();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= count()) return {};
        const RecipientRow& row = m_rows.at(index.row());
        switch (role) {
        case RecipientRole: return QVariant::fromValue(m_current);
        case AddressRole: return row.address;
        case LabelRole: return row.label;
        case AmountRole: return row.amount;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {RecipientRole, "recipientObject"},
            {AddressRole, "address"},
            {LabelRole, "label"},
            {AmountRole, "amount"},
        };
    }

    Q_INVOKABLE void clearToFront()
    {
        beginResetModel();
        while (m_rows.size() > 1) {
            m_rows.pop_back();
        }
        endResetModel();
        m_current_index = 1;
        setTotalAmountSatoshi(0);
        Q_EMIT countChanged();
        Q_EMIT currentIndexChanged();
        Q_EMIT listCleared();
    }

    Q_INVOKABLE void add()
    {
        const int row = count();
        beginInsertRows(QModelIndex{}, row, row);
        const int next = row + 1;
        m_rows.push_back({
            QStringLiteral("bcrt1qrecipient%1").arg(next),
            QStringLiteral("recipient-%1").arg(next),
            QStringLiteral("0.00%1 BTC").arg(next),
        });
        endInsertRows();
        m_current_index = count();
        Q_EMIT countChanged();
        Q_EMIT currentIndexChanged();
    }

    Q_INVOKABLE void prev() { setCurrentIndex(m_current_index - 2); }
    Q_INVOKABLE void next() { setCurrentIndex(m_current_index); }

    Q_INVOKABLE void clear() { clearToFront(); }
    Q_INVOKABLE void removeAt(int) { remove(); }
    Q_INVOKABLE void remove()
    {
        if (count() <= 1) return;
        const int row = count() - 1;
        beginRemoveRows(QModelIndex{}, row, row);
        m_rows.pop_back();
        endRemoveRows();
        if (m_current_index > count()) m_current_index = count();
        Q_EMIT countChanged();
        Q_EMIT currentIndexChanged();
    }

Q_SIGNALS:
    void currentChanged();
    void currentRecipientChanged();
    void currentIndexChanged();
    void countChanged();
    void totalAmountChanged();
    void listCleared();
    void validationChanged();

private:
    QObject* m_current{nullptr};
    int m_current_index{1};
    qint64 m_total_amount_satoshi{0};
    std::vector<RecipientRow> m_rows{};
    bool m_all_valid{true};
    QString m_validation_error;
};

class MockCoinsListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(qint64 totalSelectedSatoshi READ totalSelectedSatoshi NOTIFY selectedCoinsCountChanged)
    Q_PROPERTY(qint64 totalSatoshi READ totalSatoshi CONSTANT)
    Q_PROPERTY(qint64 lockedSatoshi READ lockedSatoshi CONSTANT)
    Q_PROPERTY(int visibleCount READ coinCount NOTIFY coinCountChanged)
    Q_PROPERTY(QString searchText MEMBER m_search NOTIFY viewChanged)
    Q_PROPERTY(QString sortBy MEMBER m_sort NOTIFY viewChanged)
    Q_PROPERTY(QString filter MEMBER m_filter NOTIFY viewChanged)
    Q_PROPERTY(QString groupBy MEMBER m_group NOTIFY viewChanged)
    Q_PROPERTY(bool sortDescending MEMBER m_descending NOTIFY viewChanged)
    Q_PROPERTY(int selectedCoinsCount READ selectedCoinsCount NOTIFY selectedCoinsCountChanged)
    Q_PROPERTY(int coinCount READ coinCount NOTIFY coinCountChanged)
    Q_PROPERTY(QString totalSelected READ totalSelected NOTIFY totalSelectedChanged)
    Q_PROPERTY(bool overRequiredAmount READ overRequiredAmount NOTIFY overRequiredAmountChanged)
    Q_PROPERTY(QString changeAmount READ changeAmount NOTIFY changeAmountChanged)

public:
    enum Roles {
        AddressRole = Qt::UserRole + 1,
        AmountRole,
        LabelRole,
        LockedRole,
        SelectedRole, DateRole, IdRole, GroupRole, SatoshiRole, GroupFirstRole, GroupLastRole
    };

    struct CoinRow {
        QString address;
        QString amount;
        QString label;
        bool locked;
        bool selected;
        QString id;
    };

    MockCoinsListModel()
    {
        m_rows = {
            {QStringLiteral("bcrt1qcoin1"), QStringLiteral("0.00100000 BTC"), QStringLiteral("utxo-1"), false, false, QStringLiteral("coin-1")},
            {QStringLiteral("bcrt1qcoin2"), QStringLiteral("0.00200000 BTC"), QStringLiteral("utxo-2"), false, false, QStringLiteral("coin-2")},
            {QStringLiteral("bcrt1qcoin3"), QStringLiteral("0.00300000 BTC"), QStringLiteral(""), true, false, QStringLiteral("coin-3")},
        };
    }

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        Q_UNUSED(parent);
        return static_cast<int>(m_rows.size());
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
        const CoinRow& row = m_rows.at(index.row());
        switch (role) {
        case DateRole: return QDateTime::fromSecsSinceEpoch(1700000000);
        case IdRole: return row.id;
        case GroupRole: return QStringLiteral("November 2023");
        case GroupFirstRole: return index.row() == 0;
        case GroupLastRole: return index.row() == rowCount() - 1;
        case SatoshiRole: return (index.row() + 1) * 100000;
        case AddressRole: return row.address;
        case AmountRole: return row.amount;
        case LabelRole: return row.label;
        case LockedRole: return row.locked;
        case SelectedRole: return row.selected;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {DateRole, "date"}, {IdRole, "coinId"}, {GroupRole, "groupTitle"}, {SatoshiRole, "amountSatoshi"},
            {GroupFirstRole, "groupFirst"}, {GroupLastRole, "groupLast"},
            {AddressRole, "address"},
            {AmountRole, "amount"},
            {LabelRole, "label"},
            {LockedRole, "locked"},
            {SelectedRole, "selected"},
        };
    }

    int selectedCoinsCount() const
    {
        return std::count_if(m_rows.begin(), m_rows.end(), [](const CoinRow& row) { return row.selected; });
    }

    qint64 totalSelectedSatoshi() const { qint64 sum = 0; for (size_t i=0;i<m_rows.size();++i) if(m_rows[i].selected) sum += (i+1)*100000; return sum; }
    qint64 totalSatoshi() const { return 600000; }
    qint64 lockedSatoshi() const { return 300000; }
    Q_INVOKABLE void beginSelection() { m_snapshot = m_rows; }
    Q_INVOKABLE void applySelection() { m_snapshot.clear(); }
    Q_INVOKABLE void cancelSelection() { if (m_snapshot.empty()) return; beginResetModel(); m_rows=m_snapshot; m_snapshot.clear(); endResetModel(); emitAggregateSignals(); }
    Q_INVOKABLE bool setCoinsLocked(const QStringList&, bool) { return true; }
    int coinCount() const { return rowCount(); }

    QString totalSelected() const
    {
        return QStringLiteral("%1 selected").arg(selectedCoinsCount());
    }

    bool overRequiredAmount() const { return selectedCoinsCount() > 1; }

    QString changeAmount() const
    {
        return overRequiredAmount() ? QStringLiteral("0.00050000 BTC") : QStringLiteral("0.00000000 BTC");
    }

    Q_INVOKABLE void toggleCoinSelection(int index)
    {
        if (index < 0 || index >= rowCount()) return;
        toggleCoinSelectionById(m_rows[static_cast<size_t>(index)].id);
    }

    Q_INVOKABLE bool toggleCoinSelectionById(const QString& id)
    {
        for (int i = 0; i < rowCount(); ++i) {
            CoinRow& row = m_rows[static_cast<size_t>(i)];
            if (row.id != id) continue;
            row.selected = !row.selected;
            const QModelIndex model_index = createIndex(i, 0);
            Q_EMIT dataChanged(model_index, model_index, {SelectedRole});
            emitAggregateSignals();
            return true;
        }
        return false;
    }

    Q_INVOKABLE bool isCoinSelected(const QString& id) const
    {
        const auto coin = std::find_if(m_rows.begin(), m_rows.end(), [&id](const CoinRow& row) { return row.id == id; });
        return coin != m_rows.end() && coin->selected;
    }

    Q_INVOKABLE void prependCoinForTest()
    {
        beginInsertRows(QModelIndex{}, 0, 0);
        m_rows.insert(m_rows.begin(), {QStringLiteral("bcrt1qnewcoin"), QStringLiteral("0.00400000 BTC"),
                                      QStringLiteral("new-coin"), false, false, QStringLiteral("new-coin")});
        endInsertRows();
        Q_EMIT coinCountChanged();
    }

    Q_INVOKABLE void removeCoinForTest(const QString& id)
    {
        const auto coin = std::find_if(m_rows.begin(), m_rows.end(), [&id](const CoinRow& row) { return row.id == id; });
        if (coin == m_rows.end()) return;
        const int index = static_cast<int>(std::distance(m_rows.begin(), coin));
        beginRemoveRows(QModelIndex{}, index, index);
        m_rows.erase(coin);
        endRemoveRows();
        Q_EMIT coinCountChanged();
        emitAggregateSignals();
    }

    Q_INVOKABLE void reset()
    {
        beginResetModel();
        m_rows = {
            {QStringLiteral("bcrt1qcoin1"), QStringLiteral("0.00100000 BTC"), QStringLiteral("utxo-1"), false, false, QStringLiteral("coin-1")},
            {QStringLiteral("bcrt1qcoin2"), QStringLiteral("0.00200000 BTC"), QStringLiteral("utxo-2"), false, false, QStringLiteral("coin-2")},
            {QStringLiteral("bcrt1qcoin3"), QStringLiteral("0.00300000 BTC"), QStringLiteral(""), true, false, QStringLiteral("coin-3")},
        };
        endResetModel();
        emitAggregateSignals();
    }

Q_SIGNALS:
    void viewChanged();
    void selectedCoinsCountChanged();
    void coinCountChanged();
    void totalSelectedChanged();
    void overRequiredAmountChanged();
    void changeAmountChanged();

private:
    void emitAggregateSignals()
    {
        Q_EMIT selectedCoinsCountChanged();
        Q_EMIT totalSelectedChanged();
        Q_EMIT overRequiredAmountChanged();
        Q_EMIT changeAmountChanged();
    }

    std::vector<CoinRow> m_rows{}, m_snapshot{};
    QString m_search, m_sort{"date"}, m_filter{"all"}, m_group{"month"};
    bool m_descending{true};
};

class MockWalletBackupModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool exportingWatchOnly READ exportingWatchOnly NOTIFY busyChanged)
    Q_PROPERTY(bool canExportWatchOnly READ canExportWatchOnly NOTIFY capabilitiesChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool overwriteConfirmationPending READ overwriteConfirmationPending NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwritePath READ pendingOverwritePath NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwriteFolder READ pendingOverwriteFolder NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingOverwriteFileName READ pendingOverwriteFileName NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(bool pendingOverwriteIsWalletFile READ pendingOverwriteIsWalletFile NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingKeepBothPath READ pendingKeepBothPath NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(QString pendingKeepBothFileName READ pendingKeepBothFileName NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(bool pendingOverwriteWatchOnly READ pendingOverwriteWatchOnly NOTIFY overwriteConfirmationChanged)
    Q_PROPERTY(int backupCalls READ backupCalls NOTIFY callsChanged)
    Q_PROPERTY(QString lastBackupPath READ lastBackupPath NOTIFY callsChanged)
    Q_PROPERTY(bool lastBackupReplace READ lastBackupReplace NOTIFY callsChanged)
    Q_PROPERTY(int watchOnlyExportCalls READ watchOnlyExportCalls NOTIFY callsChanged)
    Q_PROPERTY(QString lastWatchOnlyExportPath READ lastWatchOnlyExportPath NOTIFY callsChanged)
    Q_PROPERTY(bool lastWatchOnlyExportReplace READ lastWatchOnlyExportReplace NOTIFY callsChanged)
    Q_PROPERTY(QString backupTestError MEMBER m_backup_test_error NOTIFY callsChanged)

public:
    explicit MockWalletBackupModel(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    bool busy() const { return m_busy; }
    bool exportingWatchOnly() const { return m_busy && m_exporting_watch_only; }
    bool canExportWatchOnly() const { return m_can_export_watch_only; }
    QString error() const { return m_error; }
    bool overwriteConfirmationPending() const { return m_overwrite_pending; }
    QString pendingOverwritePath() const { return m_pending_path; }
    QString pendingOverwriteFolder() const { return m_pending_folder; }
    QString pendingOverwriteFileName() const { return m_pending_file_name; }
    bool pendingOverwriteIsWalletFile() const { return m_pending_is_wallet_file; }
    QString pendingKeepBothPath() const { return m_pending_keep_both_path; }
    QString pendingKeepBothFileName() const { return m_pending_keep_both_file_name; }
    bool pendingOverwriteWatchOnly() const { return m_overwrite_pending && m_pending_watch_only; }
    int backupCalls() const { return m_backup_calls; }
    QString lastBackupPath() const { return m_last_backup_path; }
    bool lastBackupReplace() const { return m_last_backup_replace; }
    int watchOnlyExportCalls() const { return m_watch_only_export_calls; }
    QString lastWatchOnlyExportPath() const { return m_last_watch_only_export_path; }
    bool lastWatchOnlyExportReplace() const { return m_last_watch_only_export_replace; }

    Q_INVOKABLE QString defaultFileName(bool watch_only = false) const
    {
        return watch_only
            ? QStringLiteral("wallet-watchonly-2026-01-02.dat")
            : QStringLiteral("wallet-2026-01-02.bak");
    }

    Q_INVOKABLE QString defaultFilePath(bool watch_only = false, const QString& folder = {}) const
    {
        const QString base = folder.isEmpty() ? QStringLiteral("/tmp/a#b%c") : folder;
        return base + QLatin1Char('/') + defaultFileName(watch_only);
    }

    Q_INVOKABLE void setTestDestination(const QString& path, const QVariantMap& dest)
    {
        m_test_destinations.insert(path, dest);
    }

    Q_INVOKABLE void clearTestDestinations() { m_test_destinations.clear(); }

    Q_INVOKABLE void setCanExportWatchOnly(bool value)
    {
        if (m_can_export_watch_only == value) return;
        m_can_export_watch_only = value;
        Q_EMIT capabilitiesChanged();
    }

    Q_INVOKABLE bool saveWalletFile(const QString& path, bool watch_only = false)
    {
        clearError();
        cancelOverwrite();
        if (m_busy || (watch_only && !m_can_export_watch_only)) return false;

        if (m_test_destinations.contains(path)) {
            const QVariantMap dest = m_test_destinations.value(path).toMap();
            const QString status = dest.value(QStringLiteral("status")).toString();
            if (status == QLatin1String("blocked")) {
                const QString err = dest.value(QStringLiteral("error")).toString();
                m_error = err;
                Q_EMIT errorChanged();
                Q_EMIT saveFinished(false, watch_only, path, err);
                return true;
            }
            if (status == QLatin1String("walletFile") || status == QLatin1String("otherFile")) {
                m_overwrite_pending = true;
                m_pending_watch_only = watch_only;
                m_pending_path = dest.value(QStringLiteral("path"), path).toString();
                m_pending_folder = dest.value(QStringLiteral("folder")).toString();
                m_pending_file_name = dest.value(QStringLiteral("fileName")).toString();
                m_pending_is_wallet_file = (status == QLatin1String("walletFile"));
                m_pending_keep_both_path = dest.value(QStringLiteral("keepBothPath")).toString();
                m_pending_keep_both_file_name = dest.value(QStringLiteral("keepBothFileName")).toString();
                Q_EMIT overwriteConfirmationChanged();
                return true;
            }
        }
        return runWrite(path, watch_only, /*replace=*/false);
    }

    Q_INVOKABLE bool backupWallet(const QString& path) { return saveWalletFile(path, false); }
    Q_INVOKABLE bool exportWatchOnlyWallet(const QString& path) { return saveWalletFile(path, true); }

    Q_INVOKABLE bool confirmOverwrite()
    {
        if (!m_overwrite_pending) return false;
        const QString path = m_pending_path;
        const bool watch_only = m_pending_watch_only;
        cancelOverwrite();
        return runWrite(path, watch_only, /*replace=*/true);
    }

    Q_INVOKABLE bool confirmKeepBoth()
    {
        if (!m_overwrite_pending) return false;
        const QString path = m_pending_keep_both_path;
        const bool watch_only = m_pending_watch_only;
        cancelOverwrite();
        return runWrite(path, watch_only, /*replace=*/false);
    }

    Q_INVOKABLE void cancelOverwrite()
    {
        if (!m_overwrite_pending) return;
        m_overwrite_pending = false;
        m_pending_watch_only = false;
        m_pending_path.clear();
        m_pending_folder.clear();
        m_pending_file_name.clear();
        m_pending_is_wallet_file = false;
        m_pending_keep_both_path.clear();
        m_pending_keep_both_file_name.clear();
        Q_EMIT overwriteConfirmationChanged();
    }

    Q_INVOKABLE void finishWatchOnlyExport(const QString& error)
    {
        if (!m_busy || !m_exporting_watch_only) return;
        m_busy = false;
        m_exporting_watch_only = false;
        Q_EMIT busyChanged();
        m_error = error;
        Q_EMIT errorChanged();
        Q_EMIT saveFinished(error.isEmpty(), true, m_last_watch_only_export_path, error);
    }

    Q_INVOKABLE void clearError()
    {
        if (m_error.isEmpty()) return;
        m_error.clear();
        Q_EMIT errorChanged();
    }

    void reset()
    {
        cancelOverwrite();
        m_test_destinations.clear();
        m_busy = false;
        m_exporting_watch_only = false;
        m_can_export_watch_only = true;
        m_backup_calls = 0;
        m_last_backup_path.clear();
        m_last_backup_replace = false;
        m_watch_only_export_calls = 0;
        m_last_watch_only_export_path.clear();
        m_last_watch_only_export_replace = false;
        m_backup_test_error.clear();
        clearError();
        Q_EMIT busyChanged();
        Q_EMIT capabilitiesChanged();
        Q_EMIT callsChanged();
    }

Q_SIGNALS:
    void busyChanged();
    void capabilitiesChanged();
    void errorChanged();
    void overwriteConfirmationChanged();
    void callsChanged();
    void backupFinished(bool success, const QString& error);
    void saveFinished(bool success, bool watchOnly, const QString& path, const QString& error);

private:
    bool runWrite(const QString& path, bool watch_only, bool replace)
    {
        if (watch_only) {
            ++m_watch_only_export_calls;
            m_last_watch_only_export_path = path;
            m_last_watch_only_export_replace = replace;
            m_busy = true;
            m_exporting_watch_only = true;
            Q_EMIT callsChanged();
            Q_EMIT busyChanged();
            return true;
        }
        ++m_backup_calls;
        m_last_backup_path = path;
        m_last_backup_replace = replace;
        Q_EMIT callsChanged();
        if (m_backup_test_error.isEmpty()) {
            Q_EMIT saveFinished(true, false, path, {});
            Q_EMIT backupFinished(true, {});
            return true;
        }
        m_error = m_backup_test_error;
        Q_EMIT errorChanged();
        Q_EMIT saveFinished(false, false, path, m_backup_test_error);
        Q_EMIT backupFinished(false, m_backup_test_error);
        return true;
    }

    QVariantMap m_test_destinations;
    bool m_busy{false};
    bool m_exporting_watch_only{false};
    bool m_can_export_watch_only{true};
    QString m_error;
    bool m_overwrite_pending{false};
    bool m_pending_watch_only{false};
    QString m_pending_path;
    QString m_pending_folder;
    QString m_pending_file_name;
    bool m_pending_is_wallet_file{false};
    QString m_pending_keep_both_path;
    QString m_pending_keep_both_file_name;
    int m_backup_calls{0};
    QString m_last_backup_path;
    bool m_last_backup_replace{false};
    int m_watch_only_export_calls{0};
    QString m_last_watch_only_export_path;
    bool m_last_watch_only_export_replace{false};
    QString m_backup_test_error;
};

class MockWalletDescriptorsModel;

class MockWalletDescriptorExportItem : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool valid READ valid NOTIFY changed)
    Q_PROPERTY(bool hasPreviousKeys READ hasPreviousKeys NOTIFY changed)
    Q_PROPERTY(QString id READ id NOTIFY changed)
    Q_PROPERTY(QString label READ label NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(QString scriptName READ scriptName NOTIFY changed)
    Q_PROPERTY(QString descriptor READ descriptor NOTIFY changed)
    Q_PROPERTY(bool hasDescriptorParts READ hasDescriptorParts NOTIFY changed)
    Q_PROPERTY(QString partsOpening READ partsOpening NOTIFY changed)
    Q_PROPERTY(QString partsOrigin READ partsOrigin NOTIFY changed)
    Q_PROPERTY(QString partsKey READ partsKey NOTIFY changed)
    Q_PROPERTY(QString partsPath READ partsPath NOTIFY changed)
    Q_PROPERTY(QString partsClosing READ partsClosing NOTIFY changed)
    Q_PROPERTY(QString partsChecksum READ partsChecksum NOTIFY changed)
    Q_PROPERTY(QString receiveChain READ receiveChain NOTIFY changed)
    Q_PROPERTY(QString changeChain READ changeChain NOTIFY changed)
    Q_PROPERTY(bool coversChange READ coversChange NOTIFY changed)
    Q_PROPERTY(QString xpub READ xpub NOTIFY changed)
    Q_PROPERTY(QString extendedKey READ extendedKey NOTIFY changed)
    Q_PROPERTY(QString fingerprint READ fingerprint NOTIFY changed)
    Q_PROPERTY(QString derivationPath READ derivationPath NOTIFY changed)

public:
    MockWalletDescriptorExportItem(QString address_type, const MockWalletDescriptorsModel& model, QObject* parent = nullptr);

    bool valid() const;
    bool hasPreviousKeys() const;
    QString id() const;
    QString label() const;
    QString description() const;
    QString scriptName() const;
    QString descriptor() const;
    bool hasDescriptorParts() const;
    QString partsOpening() const;
    QString partsOrigin() const;
    QString partsKey() const;
    QString partsPath() const;
    QString partsClosing() const;
    QString partsChecksum() const;
    QString receiveChain() const;
    QString changeChain() const;
    bool coversChange() const;
    QString xpub() const;
    QString extendedKey() const;
    QString fingerprint() const;
    QString derivationPath() const;

Q_SIGNALS:
    void changed();

private:
    QVariantMap activeData() const;
    QVariantMap parts() const;

    QString m_address_type;
    const MockWalletDescriptorsModel& m_model;
};

class MockWalletDescriptorExportListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        LabelRole,
        DescriptionRole,
        ScriptNameRole,
        DescriptorRole,
        HasDescriptorPartsRole,
        PartsOpeningRole,
        PartsOriginRole,
        PartsKeyRole,
        PartsPathRole,
        PartsClosingRole,
        PartsChecksumRole,
        ReceiveChainRole,
        ChangeChainRole,
        CoversChangeRole,
        XpubRole,
        ExtendedKeyRole,
        FingerprintRole,
        DerivationPathRole,
    };

    explicit MockWalletDescriptorExportListModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        if (parent.isValid()) return 0;
        return static_cast<int>(m_rows.size());
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size())) {
            return {};
        }
        const QVariantMap& item = m_rows.at(index.row());
        const QVariantMap parts = item.value(QStringLiteral("descriptorParts")).toMap();
        switch (role) {
        case IdRole: return item.value(QStringLiteral("id")).toString();
        case LabelRole: return item.value(QStringLiteral("label")).toString();
        case DescriptionRole: return item.value(QStringLiteral("description")).toString();
        case ScriptNameRole: return item.value(QStringLiteral("scriptName")).toString();
        case DescriptorRole: return item.value(QStringLiteral("descriptor")).toString();
        case HasDescriptorPartsRole: return !parts.isEmpty();
        case PartsOpeningRole: return parts.value(QStringLiteral("opening")).toString();
        case PartsOriginRole: return parts.value(QStringLiteral("origin")).toString();
        case PartsKeyRole: return parts.value(QStringLiteral("key")).toString();
        case PartsPathRole: return parts.value(QStringLiteral("path")).toString();
        case PartsClosingRole: return parts.value(QStringLiteral("closing")).toString();
        case PartsChecksumRole: return parts.value(QStringLiteral("checksum")).toString();
        case ReceiveChainRole: return item.value(QStringLiteral("receiveChain")).toString();
        case ChangeChainRole: return item.value(QStringLiteral("changeChain")).toString();
        case CoversChangeRole: return item.value(QStringLiteral("coversChange")).toBool();
        case XpubRole: return item.value(QStringLiteral("xpub")).toString();
        case ExtendedKeyRole: return item.value(QStringLiteral("extendedKey")).toString();
        case FingerprintRole: return item.value(QStringLiteral("fingerprint")).toString();
        case DerivationPathRole: return item.value(QStringLiteral("derivationPath")).toString();
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {IdRole, "exportId"},
            {LabelRole, "label"},
            {DescriptionRole, "description"},
            {ScriptNameRole, "scriptName"},
            {DescriptorRole, "descriptor"},
            {HasDescriptorPartsRole, "hasDescriptorParts"},
            {PartsOpeningRole, "partsOpening"},
            {PartsOriginRole, "partsOrigin"},
            {PartsKeyRole, "partsKey"},
            {PartsPathRole, "partsPath"},
            {PartsClosingRole, "partsClosing"},
            {PartsChecksumRole, "partsChecksum"},
            {ReceiveChainRole, "receiveChain"},
            {ChangeChainRole, "changeChain"},
            {CoversChangeRole, "coversChange"},
            {XpubRole, "xpub"},
            {ExtendedKeyRole, "extendedKey"},
            {FingerprintRole, "fingerprint"},
            {DerivationPathRole, "derivationPath"},
        };
    }

    int count() const { return static_cast<int>(m_rows.size()); }
    bool isEmpty() const { return m_rows.isEmpty(); }
    const QList<QVariantMap>& rows() const { return m_rows; }
    Q_INVOKABLE QString idAt(int index) const
    {
        if (index < 0 || index >= m_rows.size()) return {};
        return m_rows.at(index).value(QStringLiteral("id")).toString();
    }

    void replaceAll(QList<QVariantMap> rows)
    {
        const int previous = count();
        beginResetModel();
        m_rows = std::move(rows);
        endResetModel();
        if (count() != previous) Q_EMIT countChanged();
    }

Q_SIGNALS:
    void countChanged();

private:
    QList<QVariantMap> m_rows;
};

class MockWalletDescriptorsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool canShow READ canShow NOTIFY changed)
    Q_PROPERTY(bool coversChange READ coversChange NOTIFY changed)
    Q_PROPERTY(QString sharedFingerprint READ sharedFingerprint NOTIFY changed)
    Q_PROPERTY(MockWalletDescriptorExportListModel* activeExports READ activeExports CONSTANT)
    Q_PROPERTY(MockWalletDescriptorExportListModel* inactiveExports READ inactiveExports CONSTANT)
    Q_PROPERTY(int omittedImportCount READ omittedImportCount NOTIFY importDataChanged)
    Q_PROPERTY(QString importJson READ importJson NOTIFY importDataChanged)
    Q_PROPERTY(bool importDataLoading READ importDataLoading NOTIFY importDataChanged)

public:
    explicit MockWalletDescriptorsModel(QObject* parent = nullptr)
        : QObject(parent)
        , m_active_exports(this)
        , m_inactive_exports(this)
    {
    }

    bool canShow() const { return !m_active_exports.isEmpty() || !m_inactive_exports.isEmpty(); }
    bool coversChange() const
    {
        const auto& active = m_active_exports.rows();
        const auto& inactive = m_inactive_exports.rows();
        if (active.isEmpty() && inactive.isEmpty()) return false;
        const auto covers = [](const QVariantMap& row) { return row.value(QStringLiteral("coversChange")).toBool(); };
        return std::all_of(active.cbegin(), active.cend(), covers) &&
               std::all_of(inactive.cbegin(), inactive.cend(), covers);
    }
    QString sharedFingerprint() const
    {
        const auto& active = m_active_exports.rows();
        const auto& inactive = m_inactive_exports.rows();
        if (active.isEmpty() && inactive.isEmpty()) return {};
        const QString fp = (!active.isEmpty() ? active.first() : inactive.first()).value(QStringLiteral("fingerprint")).toString();
        const auto matches = [&](const QVariantMap& row) { return row.value(QStringLiteral("fingerprint")).toString() == fp; };
        return (std::all_of(active.cbegin(), active.cend(), matches) &&
                std::all_of(inactive.cbegin(), inactive.cend(), matches)) ? fp : QString{};
    }
    MockWalletDescriptorExportListModel* activeExports()
    {
        QQmlEngine::setObjectOwnership(&m_active_exports, QQmlEngine::CppOwnership);
        return &m_active_exports;
    }
    MockWalletDescriptorExportListModel* inactiveExports()
    {
        QQmlEngine::setObjectOwnership(&m_inactive_exports, QQmlEngine::CppOwnership);
        return &m_inactive_exports;
    }
    int omittedImportCount() const { return m_omitted_import_count; }
    QString importJson() const { return m_import_json; }
    bool importDataLoading() const { return false; }

    Q_INVOKABLE void refresh() {}
    Q_INVOKABLE void ensureImportData() {}
    Q_INVOKABLE MockWalletDescriptorExportItem* exportForAddressType(const QString& address_type)
    {
        auto* item = m_active_items.value(address_type);
        if (!item) {
            item = new MockWalletDescriptorExportItem(address_type, *this, this);
            m_active_items.insert(address_type, item);
        }
        QQmlEngine::setObjectOwnership(item, QQmlEngine::CppOwnership);
        return item;
    }
    Q_INVOKABLE bool hasPreviousKeysFor(const QString& address_type) const
    {
        for (const QVariantMap& entry : m_inactive_exports.rows()) {
            if (entry.value(QStringLiteral("id")).toString() == address_type) return true;
        }
        return false;
    }

    Q_INVOKABLE void setOmittedImportCountForTest(int count)
    {
        if (m_omitted_import_count == count) return;
        m_omitted_import_count = count;
        Q_EMIT importDataChanged();
    }

    void setExportsForTest(const QVariantList& active, const QVariantList& inactive)
    {
        QList<QVariantMap> active_rows;
        active_rows.reserve(active.size());
        for (const QVariant& entry : active) active_rows.push_back(entry.toMap());
        QList<QVariantMap> inactive_rows;
        inactive_rows.reserve(inactive.size());
        for (const QVariant& entry : inactive) inactive_rows.push_back(entry.toMap());
        const auto changed_items = collectChangedItems(active_rows, inactive_rows);
        m_active_exports.replaceAll(std::move(active_rows));
        m_inactive_exports.replaceAll(std::move(inactive_rows));
        QJsonArray json_items;
        for (const QVariantMap& row : m_active_exports.rows()) {
            QJsonObject obj;
            obj.insert(QStringLiteral("desc"), row.value(QStringLiteral("descriptor")).toString());
            json_items.append(obj);
        }
        for (const QVariantMap& row : m_inactive_exports.rows()) {
            QJsonObject obj;
            obj.insert(QStringLiteral("desc"), row.value(QStringLiteral("descriptor")).toString());
            json_items.append(obj);
        }
        m_import_json = json_items.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(json_items).toJson(QJsonDocument::Compact));
        for (MockWalletDescriptorExportItem* item : changed_items) Q_EMIT item->changed();
        Q_EMIT changed();
        Q_EMIT importDataChanged();
    }

    void reset()
    {
        const auto changed_items = collectChangedItems({}, {});
        m_active_exports.replaceAll({});
        m_inactive_exports.replaceAll({});
        m_omitted_import_count = 0;
        m_import_json.clear();
        for (MockWalletDescriptorExportItem* item : changed_items) Q_EMIT item->changed();
        Q_EMIT changed();
        Q_EMIT importDataChanged();
    }

Q_SIGNALS:
    void changed();
    void importDataChanged();

private:
    friend class MockWalletDescriptorExportItem;

    static const QVariantMap* findById(const QList<QVariantMap>& rows, const QString& address_type)
    {
        for (const QVariantMap& row : rows) {
            if (row.value(QStringLiteral("id")).toString() == address_type) return &row;
        }
        return nullptr;
    }

    const QVariantMap* findActiveExport(const QString& address_type) const
    {
        return findById(m_active_exports.rows(), address_type);
    }

    std::vector<MockWalletDescriptorExportItem*> collectChangedItems(const QList<QVariantMap>& next_active,
                                                                     const QList<QVariantMap>& next_inactive) const
    {
        std::vector<MockWalletDescriptorExportItem*> changed_items;
        changed_items.reserve(static_cast<size_t>(m_active_items.size()));
        for (auto it = m_active_items.cbegin(); it != m_active_items.cend(); ++it) {
            const QVariantMap* old_row = findById(m_active_exports.rows(), it.key());
            const QVariantMap* new_row = findById(next_active, it.key());
            const bool active_changed = (old_row == nullptr) != (new_row == nullptr) ||
                                        (old_row && new_row && *old_row != *new_row);
            const bool previous_changed = (findById(m_inactive_exports.rows(), it.key()) != nullptr) !=
                                          (findById(next_inactive, it.key()) != nullptr);
            if (active_changed || previous_changed) {
                changed_items.push_back(it.value());
            }
        }
        return changed_items;
    }

    MockWalletDescriptorExportListModel m_active_exports;
    MockWalletDescriptorExportListModel m_inactive_exports;
    QHash<QString, MockWalletDescriptorExportItem*> m_active_items;
    int m_omitted_import_count{0};
    QString m_import_json;
};

MockWalletDescriptorExportItem::MockWalletDescriptorExportItem(QString address_type,
                                                               const MockWalletDescriptorsModel& model,
                                                               QObject* parent)
    : QObject(parent)
    , m_address_type(std::move(address_type))
    , m_model(model)
{
}

QVariantMap MockWalletDescriptorExportItem::activeData() const
{
    const QVariantMap* row = m_model.findActiveExport(m_address_type);
    return row ? *row : QVariantMap{};
}

QVariantMap MockWalletDescriptorExportItem::parts() const
{
    return activeData().value(QStringLiteral("descriptorParts")).toMap();
}

bool MockWalletDescriptorExportItem::valid() const { return m_model.findActiveExport(m_address_type) != nullptr; }
bool MockWalletDescriptorExportItem::hasPreviousKeys() const { return m_model.hasPreviousKeysFor(m_address_type); }
QString MockWalletDescriptorExportItem::id() const { return activeData().value(QStringLiteral("id")).toString(); }
QString MockWalletDescriptorExportItem::label() const { return activeData().value(QStringLiteral("label")).toString(); }
QString MockWalletDescriptorExportItem::description() const { return activeData().value(QStringLiteral("description")).toString(); }
QString MockWalletDescriptorExportItem::scriptName() const { return activeData().value(QStringLiteral("scriptName")).toString(); }
QString MockWalletDescriptorExportItem::descriptor() const { return activeData().value(QStringLiteral("descriptor")).toString(); }
bool MockWalletDescriptorExportItem::hasDescriptorParts() const { return !parts().isEmpty(); }
QString MockWalletDescriptorExportItem::partsOpening() const { return parts().value(QStringLiteral("opening")).toString(); }
QString MockWalletDescriptorExportItem::partsOrigin() const { return parts().value(QStringLiteral("origin")).toString(); }
QString MockWalletDescriptorExportItem::partsKey() const { return parts().value(QStringLiteral("key")).toString(); }
QString MockWalletDescriptorExportItem::partsPath() const { return parts().value(QStringLiteral("path")).toString(); }
QString MockWalletDescriptorExportItem::partsClosing() const { return parts().value(QStringLiteral("closing")).toString(); }
QString MockWalletDescriptorExportItem::partsChecksum() const { return parts().value(QStringLiteral("checksum")).toString(); }
QString MockWalletDescriptorExportItem::receiveChain() const { return activeData().value(QStringLiteral("receiveChain")).toString(); }
QString MockWalletDescriptorExportItem::changeChain() const { return activeData().value(QStringLiteral("changeChain")).toString(); }
bool MockWalletDescriptorExportItem::coversChange() const { return activeData().value(QStringLiteral("coversChange")).toBool(); }
QString MockWalletDescriptorExportItem::xpub() const { return activeData().value(QStringLiteral("xpub")).toString(); }
QString MockWalletDescriptorExportItem::extendedKey() const { return activeData().value(QStringLiteral("extendedKey")).toString(); }
QString MockWalletDescriptorExportItem::fingerprint() const { return activeData().value(QStringLiteral("fingerprint")).toString(); }
QString MockWalletDescriptorExportItem::derivationPath() const { return activeData().value(QStringLiteral("derivationPath")).toString(); }

class MockReceiveAddressModel : public QObject
{
    Q_OBJECT
public:
    enum class Status {
        Idle = 0,
        Pending,
        Ready,
        NeedsUnlock,
        Unlocking,
        Error,
    };
    Q_ENUM(Status)

    enum class DeviceVerificationStatus {
        DeviceVerificationIdle = 0,
        DeviceVerificationVerifying,
        DeviceVerificationVerified,
        DeviceVerificationFailed,
    };
    Q_ENUM(DeviceVerificationStatus)

private:
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(MockReceiveAddressModel::Status status READ status NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    Q_PROPERTY(QString addressType READ addressType NOTIFY addressChanged)
    Q_PROPERTY(bool paymentReceived READ paymentReceived NOTIFY addressChanged)
    Q_PROPERTY(bool hasUsableAddress READ hasUsableAddress NOTIFY addressChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool unlocking READ unlocking NOTIFY stateChanged)
    Q_PROPERTY(bool needsUnlock READ needsUnlock NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString unlockError READ unlockError NOTIFY stateChanged)
    Q_PROPERTY(bool canVerifyOnDevice MEMBER m_can_verify_on_device NOTIFY deviceVerificationChanged)
    Q_PROPERTY(MockReceiveAddressModel::DeviceVerificationStatus deviceVerificationStatus READ deviceVerificationStatus NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString deviceVerificationAddress READ deviceVerificationAddress NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString deviceVerificationError READ deviceVerificationError NOTIFY deviceVerificationChanged)
    Q_PROPERTY(bool verifyingOnDevice READ verifyingOnDevice NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString lastVerifiedAddress MEMBER m_last_verified_address NOTIFY deviceVerificationChanged)
    Q_PROPERTY(int verifyAddressCalls MEMBER m_verify_address_calls NOTIFY deviceVerificationChanged)
    Q_PROPERTY(bool verifyAddressDeferred MEMBER m_verify_address_deferred NOTIFY deviceVerificationChanged)
    Q_PROPERTY(bool verifyAddressSucceeds MEMBER m_verify_address_succeeds NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString verifyAddressFailureError MEMBER m_verify_address_failure_error NOTIFY deviceVerificationChanged)

public:
    explicit MockReceiveAddressModel(MockPaymentRequest* receiving_address, QObject* parent = nullptr)
        : QObject(parent)
        , m_receiving_address(receiving_address)
    {
        if (m_receiving_address) {
            connect(m_receiving_address, &MockPaymentRequest::addressChanged, this, &MockReceiveAddressModel::addressChanged);
            connect(m_receiving_address, &MockPaymentRequest::addressTypeChanged, this, &MockReceiveAddressModel::addressChanged);
            connect(m_receiving_address, &MockPaymentRequest::paymentReceivedChanged, this, [this] {
                Q_EMIT addressChanged();
                evaluate();
            });
        }
    }

    bool active() const { return m_active; }
    void setActive(bool active)
    {
        if (m_active == active) return;
        m_active = active;
        Q_EMIT activeChanged();
        if (m_active) {
            m_awaiting_user_action = false;
            if (m_status == Status::Error && hasUsableAddress()) {
                m_has_retry = false;
                setState(Status::Ready, {}, {});
            }
            evaluate();
        } else if (m_status == Status::NeedsUnlock) {
            setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
        }
    }

    Status status() const { return m_status; }
    QString address() const { return m_receiving_address ? m_receiving_address->m_address : QString{}; }
    QString addressType() const { return m_receiving_address ? m_receiving_address->m_address_type : QString{}; }
    bool paymentReceived() const { return m_receiving_address && m_receiving_address->m_payment_received; }
    bool hasUsableAddress() const { return !address().isEmpty() && !paymentReceived(); }
    bool busy() const { return m_status == Status::Pending || m_status == Status::Unlocking; }
    bool unlocking() const { return m_status == Status::Unlocking; }
    bool needsUnlock() const { return m_status == Status::NeedsUnlock || m_status == Status::Unlocking; }
    QString error() const { return m_error; }
    QString unlockError() const { return m_unlock_error; }
    DeviceVerificationStatus deviceVerificationStatus() const { return m_device_verification_status; }
    QString deviceVerificationAddress() const { return m_device_verification_address; }
    QString deviceVerificationError() const { return m_device_verification_error; }
    bool verifyingOnDevice() const { return m_device_verification_in_flight; }

    void setDraftRequest(MockPaymentRequest* draft)
    {
        if (m_draft == draft) return;
        if (m_draft) disconnect(m_draft, nullptr, this, nullptr);
        m_draft = draft;
        if (m_draft) {
            connect(m_draft, &MockPaymentRequest::idChanged, this, &MockReceiveAddressModel::evaluate);
            connect(m_draft, &MockPaymentRequest::addressChanged, this, &MockReceiveAddressModel::evaluate);
            connect(m_draft, &MockPaymentRequest::addressTypeChanged, this, &MockReceiveAddressModel::evaluate);
        }
    }

    void setPaused(bool paused)
    {
        if (m_paused == paused) return;
        m_paused = paused;
        if (m_paused) {
            m_needs_recheck = true;
            setState(Status::Idle, {}, {});
        } else {
            m_awaiting_user_action = false;
            evaluate();
        }
    }

    void setEnsureCallback(std::function<bool(bool, const QString&, bool)> fn) { m_ensure_fn = std::move(fn); }
    void setUnlockCallback(std::function<bool(const QString&, bool, const QString&, bool)> fn) { m_unlock_fn = std::move(fn); }
    void setCancelCallback(std::function<void()> fn) { m_cancel_fn = std::move(fn); }

    Q_INVOKABLE void setBusyForTest(bool busy)
    {
        setState(busy ? Status::Pending : (hasUsableAddress() ? Status::Ready : Status::Idle), {}, {});
    }

    void setSuppressEvaluation(bool suppress)
    {
        if (m_suppress_evaluation == suppress) return;
        m_suppress_evaluation = suppress;
        if (!m_suppress_evaluation) {
            evaluate();
        }
    }

    void setState(Status status, const QString& error, const QString& unlock_error)
    {
        const bool needs_unlock = status == Status::NeedsUnlock || status == Status::Unlocking;
        const bool changed = m_status != status || m_error != error || m_unlock_error != unlock_error;
        m_status = status;
        m_error = error;
        m_unlock_error = unlock_error;
        if (m_receiving_address) {
            m_receiving_address->m_needs_unlock = needs_unlock;
            m_receiving_address->m_unlock_error = unlock_error;
        }
        if (changed) Q_EMIT stateChanged();
    }

    void resetState()
    {
        m_needs_recheck = false;
        m_awaiting_user_action = false;
        m_has_retry = false;
        m_retry_next = false;
        m_retry_type.clear();
        m_retry_persist_type = false;
        setState(Status::Idle, {}, {});
        m_can_verify_on_device = false;
        m_last_verified_address.clear();
        m_verify_address_calls = 0;
        m_verify_address_deferred = false;
        m_verify_address_succeeds = true;
        m_verify_address_failure_error.clear();
        m_device_verification_epoch = 0;
        m_deferred_device_verification_epoch = 0;
        m_deferred_device_verification_address.clear();
        setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
    }

    void setDeviceVerificationState(bool in_flight, DeviceVerificationStatus status,
                                    const QString& address, const QString& error)
    {
        if (m_device_verification_in_flight == in_flight
            && m_device_verification_status == status
            && m_device_verification_address == address
            && m_device_verification_error == error) {
            return;
        }
        m_device_verification_in_flight = in_flight;
        m_device_verification_status = status;
        m_device_verification_address = address;
        m_device_verification_error = error;
        Q_EMIT deviceVerificationChanged();
    }

    Q_INVOKABLE bool verifyAddressOnDevice(const QString& address)
    {
        if (verifyingOnDevice()) return false;
        const QString trimmed = address.trimmed();
        m_last_verified_address = trimmed;
        ++m_verify_address_calls;
        const quint64 req_epoch = ++m_device_verification_epoch;
        if (m_verify_address_deferred) {
            m_deferred_device_verification_epoch = req_epoch;
            m_deferred_device_verification_address = trimmed;
            setDeviceVerificationState(/*in_flight=*/true, DeviceVerificationStatus::DeviceVerificationVerifying, trimmed, {});
            return true;
        }
        if (m_verify_address_succeeds) {
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationVerified, trimmed, {});
        } else {
            const QString err = m_verify_address_failure_error.isEmpty()
                ? QStringLiteral("Signer returned error: mismatch")
                : m_verify_address_failure_error;
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, trimmed, err);
        }
        return true;
    }

    Q_INVOKABLE void finishDeferredDeviceVerification(bool success, const QString& error = {})
    {
        if (!m_device_verification_in_flight) return;
        const QString addr = m_deferred_device_verification_address;
        m_deferred_device_verification_address.clear();
        if (m_deferred_device_verification_epoch != m_device_verification_epoch) {
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
            return;
        }
        if (success) {
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationVerified, addr, {});
        } else {
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, addr,
                                       error.isEmpty() ? QStringLiteral("Signer failed") : error);
        }
    }

    Q_INVOKABLE void clearDeviceVerification()
    {
        ++m_device_verification_epoch;
        setDeviceVerificationState(m_device_verification_in_flight, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
    }

    void evaluate()
    {
        if (m_suppress_evaluation || m_in_ensure || !m_active || m_paused || m_awaiting_user_action || !m_receiving_address) return;
        if (m_draft && !m_draft->m_id.isEmpty()) return;
        const bool picked_draft = m_draft && m_draft->m_id.isEmpty()
            && !m_receiving_address->m_address.isEmpty()
            && m_draft->m_address == m_receiving_address->m_address;
        if (picked_draft) return;
        if (hasUsableAddress() && !m_needs_recheck) return;
        const QString template_type = (m_draft && m_draft->m_id.isEmpty() && address().isEmpty())
            ? m_draft->m_address_type.toLower() : QString{};
        ensureAddressInternal(false, template_type, /*persist_preferred_type=*/false);
    }

    Q_INVOKABLE bool nextAddress(const QString& address_type = {}) { return ensureAddress(true, address_type); }
    Q_INVOKABLE bool selectAddressType(const QString& address_type) { return ensureAddress(false, address_type); }
    Q_INVOKABLE bool ensureAddress(bool next = false, const QString& address_type = {})
    {
        return ensureAddressInternal(next, address_type, /*persist_preferred_type=*/!address_type.isEmpty());
    }
    bool ensureAddressInternal(bool next, const QString& address_type, bool persist_preferred_type)
    {
        if (m_in_ensure) return true;
        const bool prev = m_in_ensure;
        m_in_ensure = true;
        m_awaiting_user_action = false;
        m_has_retry = true;
        m_retry_next = next;
        m_retry_type = address_type;
        m_retry_persist_type = persist_preferred_type;
        const bool ok = m_ensure_fn ? m_ensure_fn(next, address_type, persist_preferred_type) : false;
        if (!ok && (m_status == Status::Error || m_status == Status::NeedsUnlock)) {
            m_awaiting_user_action = true;
        } else if (ok) {
            m_needs_recheck = false;
            m_has_retry = false;
            m_awaiting_user_action = false;
        }
        m_in_ensure = prev;
        return ok;
    }
    Q_INVOKABLE bool ensureAddressWithPassphrase(const QString& passphrase, bool next = false, const QString& address_type = {})
    {
        return ensureAddressWithPassphraseInternal(passphrase, next, address_type, /*persist_preferred_type=*/!address_type.isEmpty());
    }
    bool ensureAddressWithPassphraseInternal(const QString& passphrase, bool next, const QString& address_type, bool persist_preferred_type)
    {
        if (m_in_ensure) return true;
        const bool prev = m_in_ensure;
        m_in_ensure = true;
        m_awaiting_user_action = false;
        m_has_retry = true;
        m_retry_next = next;
        m_retry_type = address_type;
        m_retry_persist_type = persist_preferred_type;
        const bool ok = m_unlock_fn ? m_unlock_fn(passphrase, next, address_type, persist_preferred_type) : false;
        if (!ok && (m_status == Status::Error || m_status == Status::NeedsUnlock)) {
            m_awaiting_user_action = true;
        } else if (ok) {
            m_has_retry = false;
            m_awaiting_user_action = false;
        }
        m_in_ensure = prev;
        return ok;
    }
    Q_INVOKABLE bool retry()
    {
        if (m_has_retry) return ensureAddressInternal(m_retry_next, m_retry_type, m_retry_persist_type);
        const QString template_type = (m_draft && m_draft->m_id.isEmpty() && address().isEmpty())
            ? m_draft->m_address_type.toLower() : QString{};
        return ensureAddressInternal(false, template_type, /*persist_preferred_type=*/false);
    }
    Q_INVOKABLE bool unlock(const QString& passphrase)
    {
        if (m_has_retry) return ensureAddressWithPassphraseInternal(passphrase, m_retry_next, m_retry_type, m_retry_persist_type);
        const QString template_type = (m_draft && m_draft->m_id.isEmpty() && address().isEmpty())
            ? m_draft->m_address_type.toLower() : QString{};
        return ensureAddressWithPassphraseInternal(passphrase, false, template_type, /*persist_preferred_type=*/false);
    }
    Q_INVOKABLE void cancelUnlock()
    {
        if (m_cancel_fn) m_cancel_fn();
        if (m_status != Status::NeedsUnlock) return;
        if (hasUsableAddress()) {
            m_has_retry = false;
            m_awaiting_user_action = false;
            setState(Status::Ready, {}, {});
        } else {
            m_awaiting_user_action = true;
            setState(Status::Idle, {}, {});
        }
    }

Q_SIGNALS:
    void activeChanged();
    void addressChanged();
    void stateChanged();
    void deviceVerificationChanged();
    void finished(bool success, bool needsUnlock, const QString& error);

private:
    MockPaymentRequest* m_receiving_address{nullptr};
    MockPaymentRequest* m_draft{nullptr};
    std::function<bool(bool, const QString&, bool)> m_ensure_fn;
    std::function<bool(const QString&, bool, const QString&, bool)> m_unlock_fn;
    std::function<void()> m_cancel_fn;
    bool m_active{false};
    bool m_paused{false};
    bool m_needs_recheck{false};
    bool m_in_ensure{false};
    bool m_suppress_evaluation{false};
    bool m_awaiting_user_action{false};
    bool m_has_retry{false};
    bool m_retry_next{false};
    bool m_retry_persist_type{false};
    QString m_retry_type;
    Status m_status{Status::Idle};
    QString m_error;
    QString m_unlock_error;
    bool m_can_verify_on_device{false};
    quint64 m_device_verification_epoch{0};
    quint64 m_deferred_device_verification_epoch{0};
    QString m_deferred_device_verification_address;
    bool m_device_verification_in_flight{false};
    DeviceVerificationStatus m_device_verification_status{DeviceVerificationStatus::DeviceVerificationIdle};
    QString m_device_verification_address;
    QString m_device_verification_error;
    QString m_last_verified_address;
    int m_verify_address_calls{0};
    bool m_verify_address_deferred{false};
    bool m_verify_address_succeeds{true};
    QString m_verify_address_failure_error;
};

struct MockPreparedDraft {
    QString address;
    qint64 amount{0};
};

class MockWalletPayment : public QObject
{
    Q_OBJECT
public:
    enum PsbtImportResult {
        PsbtUnsupported = 0,
        WalletCanSign,
        WalletCannotSign,
        TransactionAlreadyKnown,
    };
    Q_ENUM(PsbtImportResult)
    enum class TransactionOperation {
        Idle = 0,
        Preparing,
        PreparingWithPassphrase,
        ImportingPsbt,
        ApprovingExternalSigner,
        EditingPsbt,
        Sending,
        SendingWithPassphrase,
        Broadcasting,
    };
    Q_ENUM(TransactionOperation)
    enum class ExternalSignerApprovalState {
        ExternalSignerInitial = 0,
        ExternalSignerWaiting,
        ExternalSignerSigned,
        ExternalSignerPartiallySigned,
        ExternalSignerFailed,
    };
    Q_ENUM(ExternalSignerApprovalState)

private:
    Q_PROPERTY(QString importedPsbtError MEMBER m_imported_psbt_error NOTIFY importedPsbtStatusChanged)
    Q_PROPERTY(QString importedPsbtMatchedTxid MEMBER m_imported_psbt_matched_txid NOTIFY importedPsbtStatusChanged)
    Q_PROPERTY(QObject* currentTransaction READ currentTransaction NOTIFY currentTransactionChanged)
    Q_PROPERTY(QVariantMap currentTransactionFlow MEMBER m_current_transaction_flow NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionSweepsWallet MEMBER m_current_transaction_sweeps_wallet NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionIsImportedPsbt MEMBER m_current_transaction_is_imported_psbt NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanSend MEMBER m_current_transaction_can_send NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanBroadcast MEMBER m_current_transaction_can_broadcast NOTIFY currentTransactionChanged)
    Q_PROPERTY(bool currentTransactionCanEdit MEMBER m_current_transaction_can_edit NOTIFY currentTransactionChanged)
    Q_PROPERTY(QString currentTransactionReviewMessage MEMBER m_current_transaction_review_message NOTIFY currentTransactionChanged)
    Q_PROPERTY(TransactionOperation transactionOperation READ transactionOperation NOTIFY transactionOperationChanged)
    Q_PROPERTY(bool transactionOperationBusy READ transactionOperationBusy NOTIFY transactionOperationChanged)
    Q_PROPERTY(ExternalSignerApprovalState externalSignerApprovalState READ externalSignerApprovalState NOTIFY externalSignerApprovalChanged)
    Q_PROPERTY(QString externalSignerApprovalError READ externalSignerApprovalError NOTIFY externalSignerApprovalChanged)
    Q_PROPERTY(QString transactionError MEMBER m_transaction_error NOTIFY transactionErrorChanged)
    Q_PROPERTY(bool transactionNeedsUnlock MEMBER m_transaction_needs_unlock NOTIFY transactionNeedsUnlockChanged)
    Q_PROPERTY(bool prepareTransactionResult MEMBER m_prepare_transaction_result NOTIFY prepareTransactionResultChanged)
    Q_PROPERTY(bool sendTransactionResult MEMBER m_send_transaction_result NOTIFY sendTransactionResultChanged)
    Q_PROPERTY(bool broadcastTransactionResult MEMBER m_broadcast_transaction_result NOTIFY broadcastTransactionResultChanged)
    Q_PROPERTY(int prepareTransactionCalls READ prepareTransactionCalls NOTIFY prepareTransactionCallsChanged)
    Q_PROPERTY(int importPsbtCalls MEMBER m_import_psbt_calls NOTIFY importPsbtCallsChanged)
    Q_PROPERTY(int sendTransactionCalls READ sendTransactionCalls NOTIFY sendTransactionCallsChanged)
    Q_PROPERTY(int sendTransactionWithPassphraseCalls MEMBER m_send_transaction_with_passphrase_calls NOTIFY sendTransactionCallsChanged)
    Q_PROPERTY(int broadcastCurrentTransactionCalls READ broadcastCurrentTransactionCalls NOTIFY broadcastCurrentTransactionCallsChanged)
    Q_PROPERTY(QString lastSavedPsbtPath MEMBER m_last_saved_psbt_path NOTIFY lastSavedPsbtPathChanged)
    Q_PROPERTY(int discardCurrentTransactionCalls READ discardCurrentTransactionCalls NOTIFY discardCurrentTransactionCallsChanged)

public:
    explicit MockWalletPayment(QObject* parent = nullptr)
        : QObject(parent)
    {
        connect(this, &MockWalletPayment::psbtImportFinished, this, [this] {
            if (m_transaction_operation == TransactionOperation::ImportingPsbt) {
                setTransactionOperation(TransactionOperation::Idle);
            }
        });
    }

    Q_INVOKABLE void clearImportedPsbtStatus()
    {
        if (m_imported_psbt_error.isEmpty() && m_imported_psbt_matched_txid.isEmpty()) return;
        m_imported_psbt_error.clear();
        m_imported_psbt_matched_txid.clear();
        Q_EMIT importedPsbtStatusChanged();
    }
    QObject* currentTransaction() const { return m_current_transaction; }
    void setCurrentTransaction(QObject* transaction) { m_current_transaction = transaction; }
    TransactionOperation transactionOperation() const { return m_transaction_operation; }
    bool transactionOperationBusy() const { return m_transaction_operation != TransactionOperation::Idle; }
    ExternalSignerApprovalState externalSignerApprovalState() const { return m_external_signer_approval_state; }
    QString externalSignerApprovalError() const { return m_external_signer_approval_error; }
    Q_INVOKABLE bool approveExternalSignerTransaction()
    {
        if (m_transaction_operation != TransactionOperation::Idle) {
            return false;
        }
        setTransactionOperation(TransactionOperation::ApprovingExternalSigner);
        setExternalSignerApprovalState(ExternalSignerApprovalState::ExternalSignerWaiting);
        return true;
    }
    void setExternalSignerApprovalState(ExternalSignerApprovalState state, const QString& error = {})
    {
        if (m_external_signer_approval_state == state && m_external_signer_approval_error == error) return;
        m_external_signer_approval_state = state;
        m_external_signer_approval_error = error;
        Q_EMIT externalSignerApprovalChanged();
    }
    int prepareTransactionCalls() const { return m_prepare_transaction_calls; }
    int sendTransactionCalls() const { return m_send_transaction_calls; }
    int broadcastCurrentTransactionCalls() const { return m_broadcast_current_transaction_calls; }
    int discardCurrentTransactionCalls() const { return m_discard_current_transaction_calls; }

    Q_INVOKABLE void setTransactionOperationForTest(const int operation)
    {
        setTransactionOperation(static_cast<TransactionOperation>(operation));
    }

    void setTransactionOperation(const TransactionOperation operation)
    {
        if (m_transaction_operation == operation) return;
        m_transaction_operation = operation;
        Q_EMIT transactionOperationChanged();
    }

    bool prepare(const std::optional<MockPreparedDraft>& draft, const bool with_passphrase, const bool selected_inputs_active)
    {
        ++m_prepare_transaction_calls;
        Q_EMIT prepareTransactionCallsChanged();
        if (m_transaction_operation != TransactionOperation::Idle) {
            Q_EMIT prepareTransactionFinished(false, false, QStringLiteral("Another transaction operation is already in progress."));
            return false;
        }
        setTransactionOperation(with_passphrase ? TransactionOperation::PreparingWithPassphrase : TransactionOperation::Preparing);
        if (m_prepare_transaction_result) {
            setTransactionStatus({}, false);
            m_current_transaction_is_imported_psbt = false;
            m_prepared_draft = draft;
            Q_EMIT currentTransactionChanged();
        } else {
            setTransactionStatus(selected_inputs_active
                ? QStringLiteral("Selected inputs do not cover the amount plus fee")
                : QStringLiteral("Amount plus fee exceeds available balance"), false);
        }
        setTransactionOperation(TransactionOperation::Idle);
        Q_EMIT prepareTransactionFinished(m_prepare_transaction_result, m_transaction_needs_unlock, m_transaction_error);
        return m_prepare_transaction_result;
    }

    Q_INVOKABLE bool sendTransaction()
    {
        ++m_send_transaction_calls;
        Q_EMIT sendTransactionCallsChanged();
        if (m_transaction_operation != TransactionOperation::Idle) {
            Q_EMIT sendTransactionFinished(false, {}, false, QStringLiteral("Another transaction operation is already in progress."));
            return false;
        }
        setTransactionOperation(TransactionOperation::Sending);
        if (m_send_transaction_result) {
            setTransactionStatus({}, false);
            const auto sent_draft = std::exchange(m_prepared_draft, std::nullopt);
            if (!m_current_transaction_is_imported_psbt && sent_draft) {
                Q_EMIT draftSent(*sent_draft);
            }
        }
        const QString txid = m_current_transaction ? m_current_transaction->property("txid").toString() : QString{};
        setTransactionOperation(TransactionOperation::Idle);
        Q_EMIT sendTransactionFinished(m_send_transaction_result, txid, m_transaction_needs_unlock, m_transaction_error);
        return m_send_transaction_result;
    }

    Q_INVOKABLE bool sendTransactionWithPassphrase(const QString&)
    {
        ++m_send_transaction_with_passphrase_calls;
        Q_EMIT sendTransactionCallsChanged();
        if (m_transaction_operation != TransactionOperation::Idle) {
            Q_EMIT sendTransactionFinished(false, {}, false, QStringLiteral("Another transaction operation is already in progress."));
            return false;
        }
        setTransactionOperation(TransactionOperation::SendingWithPassphrase);
        if (m_send_transaction_result) {
            setTransactionStatus({}, false);
            const auto sent_draft = std::exchange(m_prepared_draft, std::nullopt);
            if (!m_current_transaction_is_imported_psbt && sent_draft) {
                Q_EMIT draftSent(*sent_draft);
            }
        }
        const QString txid = m_current_transaction ? m_current_transaction->property("txid").toString() : QString{};
        setTransactionOperation(TransactionOperation::Idle);
        Q_EMIT sendTransactionFinished(m_send_transaction_result, txid, m_transaction_needs_unlock, m_transaction_error);
        return m_send_transaction_result;
    }

    /** Stand in for a new review or PSBT import replacing the transaction. */
    Q_INVOKABLE void replaceCurrentTransactionForTest(QObject* transaction)
    {
        m_current_transaction = transaction;
        Q_EMIT currentTransactionChanged();
    }

    Q_INVOKABLE bool broadcastCurrentTransaction()
    {
        ++m_broadcast_current_transaction_calls;
        Q_EMIT broadcastCurrentTransactionCallsChanged();
        if (m_transaction_operation != TransactionOperation::Idle) {
            Q_EMIT broadcastTransactionFinished(false, {}, QStringLiteral("Another transaction operation is already in progress."));
            return false;
        }
        setTransactionOperation(TransactionOperation::Broadcasting);
        const QString txid = m_current_transaction ? m_current_transaction->property("txid").toString() : QString{};
        const bool ok = m_current_transaction_can_broadcast && m_broadcast_transaction_result;
        QString error;
        if (ok) {
            m_current_transaction_can_broadcast = false;
            m_current_transaction_can_send = false;
            m_prepared_draft.reset();
            Q_EMIT currentTransactionChanged();
        } else {
            error = QStringLiteral("Transaction broadcast failed");
        }
        setTransactionOperation(TransactionOperation::Idle);
        Q_EMIT broadcastTransactionFinished(ok, ok ? txid : QString{}, error);
        return ok;
    }

    Q_INVOKABLE bool saveCurrentTransactionAsPsbt(const QString& path)
    {
        m_last_saved_psbt_path = path;
        Q_EMIT lastSavedPsbtPathChanged();
        Q_EMIT psbtSaveFinished({});
        return true;
    }

    Q_INVOKABLE void dropPendingReview() {}
    Q_INVOKABLE void discardCurrentTransaction()
    {
        ++m_discard_current_transaction_calls;
        m_current_transaction_can_send = false;
        m_current_transaction_can_broadcast = false;
        m_current_transaction_can_edit = false;
        m_current_transaction_is_imported_psbt = false;
        m_prepared_draft.reset();
        m_current_transaction_review_message.clear();
        Q_EMIT currentTransactionChanged();
        Q_EMIT discardCurrentTransactionCallsChanged();
    }

    Q_INVOKABLE void invalidateReviewedDraftForTest(const QString& message)
    {
        discardCurrentTransaction();
        Q_EMIT reviewedDraftInvalidated(message);
    }

    Q_INVOKABLE bool importPsbtFromFile(const QString&)
    {
        if (m_transaction_operation != TransactionOperation::Idle) {
            return false;
        }
        ++m_import_psbt_calls;
        Q_EMIT importPsbtCallsChanged();
        setTransactionOperation(TransactionOperation::ImportingPsbt);
        return true;
    }

    Q_INVOKABLE void completePsbtImportForTest(const int result, const QString& address, const qint64 amount_satoshi)
    {
        if (result == WalletCanSign || result == WalletCannotSign) {
            if (m_current_transaction) {
                QVariantList reviewed;
                reviewed.push_back(QVariantMap{
                    {QStringLiteral("address"), address},
                    {QStringLiteral("formattedAddress"), address},
                    {QStringLiteral("label"), QString{}},
                    {QStringLiteral("amount"), BitcoinAmount::satsToBtcString(amount_satoshi) + QStringLiteral(" BTC")},
                    {QStringLiteral("hasPaymentRequest"), false},
                });
                m_current_transaction->setProperty("reviewedRecipients", reviewed);
            }
            m_current_transaction_is_imported_psbt = true;
            m_current_transaction_can_send = (result == WalletCanSign);
            m_current_transaction_can_broadcast = (result == WalletCannotSign);
            m_current_transaction_can_edit = false;
            m_prepared_draft.reset();
            Q_EMIT currentTransactionChanged();
        }
        setTransactionOperation(TransactionOperation::Idle);
        Q_EMIT psbtImportFinished(result);
    }

Q_SIGNALS:
    void currentTransactionChanged();
    void transactionOperationChanged();
    void transactionErrorChanged();
    void transactionNeedsUnlockChanged();
    void prepareTransactionResultChanged();
    void sendTransactionResultChanged();
    void broadcastTransactionResultChanged();
    void prepareTransactionCallsChanged();
    void importPsbtCallsChanged();
    void sendTransactionCallsChanged();
    void broadcastCurrentTransactionCallsChanged();
    void discardCurrentTransactionCallsChanged();
    void lastSavedPsbtPathChanged();
    void externalSignerApprovalChanged();
    void externalSignerApprovalSucceeded();
    void externalSignerApprovalPartiallySucceeded();
    void externalSignerApprovalFailed(const QString& message, bool signerNotFound);
    void psbtImportFinished(int result);
    void importedPsbtStatusChanged();
    void prepareTransactionFinished(bool success, bool needsUnlock, const QString& error);
    void sendTransactionFinished(bool success, const QString& txid, bool needsUnlock, const QString& error);
    void broadcastTransactionFinished(bool success, const QString& txid, const QString& error);
    void psbtSaveFinished(const QString& error);
    void editPsbtFinished(bool success, const QString& error);
    void reviewedDraftInvalidated(const QString& message);
    void draftSent(const MockPreparedDraft& sent);

private:
    void setTransactionStatus(const QString& error, bool needs_unlock)
    {
        if (m_transaction_error != error) {
            m_transaction_error = error;
            Q_EMIT transactionErrorChanged();
        }
        if (m_transaction_needs_unlock != needs_unlock) {
            m_transaction_needs_unlock = needs_unlock;
            Q_EMIT transactionNeedsUnlockChanged();
        }
    }

    QString m_imported_psbt_error;
    QString m_imported_psbt_matched_txid;
    QObject* m_current_transaction{nullptr};
    QVariantMap m_current_transaction_flow;
    bool m_current_transaction_sweeps_wallet{false};
    bool m_current_transaction_is_imported_psbt{false};
    bool m_current_transaction_can_send{true};
    bool m_current_transaction_can_broadcast{false};
    bool m_current_transaction_can_edit{false};
    QString m_current_transaction_review_message;
    TransactionOperation m_transaction_operation{TransactionOperation::Idle};
    ExternalSignerApprovalState m_external_signer_approval_state{ExternalSignerApprovalState::ExternalSignerInitial};
    QString m_external_signer_approval_error;
    QString m_transaction_error;
    bool m_transaction_needs_unlock{false};
    bool m_prepare_transaction_result{true};
    bool m_send_transaction_result{true};
    bool m_broadcast_transaction_result{true};
    int m_prepare_transaction_calls{0};
    int m_import_psbt_calls{0};
    int m_send_transaction_calls{0};
    int m_send_transaction_with_passphrase_calls{0};
    int m_broadcast_current_transaction_calls{0};
    int m_discard_current_transaction_calls{0};
    QString m_last_saved_psbt_path;
    std::optional<MockPreparedDraft> m_prepared_draft;
};

class MockWalletSecurityModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy MEMBER m_busy NOTIFY busyChanged)

public:
    explicit MockWalletSecurityModel(QObject* parent = nullptr) : QObject(parent) {}
    bool m_busy{false};

Q_SIGNALS:
    void busyChanged();
};

class MockWalletQmlModel : public QObject
{
    Q_OBJECT
private:
    Q_PROPERTY(qint64 estimatedFeeSatoshi READ estimatedFeeSatoshi NOTIFY estimatedFeeChanged)
    Q_PROPERTY(QString estimatedFeeRate READ estimatedFeeRate NOTIFY estimatedFeeChanged)
    Q_PROPERTY(int estimatedInputCount READ estimatedInputCount NOTIFY estimatedFeeChanged)
    Q_PROPERTY(qint64 sendTotalSatoshi READ sendTotalSatoshi NOTIFY sendAmountExhaustsBalanceChanged)
    Q_PROPERTY(qint64 availableSendBalanceSatoshi READ availableSendBalanceSatoshi NOTIFY balanceChanged)
    Q_PROPERTY(QObject* maximumRecipient READ maximumRecipient NOTIFY maximumRecipientChanged)
    Q_PROPERTY(QString name MEMBER m_name NOTIFY nameChanged)
    Q_PROPERTY(QString displayName MEMBER m_name NOTIFY nameChanged)
    Q_PROPERTY(bool available MEMBER m_available NOTIFY availableChanged)
    Q_PROPERTY(QString balance MEMBER m_balance NOTIFY balanceChanged)
    Q_PROPERTY(qint64 balanceSatoshi MEMBER m_balance_satoshi NOTIFY balanceChanged)
    Q_PROPERTY(QObject* transactionActivityModel READ transactionActivityModel CONSTANT)
    Q_PROPERTY(QObject* security READ security CONSTANT)
    Q_PROPERTY(QString historyRecovery MEMBER m_history_recovery NOTIFY historyRecoveryChanged)
    Q_PROPERTY(int historyRecoveryProgress MEMBER m_history_recovery_progress NOTIFY historyRecoveryChanged)
    Q_PROPERTY(bool newAddressesPaused READ newAddressesPaused NOTIFY historyRecoveryChanged)
    Q_PROPERTY(int ensureReceivingAddressCalls MEMBER m_ensure_receiving_address_calls)
    Q_PROPERTY(int receivingAddressSequence MEMBER m_receiving_sequence NOTIFY receivingAddressSequenceChanged)
    Q_PROPERTY(QObject* bumpModel READ bumpModel CONSTANT)
    Q_PROPERTY(MockWalletPayment* payment READ payment CONSTANT)
    Q_PROPERTY(QObject* recipients READ recipients CONSTANT)
    Q_PROPERTY(QObject* coinsListModel READ coinsListModel CONSTANT)
    Q_PROPERTY(bool manualInputs READ manualInputs WRITE setManualInputs NOTIFY manualInputsChanged)
    Q_PROPERTY(QObject* currentPaymentRequest READ currentPaymentRequest CONSTANT)
    Q_PROPERTY(QObject* receivingAddress READ receivingAddress CONSTANT)
    Q_PROPERTY(MockReceiveAddressModel* receiveAddress READ receiveAddress CONSTANT)
    Q_PROPERTY(bool ensureReceivingAddressResult MEMBER m_ensure_receiving_address_result)
    Q_PROPERTY(bool ensureReceivingAddressNeedsUnlock MEMBER m_ensure_receiving_address_needs_unlock)
    Q_PROPERTY(QString expectedReceivingPassphrase MEMBER m_expected_receiving_passphrase)
    Q_PROPERTY(bool lastEnsureNext MEMBER m_last_ensure_next)
    Q_PROPERTY(QString lastEnsureAddressType MEMBER m_last_ensure_address_type)
    Q_PROPERTY(int cancelReceivingAddressUnlockCalls MEMBER m_cancel_receiving_address_unlock_calls)
    Q_PROPERTY(QObject* detailPaymentRequest READ detailPaymentRequest CONSTANT)
    Q_PROPERTY(QObject* receiveRequests READ receiveRequests CONSTANT)
    Q_PROPERTY(QVariantList availableReceiveAddressTypes READ availableReceiveAddressTypes CONSTANT)
    Q_PROPERTY(bool receiveRequestReconciliationPending MEMBER m_receive_request_reconciliation_pending NOTIFY receiveRequestReconciliationPendingChanged)
    Q_PROPERTY(MockAddressListModel* addressListModel READ addressListModel CONSTANT)
    Q_PROPERTY(MockWalletBackupModel* backup READ backup CONSTANT)
    Q_PROPERTY(MockWalletDescriptorsModel* descriptors READ descriptors CONSTANT)
    Q_PROPERTY(bool hasExternalSigner MEMBER m_has_external_signer NOTIFY walletInfoChanged)
    Q_PROPERTY(int displayUnit MEMBER m_display_unit NOTIFY displayUnitChanged)
    Q_PROPERTY(int targetBlocks READ targetBlocks WRITE setTargetBlocks NOTIFY targetBlocksChanged)
    Q_PROPERTY(QString estimatedFee READ estimatedFee NOTIFY estimatedFeeChanged)
    Q_PROPERTY(bool customFeeEnabled READ customFeeEnabled WRITE setCustomFeeEnabled NOTIFY customFeeEnabledChanged)
    Q_PROPERTY(QString customFeeRate READ customFeeRate WRITE setCustomFeeRate NOTIFY customFeeRateChanged)
    Q_PROPERTY(bool customFeeRateValid READ customFeeRateValid NOTIFY customFeeRateValidChanged)
    Q_PROPERTY(double minimumCustomFeeRate MEMBER m_minimum_custom_fee_rate NOTIFY customFeeRateValidChanged)
    Q_PROPERTY(bool feeEstimatePending MEMBER m_fee_estimate_pending NOTIFY feeEstimatePendingChanged)
    Q_PROPERTY(bool feeEstimationUnavailable READ feeEstimationUnavailable WRITE setFeeEstimationUnavailable NOTIFY estimatedFeeChanged)
    Q_PROPERTY(bool sendAmountExhaustsBalance READ sendAmountExhaustsBalance WRITE setSendAmountExhaustsBalance NOTIFY sendAmountExhaustsBalanceChanged)
    Q_PROPERTY(int scheduleFeeEstimatesCalls READ scheduleFeeEstimatesCalls NOTIFY scheduleFeeEstimatesCallsChanged)
    Q_PROPERTY(bool sendDraftSweepsWallet READ sendDraftSweepsWallet WRITE setSendDraftSweepsWallet NOTIFY sendDraftSweepsWalletChanged)
    Q_PROPERTY(bool editCurrentPsbtReplacesDraftResult MEMBER m_edit_current_psbt_replaces_draft)
    Q_PROPERTY(int editCurrentPsbtCalls MEMBER m_edit_current_psbt_calls NOTIFY editCurrentPsbtCallsChanged)
    Q_PROPERTY(bool editCurrentPsbtResult MEMBER m_edit_current_psbt_result)
    Q_PROPERTY(QString editCurrentPsbtError MEMBER m_edit_current_psbt_error)
    Q_PROPERTY(int useMaximumCalls MEMBER m_use_maximum_calls NOTIFY walletInfoChanged)
    Q_PROPERTY(bool isEncrypted MEMBER m_is_encrypted NOTIFY securityStateChanged)
    Q_PROPERTY(bool isLocked MEMBER m_is_locked NOTIFY securityStateChanged)
    Q_PROPERTY(QString keyScheme MEMBER m_key_scheme NOTIFY walletInfoChanged)
    Q_PROPERTY(int keySchemeKind MEMBER m_key_scheme_kind NOTIFY walletInfoChanged)
    Q_PROPERTY(QString privateKeysStatus MEMBER m_private_keys_status NOTIFY walletInfoChanged)
    Q_PROPERTY(QString externalSignerStatus MEMBER m_external_signer_status NOTIFY walletInfoChanged)
    Q_PROPERTY(bool canManagePassphrase MEMBER m_can_manage_passphrase NOTIFY walletInfoChanged)
    Q_PROPERTY(QString settingsError MEMBER m_settings_error NOTIFY settingsErrorChanged)
    Q_PROPERTY(QString lastBackupPath READ lastBackupPath NOTIFY backupWalletCallsChanged)
    Q_PROPERTY(int backupWalletCalls READ backupWalletCalls NOTIFY backupWalletCallsChanged)
    Q_PROPERTY(QString lastCommitAddressType MEMBER m_last_commit_address_type NOTIFY lastCommitAddressTypeChanged)
    Q_PROPERTY(QString lastLoadedPaymentRequestId MEMBER m_last_loaded_payment_request_id NOTIFY lastLoadedPaymentRequestIdChanged)
    Q_PROPERTY(QString lastLoadedPaymentRequestDetailId MEMBER m_last_loaded_payment_request_detail_id NOTIFY lastLoadedPaymentRequestDetailIdChanged)
    Q_PROPERTY(QString lastTemplateRequestId MEMBER m_last_template_request_id NOTIFY lastTemplateRequestIdChanged)
    Q_PROPERTY(bool usePaymentRequestAsTemplateResult MEMBER m_use_payment_request_as_template_result NOTIFY usePaymentRequestAsTemplateResultChanged)
    Q_PROPERTY(int usePaymentRequestAsTemplateCalls MEMBER m_use_payment_request_as_template_calls NOTIFY usePaymentRequestAsTemplateCallsChanged)
    Q_PROPERTY(int templateApplicationCalls MEMBER m_template_application_calls NOTIFY templateApplicationCallsChanged)
    Q_PROPERTY(QString lastRemovedRequestId MEMBER m_last_removed_request_id NOTIFY lastRemovedRequestIdChanged)
    Q_PROPERTY(bool removeReceiveRequestResult MEMBER m_remove_receive_request_result NOTIFY removeReceiveRequestResultChanged)
    Q_PROPERTY(bool deferPaymentRequestUpdate MEMBER m_defer_payment_request_update)
    Q_PROPERTY(bool updatePaymentRequestResult MEMBER m_update_payment_request_result NOTIFY updatePaymentRequestResultChanged)
    Q_PROPERTY(QString rebroadcastResponse MEMBER m_rebroadcast_response NOTIFY walletInfoChanged)
    Q_PROPERTY(bool deferRebroadcast MEMBER m_defer_rebroadcast)
    Q_PROPERTY(QString lastRebroadcastTxid MEMBER m_last_rebroadcast_txid NOTIFY lastRebroadcastTxidChanged)
    Q_PROPERTY(int rebroadcastTransactionCalls MEMBER m_rebroadcast_transaction_calls NOTIFY rebroadcastTransactionCallsChanged)
    Q_PROPERTY(QStringList pendingRebroadcastTxids READ pendingRebroadcastTxids NOTIFY pendingRebroadcastTxidsChanged)
    Q_PROPERTY(bool hasRebroadcastFeedback READ hasRebroadcastFeedback NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(QString rebroadcastFeedbackTxid READ rebroadcastFeedbackTxid NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(QString rebroadcastFeedbackError READ rebroadcastFeedbackError NOTIFY rebroadcastFeedbackChanged)
    Q_PROPERTY(bool rebroadcastFeedbackIsError READ rebroadcastFeedbackIsError NOTIFY rebroadcastFeedbackChanged)

public:
    enum class KeyScheme {
        SingleKey = 0,
        WatchOnly,
        MultiKey,
        ExternalSigner,
    };
    Q_ENUM(KeyScheme)

    MockWalletQmlModel()
        : m_receive_address_model(&m_receiving_address)
    {
        QQmlEngine::setObjectOwnership(&m_payment, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_security, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_receiving_address, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_receive_address_model, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_receive_requests, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_detail_payment_request, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_address_list_model, QQmlEngine::CppOwnership);
        connect(&m_payment, &MockWalletPayment::draftSent, this, &MockWalletQmlModel::clearCompletedMockDraft);
        m_receive_address_model.setEnsureCallback([this](bool next, const QString& type, bool persist_preferred_type) {
            return ensureReceivingAddressInternal(next, type, persist_preferred_type);
        });
        m_receive_address_model.setUnlockCallback([this](const QString& passphrase, bool next, const QString& type, bool persist_preferred_type) {
            return ensureReceivingAddressWithPassphraseInternal(passphrase, next, type, persist_preferred_type);
        });
        m_receive_address_model.setCancelCallback([this] {
            ++m_cancel_receiving_address_unlock_calls;
        });
        connect(this, &MockWalletQmlModel::historyRecoveryChanged, this, [this] {
            m_receive_address_model.setPaused(newAddressesPaused());
        });
    }

    QString m_name{QStringLiteral("testwallet")};
    QString m_balance{QStringLiteral("1.00000000 BTC")};
    qint64 m_balance_satoshi{100'000'000};
    bool m_available{true};
    QObject* m_transaction_activity_model{nullptr};
    QObject* m_bump_model{nullptr};
    MockWalletPayment m_payment;
    QObject* m_recipients{nullptr};
    QObject* m_maximum_recipient{nullptr};
    QMetaObject::Connection m_maximum_amount_connection;
    QObject* m_coins_list_model{nullptr};
    QObject* m_current_payment_request{nullptr};
    MockReceiveRequests m_receive_requests{};
    bool m_has_external_signer{false};
    int m_display_unit{0};
    QString m_default_receive_address_type{QStringLiteral("bech32")};
    QString m_last_commit_address_type;
    QString m_last_loaded_payment_request_id;
    QString m_last_loaded_payment_request_detail_id;
    QString m_last_template_request_id;
    bool m_use_payment_request_as_template_result{true};
    int m_use_payment_request_as_template_calls{0};
    int m_template_application_calls{0};
    QString m_last_removed_request_id;
    bool m_remove_receive_request_result{true};
    bool m_defer_payment_request_update{false};
    bool m_update_payment_request_result{true};
    bool m_receive_request_reconciliation_pending{false};
    QString m_rebroadcast_response;
    QString m_last_rebroadcast_txid;
    int m_rebroadcast_transaction_calls{0};
    QString m_saved_payment_request_label;
    QString m_saved_payment_request_message;
    QString m_saved_payment_request_note_self;
    QString m_saved_payment_request_amount_display;
    QString m_saved_payment_request_address_type;
    QString m_saved_payment_request_address;
    int m_target_blocks{2};

    QObject* transactionActivityModel() const { return m_transaction_activity_model; }
    QObject* bumpModel() const { return m_bump_model; }
    MockWalletPayment* payment() { return &m_payment; }
    MockWalletSecurityModel m_security;
    QObject* security() { return &m_security; }
    QObject* recipients() const { return m_recipients; }
    QObject* coinsListModel() const { return m_coins_list_model; }
    QObject* currentPaymentRequest() const { return m_current_payment_request; }
    MockPaymentRequest m_receiving_address;
    MockReceiveAddressModel m_receive_address_model;
    QObject* receivingAddress() { return &m_receiving_address; }
    MockReceiveAddressModel* receiveAddress() { return &m_receive_address_model; }
    int m_receiving_sequence{0};
    bool m_ensure_receiving_address_result{true};
    bool m_ensure_receiving_address_needs_unlock{false};
    QString m_expected_receiving_passphrase;
    bool m_last_ensure_next{false};
    QString m_last_ensure_address_type;
    int m_ensure_receiving_address_calls{0};
    int m_cancel_receiving_address_unlock_calls{0};
    Q_INVOKABLE void resetReceivingAddressTestState()
    {
        m_receiving_address.clear();
        m_ensure_receiving_address_result = true;
        m_ensure_receiving_address_needs_unlock = false;
        m_expected_receiving_passphrase.clear();
        m_last_ensure_next = false;
        m_last_ensure_address_type.clear();
        m_ensure_receiving_address_calls = 0;
        m_cancel_receiving_address_unlock_calls = 0;
        m_template_application_calls = 0;
        m_receive_address_model.setActive(false);
        m_receive_address_model.setPaused(false);
        m_receive_address_model.resetState();
    }
    bool newAddressesPaused() const
    {
        return m_history_recovery == QStringLiteral("running") || m_history_recovery == QStringLiteral("failed");
    }
    Q_INVOKABLE bool ensureReceivingAddress(bool next = false, const QString& type = {})
    {
        return m_receive_address_model.ensureAddress(next, type);
    }
    Q_INVOKABLE bool ensureReceivingAddressWithPassphrase(const QString& passphrase, bool next = false, const QString& type = {})
    {
        return m_receive_address_model.ensureAddressWithPassphrase(passphrase, next, type);
    }
    bool ensureReceivingAddressInternal(bool next, const QString& type, bool persist_preferred_type = true)
    {
        if (newAddressesPaused()) {
            m_receive_address_model.setState(MockReceiveAddressModel::Status::Idle, {}, {});
            return false;
        }
        ++m_ensure_receiving_address_calls;
        m_last_ensure_next = next;
        m_last_ensure_address_type = type;
        if (!m_ensure_receiving_address_result) {
            if (m_ensure_receiving_address_needs_unlock || m_receiving_address.m_needs_unlock) {
                m_receive_address_model.setState(MockReceiveAddressModel::Status::NeedsUnlock, {}, m_receiving_address.m_unlock_error);
                Q_EMIT m_receive_address_model.finished(false, true, m_receive_address_model.unlockError());
                Q_EMIT receivingAddressFinished(false, true, m_receive_address_model.unlockError());
            } else {
                const QString err = QStringLiteral("A receiving address could not be generated. Please try again.");
                m_receive_address_model.setState(MockReceiveAddressModel::Status::Error, err, {});
                Q_EMIT m_receive_address_model.finished(false, false, err);
                Q_EMIT receivingAddressFinished(false, false, err);
            }
            return false;
        }
        const QString selected = type.isEmpty() ? m_default_receive_address_type : type;
        // Like the wallet model, a paid address picked in Addresses stays on
        // its draft until a new address is requested explicitly.
        auto* draft = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
        const bool draft_uses_receiving = draft && draft->m_id.isEmpty()
            && !m_receiving_address.m_address.isEmpty() && draft->m_address == m_receiving_address.m_address;
        if (!next && type.isEmpty() && draft_uses_receiving && m_receiving_address.m_payment_received) {
            m_receive_address_model.setState(MockReceiveAddressModel::Status::Ready, {}, {});
            return true;
        }
        if (next || m_receiving_address.m_address.isEmpty() || m_receiving_address.m_payment_received || selected != m_receiving_address.m_address_type) {
            if (draft_uses_receiving) {
                draft->m_address.clear();
                Q_EMIT draft->addressChanged();
            }
            m_receiving_address.clear();
            m_receiving_address.m_address = QStringLiteral("bcrt1qreceivingaddress%1").arg(++m_receiving_sequence);
            m_receiving_address.m_address_type = selected;
            if (persist_preferred_type) m_default_receive_address_type = selected;
            Q_EMIT receivingAddressSequenceChanged();
            Q_EMIT m_receiving_address.addressChanged();
            Q_EMIT m_receiving_address.addressTypeChanged();
        }
        m_receive_address_model.setState(MockReceiveAddressModel::Status::Ready, {}, {});
        Q_EMIT m_receive_address_model.finished(true, false, QString{});
        Q_EMIT receivingAddressFinished(true, false, QString{});
        return true;
    }
    bool ensureReceivingAddressWithPassphraseInternal(const QString& passphrase, bool next, const QString& type, bool persist_preferred_type = true)
    {
        if (!m_expected_receiving_passphrase.isEmpty()) {
            if (passphrase != m_expected_receiving_passphrase) {
                const QString err = QStringLiteral("The wallet password you entered was incorrect.");
                m_receive_address_model.setState(MockReceiveAddressModel::Status::NeedsUnlock, {}, err);
                Q_EMIT m_receive_address_model.finished(false, true, err);
                Q_EMIT receivingAddressFinished(false, true, err);
                return false;
            }
            m_ensure_receiving_address_needs_unlock = false;
            m_ensure_receiving_address_result = true;
        }
        return ensureReceivingAddressInternal(next, type, persist_preferred_type);
    }
    Q_INVOKABLE QString receiveAddressTypeLabel(const QString& type) const { return type; }
    Q_INVOKABLE bool commitReceivingPaymentRequest()
    {
        auto* request = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
        if (!request || m_receiving_address.m_payment_received || m_receiving_address.m_address.isEmpty()) {
            Q_EMIT paymentRequestCommitted(false, QString{}, false, QString{});
            return false;
        }
        request->m_address = m_receiving_address.m_address;
        request->m_address_type = m_receiving_address.m_address_type;
        if (!commitPaymentRequest()) {
            Q_EMIT paymentRequestCommitted(false, QString{}, false, QString{});
            return false;
        }
        m_receiving_address.clear();
        m_receive_address_model.resetState();
        Q_EMIT paymentRequestCommitted(true, request->m_id, false, QString{});
        return true;
    }
    MockPaymentRequest m_detail_payment_request;
    QObject* detailPaymentRequest() { return &m_detail_payment_request; }
    QObject* receiveRequests() { return &m_receive_requests; }
    MockAddressListModel* addressListModel() { return &m_address_list_model; }
    MockWalletBackupModel* backup()
    {
        QQmlEngine::setObjectOwnership(&m_backup, QQmlEngine::CppOwnership);
        return &m_backup;
    }
    MockWalletDescriptorsModel* descriptors()
    {
        QQmlEngine::setObjectOwnership(&m_descriptors, QQmlEngine::CppOwnership);
        return &m_descriptors;
    }
    Q_INVOKABLE void setDescriptorExportsForTest(const QVariantList& exports, const QVariantList& inactive)
    {
        m_descriptors.setExportsForTest(exports, inactive);
    }
    QVariantList availableReceiveAddressTypes() const
    {
        return {
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("bech32m")},
                {QStringLiteral("label"), QStringLiteral("Bech32m (Taproot)")},
                {QStringLiteral("description"), QStringLiteral("Lower fees")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("bech32")},
                {QStringLiteral("label"), QStringLiteral("Bech32 (SegWit)")},
                {QStringLiteral("description"), QStringLiteral("Widely supported")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("p2sh-segwit")},
                {QStringLiteral("label"), QStringLiteral("Base58 (P2SH-SegWit)")},
                {QStringLiteral("description"), QStringLiteral("Backward compatible")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("legacy")},
                {QStringLiteral("label"), QStringLiteral("Base58 (Legacy)")},
                {QStringLiteral("description"), QStringLiteral("Older wallet compatibility")},
            },
        };
    }
    Q_INVOKABLE QString defaultReceiveAddressType() const { return m_default_receive_address_type; }
    qint64 estimatedFeeSatoshi() const { return m_custom_fee_enabled ? 600 : m_fee_estimation_unavailable ? -1 : m_target_blocks == 2 ? 750 : m_target_blocks == 6 ? 500 : 250; }
    QString estimatedFeeRate() const { return m_custom_fee_enabled ? m_custom_fee_rate : QStringLiteral("2.5"); }
    int estimatedInputCount() const { return 1; }
    qint64 sendTotalSatoshi() const { const auto* r = qobject_cast<MockRecipientsModel*>(m_recipients); return r ? r->totalAmountSatoshi() + estimatedFeeSatoshi() : 0; }
    qint64 availableSendBalanceSatoshi() const { return 1000000; }
    QObject* maximumRecipient() const { return m_maximum_recipient; }
    Q_INVOKABLE void clearMaximum()
    {
        if (!m_maximum_recipient) return;
        QObject::disconnect(m_maximum_amount_connection);
        m_maximum_recipient = nullptr;
        Q_EMIT maximumRecipientChanged();
    }
    Q_INVOKABLE void clearSelectedCoins()
    {
        clearMaximum();
        if (auto* c = qobject_cast<MockCoinsListModel*>(m_coins_list_model)) c->reset();
        updateManualInputs(false);
    }
    bool manualInputs() const { return m_manual_inputs; }
    void setManualInputs(bool manual)
    {
        if (manual) updateManualInputs(true);
        else if (m_manual_inputs) clearSelectedCoins();
    }
    void updateManualInputs(bool manual)
    {
        if (m_manual_inputs == manual) return;
        m_manual_inputs = manual;
        Q_EMIT manualInputsChanged();
    }
    bool m_manual_inputs{false};
    bool m_send_draft_sweeps_wallet{false};
    bool m_edit_current_psbt_replaces_draft{true};
    int m_edit_current_psbt_calls{0};
    bool m_edit_current_psbt_result{true};
    QString m_edit_current_psbt_error;
    int m_use_maximum_calls{0};
    Q_INVOKABLE void useMaximum()
    {
        ++m_use_maximum_calls;
        auto* recipients = qobject_cast<MockRecipientsModel*>(m_recipients);
        auto* recipient = recipients ? qobject_cast<MockSendRecipient*>(recipients->current()) : nullptr;
        if (recipient && recipient != m_maximum_recipient) {
            clearMaximum();
            m_maximum_recipient = recipient;
            m_maximum_amount_connection = connect(&recipient->m_amount, &MockBitcoinAmount::amountChanged, this, [this] { clearMaximum(); });
            Q_EMIT maximumRecipientChanged();
        }
        Q_EMIT walletInfoChanged();
    }
    Q_INVOKABLE void setCustomFeeTarget(int target) { setTargetBlocks(target); setCustomFeeEnabled(true); setCustomFeeRate("2.5"); }
    int targetBlocks() const { return m_target_blocks; }
    QString estimatedFee() const
    {
        return m_custom_fee_enabled ? m_custom_fee_estimate : estimatedFeeForTarget(m_target_blocks);
    }
    bool customFeeEnabled() const { return m_custom_fee_enabled; }
    QString customFeeRate() const { return m_custom_fee_rate; }
    bool customFeeRateValid() const
    {
        static const QRegularExpression pattern{
            QStringLiteral(R"(^(?:[0-9]+(?:\.[0-9]{0,3})?|\.[0-9]{1,3})$)")
        };
        const QString rate = QString{m_custom_fee_rate}.replace(QLatin1Char(','), QLatin1Char('.'));
        return pattern.match(rate).hasMatch() && rate.toDouble() >= m_minimum_custom_fee_rate;
    }
    double m_minimum_custom_fee_rate{0.1};
    int scheduleFeeEstimatesCalls() const { return m_schedule_fee_estimates_calls; }
    bool sendAmountExhaustsBalance() const { return m_send_amount_exhausts_balance; }
    QString lastBackupPath() const { return m_last_backup_path; }
    int backupWalletCalls() const { return m_backup_wallet_calls; }
    Q_INVOKABLE QString estimatedFeeForTarget(const int target) const
    {
        QString estimate = m_fee_estimates.value(target);
        if (!estimate.isEmpty()) {
            return estimate;
        }

        return {};
    }
    Q_INVOKABLE int feeTargetIndex(const int target) const
    {
        switch (target) {
        case 1: return 0;
        case 6: return 2;
        case 2:
        default:
            return 1;
        }
    }
    void setTransactionActivityModel(QObject* model) { m_transaction_activity_model = model; }
    void setBumpModel(QObject* model) { m_bump_model = model; }
    void setRecipients(QObject* model) { m_recipients = model; }
    void setCoinsListModel(QObject* model)
    {
        m_coins_list_model = model;
        if (auto* coins = qobject_cast<MockCoinsListModel*>(model)) {
            connect(coins, &MockCoinsListModel::selectedCoinsCountChanged, this, [this, coins] {
                if (coins->selectedCoinsCount() > 0) updateManualInputs(true);
            });
        }
    }
    void setCurrentTransaction(QObject* transaction) { m_payment.setCurrentTransaction(transaction); }
    void setCurrentPaymentRequest(QObject* request)
    {
        m_current_payment_request = request;
        m_receive_address_model.setDraftRequest(qobject_cast<MockPaymentRequest*>(request));
    }
    Q_INVOKABLE void loadPaymentRequest(const QString& request_id)
    {
        m_last_loaded_payment_request_id = request_id;
        Q_EMIT lastLoadedPaymentRequestIdChanged();
        auto* request = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
        if (!request) return;
        request->m_id = request_id;
        Q_EMIT request->idChanged();
    }
    Q_INVOKABLE bool loadPaymentRequestDetail(const QString& request_id)
    {
        m_last_loaded_payment_request_detail_id = request_id;
        Q_EMIT lastLoadedPaymentRequestDetailIdChanged();
        auto* request = &m_detail_payment_request;
        request->clear();
        if (!request) return false;
        request->m_id = request_id;
        request->m_label = request_id == "1" ? m_saved_payment_request_label : QStringLiteral("Alice");
        request->m_message = request_id == "1" ? m_saved_payment_request_message : QStringLiteral("Coffee");
        request->m_note_self = request_id == "1" ? m_saved_payment_request_note_self : QStringLiteral("Counter");
        request->m_address = request_id == "1" ? m_saved_payment_request_address : QStringLiteral("bcrt1qrequestaddress0000000000000000000000");
        request->m_created_iso = QStringLiteral("2026-01-02T00:00:00Z");
        request->m_is_editing = false;
        request->m_amount.m_display = request_id == "1" ? m_saved_payment_request_amount_display : QStringLiteral("0.00100000");
        request->m_address_type = m_saved_payment_request_address_type;
        request->m_amount.m_unit = MockBitcoinAmount::BTC;
        Q_EMIT request->idChanged();
        Q_EMIT request->labelChanged();
        Q_EMIT request->messageChanged();
        Q_EMIT request->noteSelfChanged();
        Q_EMIT request->addressChanged();
        Q_EMIT request->createdIsoChanged();
        Q_EMIT request->isEditingChanged();
        Q_EMIT request->m_amount.displayChanged();
        Q_EMIT request->m_amount.unitChanged();
        Q_EMIT request->m_amount.amountChanged();
        return true;
    }
    void setTargetBlocks(const int value)
    {
        if (m_target_blocks == value) return;
        m_target_blocks = value;
        Q_EMIT targetBlocksChanged();
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
        scheduleFeeEstimates();
    }
    void setCustomFeeEnabled(const bool value)
    {
        if (m_custom_fee_enabled == value) return;
        m_custom_fee_enabled = value;
        Q_EMIT customFeeEnabledChanged();
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
        scheduleFeeEstimates();
    }
    void setCustomFeeRate(const QString& value)
    {
        const bool was_valid = customFeeRateValid();
        if (m_custom_fee_rate == value) return;
        m_custom_fee_rate = value;
        m_custom_fee_estimate = customFeeRateValid() ? QStringLiteral("0.00000400 BTC") : QString{};
        Q_EMIT customFeeRateChanged();
        if (was_valid != customFeeRateValid()) {
            Q_EMIT customFeeRateValidChanged();
        }
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
        scheduleFeeEstimates();
    }
    bool feeEstimationUnavailable() const { return m_fee_estimation_unavailable; }
    void setFeeEstimationUnavailable(const bool value)
    {
        if (m_fee_estimation_unavailable == value) return;
        m_fee_estimation_unavailable = value;
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
    }
    bool sendDraftSweepsWallet() const { return m_send_draft_sweeps_wallet; }
    void setSendDraftSweepsWallet(const bool value)
    {
        if (m_send_draft_sweeps_wallet == value) return;
        m_send_draft_sweeps_wallet = value;
        Q_EMIT sendDraftSweepsWalletChanged();
    }
    void setSendAmountExhaustsBalance(const bool value)
    {
        if (m_send_amount_exhausts_balance == value) return;
        m_send_amount_exhausts_balance = value;
        Q_EMIT sendAmountExhaustsBalanceChanged();
    }

    std::optional<MockPreparedDraft> captureMockDraft() const
    {
        auto* recipients = qobject_cast<MockRecipientsModel*>(m_recipients);
        auto* current = recipients ? qobject_cast<MockSendRecipient*>(recipients->current()) : nullptr;
        if (!current) return std::nullopt;
        return MockPreparedDraft{
            .address = current->m_address.address(),
            .amount = current->m_amount.satoshi(),
        };
    }

    void clearCompletedMockDraft(const MockPreparedDraft& sent)
    {
        const auto current = captureMockDraft();
        if (!current || current->address != sent.address || current->amount != sent.amount) return;
        if (auto* recipients = qobject_cast<MockRecipientsModel*>(m_recipients)) {
            if (auto* rec = qobject_cast<MockSendRecipient*>(recipients->current())) {
                rec->m_address.setAddress({});
                rec->m_amount.setSatoshi(0);
            }
            recipients->clearToFront();
        }
        clearSelectedCoins();
    }

    Q_INVOKABLE bool editCurrentPsbtReplacesDraft() const
    {
        return m_edit_current_psbt_replaces_draft;
    }
    Q_INVOKABLE bool editCurrentPsbt()
    {
        ++m_edit_current_psbt_calls;
        Q_EMIT editCurrentPsbtCallsChanged();
        if (m_edit_current_psbt_result) {
            m_payment.setProperty("transactionError", QString{});
            Q_EMIT m_payment.editPsbtFinished(true, {});
        } else {
            m_payment.setProperty("transactionError", m_edit_current_psbt_error);
            Q_EMIT m_payment.editPsbtFinished(false, m_edit_current_psbt_error);
        }
        return m_edit_current_psbt_result;
    }
    Q_INVOKABLE bool prepareTransaction()
    {
        const bool selected_inputs_active{
            m_coins_list_model && m_coins_list_model->property("selectedCoinsCount").toInt() > 0};
        return m_payment.prepare(captureMockDraft(), /*with_passphrase=*/false, selected_inputs_active);
    }
    Q_INVOKABLE bool prepareTransactionWithPassphrase(const QString&)
    {
        const bool selected_inputs_active{
            m_coins_list_model && m_coins_list_model->property("selectedCoinsCount").toInt() > 0};
        return m_payment.prepare(captureMockDraft(), /*with_passphrase=*/true, selected_inputs_active);
    }
    Q_INVOKABLE void scheduleFeeEstimates()
    {
        ++m_schedule_fee_estimates_calls;
        Q_EMIT scheduleFeeEstimatesCallsChanged();
    }
    Q_INVOKABLE void setFeeEstimate(const int target, const QString& estimate)
    {
        if (estimate.isEmpty()) {
            m_fee_estimates.remove(target);
        } else {
            m_fee_estimates.insert(target, estimate);
        }
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
    }
    Q_INVOKABLE void clearFeeEstimates()
    {
        m_fee_estimates.clear();
        Q_EMIT estimatedFeeChanged();
        Q_EMIT sendAmountExhaustsBalanceChanged();
    }
    Q_INVOKABLE bool commitPaymentRequest()
    {
        auto* request = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
        if (!request) return false;
        m_last_commit_address_type = request->m_address_type;
        Q_EMIT lastCommitAddressTypeChanged();
        m_saved_payment_request_label = request->m_label;
        m_saved_payment_request_message = request->m_message;
        m_saved_payment_request_note_self = request->m_note_self;
        m_saved_payment_request_amount_display = request->m_amount.m_display;
        m_saved_payment_request_address_type = request->m_address_type;
        request->m_id = QStringLiteral("1");
        if (request->m_address.isEmpty()) request->m_address = QStringLiteral("bcrt1qrequestaddress0000000000000000000000");
        m_saved_payment_request_address = request->m_address;
        request->m_is_editing = false;
        Q_EMIT request->idChanged();
        Q_EMIT request->addressChanged();
        Q_EMIT request->isEditingChanged();
        return true;
    }
    Q_INVOKABLE bool updatePaymentRequest(const QString& id, qint64 amount, const QString& label, const QString& message, const QString& note)
    {
        auto* request = &m_detail_payment_request;
        if (m_defer_payment_request_update) return true;
        if (!m_update_payment_request_result || request->m_id != id) {
            Q_EMIT paymentRequestUpdated(id, false);
            return false;
        }
        if (request->m_payment_received && (amount != request->m_amount.satoshi() || label != request->m_label || message != request->m_message)) {
            Q_EMIT paymentRequestUpdated(id, false);
            return false;
        }
        request->m_amount.setSatoshi(amount);
        request->setProperty("label", label);
        request->setProperty("message", message);
        request->setProperty("noteSelf", note);
        Q_EMIT paymentRequestUpdated(id, true);
        return true;
    }
    Q_INVOKABLE bool commitPaymentRequestWithPassphrase(const QString&)
    {
        return commitPaymentRequest();
    }
    Q_INVOKABLE void clearSettingsError()
    {
        if (m_settings_error.isEmpty()) return;
        m_settings_error.clear();
        Q_EMIT settingsErrorChanged();
    }
    Q_INVOKABLE bool backupWallet(const QString& path)
    {
        m_last_backup_path = path;
        ++m_backup_wallet_calls;
        clearSettingsError();
        Q_EMIT backupWalletCallsChanged();
        return true;
    }
    Q_INVOKABLE void resetWalletSettingsTestState()
    {
        m_backup.reset();
        m_descriptors.reset();
        m_last_backup_path.clear();
        m_backup_wallet_calls = 0;
        m_key_scheme = QStringLiteral("Descriptor");
        m_private_keys_status = QStringLiteral("Enabled");
        m_external_signer_status = QStringLiteral("Not used");
        m_can_manage_passphrase = true;
        m_history_recovery.clear();
        m_history_recovery_progress = -1;
        clearSettingsError();
        Q_EMIT backupWalletCallsChanged();
        Q_EMIT walletInfoChanged();
        Q_EMIT historyRecoveryChanged();
    }
    Q_INVOKABLE void setExternalSignerWalletSettingsTestState()
    {
        m_key_scheme = QStringLiteral("Watch-only");
        m_private_keys_status = QStringLiteral("Disabled");
        m_external_signer_status = QStringLiteral("Enabled");
        m_can_manage_passphrase = false;
        m_backup.setCanExportWatchOnly(false);
        Q_EMIT walletInfoChanged();
    }
    Q_INVOKABLE bool usePaymentRequestAsTemplate(const QString& request_id)
    {
        ++m_use_payment_request_as_template_calls;
        Q_EMIT usePaymentRequestAsTemplateCallsChanged();
        if (!m_available || !m_use_payment_request_as_template_result || request_id.isEmpty()) return false;
        auto* request = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
        if (!request) return false;
        m_receive_address_model.setSuppressEvaluation(true);
        m_receiving_address.clear();
        m_receive_address_model.resetState();
        m_last_template_request_id = request_id;
        ++m_template_application_calls;
        Q_EMIT lastTemplateRequestIdChanged();
        Q_EMIT templateApplicationCallsChanged();
        const bool id_changed = !request->m_id.isEmpty();
        const bool editing_changed = !request->m_is_editing;
        request->m_id.clear();
        request->m_label = request_id == "1" ? m_saved_payment_request_label : QStringLiteral("Alice");
        request->m_message = request_id == "1" ? m_saved_payment_request_message : QStringLiteral("Coffee");
        request->m_note_self = request_id == "1" ? m_saved_payment_request_note_self : QStringLiteral("Counter");
        request->m_address.clear();
        request->m_address_type = m_saved_payment_request_address_type;
        request->m_is_editing = true;
        request->m_amount.m_display = request_id == "1" ? m_saved_payment_request_amount_display : QStringLiteral("0.00100000");
        if (id_changed) Q_EMIT request->idChanged();
        Q_EMIT request->labelChanged();
        Q_EMIT request->messageChanged();
        Q_EMIT request->noteSelfChanged();
        Q_EMIT request->addressChanged();
        Q_EMIT request->addressTypeChanged();
        if (editing_changed) Q_EMIT request->isEditingChanged();
        Q_EMIT request->m_amount.amountChanged();
        Q_EMIT request->m_amount.displayChanged();
        Q_EMIT request->templateApplied();
        m_receive_address_model.setSuppressEvaluation(false);
        return true;
    }
    Q_INVOKABLE bool removeReceiveRequest(const QString& request_id)
    {
        if (!m_remove_receive_request_result) {
            Q_EMIT paymentRequestRemoved(request_id, false);
            return false;
        }
        if (auto* current = qobject_cast<MockPaymentRequest*>(m_current_payment_request);
            current && current->m_id == request_id) {
            current->clear();
        }
        m_last_removed_request_id = request_id;
        Q_EMIT lastRemovedRequestIdChanged();
        Q_EMIT paymentRequestRemoved(request_id, true);
        return true;
    }
    struct MockRebroadcastNotice {
        QString txid;
        QString error;
        bool isError() const { return !error.isEmpty(); }
    };
    bool m_defer_rebroadcast{false};
    QStringList m_pending_rebroadcast_txids;
    QQueue<MockRebroadcastNotice> m_rebroadcast_feedback;
    QStringList pendingRebroadcastTxids() const { return m_pending_rebroadcast_txids; }
    bool hasRebroadcastFeedback() const { return !m_rebroadcast_feedback.isEmpty(); }
    QString rebroadcastFeedbackTxid() const { return m_rebroadcast_feedback.isEmpty() ? QString{} : m_rebroadcast_feedback.head().txid; }
    QString rebroadcastFeedbackError() const { return m_rebroadcast_feedback.isEmpty() ? QString{} : m_rebroadcast_feedback.head().error; }
    bool rebroadcastFeedbackIsError() const { return !m_rebroadcast_feedback.isEmpty() && m_rebroadcast_feedback.head().isError(); }
    Q_INVOKABLE void dismissRebroadcastFeedback()
    {
        if (m_rebroadcast_feedback.isEmpty()) return;
        m_rebroadcast_feedback.dequeue();
        Q_EMIT rebroadcastFeedbackChanged();
        if (!m_rebroadcast_feedback.isEmpty()) {
            Q_EMIT rebroadcastFeedbackPresented();
        }
    }
    Q_INVOKABLE void clearRebroadcastFeedback()
    {
        if (m_rebroadcast_feedback.isEmpty()) return;
        m_rebroadcast_feedback.clear();
        Q_EMIT rebroadcastFeedbackChanged();
    }
    Q_INVOKABLE void resetRebroadcastState()
    {
        m_rebroadcast_response.clear();
        m_defer_rebroadcast = false;
        m_last_rebroadcast_txid.clear();
        m_rebroadcast_transaction_calls = 0;
        if (!m_pending_rebroadcast_txids.isEmpty()) {
            m_pending_rebroadcast_txids.clear();
            Q_EMIT pendingRebroadcastTxidsChanged();
        }
        clearRebroadcastFeedback();
        Q_EMIT lastRebroadcastTxidChanged();
        Q_EMIT rebroadcastTransactionCallsChanged();
    }
    Q_INVOKABLE void completeRebroadcast(const QString& txid, const QString& error = {})
    {
        if (m_pending_rebroadcast_txids.removeAll(txid) > 0) {
            Q_EMIT pendingRebroadcastTxidsChanged();
        }
        MockRebroadcastNotice notice{txid, error};
        if (m_rebroadcast_feedback.isEmpty()) {
            m_rebroadcast_feedback.enqueue(std::move(notice));
            Q_EMIT rebroadcastFeedbackChanged();
            Q_EMIT rebroadcastFeedbackPresented();
        } else if (m_rebroadcast_feedback.head().isError()) {
            if (notice.isError()) {
                const auto insert_index = !m_rebroadcast_feedback.last().isError()
                    ? m_rebroadcast_feedback.size() - 1
                    : m_rebroadcast_feedback.size();
                m_rebroadcast_feedback.insert(insert_index, std::move(notice));
            } else if (!m_rebroadcast_feedback.last().isError()) {
                m_rebroadcast_feedback.last() = std::move(notice);
            } else {
                m_rebroadcast_feedback.enqueue(std::move(notice));
            }
        } else {
            m_rebroadcast_feedback.head() = std::move(notice);
            Q_EMIT rebroadcastFeedbackChanged();
            Q_EMIT rebroadcastFeedbackPresented();
        }
        Q_EMIT transactionRebroadcastFinished(txid, error);
    }
    Q_INVOKABLE void rebroadcastTransaction(const QString& txid)
    {
        if (m_pending_rebroadcast_txids.contains(txid)) {
            return;
        }
        ++m_rebroadcast_transaction_calls;
        m_last_rebroadcast_txid = txid;
        m_pending_rebroadcast_txids.append(txid);
        Q_EMIT lastRebroadcastTxidChanged();
        Q_EMIT rebroadcastTransactionCallsChanged();
        Q_EMIT pendingRebroadcastTxidsChanged();
        if (!m_defer_rebroadcast) {
            QMetaObject::invokeMethod(this, [this, txid, res = m_rebroadcast_response] {
                completeRebroadcast(txid, res);
            }, Qt::QueuedConnection);
        }
    }

Q_SIGNALS:
    void availableChanged();
    void nameChanged();
    void balanceChanged();
    void targetBlocksChanged();
    void customFeeEnabledChanged();
    void manualInputsChanged();
    void customFeeRateChanged();
    void customFeeRateValidChanged();
    void feeEstimatePendingChanged();
    void estimatedFeeChanged();
    void sendDraftSweepsWalletChanged();
    void editCurrentPsbtCallsChanged();
    void maximumRecipientChanged();
    void sendAmountExhaustsBalanceChanged();
    void scheduleFeeEstimatesCallsChanged();
    void securityStateChanged();
    void encryptFinished(bool success, const QString& error);
    void passphraseChangeFinished(bool success, const QString& error);
    void walletInfoChanged();
    void settingsErrorChanged();
    void backupWalletCallsChanged();
    void displayUnitChanged();
    void lastCommitAddressTypeChanged();
    void lastLoadedPaymentRequestIdChanged();
    void lastLoadedPaymentRequestDetailIdChanged();
    void lastTemplateRequestIdChanged();
    void usePaymentRequestAsTemplateResultChanged();
    void usePaymentRequestAsTemplateCallsChanged();
    void templateApplicationCallsChanged();
    void receivingAddressSequenceChanged();
    void lastRemovedRequestIdChanged();
    void removeReceiveRequestResultChanged();
    void updatePaymentRequestResultChanged();
    void receiveRequestReconciliationPendingChanged();
    void receivingAddressFinished(bool success, bool needsUnlock, const QString& error);
    void paymentRequestCommitted(bool success, const QString& requestId, bool needsUnlock, const QString& error);
    void paymentRequestUpdated(const QString& requestId, bool success);
    void paymentRequestRemoved(const QString& requestId, bool success);
    void lastRebroadcastTxidChanged();
    void rebroadcastTransactionCallsChanged();
    void pendingRebroadcastTxidsChanged();
    void rebroadcastFeedbackChanged();
    void rebroadcastFeedbackPresented();
    void transactionRebroadcastFinished(const QString& txid, const QString& error);
    void walletUnloaded();
    void historyRecoveryChanged();

private:
    QHash<int, QString> m_fee_estimates{{1, QStringLiteral("0.00000750 BTC")}, {2, QStringLiteral("0.00000500 BTC")}, {6, QStringLiteral("0.00000250 BTC")}};
    bool m_custom_fee_enabled{false};
    QString m_custom_fee_rate;
    QString m_custom_fee_estimate;
    bool m_fee_estimate_pending{false};
    bool m_fee_estimation_unavailable{false};
    bool m_send_amount_exhausts_balance{false};
    bool m_is_encrypted{false};
    bool m_is_locked{false};
    QString m_key_scheme{QStringLiteral("Descriptor")};
    int m_key_scheme_kind{0};
    QString m_private_keys_status{QStringLiteral("Enabled")};
    QString m_external_signer_status{QStringLiteral("Not used")};
    bool m_can_manage_passphrase{true};
    QString m_settings_error;
    QString m_last_backup_path;
    int m_backup_wallet_calls{0};
    int m_schedule_fee_estimates_calls{0};
    MockAddressListModel m_address_list_model;
    MockWalletBackupModel m_backup;
    MockWalletDescriptorsModel m_descriptors;
    QString m_history_recovery;
    int m_history_recovery_progress{-1};
};

class MockWalletQmlModelTransaction : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString address MEMBER m_address CONSTANT)
    Q_PROPERTY(QString label MEMBER m_label CONSTANT)
    Q_PROPERTY(QString amount MEMBER m_amount CONSTANT)
    Q_PROPERTY(QString fee MEMBER m_fee CONSTANT)
    Q_PROPERTY(QString total MEMBER m_total CONSTANT)
    Q_PROPERTY(QString txid MEMBER m_txid CONSTANT)
    Q_PROPERTY(QVariantList reviewedRecipients MEMBER m_reviewed_recipients NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QVariantList walletOwnedOutputs MEMBER m_wallet_owned_outputs NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QVariantList dataOutputs MEMBER m_data_outputs NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(int reviewTargetBlocks MEMBER m_review_target_blocks NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(int completionTargetBlocks MEMBER m_completion_target_blocks NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QString reviewFeeRate MEMBER m_review_fee_rate NOTIFY reviewedRecipientsChanged)
    Q_PROPERTY(QObject* amountAmount READ amountAmount CONSTANT)
    Q_PROPERTY(QObject* feeAmount READ feeAmount CONSTANT)
    Q_PROPERTY(QObject* totalAmount READ totalAmount CONSTANT)

public:
    MockWalletQmlModelTransaction()
    {
        QQmlEngine::setObjectOwnership(&m_amount_amount, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_fee_amount, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&m_total_amount, QQmlEngine::CppOwnership);
        m_amount_amount.m_display = QStringLiteral("0.01000000");
        m_fee_amount.m_display = QStringLiteral("0.00001000");
        m_total_amount.m_display = QStringLiteral("0.01001000");
    }

    QString m_address{QStringLiteral("bcrt1qexampleaddress")};
    QString m_label{QStringLiteral("example-label")};
    QString m_amount{QStringLiteral("0.01000000 BTC")};
    QString m_fee{QStringLiteral("0.00001000 BTC")};
    QString m_total{QStringLiteral("0.01001000 BTC")};
    QString m_txid{QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")};
    QVariantList m_reviewed_recipients;
    QVariantList m_wallet_owned_outputs;
    QVariantList m_data_outputs;
    int m_review_target_blocks{6};
    int m_completion_target_blocks{6};
    QString m_review_fee_rate{QStringLiteral("2.5")};
    MockBitcoinAmount m_amount_amount;
    MockBitcoinAmount m_fee_amount;
    MockBitcoinAmount m_total_amount;

    QObject* amountAmount() { return &m_amount_amount; }
    QObject* feeAmount() { return &m_fee_amount; }
    QObject* totalAmount() { return &m_total_amount; }

Q_SIGNALS:
    void reviewedRecipientsChanged();
};

// Stands in for ExternalSignerModel: tests set the state the pages show
// and count the actions the pages forward.
class MockExternalSignerModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString draftPath READ draftPath WRITE setDraftPath NOTIFY draftPathChanged)
    Q_PROPERTY(bool canEdit MEMBER m_can_edit NOTIFY stateChanged)
    Q_PROPERTY(bool canCheck READ canCheck NOTIFY stateChanged)
    Q_PROPERTY(bool pathPending MEMBER m_path_pending NOTIFY stateChanged)
    Q_PROPERTY(QString pathError MEMBER m_path_error NOTIFY stateChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(Status status READ status WRITE setStatus NOTIFY stateChanged)
    Q_PROPERTY(bool commandResponding READ commandResponding NOTIFY stateChanged)
    Q_PROPERTY(bool deviceReady READ deviceReady NOTIFY stateChanged)
    Q_PROPERTY(QString deviceName MEMBER m_device_name NOTIFY stateChanged)
    Q_PROPERTY(QString error MEMBER m_error NOTIFY stateChanged)
    Q_PROPERTY(QString suggestedWalletName MEMBER m_suggested_wallet_name NOTIFY stateChanged)
    // The saved path that revertDraft() puts back.
    Q_PROPERTY(QString savedPath MEMBER m_saved_path NOTIFY stateChanged)
    // With holdChecks, a check stays running until finishCheckForTest().
    Q_PROPERTY(bool holdChecks MEMBER m_hold_checks NOTIFY stateChanged)
    Q_PROPERTY(int checkCalls MEMBER m_check_calls NOTIFY stateChanged)
    Q_PROPERTY(int revertCalls MEMBER m_revert_calls NOTIFY stateChanged)

public:
    enum class Status { NotSet, NotChecked, Checking, NotResponding, NoDevice, DeviceNotReady, MultipleDevices, Ready };
    Q_ENUM(Status)

    QString draftPath() const { return m_draft_path; }
    void setDraftPath(const QString& path)
    {
        if (path == m_draft_path) return;
        m_draft_path = path;
        Q_EMIT draftPathChanged();
    }
    bool canCheck() const { return !m_checking && m_path_error.isEmpty() && (m_can_edit || m_can_check_without_edit); }
    bool checking() const { return m_checking; }
    Status status() const { return m_checking ? Status::Checking : m_status; }
    void setStatus(Status status)
    {
        m_status = status;
        Q_EMIT stateChanged();
    }
    bool commandResponding() const
    {
        const Status current{status()};
        return current == Status::NoDevice || current == Status::DeviceNotReady
            || current == Status::MultipleDevices || current == Status::Ready;
    }
    bool deviceReady() const { return status() == Status::Ready; }

    Q_INVOKABLE void check()
    {
        if (m_checking) return;
        ++m_check_calls;
        if (m_hold_checks) {
            m_checking = true;
            Q_EMIT stateChanged();
            return;
        }
        Q_EMIT stateChanged();
        Q_EMIT checkFinished();
    }
    Q_INVOKABLE void finishCheckForTest()
    {
        m_checking = false;
        Q_EMIT stateChanged();
        Q_EMIT checkFinished();
    }
    Q_INVOKABLE void revertDraft()
    {
        ++m_revert_calls;
        setDraftPath(m_saved_path);
    }
    // A path set on the command line: not editable, still checkable.
    Q_INVOKABLE void setCommandLinePathForTest(const QString& path)
    {
        m_can_edit = false;
        m_can_check_without_edit = true;
        m_saved_path = path;
        setDraftPath(path);
        Q_EMIT stateChanged();
    }
    Q_INVOKABLE void reset()
    {
        m_draft_path.clear();
        m_saved_path.clear();
        m_can_edit = true;
        m_can_check_without_edit = false;
        m_path_pending = false;
        m_path_error.clear();
        m_checking = false;
        m_hold_checks = false;
        m_status = Status::NotSet;
        m_device_name.clear();
        m_error.clear();
        m_suggested_wallet_name = QStringLiteral("external_signer");
        m_check_calls = 0;
        m_revert_calls = 0;
        Q_EMIT draftPathChanged();
        Q_EMIT stateChanged();
    }

Q_SIGNALS:
    void draftPathChanged();
    void stateChanged();
    void checkFinished();

private:
    QString m_draft_path;
    QString m_saved_path;
    bool m_can_edit{true};
    bool m_can_check_without_edit{false};
    bool m_path_pending{false};
    QString m_path_error;
    bool m_checking{false};
    bool m_hold_checks{false};
    Status m_status{Status::NotSet};
    QString m_device_name;
    QString m_error;
    QString m_suggested_wallet_name{QStringLiteral("external_signer")};
    int m_check_calls{0};
    int m_revert_calls{0};
};

class MockOpenWalletsModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        WalletRole = Qt::UserRole + 1,
    };

    explicit MockOpenWalletsModel(QObject* parent = nullptr)
        : QAbstractListModel(parent)
    {
        QQmlEngine::setObjectOwnership(this, QQmlEngine::CppOwnership);
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_visible_wallets.size());
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || index.parent().isValid() || index.column() != 0
            || index.row() < 0 || index.row() >= static_cast<int>(m_visible_wallets.size())) {
            return {};
        }
        if (role == WalletRole) {
            return QVariant::fromValue(m_visible_wallets.at(index.row()));
        }
        return {};
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {WalletRole, QByteArrayLiteral("wallet")},
        };
    }

    void setOpenWallets(const QList<QObject*>& wallets)
    {
        for (QObject* tracked : m_tracked_wallets) {
            if (!wallets.contains(tracked)) {
                disconnect(tracked, nullptr, this, nullptr);
            }
        }
        QList<QObject*> next_tracked;
        next_tracked.reserve(wallets.size());
        for (QObject* wallet : wallets) {
            if (!wallet || next_tracked.contains(wallet)) continue;
            next_tracked.append(wallet);
            if (!m_tracked_wallets.contains(wallet)) {
                QQmlEngine::setObjectOwnership(wallet, QQmlEngine::CppOwnership);
                if (auto* mock_wallet = qobject_cast<MockWalletQmlModel*>(wallet)) {
                    connect(mock_wallet, &MockWalletQmlModel::availableChanged, this, [this]() {
                        syncVisibleWallets();
                    });
                }
                connect(wallet, &QObject::destroyed, this, [this, wallet]() {
                    m_tracked_wallets.removeAll(wallet);
                    removeVisibleWallet(wallet);
                });
            }
        }
        m_tracked_wallets = std::move(next_tracked);
        syncVisibleWallets();
    }

private:
    static bool isWalletAvailable(const QObject* wallet)
    {
        if (!wallet) return false;
        const QVariant avail = wallet->property("available");
        return !avail.isValid() || avail.toBool();
    }

    void removeVisibleWallet(QObject* wallet)
    {
        const int row = static_cast<int>(m_visible_wallets.indexOf(wallet));
        if (row < 0) return;
        beginRemoveRows(QModelIndex{}, row, row);
        m_visible_wallets.removeAt(row);
        endRemoveRows();
    }

    void syncVisibleWallets()
    {
        QList<QObject*> desired;
        desired.reserve(m_tracked_wallets.size());
        for (QObject* wallet : m_tracked_wallets) {
            if (isWalletAvailable(wallet)) {
                desired.append(wallet);
            }
        }
        for (QObject* wallet : desired) {
            if (!m_visible_wallets.contains(wallet)) {
                const int row = static_cast<int>(m_visible_wallets.size());
                beginInsertRows(QModelIndex{}, row, row);
                m_visible_wallets.append(wallet);
                endInsertRows();
            }
        }
        for (int row = static_cast<int>(m_visible_wallets.size()) - 1; row >= 0; --row) {
            if (!desired.contains(m_visible_wallets.at(row))) {
                beginRemoveRows(QModelIndex{}, row, row);
                m_visible_wallets.removeAt(row);
                endRemoveRows();
            }
        }
    }

    QList<QObject*> m_tracked_wallets;
    QList<QObject*> m_visible_wallets;
};

class MockWalletManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool initialized MEMBER m_initialized NOTIFY initializedChanged)
    Q_PROPERTY(bool isWalletLoaded MEMBER m_is_wallet_loaded NOTIFY isWalletLoadedChanged)
    Q_PROPERTY(bool noWalletsFound MEMBER m_no_wallets_found NOTIFY noWalletsFoundChanged)
    Q_PROPERTY(bool walletLoadInProgress MEMBER m_wallet_load_in_progress NOTIFY walletLoadInProgressChanged)
    Q_PROPERTY(bool walletImportInProgress MEMBER m_wallet_import_in_progress NOTIFY walletImportInProgressChanged)
    Q_PROPERTY(bool walletOperationInProgress READ walletOperationInProgress NOTIFY walletOperationInProgressChanged)
    Q_PROPERTY(bool holdImport MEMBER m_hold_import)
    Q_PROPERTY(int importWalletCalls MEMBER m_import_wallet_calls)
    Q_PROPERTY(QString importingWalletName MEMBER m_importing_wallet_name NOTIFY walletImportInProgressChanged)
    Q_PROPERTY(QString walletLoadError MEMBER m_wallet_load_error NOTIFY walletLoadErrorChanged)
    Q_PROPERTY(QString walletLoadWarnings MEMBER m_wallet_load_warnings NOTIFY walletLoadWarningsChanged)
    Q_PROPERTY(QString walletImportError MEMBER m_wallet_import_error NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorTitle READ walletImportErrorTitle NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorDescription READ walletImportErrorDescription NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorHelpText READ walletImportErrorHelpText NOTIFY walletImportErrorChanged)
    Q_PROPERTY(bool walletImportCanMigrate MEMBER m_wallet_import_can_migrate NOTIFY walletImportErrorChanged)
    Q_PROPERTY(QString walletImportErrorBackupPath MEMBER m_wallet_import_error_backup_path NOTIFY walletImportErrorChanged)
    Q_PROPERTY(int restoreAndMigrateWalletCalls MEMBER m_restore_and_migrate_wallet_calls)
    Q_PROPERTY(QString lastRestoreAndMigratePath MEMBER m_last_restore_and_migrate_path)
    Q_PROPERTY(QString lastRestoreAndMigratePassphrase MEMBER m_last_restore_and_migrate_passphrase)
    Q_PROPERTY(bool holdRestoreAndMigrate MEMBER m_hold_restore_and_migrate)
    Q_PROPERTY(QString walletCreateError MEMBER m_wallet_create_error NOTIFY walletCreateErrorChanged)
    Q_PROPERTY(bool walletMigrationInProgress MEMBER m_wallet_migration_in_progress NOTIFY walletMigrationInProgressChanged)
    Q_PROPERTY(QString walletMigrationError MEMBER m_wallet_migration_error NOTIFY walletMigrationErrorChanged)
    Q_PROPERTY(bool walletMigrationNeedsPassphrase MEMBER m_wallet_migration_needs_passphrase NOTIFY walletMigrationNeedsPassphraseChanged)
    Q_PROPERTY(QString lastImportedWalletName MEMBER m_last_imported_wallet_name NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastImportedWalletKeyScheme MEMBER m_last_imported_wallet_key_scheme NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastImportedWalletBackupPath MEMBER m_last_imported_wallet_backup_path NOTIFY lastImportedWalletInfoChanged)
    Q_PROPERTY(QString lastSelectedWalletName READ lastSelectedWalletName NOTIFY lastSelectedWalletNameChanged)
    Q_PROPERTY(QString lastClosedWalletName READ lastClosedWalletName NOTIFY lastClosedWalletNameChanged)
    Q_PROPERTY(int closeWalletCalls READ closeWalletCalls NOTIFY closeWalletCallsChanged)
    Q_PROPERTY(QObject* selectedWallet READ selectedWallet NOTIFY selectedWalletChanged)
    Q_PROPERTY(QList<QObject*> openWallets READ openWallets NOTIFY openWalletsChanged)
    Q_PROPERTY(QAbstractItemModel* openWalletsModel READ openWalletsModel CONSTANT)
    Q_PROPERTY(QObject* openedWallet MEMBER m_opened_wallet NOTIFY openWalletsChanged)
    Q_PROPERTY(QObject* lastLocationWallet MEMBER m_last_location_wallet NOTIFY openWalletLocationCallsChanged)
    Q_PROPERTY(QString walletLocationOpenError READ walletLocationOpenError NOTIFY walletLocationOpenErrorChanged)
    Q_PROPERTY(int openWalletLocationCalls READ openWalletLocationCalls NOTIFY openWalletLocationCallsChanged)
    Q_PROPERTY(int retryHistoryRecoveryCalls MEMBER m_retry_history_recovery_calls)
    Q_PROPERTY(int importProgress MEMBER m_import_progress NOTIFY importProgressChanged)
    Q_PROPERTY(qint64 importHistoryStart MEMBER m_import_history_start NOTIFY importHistoryStartChanged)
    Q_PROPERTY(int refreshImportHistoryStartCalls MEMBER m_refresh_import_history_start_calls)
    Q_PROPERTY(bool holdWatchOnlyImport MEMBER m_hold_watch_only_import)
    Q_PROPERTY(int cancelImportCalls MEMBER m_cancel_import_calls)

public:
    explicit MockWalletManager(QObject* parent = nullptr)
        : QObject(parent)
        , m_open_wallets_model(new MockOpenWalletsModel(this))
    {
        connect(this, &MockWalletManager::walletLoadInProgressChanged, this, &MockWalletManager::syncWalletOperationInProgress);
        connect(this, &MockWalletManager::walletImportInProgressChanged, this, &MockWalletManager::syncWalletOperationInProgress);
        connect(this, &MockWalletManager::walletMigrationInProgressChanged, this, &MockWalletManager::syncWalletOperationInProgress);
    }

    bool walletOperationInProgress() const
    {
        return m_wallet_load_in_progress || m_wallet_import_in_progress || m_wallet_migration_in_progress;
    }
    void syncWalletOperationInProgress()
    {
        const bool busy = walletOperationInProgress();
        if (m_wallet_operation_in_progress == busy) return;
        m_wallet_operation_in_progress = busy;
        Q_EMIT walletOperationInProgressChanged();
    }
    bool m_wallet_operation_in_progress{false};

    int m_retry_history_recovery_calls{0};
    Q_INVOKABLE void retryHistoryRecovery(QObject*) { ++m_retry_history_recovery_calls; }
    bool m_initialized{true};
    int m_import_progress{-1};
    qint64 m_import_history_start{-1};
    int m_refresh_import_history_start_calls{0};
    Q_INVOKABLE void refreshImportHistoryStart() { ++m_refresh_import_history_start_calls; }
    bool m_hold_watch_only_import{false};
    int m_cancel_import_calls{0};
    bool m_is_wallet_loaded{true};
    bool m_no_wallets_found{false};
    bool m_wallet_load_in_progress{false};
    bool m_wallet_import_in_progress{false};
    bool m_hold_import{false};
    int m_import_wallet_calls{0};
    QString m_importing_wallet_name;
    QString m_wallet_load_error;
    QString m_last_watch_only_import;
    double m_last_watch_only_birth_time{-1};
    QString m_last_watch_only_address_type;
    QString m_wallet_import_error;
    bool m_wallet_import_can_migrate{false};
    QString m_wallet_import_error_backup_path;
    int m_restore_and_migrate_wallet_calls{0};
    QString m_last_restore_and_migrate_path;
    QString m_last_restore_and_migrate_passphrase;
    bool m_hold_restore_and_migrate{false};
    QString m_wallet_load_warnings;
    QString m_wallet_create_error;
    bool m_wallet_migration_in_progress{false};
    QString m_wallet_migration_error;
    bool m_wallet_migration_needs_passphrase{false};
    QString m_last_imported_wallet_name;
    QString m_last_imported_wallet_key_scheme;
    QString m_last_imported_wallet_backup_path;
    QObject* m_selected_wallet{nullptr};
    QList<QObject*> m_open_wallets;
    MockOpenWalletsModel* m_open_wallets_model{nullptr};
    // The wallet reported by create, import and load success; the selected
    // wallet unless a test sets another.
    QObject* m_opened_wallet{nullptr};
    QObject* m_last_location_wallet{nullptr};
    QObject* reportedWallet() const { return m_opened_wallet ? m_opened_wallet : m_selected_wallet; }
    QString m_last_selected_wallet_name;
    QString m_last_closed_wallet_name;
    int m_close_wallet_calls{0};
    QString m_wallet_location_open_error;
    bool m_open_wallet_location_result{true};
    QString m_open_wallet_location_error;
    int m_open_wallet_location_calls{0};

    QObject* selectedWallet() const { return m_selected_wallet; }
    QList<QObject*> openWallets() const { return m_open_wallets; }
    QAbstractItemModel* openWalletsModel() const { return m_open_wallets_model; }
    QString lastSelectedWalletName() const { return m_last_selected_wallet_name; }
    QString lastClosedWalletName() const { return m_last_closed_wallet_name; }
    int closeWalletCalls() const { return m_close_wallet_calls; }
    QString walletLocationOpenError() const { return m_wallet_location_open_error; }
    int openWalletLocationCalls() const { return m_open_wallet_location_calls; }
    QString walletImportErrorTitle() const { return m_wallet_import_error.isEmpty() ? QString{} : QStringLiteral("Failed to load wallet"); }
    QString walletImportErrorDescription() const { return m_wallet_import_error; }
    QString walletImportErrorHelpText() const { return QString{}; }
    Q_INVOKABLE QString normalizeWalletPath(const QString& path) const { return FilePaths::LocalFilePath(path); }
    Q_INVOKABLE bool walletPathExists(const QString&) const { return false; }
    Q_INVOKABLE QString walletNameAvailabilityError(const QString&) const { return QString{}; }
    Q_INVOKABLE void clearWalletLoadStatus()
    {
        m_wallet_load_error.clear();
        m_wallet_load_warnings.clear();
        Q_EMIT walletLoadErrorChanged();
        Q_EMIT walletLoadWarningsChanged();
    }
    Q_INVOKABLE void clearWalletCreateStatus()
    {
        m_wallet_create_error.clear();
        Q_EMIT walletCreateErrorChanged();
    }
    Q_INVOKABLE void clearWalletMigrationStatus()
    {
        m_wallet_migration_error.clear();
        m_wallet_migration_needs_passphrase = false;
        Q_EMIT walletMigrationErrorChanged();
        Q_EMIT walletMigrationNeedsPassphraseChanged();
    }
    Q_INVOKABLE bool createWatchOnlyWallet(const QString& /*name*/, const QString& import_text, double birth_time = -1,
                                           const QString& address_type = {})
    {
        if (walletOperationInProgress()) return false;
        clearWalletLoadStatus();
        m_last_watch_only_import = import_text;
        m_last_watch_only_birth_time = birth_time;
        m_last_watch_only_address_type = address_type;
        if (m_hold_watch_only_import) {
            m_wallet_load_in_progress = true;
            Q_EMIT walletLoadInProgressChanged();
            return true;
        }
        Q_EMIT walletCreateSucceeded(reportedWallet());
        return true;
    }
    Q_INVOKABLE void cancelViewOnlyImport()
    {
        ++m_cancel_import_calls;
        m_wallet_load_in_progress = false;
        m_wallet_load_error = QStringLiteral("The import was cancelled, and its wallet was deleted.");
        Q_EMIT walletLoadInProgressChanged();
        Q_EMIT walletLoadErrorChanged();
        Q_EMIT walletLoadFailed(m_wallet_load_error);
    }
    Q_INVOKABLE QString lastWatchOnlyImport() const { return m_last_watch_only_import; }
    Q_INVOKABLE double lastWatchOnlyBirthTime() const { return m_last_watch_only_birth_time; }
    Q_INVOKABLE QString lastWatchOnlyAddressType() const { return m_last_watch_only_address_type; }
    Q_INVOKABLE bool createSingleSigWallet(const QString&, const QString&)
    {
        if (walletOperationInProgress()) return false;
        clearWalletCreateStatus();
        clearWalletLoadStatus();
        Q_EMIT walletCreateSucceeded(reportedWallet());
        return true;
    }
    Q_INVOKABLE bool createExternalSignerWallet(const QString&)
    {
        clearWalletLoadStatus();
        Q_EMIT walletLoadSucceeded(reportedWallet());
        return true;
    }
    Q_INVOKABLE bool importWallet(const QString&)
    {
        if (walletOperationInProgress()) return false;
        clearWalletLoadStatus();
        ++m_import_wallet_calls;
        if (m_hold_import) {
            m_wallet_import_in_progress = true;
            Q_EMIT walletImportInProgressChanged();
            return true;
        }
        Q_EMIT walletImportSucceeded(reportedWallet());
        return true;
    }
    Q_INVOKABLE bool migrateWallet(const QString&, const QString& = QString())
    {
        if (walletOperationInProgress()) return false;
        clearWalletMigrationStatus();
        Q_EMIT walletMigrationSucceeded();
        return true;
    }
    Q_INVOKABLE bool restoreAndMigrateWallet(const QString& path = QString(), const QString& passphrase = QString())
    {
        if (walletOperationInProgress()) return false;
        clearWalletMigrationStatus();
        ++m_restore_and_migrate_wallet_calls;
        m_last_restore_and_migrate_path = path.isEmpty() ? m_wallet_import_error_backup_path : path;
        m_last_restore_and_migrate_passphrase = passphrase;
        if (m_hold_restore_and_migrate) {
            m_wallet_migration_in_progress = true;
            Q_EMIT walletMigrationInProgressChanged();
            return true;
        }
        Q_EMIT walletImportSucceeded(reportedWallet());
        return true;
    }
    Q_INVOKABLE void setOpenWallets(const QList<QObject*>& wallets)
    {
        if (m_open_wallets == wallets) return;
        m_open_wallets = wallets;
        m_open_wallets_model->setOpenWallets(wallets);
        Q_EMIT openWalletsChanged();
    }
    Q_INVOKABLE bool isWalletOpen(const QString& name) const
    {
        return std::any_of(m_open_wallets.begin(), m_open_wallets.end(), [&](const QObject* wallet) {
            return wallet && wallet->property("name").toString() == name;
        });
    }
    Q_INVOKABLE void setSelectedWalletObject(QObject* wallet)
    {
        if (m_selected_wallet == wallet) return;
        m_selected_wallet = wallet;
        Q_EMIT selectedWalletChanged();
    }
    Q_INVOKABLE void setSelectedWallet(const QString& name, const QString& format = QString())
    {
        Q_UNUSED(format);
        if (m_last_selected_wallet_name == name) return;
        m_last_selected_wallet_name = name;
        Q_EMIT lastSelectedWalletNameChanged();
        Q_EMIT selectedWalletChanged();
    }
    Q_INVOKABLE void closeWallet(const QString& name)
    {
        m_last_closed_wallet_name = name;
        ++m_close_wallet_calls;
        Q_EMIT lastClosedWalletNameChanged();
        Q_EMIT closeWalletCallsChanged();
    }
    Q_INVOKABLE void setInitialized(bool initialized)
    {
        if (m_initialized == initialized) return;
        m_initialized = initialized;
        Q_EMIT initializedChanged();
    }
    Q_INVOKABLE void setWalletLoaded(bool loaded)
    {
        if (m_is_wallet_loaded == loaded) return;
        m_is_wallet_loaded = loaded;
        Q_EMIT isWalletLoadedChanged();
    }
    Q_INVOKABLE void setNoWalletsFound(bool no_wallets_found)
    {
        if (m_no_wallets_found == no_wallets_found) return;
        m_no_wallets_found = no_wallets_found;
        Q_EMIT noWalletsFoundChanged();
    }
    Q_INVOKABLE void reset()
    {
        setOpenWallets({});
        m_opened_wallet = nullptr;
        m_last_location_wallet = nullptr;
        m_last_selected_wallet_name.clear();
        m_last_closed_wallet_name.clear();
        m_close_wallet_calls = 0;
        m_open_wallet_location_calls = 0;
        m_open_wallet_location_result = true;
        m_open_wallet_location_error.clear();
        clearWalletLocationOpenError();
        clearWalletLoadStatus();
        m_wallet_load_in_progress = false;
        Q_EMIT walletLoadInProgressChanged();
        m_wallet_import_error.clear();
        m_wallet_import_can_migrate = false;
        m_wallet_import_error_backup_path.clear();
        Q_EMIT walletImportErrorChanged();
        m_restore_and_migrate_wallet_calls = 0;
        m_last_restore_and_migrate_path.clear();
        m_last_restore_and_migrate_passphrase.clear();
        m_hold_restore_and_migrate = false;
        clearWalletCreateStatus();
        clearWalletMigrationStatus();
        m_wallet_migration_in_progress = false;
        Q_EMIT walletMigrationInProgressChanged();
        m_wallet_import_in_progress = false;
        m_hold_import = false;
        m_import_wallet_calls = 0;
        m_importing_wallet_name.clear();
        Q_EMIT walletImportInProgressChanged();
        m_last_imported_wallet_name.clear();
        m_last_imported_wallet_key_scheme.clear();
        m_last_imported_wallet_backup_path.clear();
        m_retry_history_recovery_calls = 0;
        m_import_progress = -1;
        m_import_history_start = -1;
        m_refresh_import_history_start_calls = 0;
        m_hold_watch_only_import = false;
        m_cancel_import_calls = 0;
        m_last_watch_only_import.clear();
        m_last_watch_only_birth_time = -1;
        m_last_watch_only_address_type.clear();
        Q_EMIT importHistoryStartChanged();
        Q_EMIT importProgressChanged();
        Q_EMIT lastSelectedWalletNameChanged();
        Q_EMIT lastClosedWalletNameChanged();
        Q_EMIT closeWalletCallsChanged();
        Q_EMIT openWalletLocationCallsChanged();
        Q_EMIT lastImportedWalletInfoChanged();
    }
    Q_INVOKABLE QVariantMap describeViewOnlyImport(const QString& import_text, const QString& address_type = {}) const
    {
        const QString text{import_text.trimmed()};
        QVariantMap result;
        if (text.isEmpty()) {
            result.insert(QStringLiteral("status"), QStringLiteral("empty"));
            return result;
        }
        const bool key{text.length() >= 100 && (text.startsWith(QStringLiteral("xpub")) || text.startsWith(QStringLiteral("tpub")))};
        const bool json{text.startsWith(QLatin1Char('[')) || text.startsWith(QLatin1Char('{'))};
        if (!key && !json && !text.contains(QLatin1Char('('))) {
            result.insert(QStringLiteral("status"), QStringLiteral("invalid"));
            result.insert(QStringLiteral("error"), QStringLiteral("Enter descriptors, or an extended public key (xpub)."));
            return result;
        }
        result.insert(QStringLiteral("status"), QStringLiteral("valid"));
        result.insert(QStringLiteral("kind"), key ? QStringLiteral("extendedKey") : json ? QStringLiteral("descriptorJson") : QStringLiteral("descriptors"));
        result.insert(QStringLiteral("descriptorCount"), json ? 4 : 2);
        result.insert(QStringLiteral("addressTypes"), json ? QStringList{QStringLiteral("Bech32 (SegWit)"), QStringLiteral("Bech32m (Taproot)")}
                                                           : QStringList{QStringLiteral("Bech32 (SegWit)")});
        result.insert(QStringLiteral("needsBirthDate"), !json);
        result.insert(QStringLiteral("createdTime"), json ? 1700000000LL : -1LL);
        result.insert(QStringLiteral("needsAddressType"), key);
        result.insert(QStringLiteral("importId"), text);
        if (json) {
            const QVariantMap segwit{{QStringLiteral("addressType"), QStringLiteral("Bech32 (SegWit)")}, {QStringLiteral("key"), QStringLiteral("[d34db33f/84h/0h/0h]")}, {QStringLiteral("receive"), true},
                                     {QStringLiteral("change"), true}, {QStringLiteral("active"), true}, {QStringLiteral("ranged"), true}, {QStringLiteral("createdTime"), 1700000000LL}};
            const QVariantMap taproot{{QStringLiteral("addressType"), QStringLiteral("Bech32m (Taproot)")}, {QStringLiteral("key"), QStringLiteral("[d34db33f/86h/0h/0h]")}, {QStringLiteral("receive"), true},
                                      {QStringLiteral("change"), false}, {QStringLiteral("active"), false}, {QStringLiteral("ranged"), true}, {QStringLiteral("createdTime"), 1800000000LL}};
            result.insert(QStringLiteral("rows"), QVariantList{segwit, taproot});
        }
        if (key) {
            const QVariantMap taproot{{QStringLiteral("id"), QStringLiteral("bech32m")}, {QStringLiteral("label"), QStringLiteral("Bech32m (Taproot)")}};
            const QVariantMap segwit{{QStringLiteral("id"), QStringLiteral("bech32")}, {QStringLiteral("label"), QStringLiteral("Bech32 (SegWit)")}};
            result.insert(QStringLiteral("addressTypeOptions"), QVariantList{segwit, taproot});
            result.insert(QStringLiteral("addressTypes"), address_type == QStringLiteral("bech32m") ? QStringList{QStringLiteral("Bech32m (Taproot)")}
                                          : address_type == QStringLiteral("bech32") ? QStringList{QStringLiteral("Bech32 (SegWit)")} : QStringList{});
        }
        return result;
    }
    Q_INVOKABLE void setOpenWalletLocationResult(const bool result, const QString& error = QString())
    {
        m_open_wallet_location_result = result;
        m_open_wallet_location_error = error;
    }
    Q_INVOKABLE bool openWalletLocation(QObject* wallet)
    {
        m_last_location_wallet = wallet;
        ++m_open_wallet_location_calls;
        Q_EMIT openWalletLocationCallsChanged();
        if (m_open_wallet_location_result) {
            clearWalletLocationOpenError();
            return true;
        }
        m_wallet_location_open_error = m_open_wallet_location_error.isEmpty()
            ? QStringLiteral("Could not open wallet file location.")
            : m_open_wallet_location_error;
        Q_EMIT walletLocationOpenErrorChanged();
        return false;
    }
    Q_INVOKABLE void clearWalletLocationOpenError()
    {
        if (m_wallet_location_open_error.isEmpty()) return;
        m_wallet_location_open_error.clear();
        Q_EMIT walletLocationOpenErrorChanged();
    }

Q_SIGNALS:
    void initializedChanged();
    void isWalletLoadedChanged();
    void noWalletsFoundChanged();
    void walletLoadInProgressChanged();
    void walletImportInProgressChanged();
    void walletOperationInProgressChanged();
    void walletLoadErrorChanged();
    void walletLoadWarningsChanged();
    void walletCreateErrorChanged();
    void walletCreateFailed(const QString& error);
    void walletLoadFailed(const QString& error);
    void walletMigrationInProgressChanged();
    void walletMigrationErrorChanged();
    void walletMigrationNeedsPassphraseChanged();
    void lastImportedWalletInfoChanged();
    void lastSelectedWalletNameChanged();
    void lastClosedWalletNameChanged();
    void closeWalletCallsChanged();
    void selectedWalletChanged();
    void openWalletsChanged();
    void walletCreateSucceeded(QObject* wallet);
    void walletLoadSucceeded(QObject* wallet);
    void walletImportSucceeded(QObject* wallet);
    void walletImportFailed();
    void walletImportErrorChanged();
    void walletMigrationSucceeded();
    void walletLoadStateChanged(const QString& name, int state, const QString& error);
    void walletMigrationRequired(const QString& wallet_name);
    void walletMigrationPassphraseRequired(const QString& wallet_name);
    void walletMigrationFailed();
    void walletImportMigrationPassphraseRequired(const QString& path);
    void walletImportMigrationFailed();
    void walletLocationOpenErrorChanged();
    void openWalletLocationCallsChanged();
    void importProgressChanged();
    void importHistoryStartChanged();
};

class MockCoreSettingsModel;

class MockCoreSettingEntryModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString key READ key CONSTANT)
    Q_PROPERTY(QVariant value READ value WRITE setValue NOTIFY valueChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QString address READ address WRITE setAddress NOTIFY addressChanged)
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool canEdit READ canEdit NOTIFY statusChanged)
    Q_PROPERTY(QString infoText READ infoText NOTIFY statusChanged)
    Q_PROPERTY(bool createsGuiOverride READ createsGuiOverride NOTIFY statusChanged)

public:
    MockCoreSettingEntryModel(QString key, MockCoreSettingsModel& model, QObject* parent = nullptr);

    QString key() const { return m_key; }
    QVariant value() const;
    void setValue(const QVariant& value);
    bool enabled() const;
    void setEnabled(bool enabled);
    QString address() const;
    void setAddress(const QString& address);
    QVariantMap status() const;
    bool canEdit() const;
    QString infoText() const;
    bool createsGuiOverride() const;

    Q_INVOKABLE QString validate(const QString& value) const;
    Q_INVOKABLE bool commitAddress(const QString& address);
    Q_INVOKABLE QString defaultAddress() const;

Q_SIGNALS:
    void valueChanged();
    void enabledChanged();
    void addressChanged();
    void statusChanged();

private:
    QString m_key;
    MockCoreSettingsModel& m_model;
};

class MockCoreSettingsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap statuses READ statuses NOTIFY statusesChanged)

public:
    explicit MockCoreSettingsModel(QObject* parent = nullptr) : QObject{parent} {}

    Q_INVOKABLE MockCoreSettingEntryModel* entry(const QString& key)
    {
        if (MockCoreSettingEntryModel* existing = m_entries.value(key)) return existing;
        auto* entry = new MockCoreSettingEntryModel{key, *this, this};
        m_entries.insert(key, entry);
        return entry;
    }

    bool listen() const { return m_listen; }
    bool natpmp() const { return m_natpmp; }
    bool server() const { return m_server; }
    bool prune() const { return m_prune; }
    int pruneSizeGB() const { return m_prune_size_gb; }
    bool proxyEnabled() const { return m_proxy_enabled; }
    bool torEnabled() const { return m_tor_enabled; }
    QString proxyAddress() const { return m_proxy_address; }
    QString torAddress() const { return m_tor_address; }
    QVariantMap statuses() const { return m_statuses; }
    QVariantMap status(const QString& key) const { return m_statuses.value(key).toMap(); }
    bool canEdit(const QString& key) const { return status(key).value(QStringLiteral("canEdit"), true).toBool(); }
    QString defaultAddress() const { return QStringLiteral("127.0.0.1:9050"); }
    QString validateAddress(const QString& value) const { return value.length() > 0 ? QString{} : QStringLiteral("Proxy location is required."); }

    void setStatuses(const QVariantMap& statuses)
    {
        m_statuses = statuses;
        Q_EMIT statusesChanged();
        for (MockCoreSettingEntryModel* entry : std::as_const(m_entries)) {
            Q_EMIT entry->statusChanged();
        }
    }

    void setListen(bool value) { setBool(QStringLiteral("listen"), m_listen, value); }
    void setNatpmp(bool value) { setBool(QStringLiteral("natpmp"), m_natpmp, value); }
    void setServer(bool value) { setBool(QStringLiteral("server"), m_server, value); }
    void setPrune(bool value) { setBool(QStringLiteral("prune"), m_prune, value); }
    void setPruneSizeGB(int value)
    {
        if (!canEdit(QStringLiteral("prune")) || value == m_prune_size_gb || value < 1) return;
        m_prune_size_gb = value;
        Q_EMIT entry(QStringLiteral("prune"))->valueChanged();
        Q_EMIT changed();
    }
    void setProxyEnabled(bool value) { setBool(QStringLiteral("proxy"), m_proxy_enabled, value); }
    void setTorEnabled(bool value) { setBool(QStringLiteral("onion"), m_tor_enabled, value); }
    bool setProxyAddress(const QString& value) { return setAddress(QStringLiteral("proxy"), m_proxy_address, value); }
    bool setTorAddress(const QString& value) { return setAddress(QStringLiteral("onion"), m_tor_address, value); }

Q_SIGNALS:
    void changed();
    void statusesChanged();

private:
    friend class MockCoreSettingEntryModel;

    void setBool(const QString& key, bool& field, bool value)
    {
        if (!canEdit(key) || value == field) return;
        field = value;
        auto* entry_model = entry(key);
        Q_EMIT entry_model->valueChanged();
        Q_EMIT entry_model->enabledChanged();
        Q_EMIT changed();
    }

    bool setAddress(const QString& key, QString& field, const QString& value)
    {
        if (!canEdit(key) || !validateAddress(value).isEmpty()) return false;
        if (value == field) return true;
        field = value;
        auto* entry_model = entry(key);
        Q_EMIT entry_model->addressChanged();
        Q_EMIT entry_model->valueChanged();
        Q_EMIT changed();
        return true;
    }

    bool m_listen{true};
    bool m_natpmp{false};
    bool m_server{false};
    bool m_prune{true};
    int m_prune_size_gb{2};
    bool m_proxy_enabled{false};
    bool m_tor_enabled{false};
    QString m_proxy_address{QStringLiteral("127.0.0.1:9050")};
    QString m_tor_address{QStringLiteral("127.0.0.1:9050")};
    QVariantMap m_statuses;
    QHash<QString, MockCoreSettingEntryModel*> m_entries;
};

MockCoreSettingEntryModel::MockCoreSettingEntryModel(QString key, MockCoreSettingsModel& model, QObject* parent)
    : QObject{parent}
    , m_key{std::move(key)}
    , m_model{model}
{
}

QVariant MockCoreSettingEntryModel::value() const
{
    if (m_key == QStringLiteral("listen")) return m_model.listen();
    if (m_key == QStringLiteral("natpmp")) return m_model.natpmp();
    if (m_key == QStringLiteral("server")) return m_model.server();
    if (m_key == QStringLiteral("prune")) return m_model.pruneSizeGB();
    if (m_key == QStringLiteral("proxy")) return m_model.proxyAddress();
    if (m_key == QStringLiteral("onion")) return m_model.torAddress();
    return {};
}

void MockCoreSettingEntryModel::setValue(const QVariant& value)
{
    if (m_key == QStringLiteral("listen")) {
        m_model.setListen(value.toBool());
    } else if (m_key == QStringLiteral("natpmp")) {
        m_model.setNatpmp(value.toBool());
    } else if (m_key == QStringLiteral("server")) {
        m_model.setServer(value.toBool());
    } else if (m_key == QStringLiteral("prune")) {
        m_model.setPruneSizeGB(value.toInt());
    } else if (m_key == QStringLiteral("proxy")) {
        m_model.setProxyAddress(value.toString());
    } else if (m_key == QStringLiteral("onion")) {
        m_model.setTorAddress(value.toString());
    }
}

bool MockCoreSettingEntryModel::enabled() const
{
    if (m_key == QStringLiteral("listen")) return m_model.listen();
    if (m_key == QStringLiteral("natpmp")) return m_model.natpmp();
    if (m_key == QStringLiteral("server")) return m_model.server();
    if (m_key == QStringLiteral("prune")) return m_model.prune();
    if (m_key == QStringLiteral("proxy")) return m_model.proxyEnabled();
    if (m_key == QStringLiteral("onion")) return m_model.torEnabled();
    return false;
}

void MockCoreSettingEntryModel::setEnabled(bool enabled)
{
    if (m_key == QStringLiteral("listen")) {
        m_model.setListen(enabled);
    } else if (m_key == QStringLiteral("natpmp")) {
        m_model.setNatpmp(enabled);
    } else if (m_key == QStringLiteral("server")) {
        m_model.setServer(enabled);
    } else if (m_key == QStringLiteral("prune")) {
        m_model.setPrune(enabled);
    } else if (m_key == QStringLiteral("proxy")) {
        m_model.setProxyEnabled(enabled);
    } else if (m_key == QStringLiteral("onion")) {
        m_model.setTorEnabled(enabled);
    }
}

QString MockCoreSettingEntryModel::address() const
{
    if (m_key == QStringLiteral("proxy")) return m_model.proxyAddress();
    if (m_key == QStringLiteral("onion")) return m_model.torAddress();
    return {};
}

void MockCoreSettingEntryModel::setAddress(const QString& address)
{
    commitAddress(address);
}

QVariantMap MockCoreSettingEntryModel::status() const
{
    return m_model.status(m_key);
}

bool MockCoreSettingEntryModel::canEdit() const
{
    return status().value(QStringLiteral("canEdit"), true).toBool();
}

QString MockCoreSettingEntryModel::infoText() const
{
    return status().value(QStringLiteral("infoText")).toString();
}

bool MockCoreSettingEntryModel::createsGuiOverride() const
{
    return status().value(QStringLiteral("createsGuiOverride")).toBool();
}

QString MockCoreSettingEntryModel::validate(const QString& value) const
{
    return m_model.validateAddress(value);
}

bool MockCoreSettingEntryModel::commitAddress(const QString& address)
{
    if (m_key == QStringLiteral("proxy")) return m_model.setProxyAddress(address);
    if (m_key == QStringLiteral("onion")) return m_model.setTorAddress(address);
    return false;
}

QString MockCoreSettingEntryModel::defaultAddress() const
{
    return m_model.defaultAddress();
}

class MockOptionsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool settingsReady MEMBER m_settings_ready NOTIFY settingsReadyChanged)
    Q_PROPERTY(bool settingsPending MEMBER m_settings_pending NOTIFY settingsPendingChanged)
    Q_PROPERTY(bool proxySavePending MEMBER m_proxy_save_pending NOTIFY proxySavePendingChanged)
    Q_PROPERTY(bool deferProxyDraftSave MEMBER m_defer_proxy_draft_save)
    Q_PROPERTY(QString settingsError MEMBER m_settings_error NOTIFY settingsErrorChanged)
    Q_PROPERTY(bool validationPending MEMBER m_validation_pending NOTIFY validationPendingChanged)
    Q_PROPERTY(bool signerPathValidationPending MEMBER m_signer_path_validation_pending NOTIFY signerPathValidationChanged)
    Q_PROPERTY(QString signerPathError MEMBER m_signer_path_error NOTIFY signerPathValidationChanged)
    Q_PROPERTY(bool listen READ listen WRITE setListen NOTIFY listenChanged)
    Q_PROPERTY(bool natpmp READ natpmp WRITE setNatpmp NOTIFY natpmpChanged)
    Q_PROPERTY(bool server READ server WRITE setServer NOTIFY serverChanged)
    Q_PROPERTY(int dbcacheSizeMiB MEMBER m_dbcache_size_mib NOTIFY dbcacheSizeMiBChanged)
    Q_PROPERTY(int minDbcacheSizeMiB MEMBER m_min_dbcache_size_mib CONSTANT)
    Q_PROPERTY(int maxDbcacheSizeMiB MEMBER m_max_dbcache_size_mib CONSTANT)
    Q_PROPERTY(int scriptThreads MEMBER m_script_threads NOTIFY scriptThreadsChanged)
    Q_PROPERTY(int minScriptThreads MEMBER m_min_script_threads CONSTANT)
    Q_PROPERTY(int maxScriptThreads MEMBER m_max_script_threads CONSTANT)
    Q_PROPERTY(int maxMempoolSizeMB READ maxMempoolSizeMB WRITE setMaxMempoolSizeMB NOTIFY maxMempoolSizeMBChanged)
    Q_PROPERTY(int maxMaxMempoolSizeMB MEMBER m_max_max_mempool_size_mb CONSTANT)
    Q_PROPERTY(int minMaxMempoolSizeMB MEMBER m_min_max_mempool_size_mb CONSTANT)
    Q_PROPERTY(bool prune READ prune WRITE setPrune NOTIFY pruneChanged)
    Q_PROPERTY(int pruneSizeGB READ pruneSizeGB WRITE setPruneSizeGB NOTIFY pruneSizeGBChanged)
    Q_PROPERTY(QString dataDir MEMBER m_data_dir NOTIFY dataDirChanged)
    Q_PROPERTY(QString customDataDir READ getCustomDataDirString NOTIFY customDataDirStringChanged)
    Q_PROPERTY(QString getDefaultDataDirString READ getDefaultDataDirString CONSTANT)
    Q_PROPERTY(int displayUnit READ displayUnit WRITE setDisplayUnit NOTIFY displayUnitChanged)
    Q_PROPERTY(QString displayUnitLabel READ displayUnitLabel NOTIFY displayUnitChanged)
    Q_PROPERTY(QString languageSummary READ languageSummary NOTIFY languageChanged)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QStringList availableLanguages READ availableLanguages CONSTANT)
    Q_PROPERTY(bool connectionSettingsDirty MEMBER m_connection_settings_dirty NOTIFY connectionSettingsDirtyChanged)
    Q_PROPERTY(bool storageSettingsDirty MEMBER m_storage_settings_dirty NOTIFY storageSettingsDirtyChanged)
    Q_PROPERTY(bool developerSettingsDirty MEMBER m_developer_settings_dirty NOTIFY developerSettingsDirtyChanged)
    Q_PROPERTY(bool mempoolSettingsDirty MEMBER m_mempool_settings_dirty NOTIFY mempoolSettingsDirtyChanged)
    Q_PROPERTY(bool proxySettingsDirty MEMBER m_proxy_settings_dirty NOTIFY proxySettingsDirtyChanged)
    Q_PROPERTY(bool walletSettingsDirty MEMBER m_wallet_settings_dirty NOTIFY walletSettingsDirtyChanged)
    Q_PROPERTY(bool restartRequired MEMBER m_restart_required NOTIFY restartRequiredChanged)
    Q_PROPERTY(MockCoreSettingsModel* coreSettings READ coreSettings CONSTANT)
    Q_PROPERTY(QVariantMap coreSettingStatuses READ coreSettingStatuses NOTIFY coreSettingStatusesChanged)
    Q_PROPERTY(QString previewError MEMBER m_preview_error NOTIFY previewErrorChanged)
    Q_PROPERTY(QString submissionError MEMBER m_submission_error NOTIFY submissionChanged)
    Q_PROPERTY(bool submissionPending MEMBER m_submission_pending NOTIFY submissionChanged)
    Q_PROPERTY(bool canFinish READ canFinish NOTIFY canFinishChanged)
    Q_PROPERTY(int assumedBlockchainSize MEMBER m_assumed_blockchain_size NOTIFY assumedSizesChanged)
    Q_PROPERTY(int assumedChainstateSize MEMBER m_assumed_chainstate_size NOTIFY assumedSizesChanged)
    Q_PROPERTY(bool existingProfile READ existingProfile WRITE setExistingProfile NOTIFY storageStatusChanged)
    Q_PROPERTY(qint64 currentPruneTargetMiB MEMBER m_current_prune_target_mib NOTIFY storageStatusChanged)
    Q_PROPERTY(bool keepingCurrentStorage MEMBER m_keeping_current_storage NOTIFY storageStatusChanged)
    Q_PROPERTY(bool storageCheckPending MEMBER m_storage_check_pending NOTIFY storageStatusChanged)
    Q_PROPERTY(QString storageStatus READ storageStatus NOTIFY storageStatusChanged)
    Q_PROPERTY(int storageAvailableGB MEMBER m_storage_available_gb NOTIFY storageStatusChanged)
    Q_PROPERTY(QString storageAvailableText READ storageAvailableText NOTIFY storageStatusChanged)
    Q_PROPERTY(QString storagePathMessage MEMBER m_storage_path_message NOTIFY storageStatusChanged)
    Q_PROPERTY(QString storageWarningText MEMBER m_storage_warning_text NOTIFY storageStatusChanged)
    Q_PROPERTY(QString storageErrorText MEMBER m_storage_error_text NOTIFY storageStatusChanged)
    Q_PROPERTY(int storageMinimumRequiredGB READ storageMinimumRequiredGB NOTIFY storageStatusChanged)
    Q_PROPERTY(int fullStorageRequiredGB READ fullStorageRequiredGB NOTIFY storageStatusChanged)
    Q_PROPERTY(int prunedStorageRequiredGB READ prunedStorageRequiredGB NOTIFY storageStatusChanged)
    Q_PROPERTY(int selectedStorageRequiredGB READ selectedStorageRequiredGB NOTIFY storageStatusChanged)
    Q_PROPERTY(bool storageEnoughForSelected READ storageEnoughForSelected NOTIFY storageStatusChanged)
    Q_PROPERTY(bool storageEnoughForFull READ storageEnoughForFull NOTIFY storageStatusChanged)
    Q_PROPERTY(QString thirdPartyTransactionUrls MEMBER m_third_party_transaction_urls NOTIFY thirdPartyTransactionUrlsChanged)
    Q_PROPERTY(QString moneyFontChoice MEMBER m_money_font_choice NOTIFY moneyFontChoiceChanged)
    Q_PROPERTY(bool hideAmounts MEMBER m_hide_amounts NOTIFY hideAmountsChanged)
    Q_PROPERTY(bool amountsHidden READ amountsHidden NOTIFY amountsHiddenChanged)
    Q_PROPERTY(QString externalSignerPath MEMBER m_external_signer_path NOTIFY externalSignerPathChanged)
    Q_PROPERTY(QFont moneyFont READ moneyFont NOTIFY moneyFontChanged)

public:
    bool m_settings_ready{true};
    bool m_settings_pending{false};
    bool m_validation_pending{false};
    QString m_settings_error;
    bool m_signer_path_validation_pending{false};
    QString m_signer_path_error;
    Q_PROPERTY(bool holdSignerPathValidationForTest MEMBER m_hold_signer_validation)
    bool m_hold_signer_validation{false};
    Q_INVOKABLE void requestExternalSignerPathValidation(const QString&)
    {
        m_signer_path_validation_pending = m_hold_signer_validation;
        m_signer_path_error.clear();
        Q_EMIT signerPathValidationChanged();
    }
    Q_INVOKABLE void finishSignerPathValidationForTest(const QString& error)
    {
        m_signer_path_validation_pending = false;
        m_signer_path_error = error;
        Q_EMIT signerPathValidationChanged();
    }
    bool m_listen{true};
    bool m_natpmp{false};
    bool m_server{false};
    int m_dbcache_size_mib{450};
    int m_min_dbcache_size_mib{4};
    int m_max_dbcache_size_mib{std::numeric_limits<int>::max()};
    int m_script_threads{0};
    int m_min_script_threads{-8};
    int m_max_script_threads{15};
    int m_max_mempool_size_mb{300};
    int m_max_max_mempool_size_mb{99999};
    int m_min_max_mempool_size_mb{1};
    bool m_prune{true};
    int m_prune_size_gb{2};
    QString m_data_dir{QStringLiteral("/tmp/bitcoin-default")};
    QString m_custom_data_dir{QStringLiteral("/tmp/bitcoin-custom")};
    bool m_connection_settings_dirty{false};
    bool m_storage_settings_dirty{false};
    bool m_developer_settings_dirty{false};
    bool m_mempool_settings_dirty{false};
    bool m_proxy_settings_dirty{false};
    bool m_wallet_settings_dirty{false};
    bool m_restart_required{false};
    QString m_preview_error;
    QString m_submission_error;
    bool m_submission_pending{false};
    int m_assumed_blockchain_size{610};
    int m_assumed_chainstate_size{12};
    bool m_existing_profile{false};
    qint64 m_current_prune_target_mib{0};
    int m_current_prune_size_gb{2};
    bool m_keeping_current_storage{false};
    bool m_storage_check_pending{false};
    int m_storage_available_gb{123};
    QString m_storage_path_message{QStringLiteral("Directory already exists.")};
    QString m_storage_warning_text;
    QString m_storage_error_text;
    QString m_third_party_transaction_urls;
    QString m_money_font_choice{QStringLiteral("embedded")};
    bool m_hide_amounts{false};
    QString m_external_signer_path;
    QVariantMap m_core_setting_status_overrides;
    MockCoreSettingsModel m_core_settings;

    MockOptionsModel()
    {
        QQmlEngine::setObjectOwnership(&m_core_settings, QQmlEngine::CppOwnership);
        connect(&m_core_settings, &MockCoreSettingsModel::changed, this, &MockOptionsModel::syncCoreSettingsFromDocument);
        connect(this, &MockOptionsModel::settingsReadyChanged, this, &MockOptionsModel::amountsHiddenChanged);
        connect(this, &MockOptionsModel::hideAmountsChanged, this, &MockOptionsModel::amountsHiddenChanged);
        m_core_settings.setListen(m_listen);
        m_core_settings.setNatpmp(m_natpmp);
        m_core_settings.setServer(m_server);
        m_core_settings.setPrune(m_prune);
        m_core_settings.setPruneSizeGB(m_prune_size_gb);
        m_core_settings.setStatuses(coreSettingStatuses());
    }

    bool amountsHidden() const { return !m_settings_ready || m_hide_amounts; }
    bool listen() const { return m_core_settings.listen(); }
    void setListen(bool value) { m_core_settings.setListen(value); }
    bool natpmp() const { return m_core_settings.natpmp(); }
    void setNatpmp(bool value) { m_core_settings.setNatpmp(value); }
    bool server() const { return m_core_settings.server(); }
    void setServer(bool value) { m_core_settings.setServer(value); }
    int maxMempoolSizeMB() const { return m_max_mempool_size_mb; }
    Q_INVOKABLE QString commitMaxMempoolSizeMB(const QString& text, const QString& locale_name)
    {
        const auto value = ParseLocalizedInteger(text, locale_name, m_min_max_mempool_size_mb, m_max_max_mempool_size_mb);
        if (!value || !m_core_settings.canEdit(QStringLiteral("maxmempool"))) return QStringLiteral("Invalid mempool size.");
        setMaxMempoolSizeMB(*value);
        return {};
    }
    Q_INVOKABLE QString commitDbcacheSizeMiB(const QString& text, const QString& locale_name)
    {
        const auto value = ParseLocalizedInteger(text, locale_name, m_min_dbcache_size_mib, m_max_dbcache_size_mib);
        if (!m_core_settings.canEdit(QStringLiteral("dbcache"))) return QStringLiteral("This setting is set by the command line.");
        if (!value) return QStringLiteral("Enter a whole number of at least %1 MiB.").arg(m_min_dbcache_size_mib);
        m_dbcache_size_mib = *value;
        Q_EMIT dbcacheSizeMiBChanged();
        return {};
    }
    Q_INVOKABLE QString commitScriptThreads(const QString& text, const QString& locale_name)
    {
        const auto value = ParseLocalizedInteger(text, locale_name, m_min_script_threads, m_max_script_threads);
        if (!value || !m_core_settings.canEdit(QStringLiteral("par"))) return QStringLiteral("Invalid thread count.");
        m_script_threads = *value;
        Q_EMIT scriptThreadsChanged();
        return {};
    }
    Q_INVOKABLE QString commitPruneSizeGB(const QString& text, const QString& locale_name)
    {
        const int maximum = m_storage_check_pending ? std::numeric_limits<int>::max() : std::max(0, m_storage_available_gb - m_assumed_chainstate_size);
        const auto value = ParseLocalizedInteger(text, locale_name, 1, maximum);
        if (!value || !m_core_settings.canEdit(QStringLiteral("prune"))) return QStringLiteral("Choose a value between 1 GB and %1 GB.").arg(maximum);
        setPruneSizeGB(*value);
        return {};
    }
    void setMaxMempoolSizeMB(int value)
    {
        if (value == m_max_mempool_size_mb) return;
        m_max_mempool_size_mb = value;
        Q_EMIT maxMempoolSizeMBChanged(value);
    }
    QString getDefaultDataDirString() const { return QStringLiteral("/tmp/bitcoin-default"); }
    bool canFinish() const { return m_preview_error.isEmpty() && !m_storage_check_pending && m_storage_error_text.isEmpty() && !m_submission_pending; }
    QString storageStatus() const
    {
        if (m_storage_check_pending) return QStringLiteral("checking");
        if (!m_storage_error_text.isEmpty()) return QStringLiteral("error");
        if (!m_storage_warning_text.isEmpty()) return QStringLiteral("warning");
        return QStringLiteral("ok");
    }
    QString storageAvailableText() const
    {
        return m_storage_check_pending ? QStringLiteral("Checking available storage…") : QStringLiteral("%1GB available").arg(m_storage_available_gb);
    }
    bool existingProfile() const { return m_existing_profile; }
    void setExistingProfile(bool value)
    {
        if (m_existing_profile == value && (value || (m_current_prune_target_mib == 0 && !m_keeping_current_storage))) return;
        m_existing_profile = value;
        if (!value) {
            m_current_prune_target_mib = 0;
            m_keeping_current_storage = false;
        }
        Q_EMIT storageStatusChanged();
        Q_EMIT canFinishChanged();
    }
    Q_INVOKABLE void setCurrentStorageForTest(qint64 target_mib)
    {
        m_current_prune_target_mib = target_mib;
        m_current_prune_size_gb = target_mib > 1 ? static_cast<int>((target_mib * 1024 * 1024 + 999999999) / 1000000000) : 2;
        setPrune(target_mib > 1);
        setPruneSizeGB(m_current_prune_size_gb);
        m_existing_profile = true;
        m_keeping_current_storage = true;
        Q_EMIT storageStatusChanged();
    }
    Q_INVOKABLE void keepCurrentStorage()
    {
        setPrune(m_current_prune_target_mib > 1);
        setPruneSizeGB(m_current_prune_size_gb);
        m_keeping_current_storage = true;
        Q_EMIT storageStatusChanged();
    }
    Q_INVOKABLE void selectStorage(bool prune, int target_gb)
    {
        setPrune(prune);
        if (prune) setPruneSizeGB(target_gb);
        m_keeping_current_storage = false;
        restoreExactStorageSelection();
        Q_EMIT storageStatusChanged();
    }
    void restoreExactStorageSelection()
    {
        const qint64 target_mib = prune() ? qint64{pruneSizeGB()} * 1000000000 / 1024 / 1024 : 0;
        if (m_existing_profile && target_mib == m_current_prune_target_mib) m_keeping_current_storage = true;
    }
    int storageMinimumRequiredGB() const { return m_existing_profile ? 1 : m_assumed_chainstate_size + 2; }
    int fullStorageRequiredGB() const { return m_assumed_blockchain_size + m_assumed_chainstate_size; }
    bool prune() const { return m_core_settings.prune(); }
    void setPrune(bool value) { m_core_settings.setPrune(value); }
    int pruneSizeGB() const { return m_core_settings.pruneSizeGB(); }
    void setPruneSizeGB(int value) { m_core_settings.setPruneSizeGB(value); }
    int prunedStorageRequiredGB() const { return pruneSizeGB() + m_assumed_chainstate_size; }
    int selectedStorageRequiredGB() const { return m_existing_profile ? storageMinimumRequiredGB() : (prune() ? prunedStorageRequiredGB() : fullStorageRequiredGB()); }
    bool storageEnoughForSelected() const { return m_storage_available_gb >= selectedStorageRequiredGB(); }
    bool storageEnoughForFull() const { return m_existing_profile ? storageEnoughForSelected() : m_storage_available_gb >= fullStorageRequiredGB(); }
    Q_INVOKABLE QString getCustomDataDirString() const { return m_custom_data_dir; }
    Q_INVOKABLE void setCustomDataDirString(const QString& dir) { m_custom_data_dir = dir; Q_EMIT customDataDirStringChanged(); }
    Q_INVOKABLE void setCustomDataDirArgs(const QString& dir) { selectCustomDataDir(dir); }
    Q_INVOKABLE QString validateCustomDataDir(const QString& path) const { return path == m_data_dir ? QString{} : QStringLiteral("The directory has not been checked."); }
    Q_INVOKABLE bool selectCustomDataDir(const QString& dir) { setCustomDataDirString(dir); m_data_dir = dir; Q_EMIT dataDirChanged(); return true; }
    Q_INVOKABLE void useDefaultDataDir() { m_data_dir = getDefaultDataDirString(); Q_EMIT dataDirChanged(); }
    Q_INVOKABLE void requestStorageLocationNext()
    {
        if (!canFinish()) return;
        setSubmissionForTest(false, {});
        Q_EMIT storageLocationApproved();
    }
    Q_INVOKABLE void requestFinish()
    {
        if (!canFinish()) return;
        setSubmissionForTest(false, {});
        Q_EMIT finishApproved();
    }
    Q_INVOKABLE void cancelSubmission() { setSubmissionForTest(false, {}); }
    Q_INVOKABLE void setSubmissionForTest(bool pending, const QString& error)
    {
        m_submission_pending = pending;
        m_submission_error = error;
        Q_EMIT submissionChanged();
        Q_EMIT canFinishChanged();
    }
    Q_INVOKABLE void setStorageStatusForTest(bool pending, int available_gb, const QString& error_text, const QString& warning_text) {
        m_storage_check_pending = pending;
        m_storage_available_gb = available_gb;
        m_storage_error_text = error_text;
        m_storage_warning_text = warning_text;
        Q_EMIT storageStatusChanged();
        Q_EMIT canFinishChanged();
    }
    Q_INVOKABLE QString validateProxyLocation(const QString& location) const { return location.length() > 0 ? QString{} : QStringLiteral("Proxy location is required."); }
    Q_INVOKABLE bool commitProxyLocation(const QString&) { return true; }
    Q_INVOKABLE bool commitTorLocation(const QString&) { return true; }
    bool m_proxy_save_pending{false};
    bool m_defer_proxy_draft_save{false};
    Q_INVOKABLE bool commitProxyDraft(bool proxy_enabled, const QString& proxy_address,
                                      bool tor_enabled, const QString& tor_address) {
        if (m_defer_proxy_draft_save) {
            m_proxy_save_pending = true;
            Q_EMIT proxySavePendingChanged();
            return true;
        }
        auto* proxy_entry = m_core_settings.entry(QStringLiteral("proxy"));
        auto* onion_entry = m_core_settings.entry(QStringLiteral("onion"));
        if (proxy_entry && proxy_entry->canEdit()) {
            const QString trimmed = proxy_address.trimmed();
            if (!trimmed.isEmpty()) proxy_entry->commitAddress(trimmed);
            proxy_entry->setEnabled(proxy_enabled);
        }
        if (onion_entry && onion_entry->canEdit()) {
            const QString trimmed = tor_address.trimmed();
            if (!trimmed.isEmpty()) onion_entry->commitAddress(trimmed);
            onion_entry->setEnabled(tor_enabled);
        }
        Q_EMIT proxyDraftSaved(true);
        return true;
    }
    Q_INVOKABLE QString defaultProxyAddress() const { return QStringLiteral("127.0.0.1:9050"); }
    Q_INVOKABLE QString externalSignerPathValidationError(const QString&) const { return {}; }
    Q_INVOKABLE QUrl externalSignerPathFolder(const QString&) const { return QUrl{QStringLiteral("file:///signer/folder")}; }
    MockCoreSettingsModel* coreSettings() { return &m_core_settings; }
    QVariantMap coreSettingStatuses() const {
        QVariantMap statuses;
        const QStringList names{
            QStringLiteral("listen"),
            QStringLiteral("natpmp"),
            QStringLiteral("server"),
            QStringLiteral("prune"),
            QStringLiteral("dbcache"),
            QStringLiteral("par"),
            QStringLiteral("maxmempool"),
            QStringLiteral("proxy"),
            QStringLiteral("onion"),
            QStringLiteral("signer"),
            QStringLiteral("lang"),
        };
        for (const QString& name : names) {
            statuses.insert(name, coreSettingStatus(name));
        }
        return statuses;
    }
    Q_INVOKABLE QVariantMap coreSettingStatus(const QString& name) const {
        if (m_core_setting_status_overrides.contains(name)) {
            return m_core_setting_status_overrides.value(name).toMap();
        }
        return defaultCoreSettingStatus();
    }
    Q_INVOKABLE void setCoreSettingStatusForTest(const QString& name, bool can_edit, const QString& source, const QString& info_text, bool creates_gui_override) {
        QVariantMap status = defaultCoreSettingStatus();
        status.insert(QStringLiteral("source"), source);
        status.insert(QStringLiteral("canEdit"), can_edit);
        status.insert(QStringLiteral("commandLineOverridden"), !can_edit);
        status.insert(QStringLiteral("hasRwSetting"), source == QStringLiteral("settings_json"));
        status.insert(QStringLiteral("hasConfigSetting"), source == QStringLiteral("bitcoin_conf"));
        status.insert(QStringLiteral("createsGuiOverride"), creates_gui_override);
        status.insert(QStringLiteral("infoText"), info_text);
        m_core_setting_status_overrides.insert(name, status);
        m_core_settings.setStatuses(coreSettingStatuses());
        Q_EMIT coreSettingStatusesChanged();
    }
    Q_INVOKABLE void clearCoreSettingStatusesForTest() {
        m_core_setting_status_overrides.clear();
        m_core_settings.setStatuses(coreSettingStatuses());
        Q_EMIT coreSettingStatusesChanged();
    }
    QVariantMap defaultCoreSettingStatus() const {
        QVariantMap status;
        status.insert(QStringLiteral("source"), QStringLiteral("default"));
        status.insert(QStringLiteral("canEdit"), true);
        status.insert(QStringLiteral("commandLineOverridden"), false);
        status.insert(QStringLiteral("hasRwSetting"), false);
        status.insert(QStringLiteral("hasConfigSetting"), false);
        status.insert(QStringLiteral("createsGuiOverride"), false);
        status.insert(QStringLiteral("infoText"), QString{});
        return status;
    }
    Q_INVOKABLE QVariantList thirdPartyTransactionLinks(const QString& txid) const {
        QVariantList result;
        if (m_third_party_transaction_urls.isEmpty()) return result;
        QVariantMap link;
        link.insert("host", "example.com");
        link.insert("url", QString("https://example.com/tx/%1").arg(txid));
        result.push_back(link);
        return result;
    }

    int displayUnit() const { return m_displayUnit; }
    void setDisplayUnit(int u) {
        if (u != m_displayUnit) { m_displayUnit = u; Q_EMIT displayUnitChanged(u); }
    }
    QString displayUnitLabel() const
    {
        if (m_displayUnit == 1) return QStringLiteral("mBTC");
        if (m_displayUnit == 2) return QStringLiteral("bits");
        if (m_displayUnit == 3) return QStringLiteral("sat");
        return QStringLiteral("BTC");
    }
    Q_INVOKABLE QString displayUnitLabelForAmount(qint64 satoshi) const {
        if (m_displayUnit == 1) return QString("mBTC");
        if (m_displayUnit == 2) return QString("bits");
        if (m_displayUnit != 3) return QString("₿");
        return (qAbs(satoshi) == 1) ? QString("sat") : QString("sats");
    }
    QString language() const { return m_language; }
    void setLanguage(const QString& l) {
        if (l != m_language) { m_language = l; Q_EMIT languageChanged(); }
    }
    QString languageSummary() const { return m_language.isEmpty() ? "System default" : m_language; }
    QStringList availableLanguages() const { return {"", "de", "es", "fr"}; }
    QFont moneyFont() const { return QFont(QStringLiteral("Roboto Mono")); }
    Q_INVOKABLE QString languageLabel(const QString& tag) const {
        if (tag.isEmpty()) return "System default";
        if (tag == "de") return "Deutsch — German";
        if (tag == "es") return "Español — Spanish";
        if (tag == "fr") return "Français — French";
        return tag;
    }
    Q_INVOKABLE QString languageCoverageNote(const QString& tag) const {
        return tag == "es" ? QStringLiteral("Partially translated (34%)") : QString();
    }

    void syncCoreSettingsFromDocument() {
        if (m_listen != m_core_settings.listen()) {
            m_listen = m_core_settings.listen();
            Q_EMIT listenChanged();
        }
        if (m_natpmp != m_core_settings.natpmp()) {
            m_natpmp = m_core_settings.natpmp();
            Q_EMIT natpmpChanged();
        }
        if (m_server != m_core_settings.server()) {
            m_server = m_core_settings.server();
            Q_EMIT serverChanged();
        }
        if (m_prune != m_core_settings.prune()) {
            m_keeping_current_storage = false;
            m_prune = m_core_settings.prune();
            restoreExactStorageSelection();
            Q_EMIT pruneChanged();
            Q_EMIT storageStatusChanged();
        }
        if (m_prune_size_gb != m_core_settings.pruneSizeGB()) {
            m_keeping_current_storage = false;
            m_prune_size_gb = m_core_settings.pruneSizeGB();
            restoreExactStorageSelection();
            Q_EMIT pruneSizeGBChanged();
            Q_EMIT storageStatusChanged();
        }
    }

Q_SIGNALS:
    void settingsReadyChanged();
    void proxyDraftSaved(bool ok);
    void settingsPendingChanged();
    void proxySavePendingChanged();
    void settingsErrorChanged();
    void validationPendingChanged();
    void signerPathValidationChanged();
    void dataDirSelectionFinished(bool success, const QString& error);
    void listenChanged();
    void natpmpChanged();
    void serverChanged();
    void dbcacheSizeMiBChanged();
    void scriptThreadsChanged();
    void maxMempoolSizeMBChanged(int value);
    void pruneChanged();
    void pruneSizeGBChanged();
    void dataDirChanged();
    void customDataDirStringChanged();
    void displayUnitChanged(int unit);
    void languageChanged();
    void connectionSettingsDirtyChanged();
    void storageSettingsDirtyChanged();
    void developerSettingsDirtyChanged();
    void mempoolSettingsDirtyChanged();
    void proxySettingsDirtyChanged();
    void walletSettingsDirtyChanged();
    void restartRequiredChanged();
    void coreSettingStatusesChanged();
    void previewErrorChanged();
    void submissionChanged();
    void storageLocationApproved();
    void finishApproved();
    void canFinishChanged();
    void assumedSizesChanged();
    void storageStatusChanged();
    void thirdPartyTransactionUrlsChanged();
    void moneyFontChoiceChanged();
    void hideAmountsChanged();
    void amountsHiddenChanged();
    void externalSignerPathChanged();
    void moneyFontChanged();

private:
    int m_displayUnit{0};
    QString m_language;
};

class MockChainModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int assumedChainstateSize MEMBER m_assumed_chainstate_size CONSTANT)
    Q_PROPERTY(int assumedBlockchainSize MEMBER m_assumed_blockchain_size CONSTANT)
    Q_PROPERTY(QString networkName MEMBER m_network_name CONSTANT)

public:
    int m_assumed_chainstate_size{12};
    int m_assumed_blockchain_size{610};
    QString m_network_name{QStringLiteral("REGTEST")};
};

class MockBlockClockModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(qreal currentTimeFraction MEMBER m_current_time_fraction NOTIFY currentTimeFractionChanged)
    Q_PROPERTY(QList<qreal> blockTimeFractions MEMBER m_block_time_fractions NOTIFY blockTimeFractionsChanged)

public:
    qreal m_current_time_fraction{0.25};
    QList<qreal> m_block_time_fractions{0.1, 0.2};

Q_SIGNALS:
    void currentTimeFractionChanged();
    void blockTimeFractionsChanged();
};

class MockNodeModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool networkActionReady MEMBER m_network_action_ready NOTIFY networkActionReadyChanged)
    Q_PROPERTY(bool networkActionPending MEMBER m_network_action_pending NOTIFY networkActionPendingChanged)
    Q_PROPERTY(QString networkActionError MEMBER m_network_action_error NOTIFY networkActionErrorChanged)
    Q_PROPERTY(bool pause MEMBER m_pause NOTIFY pauseChanged)
    Q_PROPERTY(int numPeers MEMBER m_num_peers NOTIFY numPeersChanged)
    Q_PROPERTY(int numInboundPeers MEMBER m_num_inbound_peers NOTIFY numInboundPeersChanged)
    Q_PROPERTY(int numOutboundPeers MEMBER m_num_outbound_peers NOTIFY numOutboundPeersChanged)
    Q_PROPERTY(int maxNumOutboundPeers MEMBER m_max_num_outbound_peers NOTIFY maxNumOutboundPeersChanged)
    Q_PROPERTY(double verificationProgress MEMBER m_verification_progress NOTIFY verificationProgressChanged)
    Q_PROPERTY(bool initialSyncComplete MEMBER m_initial_sync_complete NOTIFY initialSyncCompleteChanged)
    Q_PROPERTY(int remainingSyncTime MEMBER m_remaining_sync_time NOTIFY remainingSyncTimeChanged)
    Q_PROPERTY(bool headerSyncActive MEMBER m_header_sync_active NOTIFY headerSyncChanged)
    Q_PROPERTY(bool blockSyncActive MEMBER m_block_sync_active NOTIFY blockSyncActiveChanged)
    Q_PROPERTY(bool headerPresync MEMBER m_header_presync NOTIFY headerSyncChanged)
    Q_PROPERTY(double headerSyncProgress MEMBER m_header_sync_progress NOTIFY headerSyncChanged)
    Q_PROPERTY(bool faulted MEMBER m_faulted NOTIFY faultedChanged)
    Q_PROPERTY(QString startupError MEMBER m_startup_error NOTIFY startupErrorChanged)
    Q_PROPERTY(bool fatalException MEMBER m_fatal_exception NOTIFY fatalExceptionChanged)
    Q_PROPERTY(QString warnings MEMBER m_warnings NOTIFY warningsChanged)
    Q_PROPERTY(QStringList warningList MEMBER m_warning_list NOTIFY warningsChanged)
    Q_PROPERTY(bool hasWarnings READ hasWarnings NOTIFY warningsChanged)
    Q_PROPERTY(bool runtimeDialogVisible MEMBER m_runtime_dialog_visible NOTIFY runtimeDialogChanged)
    Q_PROPERTY(QString runtimeDialogTitle MEMBER m_runtime_dialog_title NOTIFY runtimeDialogChanged)
    Q_PROPERTY(QString runtimeDialogMessage MEMBER m_runtime_dialog_message NOTIFY runtimeDialogChanged)
    Q_PROPERTY(RuntimeDialogSeverity runtimeDialogSeverity MEMBER m_runtime_dialog_severity NOTIFY runtimeDialogChanged)
    Q_PROPERTY(unsigned int runtimeDialogButtons MEMBER m_runtime_dialog_buttons NOTIFY runtimeDialogChanged)
    Q_PROPERTY(bool runtimeDialogQuestion MEMBER m_runtime_dialog_question NOTIFY runtimeDialogChanged)
    Q_PROPERTY(unsigned int lastRuntimeDialogAnswer MEMBER m_last_runtime_dialog_answer NOTIFY runtimeDialogChanged)
    Q_PROPERTY(int blockTipHeight MEMBER m_block_tip_height NOTIFY blockTipHeightChanged)
    Q_PROPERTY(int mempoolTransactionCount MEMBER m_mempool_transaction_count NOTIFY mempoolInfoChanged)
    Q_PROPERTY(double mempoolUsageMB MEMBER m_mempool_usage_mb NOTIFY mempoolInfoChanged)
    Q_PROPERTY(double mempoolMaxUsageMB MEMBER m_mempool_max_usage_mb NOTIFY mempoolInfoChanged)
    Q_PROPERTY(bool mempoolInfoPollingActive READ mempoolInfoPollingActive WRITE setMempoolInfoPollingActive NOTIFY mempoolInfoPollingActiveChanged)
    Q_PROPERTY(bool mempoolInformationAvailable MEMBER m_mempool_information_available NOTIFY mempoolInformationAvailableChanged)
    Q_PROPERTY(bool disconnectPeerResult MEMBER m_disconnect_peer_result NOTIFY peerActionStateChanged)
    Q_PROPERTY(bool banPeerResult MEMBER m_ban_peer_result NOTIFY peerActionStateChanged)
    Q_PROPERTY(int disconnectPeerCalls READ disconnectPeerCalls NOTIFY peerActionCallsChanged)
    Q_PROPERTY(int banPeerCalls READ banPeerCalls NOTIFY peerActionCallsChanged)
    Q_PROPERTY(int lastDisconnectedNodeId MEMBER m_last_disconnected_node_id NOTIFY peerActionCallsChanged)
    Q_PROPERTY(QString lastBannedAddress MEMBER m_last_banned_address NOTIFY peerActionCallsChanged)

public:
    enum class RuntimeDialogSeverity {
        Info,
        Warning,
        Error,
    };
    Q_ENUM(RuntimeDialogSeverity)

    bool m_network_action_ready{true};
    bool m_network_action_pending{false};
    QString m_network_action_error;
    int m_last_disconnected_node_id{-1};
    QString m_last_banned_address;
    bool m_pause{false};
    int m_num_peers{0};
    int m_num_inbound_peers{0};
    int m_num_outbound_peers{0};
    int m_max_num_outbound_peers{8};
    double m_verification_progress{0.0};
    bool m_initial_sync_complete{false};
    int m_remaining_sync_time{0};
    bool m_header_sync_active{false};
    bool m_block_sync_active{false};
    bool m_header_presync{false};
    double m_header_sync_progress{0.0};
    bool m_faulted{false};
    QString m_startup_error;
    bool m_fatal_exception{false};
    QString m_warnings;
    QStringList m_warning_list;
    bool m_runtime_dialog_visible{false};
    QString m_runtime_dialog_title;
    QString m_runtime_dialog_message;
    RuntimeDialogSeverity m_runtime_dialog_severity{RuntimeDialogSeverity::Info};
    unsigned int m_runtime_dialog_buttons{0};
    bool m_runtime_dialog_question{false};
    unsigned int m_last_runtime_dialog_answer{0};
    int m_block_tip_height{0};
    int m_mempool_transaction_count{0};
    double m_mempool_usage_mb{0.0};
    double m_mempool_max_usage_mb{300.0};
    bool m_mempool_info_polling_active{false};
    bool m_mempool_information_available{true};
    bool m_disconnect_peer_result{true};
    bool m_ban_peer_result{true};
    int m_disconnect_peer_calls{0};
    int m_ban_peer_calls{0};
    bool hasWarnings() const { return !m_warning_list.isEmpty(); }
    bool mempoolInfoPollingActive() const { return m_mempool_info_polling_active; }
    int disconnectPeerCalls() const { return m_disconnect_peer_calls; }
    int banPeerCalls() const { return m_ban_peer_calls; }
    void setMempoolInfoPollingActive(bool active)
    {
        if (m_mempool_info_polling_active == active) return;
        m_mempool_info_polling_active = active;
        Q_EMIT mempoolInfoPollingActiveChanged(active);
    }

    Q_INVOKABLE void requestInitialization() {}
    Q_INVOKABLE void requestShutdown()
    {
        Q_EMIT requestedShutdown();
        Q_EMIT shutdownStarted();
    }
    Q_INVOKABLE void answerRuntimeDialog(unsigned int button)
    {
        m_last_runtime_dialog_answer = button;
        m_runtime_dialog_visible = false;
        Q_EMIT runtimeDialogChanged();
    }
    Q_INVOKABLE QVariantList nodeInformationRows() const
    {
        QVariantMap version;
        version.insert(QStringLiteral("label"), QStringLiteral("Client version"));
        version.insert(QStringLiteral("value"), QStringLiteral("Bitcoin Core test"));

        QVariantMap network;
        network.insert(QStringLiteral("label"), QStringLiteral("Network"));
        network.insert(QStringLiteral("value"), QStringLiteral("regtest"));

        QVariantMap peers;
        peers.insert(QStringLiteral("label"), QStringLiteral("Peers"));
        peers.insert(QStringLiteral("value"), QStringLiteral("0 total (0 inbound, 0 outbound)"));

        QVariantList rows;
        rows.push_back(QVariant::fromValue(version));
        rows.push_back(QVariant::fromValue(network));
        rows.push_back(QVariant::fromValue(peers));
        if (!m_warning_list.isEmpty()) {
            QVariantMap warnings;
            warnings.insert(QStringLiteral("label"), QStringLiteral("Warnings"));
            warnings.insert(QStringLiteral("value"), m_warning_list.join(QStringLiteral("\n")));
            rows.push_back(QVariant::fromValue(warnings));
        }
        return rows;
    }
    Q_INVOKABLE void setWarningsForTest(const QStringList& warnings)
    {
        m_warning_list = warnings;
        m_warnings = warnings.join(QStringLiteral("<hr />"));
        Q_EMIT warningsChanged();
    }
    Q_INVOKABLE void setBlockSyncActiveForTest(bool active)
    {
        if (m_block_sync_active == active) return;
        m_block_sync_active = active;
        Q_EMIT blockSyncActiveChanged();
    }
    Q_INVOKABLE void setRuntimeDialogForTest(const QString& title, const QString& message, unsigned int buttons, bool question)
    {
        m_runtime_dialog_title = title;
        m_runtime_dialog_message = message;
        m_runtime_dialog_severity = question ? RuntimeDialogSeverity::Warning : RuntimeDialogSeverity::Info;
        m_runtime_dialog_buttons = buttons;
        m_runtime_dialog_question = question;
        m_runtime_dialog_visible = true;
        Q_EMIT runtimeDialogChanged();
    }
    Q_INVOKABLE void setStartupErrorForTest(const QString& error)
    {
        m_startup_error = error;
        m_faulted = !error.isEmpty();
        Q_EMIT startupErrorChanged();
        Q_EMIT faultedChanged();
    }
    Q_INVOKABLE void resetMempoolInfoPollingTestState()
    {
        setMempoolInfoPollingActive(false);
    }
    Q_INVOKABLE void resetPeerActionTestState()
    {
        m_disconnect_peer_result = true;
        m_ban_peer_result = true;
        m_disconnect_peer_calls = 0;
        m_ban_peer_calls = 0;
        Q_EMIT peerActionStateChanged();
        Q_EMIT peerActionCallsChanged();
    }
    Q_INVOKABLE QString defaultProxyAddress() const { return QStringLiteral("127.0.0.1:9050"); }
    Q_INVOKABLE bool validateProxyAddress(const QString& value) const
    {
        // Minimal test stub to emulate host:port and [ipv6]:port acceptance.
        static const QRegularExpression pattern{
            QStringLiteral(R"(^(\[[0-9A-Fa-f:.]+\]|[0-9]{1,3}(\.[0-9]{1,3}){3}):([0-9]{1,5})$)")
        };
        return pattern.match(value).hasMatch();
    }
    Q_INVOKABLE bool disconnectPeer(int node_id)
    {
        m_last_disconnected_node_id = node_id;
        ++m_disconnect_peer_calls;
        Q_EMIT peerActionCallsChanged();
        return m_disconnect_peer_result;
    }
    Q_INVOKABLE bool banPeer(const QString& raw_address, qint64 ban_duration)
    {
        m_last_banned_address = raw_address;
        Q_UNUSED(ban_duration);
        ++m_ban_peer_calls;
        Q_EMIT peerActionCallsChanged();
        return m_ban_peer_result;
    }

Q_SIGNALS:
    void networkActionReadyChanged();
    void networkActionPendingChanged();
    void networkActionErrorChanged();
    void requestedShutdown();
    void shutdownStarted();
    void pauseChanged();
    void numPeersChanged();
    void numInboundPeersChanged();
    void numOutboundPeersChanged();
    void maxNumOutboundPeersChanged();
    void verificationProgressChanged();
    void initialSyncCompleteChanged();
    void remainingSyncTimeChanged();
    void headerSyncChanged();
    void blockSyncActiveChanged();
    void faultedChanged();
    void startupErrorChanged();
    void fatalExceptionChanged();
    void warningsChanged();
    void runtimeDialogChanged();
    void blockTipHeightChanged();
    void mempoolInfoChanged();
    void mempoolInfoPollingActiveChanged(bool active);
    void mempoolInformationAvailableChanged();
    void peerActionStateChanged();
    void peerActionCallsChanged();
};

class MockPeerTableModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool autoRefreshActive MEMBER m_auto_refresh_active NOTIFY autoRefreshActiveChanged)
    Q_PROPERTY(int refreshCalls READ refreshCalls NOTIFY refreshCallsChanged)

public:
    Q_INVOKABLE void startAutoRefresh() { m_auto_refresh_active = true; Q_EMIT autoRefreshActiveChanged(); }
    Q_INVOKABLE void stopAutoRefresh() { m_auto_refresh_active = false; Q_EMIT autoRefreshActiveChanged(); }
    Q_INVOKABLE void refresh()
    {
        ++m_refresh_calls;
        Q_EMIT refreshCallsChanged();
    }
    Q_INVOKABLE void resetTestState()
    {
        m_refresh_calls = 0;
        Q_EMIT refreshCallsChanged();
    }
    int refreshCalls() const { return m_refresh_calls; }

Q_SIGNALS:
    void refreshCallsChanged();
    void autoRefreshActiveChanged();

private:
    int m_refresh_calls{0};
    bool m_auto_refresh_active{false};
};

class MockNetworkTrafficTower : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(quint64 totalBytesReceived MEMBER m_total_bytes_received NOTIFY totalBytesReceivedChanged)
    Q_PROPERTY(quint64 totalBytesSent MEMBER m_total_bytes_sent NOTIFY totalBytesSentChanged)
    Q_PROPERTY(double maxReceivedRateBps MEMBER m_max_received_rate_bps NOTIFY maxReceivedRateBpsChanged)
    Q_PROPERTY(double maxSentRateBps MEMBER m_max_sent_rate_bps NOTIFY maxSentRateBpsChanged)
    Q_PROPERTY(QQueue<float> receivedRateList MEMBER m_received_rate_list NOTIFY receivedRateListChanged)
    Q_PROPERTY(QQueue<float> sentRateList MEMBER m_sent_rate_list NOTIFY sentRateListChanged)
    Q_PROPERTY(int lastFilterWindowSize MEMBER m_last_filter_window_size NOTIFY lastFilterWindowSizeChanged)

public:
    MockNetworkTrafficTower()
    {
        m_received_rate_list << 10.0f << 20.0f << 30.0f;
        m_sent_rate_list << 15.0f << 25.0f << 35.0f;
    }

    bool active() const { return m_active; }
    void setActive(bool active)
    {
        if (m_active == active) return;
        m_active = active;
        Q_EMIT activeChanged();
    }

    bool m_active{false};
    quint64 m_total_bytes_received{1'000};
    quint64 m_total_bytes_sent{2'000};
    double m_max_received_rate_bps{100.0};
    double m_max_sent_rate_bps{200.0};
    QQueue<float> m_received_rate_list;
    QQueue<float> m_sent_rate_list;
    int m_last_filter_window_size{30};

    Q_INVOKABLE void updateFilterWindowSize(const int window_size)
    {
        m_last_filter_window_size = window_size;
        Q_EMIT lastFilterWindowSizeChanged();
    }

Q_SIGNALS:
    void activeChanged();
    void totalBytesReceivedChanged();
    void totalBytesSentChanged();
    void maxReceivedRateBpsChanged();
    void maxSentRateBpsChanged();
    void receivedRateListChanged();
    void sentRateListChanged();
    void lastFilterWindowSizeChanged();
};

class MockNetworkStatusModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool reachabilityAvailable MEMBER m_reachability_available NOTIFY reachabilityChanged)
    Q_PROPERTY(bool networkOffline MEMBER m_network_offline NOTIFY reachabilityChanged)
    Q_PROPERTY(QString reachability MEMBER m_reachability NOTIFY reachabilityChanged)

public:
    bool m_reachability_available{true};
    bool m_network_offline{false};
    QString m_reachability{QStringLiteral("Online")};

    Q_INVOKABLE void setNetworkOfflineForTest(bool offline)
    {
        if (m_network_offline == offline) return;
        m_network_offline = offline;
        m_reachability = offline ? QStringLiteral("Disconnected") : QStringLiteral("Online");
        Q_EMIT reachabilityChanged();
    }

Q_SIGNALS:
    void reachabilityChanged();
};

class MockPeerListModelProxy : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString sortBy READ sortBy WRITE setSortBy NOTIFY sortByChanged)
    Q_PROPERTY(bool sortAscending MEMBER m_sort_ascending NOTIFY sortAscendingChanged)
    Q_PROPERTY(QString searchText MEMBER m_search_text NOTIFY searchTextChanged)
    Q_PROPERTY(QStringList directionFilters MEMBER m_direction_filters NOTIFY directionFiltersChanged)
    Q_PROPERTY(QStringList connectionTypeFilters MEMBER m_connection_type_filters NOTIFY connectionTypeFiltersChanged)
    Q_PROPERTY(QStringList networkFilters MEMBER m_network_filters NOTIFY networkFiltersChanged)
    Q_PROPERTY(QStringList transportFilters MEMBER m_transport_filters NOTIFY transportFiltersChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Roles {
        NodeIdRole = Qt::UserRole,
        AddressRole,
        SubversionRole,
        DirectionRole,
        ConnectionTypeRole,
        NetworkRole,
        TransportRole,
        SentRole,
        ReceivedRole,
    };

    QString sortBy() const { return m_sort_by; }
    void setSortBy(const QString& value)
    {
        if (m_sort_by == value) return;
        m_sort_by = value;
        Q_EMIT sortByChanged(m_sort_by);
    }

    struct PeerEntry {
        qint64 node_id{0};
        QObject* details{nullptr};
        QString address{QStringLiteral("127.0.0.1:8333")};
    };

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        Q_UNUSED(parent);
        return static_cast<int>(m_entries.size());
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
        const PeerEntry& entry = m_entries.at(static_cast<size_t>(index.row()));
        switch (role) {
        case NodeIdRole: return entry.node_id;
        case AddressRole: return entry.address;
        case SubversionRole: return QStringLiteral("/Satoshi:test/");
        case DirectionRole: return QStringLiteral("Outbound");
        case ConnectionTypeRole: return QStringLiteral("Full relay");
        case NetworkRole: return QStringLiteral("IPv4");
        case TransportRole: return QStringLiteral("v2");
        case SentRole: return QStringLiteral("1 kB");
        case ReceivedRole: return QStringLiteral("2 kB");
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {NodeIdRole, "nodeId"},
            {AddressRole, "address"},
            {SubversionRole, "subversion"},
            {DirectionRole, "direction"},
            {ConnectionTypeRole, "connectionType"},
            {NetworkRole, "network"},
            {TransportRole, "transport"},
            {SentRole, "sent"},
            {ReceivedRole, "received"},
        };
    }

    Q_INVOKABLE void setPeerCountForTest(int count)
    {
        const int target = std::max(0, count);
        beginResetModel();
        m_entries.clear();
        m_entries.reserve(static_cast<size_t>(target));
        for (int i = 0; i < target; ++i) {
            m_entries.push_back(PeerEntry{i, m_peer_details, QStringLiteral("127.0.0.1:8333")});
        }
        endResetModel();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void setPeersForTest(const QVariantList& peers)
    {
        beginResetModel();
        m_entries.clear();
        m_entries.reserve(static_cast<size_t>(peers.size()));
        for (const QVariant& item : peers) {
            const QVariantMap map = item.toMap();
            PeerEntry entry;
            entry.node_id = map.value(QStringLiteral("nodeId")).toLongLong();
            entry.details = map.value(QStringLiteral("details")).value<QObject*>();
            if (map.contains(QStringLiteral("address"))) {
                entry.address = map.value(QStringLiteral("address")).toString();
            }
            m_entries.push_back(std::move(entry));
        }
        endResetModel();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void removePeerAtForTest(int row)
    {
        if (row < 0 || row >= rowCount()) return;
        beginRemoveRows({}, row, row);
        m_entries.erase(m_entries.begin() + row);
        endRemoveRows();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void insertPeerAtForTest(int row, qint64 node_id, QObject* details,
                                         const QString& address = QStringLiteral("127.0.0.1:8333"))
    {
        const int clamped = std::clamp(row, 0, rowCount());
        beginInsertRows({}, clamped, clamped);
        m_entries.insert(m_entries.begin() + clamped, PeerEntry{node_id, details, address});
        endInsertRows();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void swapPeerAtLayoutChangedForTest(int row, qint64 node_id, QObject* details,
                                                    const QString& address = QStringLiteral("192.0.2.1:8333"))
    {
        if (row < 0 || row >= rowCount()) return;
        Q_EMIT layoutAboutToBeChanged();
        m_entries.at(static_cast<size_t>(row)) = PeerEntry{node_id, details, address};
        Q_EMIT layoutChanged();
    }

    Q_INVOKABLE void reversePeersLayoutChangedForTest()
    {
        Q_EMIT layoutAboutToBeChanged();
        const int count = rowCount();
        const QModelIndexList persistent = persistentIndexList();
        QModelIndexList updated;
        updated.reserve(persistent.size());
        for (const QModelIndex& idx : persistent) {
            updated.push_back(index(count - 1 - idx.row(), idx.column()));
        }
        std::reverse(m_entries.begin(), m_entries.end());
        changePersistentIndexList(persistent, updated);
        Q_EMIT layoutChanged();
    }

    Q_INVOKABLE QObject* peerDetailsAt(int row) const
    {
        return row >= 0 && row < rowCount() ? m_entries.at(static_cast<size_t>(row)).details : nullptr;
    }

    void setPeerDetailsForTest(QObject* peer_details) { m_peer_details = peer_details; }

Q_SIGNALS:
    void sortByChanged(const QString& roleName);
    void sortAscendingChanged();
    void searchTextChanged();
    void directionFiltersChanged();
    void connectionTypeFiltersChanged();
    void networkFiltersChanged();
    void transportFiltersChanged();
    void countChanged();

private:
    std::vector<PeerEntry> m_entries;
    QObject* m_peer_details{nullptr};
    QString m_sort_by{QStringLiteral("nodeId")};
    bool m_sort_ascending{true};
    QString m_search_text;
    QStringList m_direction_filters;
    QStringList m_connection_type_filters;
    QStringList m_network_filters;
    QStringList m_transport_filters;
};

class MockBanListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool unbanResult MEMBER m_unban_result NOTIFY actionStateChanged)
    Q_PROPERTY(bool resetOnUnban MEMBER m_reset_on_unban NOTIFY actionStateChanged)
    Q_PROPERTY(int unbanCalls READ unbanCalls NOTIFY actionCallsChanged)
    Q_PROPERTY(int refreshCalls READ refreshCalls NOTIFY refreshCallsChanged)

public:
    enum Roles {
        AddressRole = Qt::UserRole,
        BanUntilRole
    };

    int count() const { return 1; }
    int unbanCalls() const { return m_unban_calls; }
    int refreshCalls() const { return m_refresh_calls; }

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        Q_UNUSED(parent);
        return count();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= count()) return {};
        switch (role) {
        case AddressRole:
            return QStringLiteral("127.0.0.1/32");
        case BanUntilRole:
            return QStringLiteral("January 1, 2030 12:00 AM");
        default:
            return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {AddressRole, "address"},
            {BanUntilRole, "banUntil"},
        };
    }

    Q_INVOKABLE bool unbanAt(int row)
    {
        ++m_unban_calls;
        Q_EMIT actionCallsChanged();
        if (m_reset_on_unban) {
            beginResetModel();
            endResetModel();
        }
        return row >= 0 && row < count() && m_unban_result;
    }

    Q_INVOKABLE void refresh()
    {
        ++m_refresh_calls;
        Q_EMIT refreshCallsChanged();
    }

    Q_INVOKABLE void resetTestState()
    {
        m_unban_result = true;
        m_reset_on_unban = false;
        m_unban_calls = 0;
        m_refresh_calls = 0;
        Q_EMIT actionStateChanged();
        Q_EMIT actionCallsChanged();
        Q_EMIT refreshCallsChanged();
    }

Q_SIGNALS:
    void countChanged();
    void actionStateChanged();
    void actionCallsChanged();
    void refreshCallsChanged();

private:
    bool m_unban_result{true};
    bool m_reset_on_unban{false};
    int m_unban_calls{0};
    int m_refresh_calls{0};
};

class MockWalletListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int listWalletDirCalls READ listWalletDirCalls NOTIFY listWalletDirCallsChanged)
    Q_PROPERTY(bool walletDirLoaded READ walletDirLoaded WRITE setWalletDirLoaded NOTIFY walletDirLoadedChanged)

public:
    enum class LoadState {
        Closed = 0,
        Open = 1,
        Loading = 2,
        LoadError = 3,
    };
    Q_ENUM(LoadState)

    enum Roles {
        NameRole = Qt::UserRole + 1,
        FormatRole,
        DisplayNameRole,
        LoadStateRole,
        ErrorMessageRole,
        BalanceRole,
        KeySchemeKindRole,
        WalletSectionRole,
        BalanceSatoshiRole,
        ImportingRole,
    };

    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        Q_UNUSED(parent);
        return m_wallet_names.size();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_wallet_names.size()) return {};
        if (role == Qt::DisplayRole || role == DisplayNameRole) return m_wallet_names.at(index.row());
        if (role == NameRole) return m_wallet_names.at(index.row());
        if (role == FormatRole) return QStringLiteral("sqlite");
        const bool importing{!m_importing_wallet.isEmpty() && m_wallet_names.at(index.row()) == m_importing_wallet};
        if (role == LoadStateRole) return importing ? 2 : m_wallet_load_states.at(index.row());
        if (role == ImportingRole) return importing;
        if (role == ErrorMessageRole) return QString{};
        if (role == BalanceRole) return QString{};
        if (role == BalanceSatoshiRole) return qint64{0};
        if (role == WalletSectionRole) return m_wallet_load_states.at(index.row()) == 1 ? QStringLiteral("open") : QStringLiteral("closed");
        if (role == KeySchemeKindRole) return 0;
        return {};
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {NameRole, "name"},
            {FormatRole, "format"},
            {DisplayNameRole, "displayName"},
            {LoadStateRole, "loadState"},
            {ErrorMessageRole, "errorMessage"},
            {BalanceRole, "balance"},
            {KeySchemeKindRole, "keySchemeKind"},
            {WalletSectionRole, "walletSection"},
            {BalanceSatoshiRole, "balanceSatoshi"},
            {ImportingRole, "importing"},
        };
    }

    int listWalletDirCalls() const { return m_list_wallet_dir_calls; }
    bool walletDirLoaded() const { return m_wallet_dir_loaded; }

    Q_INVOKABLE void listWalletDir()
    {
        ++m_list_wallet_dir_calls;
        Q_EMIT listWalletDirCallsChanged();
        setWalletDirLoaded(true);
    }
    Q_INVOKABLE void reset()
    {
        m_list_wallet_dir_calls = 0;
        m_wallet_dir_loaded = false;
        Q_EMIT listWalletDirCallsChanged();
        Q_EMIT walletDirLoadedChanged();
        setWalletLoadState(QStringLiteral("testwallet"), 1);
        setWalletLoadState(QStringLiteral("secondarywallet"), 0);
        setImportingWallet(QString());
    }
    Q_INVOKABLE void setImportingWallet(const QString& name)
    {
        if (m_importing_wallet == name) return;
        m_importing_wallet = name;
        Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0), {LoadStateRole, ImportingRole});
    }
    Q_INVOKABLE void setWalletDirLoaded(bool loaded)
    {
        if (m_wallet_dir_loaded == loaded) return;
        m_wallet_dir_loaded = loaded;
        Q_EMIT walletDirLoadedChanged();
    }
    Q_INVOKABLE void setWalletLoadState(const QString& name, int state)
    {
        const int row = m_wallet_names.indexOf(name);
        if (row < 0 || m_wallet_load_states.at(row) == state) return;
        m_wallet_load_states[row] = state;
        const QModelIndex changed_index = index(row, 0);
        Q_EMIT dataChanged(changed_index, changed_index, {LoadStateRole, WalletSectionRole});
    }

Q_SIGNALS:
    void listWalletDirCallsChanged();
    void walletDirLoadedChanged();

private:
    int m_list_wallet_dir_calls{0};
    bool m_wallet_dir_loaded{false};
    QStringList m_wallet_names{QStringLiteral("testwallet"), QStringLiteral("secondarywallet")};
    QVector<int> m_wallet_load_states{1, 0};
    QString m_importing_wallet;
};

class MockBumpTransactionModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int state READ state WRITE setState NOTIFY stateChanged)
    Q_PROPERTY(bool requireUnlock READ requireUnlock WRITE setRequireUnlock NOTIFY resultChanged)
    Q_PROPERTY(QString oldFee MEMBER m_old_fee NOTIFY resultChanged)
    Q_PROPERTY(QString newFee MEMBER m_new_fee NOTIFY resultChanged)
    Q_PROPERTY(QString feeIncrease MEMBER m_fee_increase NOTIFY resultChanged)
    Q_PROPERTY(QString oldTxid MEMBER m_old_txid NOTIFY resultChanged)
    Q_PROPERTY(QString newTxid MEMBER m_new_txid NOTIFY resultChanged)
    Q_PROPERTY(QString errorText MEMBER m_error_text NOTIFY resultChanged)
    Q_PROPERTY(QString prepareError MEMBER m_prepare_error NOTIFY resultChanged)
    Q_PROPERTY(QString rejectPassphraseError MEMBER m_reject_passphrase_error NOTIFY resultChanged)
    Q_PROPERTY(bool needsUnlock MEMBER m_needs_unlock NOTIFY needsUnlockChanged)
    Q_PROPERTY(bool psbtMode MEMBER m_psbt_mode NOTIFY resultChanged)
    Q_PROPERTY(bool canSignWithExternalSigner MEMBER m_can_sign_external NOTIFY resultChanged)
    Q_PROPERTY(QString psbtBase64 MEMBER m_psbt_base64 NOTIFY resultChanged)
    Q_PROPERTY(bool savingPsbt MEMBER m_saving_psbt NOTIFY savingPsbtChanged)
    Q_PROPERTY(int saveBumpPsbtCalls MEMBER m_save_bump_psbt_calls)
    Q_PROPERTY(QString lastSavedPsbtPath MEMBER m_last_saved_psbt_path)
    Q_PROPERTY(QString savePsbtError MEMBER m_save_psbt_error)

public:
    enum State { Idle, Preparing, NeedsConfirmation, Committing, Succeeded, Failed };
    Q_ENUM(State)

    enum ActionType { SpeedUp };
    Q_ENUM(ActionType)

    int state() const { return m_state; }
    bool requireUnlock() const { return m_require_unlock; }

    void setState(int state)
    {
        if (m_state == state) return;
        m_state = state;
        Q_EMIT stateChanged();
    }

    void setRequireUnlock(bool require_unlock)
    {
        if (m_require_unlock == require_unlock) return;
        m_require_unlock = require_unlock;
        Q_EMIT resultChanged();
    }

    Q_INVOKABLE void prepareFeeBump(const QString& txid, unsigned int targetBlocks)
    {
        Q_UNUSED(targetBlocks);
        m_old_txid = txid;
        if (!m_prepare_error.isEmpty()) {
            m_error_text = m_prepare_error;
            setState(Failed);
            Q_EMIT resultChanged();
            return;
        }
        m_old_fee = QStringLiteral("0.00000500 BTC");
        m_new_fee = QStringLiteral("0.00001000 BTC");
        m_fee_increase = QStringLiteral("0.00000500 BTC");
        setState(NeedsConfirmation);
        Q_EMIT resultChanged();
    }

    Q_INVOKABLE bool confirmFeeBump()
    {
        if (m_require_unlock) {
            setState(Committing);
            m_error_text = QStringLiteral("Enter your wallet password to update this transaction.");
            m_needs_unlock = true;
            Q_EMIT resultChanged();
            Q_EMIT needsUnlockChanged();
            setState(NeedsConfirmation);
            return true;
        }

        m_new_txid = QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        m_needs_unlock = false;
        setState(Succeeded);
        Q_EMIT resultChanged();
        Q_EMIT needsUnlockChanged();
        return true;
    }

    Q_INVOKABLE bool confirmFeeBumpWithPassphrase(const QString& passphrase)
    {
        Q_UNUSED(passphrase);
        if (!m_reject_passphrase_error.isEmpty()) {
            setState(Committing);
            m_error_text = m_reject_passphrase_error;
            m_needs_unlock = true;
            Q_EMIT resultChanged();
            Q_EMIT needsUnlockChanged();
            setState(NeedsConfirmation);
            return true;
        }
        m_require_unlock = false;
        return confirmFeeBump();
    }

    Q_INVOKABLE bool saveBumpPsbt(const QString& path)
    {
        ++m_save_bump_psbt_calls;
        m_last_saved_psbt_path = path;
        Q_EMIT psbtSaveFinished(m_save_psbt_error);
        return m_save_psbt_error.isEmpty();
    }

    Q_INVOKABLE void reset()
    {
        m_state = Idle;
        m_old_fee.clear();
        m_new_fee.clear();
        m_fee_increase.clear();
        m_old_txid.clear();
        m_new_txid.clear();
        m_error_text.clear();
        m_reject_passphrase_error.clear();
        m_needs_unlock = false;
        m_require_unlock = false;
        m_psbt_mode = false;
        m_can_sign_external = false;
        m_psbt_base64.clear();
        m_saving_psbt = false;
        m_save_psbt_error.clear();
        Q_EMIT stateChanged();
        Q_EMIT resultChanged();
        Q_EMIT needsUnlockChanged();
        Q_EMIT savingPsbtChanged();
    }

Q_SIGNALS:
    void stateChanged();
    void actionTypeChanged();
    void resultChanged();
    void needsUnlockChanged();
    void savingPsbtChanged();
    void psbtSaveFinished(const QString& error);

private:
    int m_state{Idle};
    QString m_old_fee;
    QString m_new_fee;
    QString m_fee_increase;
    QString m_old_txid;
    QString m_new_txid;
    QString m_error_text;
    QString m_prepare_error;
    QString m_reject_passphrase_error;
    bool m_needs_unlock{false};
    bool m_require_unlock{false};
    bool m_psbt_mode{false};
    bool m_can_sign_external{false};
    QString m_psbt_base64;
    bool m_saving_psbt{false};
    int m_save_bump_psbt_calls{0};
    QString m_last_saved_psbt_path;
    QString m_save_psbt_error;
};

// Configurable presentation fixture. Transaction interpretation and filtering
// correctness are covered by the C++ model tests; this supplies their QML roles.
class MockTransactionActivityModel : public QAbstractListModel, public TransactionActivityDetailsSource
{
    Q_OBJECT
    Q_INTERFACES(TransactionActivityDetailsSource)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(bool loading MEMBER m_loading NOTIFY countChanged)
    Q_PROPERTY(QString loadError MEMBER m_load_error NOTIFY countChanged)
    Q_PROPERTY(bool deferDetailLookup MEMBER m_defer_detail_lookup)
public:
    explicit MockTransactionActivityModel(QObject* parent = nullptr)
        : QAbstractListModel(parent)
    {
    }
    enum ActivityType { Send, Receive, Multiple, Consolidation, Split, InternalTransfer, Mined, Other };
    Q_ENUM(ActivityType)
    enum ActionDirection { SendAction, ReceiveAction, InternalAction };
    Q_ENUM(ActionDirection)
    enum ActionSource { Output, WalletInputs };
    Q_ENUM(ActionSource)

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : m_rows.size(); }
    QHash<int, QByteArray> roleNames() const override
    {
        QHash<int, QByteArray> roles;
        const QList<QByteArray> names{
            "activityId", "activityType", "txid", "requestId", "label", "address", "amount", "netAmountSat", "timestamp",
            "status", "depth", "blocksToMaturity", "statusKnown", "isInactive", "isPending", "isPendingRequest",
            "replacedByTxid", "hasPaymentRequest", "actions", "previewActions", "actionCount", "type", "paymentRequests",
            "canBump", "canRebroadcast"};
        for (int i = 0; i < names.size(); ++i) roles.insert(Qt::UserRole + 500 + i, names[i]);
        return roles;
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size()) return {};
        const QVariantMap row = m_rows[index.row()].toMap();
        const QString key = QString::fromUtf8(roleNames().value(role));
        if (row.contains(key)) return row.value(key);
        if (key == QLatin1String("previewActions")) {
            const QVariantList actions = row.value(QStringLiteral("actions")).toList();
            return actions.size() <= 3 ? actions : actions.first(3);
        }
        if (key == QLatin1String("actionCount")) {
            return row.value(QStringLiteral("actions")).toList().size();
        }
        return {};
    }
    Q_INVOKABLE void setRows(const QVariantList& rows)
    {
        beginResetModel();
        m_rows = rows;
        endResetModel();
        Q_EMIT countChanged();
        Q_EMIT detailSourceUpdated({}, true, true);
    }
    Q_INVOKABLE void prependRow(const QVariantMap& row)
    {
        beginInsertRows({}, 0, 0);
        m_rows.prepend(row);
        endInsertRows();
        Q_EMIT countChanged();
        Q_EMIT detailSourceUpdated({}, true, true);
    }
    Q_INVOKABLE void emitLayoutChange()
    {
        Q_EMIT layoutAboutToBeChanged();
        Q_EMIT layoutChanged();
    }
    Q_INVOKABLE void reload() {}
    Q_INVOKABLE void trackDetailInstance(QObject* detail)
    {
        if (detail && !m_tracked_details.contains(detail)) {
            m_tracked_details.append(detail);
        }
    }
    Q_INVOKABLE void resetTrackedDetailInstances() { m_tracked_details.clear(); }
    Q_INVOKABLE int trackedLiveDetailCount() const
    {
        int count = 0;
        for (const auto& obj : m_tracked_details) {
            if (obj) ++count;
        }
        return count;
    }
    Q_INVOKABLE int pendingDetailLookupCount() const
    {
        int count = 0;
        for (const auto& entry : m_pending_lookups) {
            if (entry.cancelled && !*entry.cancelled) ++count;
        }
        return count;
    }
    Q_INVOKABLE void resetStopped() { m_stopped = false; }
    Q_INVOKABLE void setCanBumpWithoutRowChange(const QString& txid, bool can_bump)
    {
        for (int i = 0; i < m_rows.size(); ++i) {
            QVariantMap row = m_rows.at(i).toMap();
            if (row.value(QStringLiteral("txid")).toString() == txid
                && !row.value(QStringLiteral("isPendingRequest")).toBool()) {
                row.insert(QStringLiteral("canBump"), can_bump);
                m_rows[i] = row;
                return;
            }
        }
    }
    Q_INVOKABLE void notifyWalletUnloaded()
    {
        m_stopped = true;
        Q_EMIT detailSourceUpdated({}, true, false);
    }
    Q_INVOKABLE void finishPendingDetailLookup(const QString& txid, bool missing = false, const QString& error = {})
    {
        QList<PendingLookup> remaining;
        for (const auto& entry : m_pending_lookups) {
            if (entry.txid != txid) {
                remaining.append(entry);
                continue;
            }
            if (!entry.cancelled || *entry.cancelled) continue;
            TransactionActivityDetailsSource::ResolvedDetail resolved;
            if (!error.isEmpty()) {
                resolved.failed = true;
                resolved.error = error;
            } else if (missing || rowForTxid(txid).isEmpty()) {
                resolved.missing = true;
            } else {
                const QVariantMap row = rowForTxid(txid);
                resolved.flow_resolved = true;
                resolved.flow = row.value(QStringLiteral("flow")).toMap();
                resolved.raw_transaction = row.value(QStringLiteral("rawTransaction")).toString();
                resolved.can_bump = row.value(QStringLiteral("canBump")).toBool();
            }
            *entry.cancelled = true;
            if (entry.on_done) entry.on_done(resolved);
        }
        m_pending_lookups = std::move(remaining);
    }
    Q_INVOKABLE QVariantMap rowDataForTxid(const QString& txid) const { return rowForTxid(txid); }

    bool populateDetailPreview(const QString& txid,
                               bool& has_row,
                               QVariantMap& preview_flow,
                               QVariantMap& row_data) const override
    {
        has_row = false;
        preview_flow.clear();
        row_data.clear();
        const QVariantMap row = rowForTxid(txid);
        if (row.isEmpty()) return false;
        has_row = true;
        row_data = row;
        preview_flow = row.value(QStringLiteral("flow")).toMap();
        return true;
    }
    TransactionActivityDetails::Data buildDetailData(
        const QString& txid,
        const QVariantMap& row_data,
        const QVariantMap& base_flow,
        bool flow_resolved,
        const QString& raw_transaction,
        bool can_bump) const override
    {
        const auto is_known = [](const QVariant& value) { return value.isValid() && !value.isNull(); };
        TransactionActivityDetails::Data data;
        data.txid = txid;
        if (row_data.isEmpty()) return data;
        data.has_details = true;
        data.amount = row_data.value(QStringLiteral("amount")).toString();
        const QVariant timestamp_value = row_data.value(QStringLiteral("timestamp"));
        data.timestamp_known = is_known(timestamp_value);
        data.timestamp = data.timestamp_known ? timestamp_value.toLongLong() : 0;
        data.activity_type = row_data.value(QStringLiteral("activityType")).toInt();
        data.status = row_data.value(QStringLiteral("status")).toInt();
        data.depth = row_data.value(QStringLiteral("depth")).toInt();
        data.blocks_to_maturity = row_data.value(QStringLiteral("blocksToMaturity")).toInt();
        const QVariant block_height_value = row_data.value(QStringLiteral("blockHeight"));
        data.block_height_known = is_known(block_height_value);
        data.block_height = data.block_height_known ? block_height_value.toInt() : 0;
        data.status_known = row_data.contains(QStringLiteral("statusKnown"))
            ? row_data.value(QStringLiteral("statusKnown")).toBool() : true;
        data.is_inactive = row_data.value(QStringLiteral("isInactive")).toBool();
        data.net_amount_sat = row_data.value(QStringLiteral("netAmountSat")).toLongLong();
        data.replaced_by_txid = row_data.value(QStringLiteral("replacedByTxid")).toString();
        data.can_bump = flow_resolved ? can_bump : row_data.value(QStringLiteral("canBump")).toBool();
        data.can_rebroadcast = row_data.value(QStringLiteral("canRebroadcast")).toBool();
        data.fee_known = row_data.value(QStringLiteral("feeKnown")).toBool();
        data.fee_sat = data.fee_known ? row_data.value(QStringLiteral("feeSat")).toLongLong() : 0;
        const QVariant fee_rate_value = row_data.value(QStringLiteral("feeRateSatPerVb"));
        data.fee_rate_known = is_known(fee_rate_value);
        data.fee_rate_sat_per_vb = data.fee_rate_known ? fee_rate_value.toDouble() : 0.0;
        data.size = is_known(row_data.value(QStringLiteral("size"))) ? row_data.value(QStringLiteral("size")).toLongLong() : 0;
        data.virtual_size = is_known(row_data.value(QStringLiteral("virtualSize"))) ? row_data.value(QStringLiteral("virtualSize")).toLongLong() : 0;
        data.weight = is_known(row_data.value(QStringLiteral("weight"))) ? row_data.value(QStringLiteral("weight")).toLongLong() : 0;
        const QVariant version_value = row_data.value(QStringLiteral("version"));
        data.version_known = is_known(version_value);
        data.version = data.version_known ? version_value.toLongLong() : 0;
        const QVariant lock_time_value = row_data.value(QStringLiteral("lockTime"));
        data.lock_time_known = is_known(lock_time_value);
        data.lock_time = data.lock_time_known ? lock_time_value.toLongLong() : 0;
        const QVariant signals_rbf_value = row_data.value(QStringLiteral("signalsRbf"));
        data.signals_rbf_known = is_known(signals_rbf_value);
        data.signals_rbf = data.signals_rbf_known && signals_rbf_value.toBool();
        data.raw_transaction = flow_resolved ? raw_transaction : row_data.value(QStringLiteral("rawTransaction")).toString();
        data.flow = base_flow;
        data.coinbase = data.flow.value(QStringLiteral("coinbase")).toBool();
        return data;
    }
    bool detailSourceStopped() const override { return m_stopped; }
    QString detailSourceLoadError() const override { return m_load_error; }
    std::unique_ptr<DetailTask> createDetailTask() override
    {
        class MockDetailTask final : public DetailTask
        {
        public:
            explicit MockDetailTask(MockTransactionActivityModel* model)
                : m_model(model)
            {
            }
            ~MockDetailTask() override { cancel(); }

            bool resolve(const QString& txid,
                         std::function<void(const ResolvedDetail&)> on_done) override
            {
                cancel();
                if (!m_model || m_model->m_stopped || txid.isEmpty()) return false;
                ++m_model->m_detail_resolve_calls;
                const QVariantMap row = m_model->rowForTxid(txid);
                if (m_model->m_defer_detail_lookup
                    || (row.contains(QStringLiteral("detailsLoading")) && row.value(QStringLiteral("detailsLoading")).toBool())) {
                    m_cancelled = std::make_shared<bool>(false);
                    QList<PendingLookup> live;
                    for (auto& entry : m_model->m_pending_lookups) {
                        if (entry.cancelled && !*entry.cancelled) live.append(std::move(entry));
                    }
                    live.append({txid, m_cancelled, std::move(on_done)});
                    m_model->m_pending_lookups = std::move(live);
                    return true;
                }
                ResolvedDetail resolved;
                if (!m_model->m_detail_error.isEmpty()) {
                    resolved.failed = true;
                    resolved.error = m_model->m_detail_error;
                } else if (m_model->m_detail_missing || row.isEmpty()) {
                    resolved.missing = true;
                } else if (row.contains(QStringLiteral("detailsError")) && !row.value(QStringLiteral("detailsError")).toString().isEmpty()) {
                    resolved.failed = true;
                    resolved.error = row.value(QStringLiteral("detailsError")).toString();
                } else {
                    resolved.flow_resolved = true;
                    resolved.flow = row.value(QStringLiteral("flow")).toMap();
                    resolved.raw_transaction = row.value(QStringLiteral("rawTransaction")).toString();
                    resolved.can_bump = row.value(QStringLiteral("canBump")).toBool();
                }
                if (on_done) on_done(resolved);
                return true;
            }

            bool checkBumpEligibility(const QString& txid,
                                      std::function<void(bool can_bump)> on_done) override
            {
                if (!m_model || m_model->m_stopped || txid.isEmpty()) return false;
                ++m_model->m_bump_check_calls;
                const QVariantMap row = m_model->rowForTxid(txid);
                if (row.isEmpty()) return false;
                if (on_done) on_done(row.value(QStringLiteral("canBump")).toBool());
                return true;
            }

            void cancel() override
            {
                if (m_cancelled) {
                    *m_cancelled = true;
                    m_cancelled.reset();
                }
            }

        private:
            QPointer<MockTransactionActivityModel> m_model;
            std::shared_ptr<bool> m_cancelled;
        };

        if (m_stopped) return nullptr;
        return std::make_unique<MockDetailTask>(this);
    }
    QMetaObject::Connection observeDetailSource(
        TransactionActivityDetails* observer,
        std::function<void(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details)> on_changed) override
    {
        return connect(this, &MockTransactionActivityModel::detailSourceUpdated, observer, std::move(on_changed));
    }

    Q_INVOKABLE void finishDetailLookupMissing()
    {
        const auto pending = std::exchange(m_pending_lookups, {});
        for (const auto& entry : pending) {
            if (!entry.cancelled || *entry.cancelled) continue;
            TransactionActivityDetailsSource::ResolvedDetail resolved;
            resolved.missing = true;
            *entry.cancelled = true;
            if (entry.on_done) entry.on_done(resolved);
        }
    }
    Q_INVOKABLE void finishDetailLookupError(const QString& error)
    {
        const auto pending = std::exchange(m_pending_lookups, {});
        for (const auto& entry : pending) {
            if (!entry.cancelled || *entry.cancelled) continue;
            TransactionActivityDetailsSource::ResolvedDetail resolved;
            resolved.failed = true;
            resolved.error = error;
            *entry.cancelled = true;
            if (entry.on_done) entry.on_done(resolved);
        }
    }
    Q_INVOKABLE int detailResolveCalls() const { return m_detail_resolve_calls; }
    Q_INVOKABLE int bumpCheckCalls() const { return m_bump_check_calls; }
    Q_INVOKABLE void resetDetailLookupCalls()
    {
        m_detail_resolve_calls = 0;
        m_bump_check_calls = 0;
    }
    Q_INVOKABLE void resetDetailRequests()
    {
        m_detail_missing = false;
        m_detail_error.clear();
        m_defer_detail_lookup = false;
        m_stopped = false;
        m_pending_lookups.clear();
        m_detail_resolve_calls = 0;
        m_bump_check_calls = 0;
    }
    Q_INVOKABLE QString rawTransaction(const QString& txid) const { return rowForTxid(txid).value("rawTransaction").toString(); }
    Q_INVOKABLE bool hasTransaction(const QString& txid) const
    {
        ++m_menu_lookup_calls;
        for (const auto& row : m_rows) {
            const auto map = row.toMap();
            if (map.value("txid").toString() == txid && !map.value("isPendingRequest").toBool()) return true;
        }
        return false;
    }
    Q_INVOKABLE bool canRebroadcastTransaction(const QString& txid) const
    {
        ++m_menu_lookup_calls;
        for (const auto& row : m_rows) {
            const auto map = row.toMap();
            if (map.value("txid").toString() == txid && !map.value("isPendingRequest").toBool()) {
                return map.value("canRebroadcast").toBool();
            }
        }
        return false;
    }
    Q_INVOKABLE int menuLookupCalls() const { return m_menu_lookup_calls; }
    Q_INVOKABLE void resetMenuLookupCalls() { m_menu_lookup_calls = 0; }
    Q_INVOKABLE QString paymentRequestUri(const QString& request_id) const
    {
        for (const auto& row : m_rows) if (row.toMap().value("requestId").toString() == request_id) return row.toMap().value("uri").toString();
        return {};
    }
Q_SIGNALS:
    void countChanged();
    void detailSourceUpdated(const QSet<QString>& changed_txids, bool reload_all, bool resolve_details);
private:
    QVariantMap rowForTxid(const QString& txid) const
    {
        if (txid.isEmpty()) return {};
        for (const auto& row : m_rows) {
            const auto map = row.toMap();
            if (map.value(QStringLiteral("txid")).toString() == txid
                && !map.value(QStringLiteral("isPendingRequest")).toBool()) {
                return map;
            }
        }
        return {};
    }
    struct PendingLookup {
        QString txid;
        std::shared_ptr<bool> cancelled;
        std::function<void(const ResolvedDetail&)> on_done;
    };
    QList<PendingLookup> m_pending_lookups;
    QList<QPointer<QObject>> m_tracked_details;
    bool m_defer_detail_lookup{false};
    bool m_stopped{false};
    QVariantList m_rows;
    bool m_loading{false};
    QString m_load_error;
    bool m_detail_missing{false};
    QString m_detail_error;
    int m_detail_resolve_calls{0};
    int m_bump_check_calls{0};
    mutable int m_menu_lookup_calls{0};
};

class MockActivityFilterProxyModel : public QSortFilterProxyModel
{
    Q_OBJECT
    Q_PROPERTY(QString lastExportPath MEMBER lastExportPath)
    Q_PROPERTY(bool exportPending MEMBER exportPending NOTIFY exportPendingChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY searchTextChanged)
    Q_PROPERTY(DateFilter dateFilter READ dateFilter WRITE setDateFilter NOTIFY dateFilterChanged)
    Q_PROPERTY(TypeFilter typeFilter READ typeFilter WRITE setTypeFilter NOTIFY typeFilterChanged)
    Q_PROPERTY(QList<int> typeFilters READ typeFilters WRITE setTypeFilters NOTIFY typeFiltersChanged)
    Q_PROPERTY(int displayUnit READ displayUnit WRITE setDisplayUnit NOTIFY displayUnitChanged)
    Q_PROPERTY(qint64 minAmount READ minAmount WRITE setMinAmount NOTIFY minAmountChanged)
    Q_PROPERTY(qint64 maxAmount READ maxAmount WRITE setMaxAmount NOTIFY maxAmountChanged)
    Q_PROPERTY(qint64 availableMaxAmount READ availableMaxAmount NOTIFY availableMaxAmountChanged)
    Q_PROPERTY(QDate rangeStart READ rangeStart NOTIFY rangeChanged)
    Q_PROPERTY(QDate rangeEnd READ rangeEnd NOTIFY rangeChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int transactionCount READ transactionCount NOTIFY countChanged)
    Q_PROPERTY(int requestCount READ requestCount NOTIFY countChanged)
    Q_PROPERTY(qint64 pendingBalanceSat READ pendingBalanceSat NOTIFY pendingBalanceChanged)
    Q_PROPERTY(QString pendingBalance READ pendingBalance NOTIFY pendingBalanceChanged)
    Q_PROPERTY(GroupBy groupBy READ groupBy WRITE setGroupBy NOTIFY groupByChanged)

public:
    enum DateFilter {
        DateAll,
        Today,
        ThisWeek,
        ThisMonth,
        ThisYear,
        CustomRange
    };
    Q_ENUM(DateFilter)

    enum TypeFilter {
        TypeAll,
        Received,
        Sent,
        SentToSelf,
        Mined,
        Other,
        PaymentRequest,
        Multiple,
        Consolidation,
        Split
    };
    Q_ENUM(TypeFilter)

    enum GroupBy { Month, Day };
    Q_ENUM(GroupBy)
    enum SectionRole { SectionKeyRole = Qt::UserRole + 200, SectionLabelRole, DateTimeLabelRole };
    GroupBy groupBy() const { return m_group_by; }
    void setGroupBy(GroupBy group)
    {
        if (group == m_group_by) return;
        m_group_by = group;
        if (rowCount()) Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0));
        Q_EMIT groupByChanged();
    }
    bool grouped() const { return qobject_cast<MockTransactionActivityModel*>(sourceModel()); }
    QVariant namedData(const QModelIndex& index, const QByteArray& name) const
    {
        const auto roles = index.model()->roleNames();
        return index.data(roles.key(name, -1));
    }
    int requestCount() const
    {
        int count{0};
        for (int i = 0; i < rowCount(); ++i) count += namedData(mapToSource(index(i, 0)), "isPendingRequest").toBool();
        return count;
    }
    int transactionCount() const { return rowCount() - requestCount(); }
    qint64 pendingBalanceSat() const
    {
        qint64 total{0};
        if (!grouped()) return total;
        for (int i = 0; i < rowCount(); ++i) {
            const auto row = mapToSource(index(i, 0));
            if (namedData(row, "isPending").toBool() && !namedData(row, "isPendingRequest").toBool()) {
                total += namedData(row, "netAmountSat").toLongLong();
            }
        }
        return total;
    }
    QString pendingBalance() const
    {
        MockBitcoinAmount amount;
        amount.setUnit(static_cast<MockBitcoinAmount::Unit>(m_display_unit));
        amount.setSatoshi(pendingBalanceSat());
        return (pendingBalanceSat() > 0 ? QStringLiteral("+") : QString{}) + amount.displayWithUnit();
    }

    explicit MockActivityFilterProxyModel(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent)
    {
        connect(this, &QAbstractItemModel::rowsInserted, this, &MockActivityFilterProxyModel::countChanged);
        connect(this, &QAbstractItemModel::rowsRemoved, this, &MockActivityFilterProxyModel::countChanged);
        connect(this, &QAbstractItemModel::modelReset, this, &MockActivityFilterProxyModel::countChanged);
        connect(this, &QAbstractItemModel::layoutChanged, this, &MockActivityFilterProxyModel::countChanged);
        connect(this, &MockActivityFilterProxyModel::countChanged, this, &MockActivityFilterProxyModel::pendingBalanceChanged);
        connect(this, &QAbstractItemModel::dataChanged, this, &MockActivityFilterProxyModel::pendingBalanceChanged);
        connect(this, &MockActivityFilterProxyModel::displayUnitChanged, this, &MockActivityFilterProxyModel::pendingBalanceChanged);
    }

    QHash<int, QByteArray> roleNames() const override
    {
        auto roles = sourceModel() ? sourceModel()->roleNames() : QHash<int, QByteArray>{};
        if (grouped()) {
            roles.insert(SectionKeyRole, "sectionKey");
            roles.insert(SectionLabelRole, "sectionLabel");
            roles.insert(DateTimeLabelRole, "dateTimeLabel");
        }
        return roles;
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (grouped() && (role == SectionKeyRole || role == SectionLabelRole || role == DateTimeLabelRole)) {
            const auto source = mapToSource(index);
            const bool pending = namedData(source, "isPending").toBool();
            const auto date = QDateTime::fromSecsSinceEpoch(namedData(source, "timestamp").toLongLong());
            if (role == DateTimeLabelRole) return date.toString(m_group_by == Day && !pending ? "h:mm AP" : "MMM d, h:mm AP");
            if (pending) return QStringLiteral("Pending");
            return date.toString(m_group_by == Day ? "MMMM d, yyyy" : "MMMM yyyy");
        }
        return QSortFilterProxyModel::data(index, role);
    }

    void setSourceModel(QAbstractItemModel* source_model) override
    {
        if (sourceModel() == source_model) return;
        for (const auto& connection : m_source_connections) disconnect(connection);
        m_source_connections.clear();
        QSortFilterProxyModel::setSourceModel(source_model);
        if (source_model) {
            m_source_connections << connect(source_model, &QAbstractItemModel::modelReset, this, &MockActivityFilterProxyModel::availableMaxAmountChanged);
            m_source_connections << connect(source_model, &QAbstractItemModel::rowsInserted, this, &MockActivityFilterProxyModel::availableMaxAmountChanged);
            m_source_connections << connect(source_model, &QAbstractItemModel::rowsRemoved, this, &MockActivityFilterProxyModel::availableMaxAmountChanged);
            m_source_connections << connect(source_model, &QAbstractItemModel::dataChanged, this, &MockActivityFilterProxyModel::availableMaxAmountChanged);
        }
        Q_EMIT availableMaxAmountChanged();
        if (grouped()) sort(0, Qt::DescendingOrder);
        Q_EMIT countChanged();
    }

    QString searchText() const { return m_search_text; }
    void setSearchText(const QString& search_text)
    {
        if (m_search_text == search_text) return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
#endif
        m_search_text = search_text;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
        invalidateFilter();
#endif
        Q_EMIT searchTextChanged();
        Q_EMIT countChanged();
    }

    DateFilter dateFilter() const { return m_date_filter; }
    void setDateFilter(DateFilter date_filter)
    {
        if (m_date_filter == date_filter) return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
#endif
        m_date_filter = date_filter;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
        invalidateFilter();
#endif
        Q_EMIT dateFilterChanged();
        Q_EMIT countChanged();
    }

    TypeFilter typeFilter() const { return m_type_filters.isEmpty() ? TypeAll : static_cast<TypeFilter>(m_type_filters.first()); }
    QList<int> typeFilters() const { return m_type_filters; }
    void setTypeFilter(TypeFilter type) { setTypeFilters(type == TypeAll ? QList<int>{} : QList<int>{type}); }
    void setTypeFilters(const QList<int>& types)
    {
        QList<int> normalized;
        for (int type : types) {
            if (type > TypeAll && type <= Split && !normalized.contains(type)) normalized.append(type);
        }
        std::sort(normalized.begin(), normalized.end());
        if (m_type_filters == normalized) return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
#endif
        m_type_filters = normalized;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
        invalidateFilter();
#endif
        Q_EMIT typeFilterChanged();
        Q_EMIT typeFiltersChanged();
        Q_EMIT countChanged();
    }

    int displayUnit() const { return m_display_unit; }
    void setDisplayUnit(int display_unit)
    {
        if (m_display_unit == display_unit) return;
        m_display_unit = display_unit;
        Q_EMIT displayUnitChanged();
    }

    qint64 minAmount() const { return m_min_amount; }
    qint64 maxAmount() const { return m_max_amount; }
    void setMinAmount(qint64 value) { setAmountRange(value, m_max_amount); }
    void setMaxAmount(qint64 value) { setAmountRange(m_min_amount, value); }
    Q_INVOKABLE bool setAmountRange(qint64 minimum, qint64 maximum)
    {
        // Negative bounds are unset; an inverted range must not hide all activity.
        minimum = minimum < 0 ? -1 : minimum;
        maximum = maximum < 0 ? -1 : maximum;
        if (minimum >= 0 && maximum >= 0 && minimum > maximum) return false;
        const bool min_changed = m_min_amount != minimum;
        const bool max_changed = m_max_amount != maximum;
        if (!min_changed && !max_changed) return true;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
#endif
        m_min_amount = minimum;
        m_max_amount = maximum;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
        invalidateFilter();
#endif
        if (min_changed) Q_EMIT minAmountChanged();
        if (max_changed) Q_EMIT maxAmountChanged();
        Q_EMIT countChanged();
        return true;
    }

    qint64 availableMaxAmount() const
    {
        qint64 result{0};
        if (sourceModel()) for (int i = 0; i < sourceModel()->rowCount(); ++i) {
            const auto row = sourceModel()->index(i, 0);
            if (!namedData(row, "isPendingRequest").toBool()) result = qMax(result, qAbs(namedData(row, "netAmountSat").toLongLong()));
        }
        return result;
    }

    QDate rangeStart() const { return m_range_start; }
    QDate rangeEnd() const { return m_range_end; }

    Q_INVOKABLE bool applyCustomRange(const QString& start_iso, const QString& end_iso)
    {
        const QDate start = QDate::fromString(start_iso, Qt::ISODate);
        const QDate end = QDate::fromString(end_iso, Qt::ISODate);
        if (!start.isValid() || !end.isValid() || start > end) return false;

        const bool range_changed = start != m_range_start || end != m_range_end;
        const bool filter_changed = m_date_filter != CustomRange;
        if (!range_changed && !filter_changed) return true;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
#endif
        m_range_start = start;
        m_range_end = end;
        m_date_filter = CustomRange;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
        invalidateFilter();
#endif

        if (range_changed) Q_EMIT rangeChanged();
        if (filter_changed) Q_EMIT dateFilterChanged();
        Q_EMIT countChanged();
        return true;
    }

    int count() const { return rowCount(); }

    QString lastExportPath;
    bool exportPending{false};
    Q_INVOKABLE void exportCsv(const QString& path)
    {
        if (exportPending) return;
        lastExportPath = path;
        exportPending = true;
        Q_EMIT exportPendingChanged();
    }

    Q_INVOKABLE void finishExport(bool success)
    {
        exportPending = false;
        Q_EMIT exportPendingChanged();
        Q_EMIT exportFinished(success);
    }

    bool matchesTypes(const QModelIndex& row) const
    {
        using Model = MockTransactionActivityModel;
        if (m_type_filters.isEmpty()) return true;
        const bool request = namedData(row, "isPendingRequest").toBool();
        const int kind = namedData(row, "activityType").toInt();
        for (int type : m_type_filters) {
            if (type == PaymentRequest && (request || namedData(row, "hasPaymentRequest").toBool())) return true;
            if (request) continue;
            if ((type == Multiple && kind == Model::Multiple) || (type == Consolidation && kind == Model::Consolidation)
                || (type == Split && kind == Model::Split) || (type == Mined && kind == Model::Mined)
                || (type == Other && kind == Model::Other) || (type == SentToSelf && (kind == Model::InternalTransfer || kind == Model::Consolidation || kind == Model::Split))) return true;
            if (type == Sent || type == Received) {
                if ((type == Sent && kind == Model::Send) || (type == Received && kind == Model::Receive)) return true;
                for (const auto& action : namedData(row, "actions").toList()) {
                    if (action.toMap().value("direction").toInt() == (type == Sent ? Model::SendAction : Model::ReceiveAction)) return true;
                }
            }
        }
        return false;
    }

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const override
    {
        if (grouped()) {
            const auto row = sourceModel()->index(source_row, 0, source_parent);
            QString search = namedData(row, "label").toString() + namedData(row, "address").toString() + namedData(row, "txid").toString();
            for (const auto& action : namedData(row, "actions").toList()) search += action.toMap().value("label").toString() + action.toMap().value("address").toString();
            return search.contains(m_search_text.trimmed(), Qt::CaseInsensitive)
                && (m_min_amount < 0 || qAbs(namedData(row, "netAmountSat").toLongLong()) >= m_min_amount)
                && (m_max_amount < 0 || qAbs(namedData(row, "netAmountSat").toLongLong()) <= m_max_amount)
                && matchesTypes(row) && m_date_filter == DateAll;
        }
        Q_UNUSED(source_row);
        Q_UNUSED(source_parent);
        return m_search_text.trimmed().isEmpty() &&
            m_date_filter == DateAll &&
            m_type_filters.isEmpty();
    }

    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override
    {
        if (!grouped()) return QSortFilterProxyModel::lessThan(left, right);
        const bool a = namedData(left, "isPending").toBool(), b = namedData(right, "isPending").toBool();
        if (a != b) return !a;
        return namedData(left, "timestamp").toLongLong() < namedData(right, "timestamp").toLongLong();
    }

Q_SIGNALS:
    void exportPendingChanged();
    void exportFinished(bool success);
    void searchTextChanged();
    void dateFilterChanged();
    void typeFilterChanged();
    void typeFiltersChanged();
    void displayUnitChanged();
    void minAmountChanged();
    void maxAmountChanged();
    void availableMaxAmountChanged();
    void rangeChanged();
    void countChanged();

    void groupByChanged();
    void pendingBalanceChanged();

private:
    QString m_search_text;
    GroupBy m_group_by{Month};
    DateFilter m_date_filter{DateAll};
    QList<int> m_type_filters;
    QList<QMetaObject::Connection> m_source_connections;
    int m_display_unit{0};
    qint64 m_min_amount{-1};
    qint64 m_max_amount{-1};
    QDate m_range_start;
    QDate m_range_end;
};

class MockDesktopWindowBehaviorModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool desktopPlatform READ desktopPlatform CONSTANT)
    Q_PROPERTY(bool desktopNotifications MEMBER m_desktop_notifications NOTIFY desktopNotificationsChanged)
    Q_PROPERTY(bool showTrayIcon READ showTrayIcon WRITE setShowTrayIcon NOTIFY showTrayIconChanged)
    Q_PROPERTY(bool minimizeToTray READ minimizeToTray WRITE setMinimizeToTray NOTIFY minimizeToTrayChanged)
    Q_PROPERTY(bool minimizeOnClose READ minimizeOnClose WRITE setMinimizeOnClose NOTIFY minimizeOnCloseChanged)

public:
    bool desktopPlatform() const { return m_desktop_platform; }

    bool showTrayIcon() const { return m_show_tray_icon; }
    void setShowTrayIcon(bool show) {
        if (m_show_tray_icon == show) return;
        m_show_tray_icon = show;
        if (!show && m_minimize_to_tray) {
            setMinimizeToTray(false);
        }
        Q_EMIT showTrayIconChanged(show);
    }

    bool minimizeToTray() const { return m_minimize_to_tray; }
    void setMinimizeToTray(bool minimize) {
        if (!m_show_tray_icon && minimize) return;
        if (m_minimize_to_tray == minimize) return;
        m_minimize_to_tray = minimize;
        Q_EMIT minimizeToTrayChanged(minimize);
    }

    bool minimizeOnClose() const { return m_minimize_on_close; }
    void setMinimizeOnClose(bool minimize) {
        if (m_minimize_on_close == minimize) return;
        m_minimize_on_close = minimize;
        Q_EMIT minimizeOnCloseChanged(minimize);
    }

    Q_INVOKABLE bool shouldHideToTrayOnMinimize() const {
        return m_desktop_platform && m_show_tray_icon && m_minimize_to_tray;
    }
    Q_INVOKABLE bool shouldMinimizeWindowOnClose() const {
        return m_desktop_platform && m_minimize_on_close;
    }

Q_SIGNALS:
    void desktopNotificationsChanged();
    void showTrayIconChanged(bool show);
    void minimizeToTrayChanged(bool minimize);
    void minimizeOnCloseChanged(bool minimize);

private:
    bool m_desktop_platform{true};
    bool m_desktop_notifications{false};
    bool m_show_tray_icon{true};
    bool m_minimize_to_tray{false};
    bool m_minimize_on_close{false};
};

class MockDebugLogModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool hasMoreLines READ hasMoreLines NOTIFY hasMoreLinesChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(bool warningsAndErrorsOnly READ warningsAndErrorsOnly WRITE setWarningsAndErrorsOnly NOTIFY warningsAndErrorsOnlyChanged)
    Q_PROPERTY(QString openError READ openError NOTIFY openErrorChanged)
    Q_PROPERTY(bool logAvailable READ logAvailable NOTIFY logAvailableChanged)
    Q_PROPERTY(bool canOpenLogFile READ canOpenLogFile NOTIFY canOpenLogFileChanged)
    Q_PROPERTY(bool fileLoggingEnabled READ fileLoggingEnabled NOTIFY fileLoggingEnabledChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int loadMoreCalls READ loadMoreCalls NOTIFY loadMoreCallsChanged)
    Q_PROPERTY(int openLogFileCalls READ openLogFileCalls NOTIFY openLogFileCallsChanged)

public:
    enum Role {
        MessageRole = Qt::UserRole + 1,
        TimestampRole,
        IsErrorRole,
        IsWarningRole,
    };
    Q_ENUM(Role)

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_rows.size();
    }

    int count() const { return m_rows.size(); }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
        const Row& row = m_rows.at(index.row());
        switch (role) {
        case MessageRole: return row.message;
        case TimestampRole: return row.timestamp;
        case IsErrorRole: return row.is_error;
        case IsWarningRole: return row.is_warning;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {MessageRole, "message"},
            {TimestampRole, "timestamp"},
            {IsErrorRole, "isError"},
            {IsWarningRole, "isWarning"},
        };
    }

    bool active() const { return m_active; }
    void setActive(bool active)
    {
        if (m_active == active) return;
        m_active = active;
        Q_EMIT activeChanged();
    }

    bool hasMoreLines() const { return m_has_more_lines; }
    QString filter() const { return m_filter; }
    void setFilter(const QString& filter)
    {
        if (m_filter == filter) return;
        m_filter = filter;
        Q_EMIT filterChanged();
    }
    QString openError() const { return m_open_error; }
    bool logAvailable() const { return m_log_available; }
    Q_INVOKABLE void setLogAvailable(bool available)
    {
        if (m_log_available == available) return;
        m_log_available = available;
        Q_EMIT logAvailableChanged();
        setCanOpenLogFile(available);
    }
    bool canOpenLogFile() const { return m_can_open_log_file; }
    Q_INVOKABLE void setCanOpenLogFile(bool can_open)
    {
        if (m_can_open_log_file == can_open) return;
        m_can_open_log_file = can_open;
        Q_EMIT canOpenLogFileChanged();
    }
    bool fileLoggingEnabled() const { return m_file_logging_enabled; }
    Q_INVOKABLE void setFileLoggingEnabled(bool enabled)
    {
        if (m_file_logging_enabled == enabled) return;
        m_file_logging_enabled = enabled;
        Q_EMIT fileLoggingEnabledChanged();
    }
    bool warningsAndErrorsOnly() const { return m_warnings_and_errors_only; }
    void setWarningsAndErrorsOnly(bool warnings_and_errors_only)
    {
        if (m_warnings_and_errors_only == warnings_and_errors_only) return;
        m_warnings_and_errors_only = warnings_and_errors_only;
        Q_EMIT warningsAndErrorsOnlyChanged();
    }
    int loadMoreCalls() const { return m_load_more_calls; }
    int openLogFileCalls() const { return m_open_log_file_calls; }

    Q_INVOKABLE void refresh(bool = false) {}
    Q_INVOKABLE void loadMore()
    {
        ++m_load_more_calls;
        Q_EMIT loadMoreCallsChanged();
        prependRowsForTest(20);
        setHasMoreLinesForTest(false);
    }
    Q_INVOKABLE bool openLogFile()
    {
        ++m_open_log_file_calls;
        Q_EMIT openLogFileCallsChanged();
        const QString next = m_open_result ? QString{} : m_pending_error;
        if (m_open_error != next) {
            m_open_error = next;
            Q_EMIT openErrorChanged();
        }
        return m_open_result;
    }
    Q_INVOKABLE void setOpenLogFileResult(bool ok, const QString& error)
    {
        m_open_result = ok;
        m_pending_error = error;
    }
    Q_INVOKABLE void clearOpenError()
    {
        if (m_open_error.isEmpty()) return;
        m_open_error.clear();
        Q_EMIT openErrorChanged();
    }
    Q_INVOKABLE void reset()
    {
        m_open_result = true;
        m_pending_error.clear();
        setLogAvailable(true);
        setCanOpenLogFile(true);
        setFileLoggingEnabled(true);
        if (!m_open_error.isEmpty()) {
            m_open_error.clear();
            Q_EMIT openErrorChanged();
        }
    }

    Q_INVOKABLE void resetForTest(int count, bool has_more_lines)
    {
        m_filter.clear();
        m_warnings_and_errors_only = false;
        beginResetModel();
        m_rows.clear();
        m_rows.reserve(count);
        for (int i = 0; i < count; ++i) {
            m_rows.append(makeRow(QStringLiteral("entry-%1").arg(i)));
        }
        endResetModel();
        m_next_new_row = 0;
        m_next_old_row = count;
        m_load_more_calls = 0;
        m_open_log_file_calls = 0;
        Q_EMIT countChanged();
        Q_EMIT filterChanged();
        Q_EMIT warningsAndErrorsOnlyChanged();
        Q_EMIT loadMoreCallsChanged();
        Q_EMIT openLogFileCallsChanged();
        setHasMoreLinesForTest(has_more_lines);
    }

    Q_INVOKABLE void prependRowsForTest(int count)
    {
        if (count <= 0) return;

        QList<Row> added;
        added.reserve(count);
        for (int i = 0; i < count; ++i) {
            added.append(makeRow(QStringLiteral("old-%1").arg(m_next_old_row++)));
        }

        beginInsertRows(QModelIndex(), 0, count - 1);
        for (int i = count - 1; i >= 0; --i) {
            m_rows.prepend(std::move(added[i]));
        }
        endInsertRows();
        Q_EMIT countChanged();
        Q_EMIT newLinesAdded(count);
    }

    Q_INVOKABLE void appendRowsForTest(int count)
    {
        if (count <= 0) return;

        const int first = m_rows.size();
        beginInsertRows(QModelIndex(), first, first + count - 1);
        for (int i = 0; i < count; ++i) {
            m_rows.append(makeRow(QStringLiteral("new-%1").arg(m_next_new_row++)));
        }
        endInsertRows();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void removeRowsFromEndForTest(int count)
    {
        count = std::min<int>(count, m_rows.size());
        if (count <= 0) return;

        const int first = m_rows.size() - count;
        beginRemoveRows(QModelIndex(), first, m_rows.size() - 1);
        m_rows.remove(first, count);
        endRemoveRows();
        Q_EMIT countChanged();
    }

    Q_INVOKABLE void prependAndPruneRowsForTest(int prepend_count, int prune_count)
    {
        prependRowsForTest(prepend_count);
        removeRowsFromEndForTest(prune_count);
    }

    Q_INVOKABLE void prependAndAppendRowsForTest(int prepend_count,
                                                 int append_count,
                                                 bool prepend_first)
    {
        if (prepend_first) {
            prependRowsForTest(prepend_count);
            appendRowsForTest(append_count);
        } else {
            appendRowsForTest(append_count);
            prependRowsForTest(prepend_count);
        }
    }

    Q_INVOKABLE void setMessageForTest(int row, const QString& message)
    {
        if (row < 0 || row >= m_rows.size() || m_rows.at(row).message == message) return;
        m_rows[row].message = message;
        const QModelIndex changed_index = index(row, 0);
        Q_EMIT dataChanged(changed_index, changed_index, {MessageRole});
    }

    Q_INVOKABLE void setStructuredFieldsForTest(int row,
                                                bool is_error,
                                                const QString& timestamp)
    {
        if (row < 0 || row >= m_rows.size()) return;
        Row& item = m_rows[row];
        item.is_error = is_error;
        item.is_warning = false;
        item.timestamp = timestamp;
        const QModelIndex changed_index = index(row, 0);
        Q_EMIT dataChanged(changed_index, changed_index,
                           {IsErrorRole, IsWarningRole, TimestampRole});
    }

    Q_INVOKABLE void setWarningForTest(int row, bool is_warning)
    {
        if (row < 0 || row >= m_rows.size()) return;
        Row& item = m_rows[row];
        item.is_warning = is_warning;
        if (is_warning) item.is_error = false;
        const QModelIndex changed_index = index(row, 0);
        Q_EMIT dataChanged(changed_index, changed_index, {IsErrorRole, IsWarningRole});
    }

    Q_INVOKABLE QString messageAt(int row) const
    {
        if (row < 0 || row >= m_rows.size()) return {};
        return m_rows.at(row).message;
    }

    Q_INVOKABLE void setHasMoreLinesForTest(bool has_more_lines)
    {
        if (m_has_more_lines == has_more_lines) return;
        m_has_more_lines = has_more_lines;
        Q_EMIT hasMoreLinesChanged();
    }

Q_SIGNALS:
    void activeChanged();
    void hasMoreLinesChanged();
    void filterChanged();
    void warningsAndErrorsOnlyChanged();
    void openErrorChanged();
    void logAvailableChanged();
    void canOpenLogFileChanged();
    void fileLoggingEnabledChanged();
    void newLinesAdded(int count);
    void countChanged();
    void loadMoreCallsChanged();
    void openLogFileCallsChanged();

private:
    struct Row {
        QString message;
        QString timestamp;
        bool is_error{false};
        bool is_warning{false};
    };

    static Row makeRow(const QString& message)
    {
        return Row{
            message,
            QStringLiteral("15:42:08"),
            false,
            false,
        };
    }

    bool m_active{false};
    bool m_has_more_lines{false};
    QString m_filter;
    bool m_warnings_and_errors_only{false};
    QList<Row> m_rows;
    int m_load_more_calls{0};
    int m_open_log_file_calls{0};
    int m_next_new_row{0};
    int m_next_old_row{0};
    QString m_open_error;
    QString m_pending_error;
    bool m_open_result{true};
    bool m_log_available{true};
    bool m_can_open_log_file{true};
    bool m_file_logging_enabled{true};
};

class MockDesktopTrayIconController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(bool visible MEMBER m_visible NOTIFY visibleChanged)
    Q_PROPERTY(bool notificationsAvailable MEMBER m_notifications_available NOTIFY notificationsAvailableChanged)
    Q_PROPERTY(bool windowVisible MEMBER m_window_visible NOTIFY windowVisibleChanged)
    Q_PROPERTY(int showMainWindowCalls READ showMainWindowCalls NOTIFY showMainWindowCallsChanged)

public:
    bool supported() const { return false; }
    int showMainWindowCalls() const { return m_show_main_window_calls; }
    Q_INVOKABLE void showMainWindow()
    {
        ++m_show_main_window_calls;
        m_window_visible = true;
        Q_EMIT showMainWindowCallsChanged();
        Q_EMIT windowVisibleChanged();
    }
    Q_INVOKABLE void hideMainWindow() { m_window_visible = false; Q_EMIT windowVisibleChanged(); }
    Q_INVOKABLE void reset()
    {
        m_show_main_window_calls = 0;
        Q_EMIT showMainWindowCallsChanged();
    }
    Q_INVOKABLE void requestQuitForTest() { Q_EMIT quitRequested(); }

Q_SIGNALS:
    void visibleChanged();
    void notificationsAvailableChanged();
    void windowVisibleChanged();
    void showMainWindowCallsChanged();
    void showRequested();
    void hideRequested();
    void quitRequested();

private:
    bool m_visible{false};
    bool m_notifications_available{false};
    bool m_window_visible{true};
    int m_show_main_window_calls{0};
};

//! Stands in for QmlQuitHandler, which only reacts to a QEvent::Quit.
class MockQuitHandler : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE void requestQuitForTest() { Q_EMIT quitRequested(); }

Q_SIGNALS:
    void quitRequested();
};

//! The production queue, filled from QML because tests have no command line.
class TestPaymentUriHandler : public PaymentUriHandler
{
    Q_OBJECT

public:
    Q_INVOKABLE void queueForTest(const QString& uri) { queueRequest(uri); }
    Q_INVOKABLE void clearForTest() { resetState(); }
};

class MockRpcOutputModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        TimestampRole = Qt::UserRole + 1,
        ContentRole,
        PlainContentRole,
        CategoryRole,
        EntryRole,
        CommandRole,
        WalletNameRole,
    };

    int count() const { return m_rows.size(); }
    int rowCount(const QModelIndex& parent = QModelIndex{}) const override
    {
        return parent.isValid() ? 0 : count();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= count()) return {};
        return get(index.row()).value(QString::fromLatin1(roleNames().value(role)));
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {
            {TimestampRole, "timestamp"},
            {ContentRole, "content"},
            {PlainContentRole, "plainContent"},
            {CategoryRole, "category"},
            {EntryRole, "entry"},
            {CommandRole, "command"},
            {WalletNameRole, "walletName"},
        };
    }

    Q_INVOKABLE QVariantMap get(int row) const
    {
        if (row < 0 || row >= count()) return {};
        return m_rows.at(row);
    }

    Q_INVOKABLE QString plainTextAt(int row) const
    {
        return get(row).value(QStringLiteral("plainContent")).toString();
    }

    void appendEntry(int category, const QString& text, const QString& command,
                     const QString& wallet_name = {})
    {
        const QStringList lines = text.split(QLatin1Char('\n'));
        beginInsertRows({}, count(), count() + lines.size() - 1);
        for (int i = 0; i < lines.size(); ++i) {
            m_rows.append(QVariantMap{
                {QStringLiteral("timestamp"), i == 0 ? QStringLiteral("12:00:00") : QString{}},
                {QStringLiteral("content"), lines.at(i).toHtmlEscaped()},
                {QStringLiteral("plainContent"), lines.at(i)},
                {QStringLiteral("category"), category},
                {QStringLiteral("entry"), m_next_entry},
                {QStringLiteral("command"), command},
                {QStringLiteral("walletName"), wallet_name},
            });
        }
        ++m_next_entry;
        endInsertRows();
        Q_EMIT countChanged();
    }

    void appendRawHtml(int category, const QString& html, const QString& plain)
    {
        beginInsertRows({}, count(), count());
        m_rows.append(QVariantMap{
            {QStringLiteral("timestamp"), QStringLiteral("12:00:00")},
            {QStringLiteral("content"), html},
            {QStringLiteral("plainContent"), plain},
            {QStringLiteral("category"), category},
            {QStringLiteral("entry"), m_next_entry++},
            {QStringLiteral("command"), QString{}},
            {QStringLiteral("walletName"), QString{}},
        });
        endInsertRows();
        Q_EMIT countChanged();
    }

    void removeFront(int count)
    {
        count = std::min(count, int(m_rows.size()));
        if (count <= 0) return;
        beginRemoveRows({}, 0, count - 1);
        m_rows.remove(0, count);
        endRemoveRows();
        Q_EMIT countChanged();
    }

    void clear()
    {
        beginResetModel();
        m_rows.clear();
        endResetModel();
        Q_EMIT countChanged();
    }

Q_SIGNALS:
    void countChanged();

private:
    QList<QVariantMap> m_rows;
    int m_next_entry{0};
};

class MockRpcConsoleModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool executing MEMBER m_executing NOTIFY executingChanged)
    Q_PROPERTY(QStringList availableCommands READ availableCommands CONSTANT)
    Q_PROPERTY(QString recallWarning READ recallWarning NOTIFY recallWarningChanged)
    Q_PROPERTY(QAbstractListModel* outputModel READ outputModel CONSTANT)
    Q_PROPERTY(QString lastSubmittedCommand MEMBER m_last_submitted NOTIFY testStateChanged)
    Q_PROPERTY(QString lastSubmittedWallet MEMBER m_last_wallet NOTIFY testStateChanged)
    Q_PROPERTY(int lastRecalledRow MEMBER m_last_recalled_row NOTIFY testStateChanged)
    Q_PROPERTY(QStringList submittedCommands READ submittedCommands NOTIFY testStateChanged)
    Q_PROPERTY(int submitCalls MEMBER m_submit_calls NOTIFY testStateChanged)
    Q_PROPERTY(int clearCalls MEMBER m_clear_calls NOTIFY testStateChanged)

public:
    MockRpcConsoleModel()
    {
        QQmlEngine::setObjectOwnership(&m_output, QQmlEngine::CppOwnership);
    }
    QStringList availableCommands() const
    {
        return {QStringLiteral("getblockcount"), QStringLiteral("getblockchaininfo"), QStringLiteral("help")};
    }
    QString recallWarning() const { return m_recall_warning; }
    QAbstractListModel* outputModel() { return &m_output; }
    QStringList submittedCommands() const { return m_submitted_commands; }

    Q_INVOKABLE bool submitCommand(const QString& command, const QString& wallet_name = {})
    {
        if (!m_accept_commands) return false;
        if (!m_next_warning.isEmpty()) {
            setRecallWarning(m_next_warning);
            m_next_warning.clear();
            return false;
        }
        setRecallWarning({});
        m_last_submitted = command;
        m_last_wallet = wallet_name;
        m_submitted_commands.append(command);
        ++m_submit_calls;
        Q_EMIT testStateChanged();
        return true;
    }
    Q_INVOKABLE QString recallCommandRow(int row)
    {
        m_last_recalled_row = row;
        Q_EMIT testStateChanged();
        QString command = m_output.get(row).value(QStringLiteral("command")).toString();
        if (command.isEmpty()) return {};
        setRecallWarning({});
        return command;
    }
    Q_INVOKABLE QString browseHistory(int, const QString& current) { return current; }
    Q_INVOKABLE void resetHistoryNavigation() { setRecallWarning({}); }
    Q_INVOKABLE void clear()
    {
        ++m_clear_calls;
        m_output.clear();
        Q_EMIT testStateChanged();
    }

    Q_INVOKABLE void setAcceptCommands(bool accept) { m_accept_commands = accept; }
    Q_INVOKABLE void setNextWarningForTest(const QString& warning) { m_next_warning = warning; }

    Q_INVOKABLE void appendForTest(int category, const QString& text,
                                   const QString& command = {},
                                   const QString& wallet_name = {})
    {
        m_output.appendEntry(category, text, command, wallet_name);
    }

    Q_INVOKABLE void appendRawHtmlForTest(int category, const QString& html, const QString& plain)
    {
        m_output.appendRawHtml(category, html, plain);
    }

    Q_INVOKABLE void trimForTest(int count) { m_output.removeFront(count); }

    Q_INVOKABLE void resetForTest()
    {
        m_output.clear();
        m_executing = false;
        m_accept_commands = true;
        m_next_warning.clear();
        setRecallWarning({});
        m_last_submitted.clear();
        m_last_wallet.clear();
        m_last_recalled_row = -1;
        m_submitted_commands.clear();
        m_submit_calls = 0;
        m_clear_calls = 0;
        Q_EMIT executingChanged();
        Q_EMIT testStateChanged();
    }

Q_SIGNALS:
    void executingChanged();
    void recallWarningChanged();
    void testStateChanged();

private:
    void setRecallWarning(const QString& warning)
    {
        if (m_recall_warning != warning) {
            m_recall_warning = warning;
            Q_EMIT recallWarningChanged();
        }
    }

    MockRpcOutputModel m_output;
    bool m_executing{false};
    bool m_accept_commands{true};
    QString m_next_warning;
    QString m_recall_warning;
    QString m_last_submitted;
    QString m_last_wallet;
    int m_last_recalled_row{-1};
    QStringList m_submitted_commands;
    int m_submit_calls{0};
    int m_clear_calls{0};
};

class TestIconProvider : public QQuickImageProvider
{
public:
    TestIconProvider() : QQuickImageProvider(QQuickImageProvider::Pixmap) {}

    QPixmap requestPixmap(const QString& id, QSize* size, const QSize& requested_size) override
    {
        // The app provider takes "<icon>?color=<rrggbb>"; the color doesn't matter here.
        const QString name = id.section(QLatin1Char('?'), 0, 0);
        const QPixmap pixmap = QIcon(QStringLiteral(":/icons/") +
            (name == QStringLiteral("app") ? QStringLiteral("bitcoin") : name)).pixmap(requested_size);
        if (size) *size = pixmap.size();
        return pixmap;
    }
};

//! Test double for UrlOpener so popup success and failure paths can be driven
//! without launching a browser while still running the production scheme
//! allowlist in UrlOpener::openUrl().
class MockUrlOpener : public UrlOpener
{
    Q_OBJECT

public:
    struct State {
        bool open_result{true};
        QString last_url;
    };

    explicit MockUrlOpener(std::shared_ptr<State> state = std::make_shared<State>(), QObject* parent = nullptr)
        : UrlOpener(parent), m_state(std::move(state))
    {
    }

    std::shared_ptr<State> state() const { return m_state; }

    Q_INVOKABLE void setOpenResult(bool ok) { m_state->open_result = ok; }
    Q_INVOKABLE QString lastUrl() const { return m_state->last_url; }
    Q_INVOKABLE void reset()
    {
        m_state->open_result = true;
        m_state->last_url.clear();
    }

protected:
    bool openExternal(const QUrl& url) const override
    {
        m_state->last_url = url.toString();
        return m_state->open_result;
    }

private:
    std::shared_ptr<State> m_state;
};

// Reads what a screen reader receives for an item. Controls fill in their
// roles, names and states only once an assistive tool attaches. On older Qt
// (6.5 and earlier) activate() only reaches the items that already exist,
// and they don't track later changes, so tests call it after creating items
// and again after changing them.
class TestAccessibility : public QObject
{
    Q_OBJECT

public:
    // Returns whether accessibility is now active. Qt 6.5 and older only
    // notify observers here; without a platform bridge isActive() stays
    // false and controls never fill in their automatic names and states.
    Q_INVOKABLE bool activate()
    {
        QAccessible::setActive(true);
        return QAccessible::isActive();
    }
    Q_INVOKABLE void deactivate() { QAccessible::setActive(false); }
    Q_INVOKABLE QVariantMap info(QObject* object) const
    {
        QVariantMap result;
        QAccessibleInterface* iface = object ? QAccessible::queryAccessibleInterface(object) : nullptr;
        if (!iface) return result;
        const QAccessible::State state = iface->state();
        result[QStringLiteral("role")] = int(iface->role());
        result[QStringLiteral("name")] = iface->text(QAccessible::Name);
        result[QStringLiteral("description")] = iface->text(QAccessible::Description);
        result[QStringLiteral("checkable")] = bool(state.checkable);
        result[QStringLiteral("checked")] = bool(state.checked);
        return result;
    }
};

class TestImage : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE QColor pixelAt(const QImage& image, const QPointF& point, qreal logical_width) const
    {
        if (image.isNull() || logical_width <= 0) return {};
        // The grab has device pixels; the sample point uses item coordinates.
        const qreal ratio = image.width() / logical_width;
        return image.pixelColor(qRound(point.x() * ratio), qRound(point.y() * ratio));
    }
};

// QML can't list a resource folder; the design system test needs the
// shared controls and components to check that each has a showcase entry.
class TestResources : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE QStringList qmlTypes(const QString& folder) const
    {
        QStringList names;
        const QDir dir(QStringLiteral(":/qml/") + folder);
        for (const QFileInfo& info : dir.entryInfoList({QStringLiteral("*.qml")}, QDir::Files, QDir::Name)) {
            names << info.completeBaseName();
        }
        return names;
    }
};

class MockApplicationModels : public QObject
{
    Q_OBJECT
    Q_PROPERTY(MockNodeModel* nodeModel READ nodeModel CONSTANT)
    Q_PROPERTY(MockChainModel* chainModel READ chainModel CONSTANT)
    Q_PROPERTY(MockBlockClockModel* blockClockModel READ blockClockModel CONSTANT)
    Q_PROPERTY(MockOptionsModel* optionsModel READ optionsModel NOTIFY settingsModelsChanged)
    Q_PROPERTY(MockNetworkTrafficTower* networkTrafficTower READ networkTrafficTower CONSTANT)
    Q_PROPERTY(MockNetworkStatusModel* networkStatusModel READ networkStatusModel CONSTANT)
    Q_PROPERTY(MockPeerTableModel* peerTableModel READ peerTableModel CONSTANT)
    Q_PROPERTY(MockPeerListModelProxy* peerListModelProxy READ peerListModelProxy CONSTANT)
    Q_PROPERTY(MockBanListModel* banListModel READ banListModel CONSTANT)
    Q_PROPERTY(MockDebugLogModel* debugLogModel READ debugLogModel CONSTANT)
    Q_PROPERTY(MockRpcConsoleModel* rpcConsoleModel READ rpcConsoleModel CONSTANT)
    Q_PROPERTY(MockWalletManager* walletManager READ walletManager CONSTANT)
    Q_PROPERTY(MockWalletListModel* walletListModel READ walletListModel CONSTANT)
    Q_PROPERTY(MockExternalSignerModel* externalSignerModel READ externalSignerModel CONSTANT)
    Q_PROPERTY(MockDesktopWindowBehaviorModel* desktopWindowBehaviorModel READ desktopWindowBehaviorModel CONSTANT)
    Q_PROPERTY(MockDesktopTrayIconController* desktopTrayIconController READ desktopTrayIconController CONSTANT)
    Q_PROPERTY(MockQuitHandler* quitHandler READ quitHandler CONSTANT)
    Q_PROPERTY(TestPaymentUriHandler* paymentUriHandler READ paymentUriHandler CONSTANT)
    Q_PROPERTY(MockOptionsModel* onboardingOptionsModel READ onboardingOptionsModel NOTIFY settingsModelsChanged)
    Q_PROPERTY(QString startupError READ startupError CONSTANT)

public:
    explicit MockApplicationModels(QQmlEngine* engine) : QObject(engine), m_context(engine->rootContext()) {}

    MockNodeModel* nodeModel() const { return m_context ? m_context->contextProperty(QStringLiteral("nodeModel")).value<MockNodeModel*>() : nullptr; }
    MockChainModel* chainModel() const { return m_context ? m_context->contextProperty(QStringLiteral("chainModel")).value<MockChainModel*>() : nullptr; }
    MockBlockClockModel* blockClockModel() const { return m_context ? m_context->contextProperty(QStringLiteral("blockClockModel")).value<MockBlockClockModel*>() : nullptr; }
    MockOptionsModel* optionsModel() const { return (!m_preinit && m_context) ? m_context->contextProperty(QStringLiteral("optionsModel")).value<MockOptionsModel*>() : nullptr; }
    MockNetworkTrafficTower* networkTrafficTower() const { return m_context ? m_context->contextProperty(QStringLiteral("networkTrafficTower")).value<MockNetworkTrafficTower*>() : nullptr; }
    MockNetworkStatusModel* networkStatusModel() const { return m_context ? m_context->contextProperty(QStringLiteral("networkStatusModel")).value<MockNetworkStatusModel*>() : nullptr; }
    MockPeerTableModel* peerTableModel() const { return m_context ? m_context->contextProperty(QStringLiteral("peerTableModel")).value<MockPeerTableModel*>() : nullptr; }
    MockPeerListModelProxy* peerListModelProxy() const { return m_context ? m_context->contextProperty(QStringLiteral("peerListModelProxy")).value<MockPeerListModelProxy*>() : nullptr; }
    MockBanListModel* banListModel() const { return m_context ? m_context->contextProperty(QStringLiteral("banListModel")).value<MockBanListModel*>() : nullptr; }
    MockDebugLogModel* debugLogModel() const { return m_context ? m_context->contextProperty(QStringLiteral("debugLogModel")).value<MockDebugLogModel*>() : nullptr; }
    MockRpcConsoleModel* rpcConsoleModel() const { return m_context ? m_context->contextProperty(QStringLiteral("rpcConsoleModel")).value<MockRpcConsoleModel*>() : nullptr; }
    MockWalletManager* walletManager() const { return m_context ? m_context->contextProperty(QStringLiteral("walletManager")).value<MockWalletManager*>() : nullptr; }
    MockWalletListModel* walletListModel() const { return m_context ? m_context->contextProperty(QStringLiteral("walletListModel")).value<MockWalletListModel*>() : nullptr; }
    MockExternalSignerModel* externalSignerModel() const { return m_context ? m_context->contextProperty(QStringLiteral("externalSignerModel")).value<MockExternalSignerModel*>() : nullptr; }
    MockDesktopWindowBehaviorModel* desktopWindowBehaviorModel() const { return m_context ? m_context->contextProperty(QStringLiteral("desktopWindowBehaviorModel")).value<MockDesktopWindowBehaviorModel*>() : nullptr; }
    MockDesktopTrayIconController* desktopTrayIconController() const { return m_context ? m_context->contextProperty(QStringLiteral("desktopTrayIconController")).value<MockDesktopTrayIconController*>() : nullptr; }
    MockQuitHandler* quitHandler() const { return m_context ? m_context->contextProperty(QStringLiteral("quitHandler")).value<MockQuitHandler*>() : nullptr; }
    TestPaymentUriHandler* paymentUriHandler() const { return m_context ? m_context->contextProperty(QStringLiteral("paymentUriHandler")).value<TestPaymentUriHandler*>() : nullptr; }
    MockOptionsModel* onboardingOptionsModel() const { return (m_preinit && m_context) ? m_context->contextProperty(QStringLiteral("optionsModel")).value<MockOptionsModel*>() : nullptr; }
    QString startupError() const { return m_context ? m_context->contextProperty(QStringLiteral("message")).toString() : QString{}; }

    Q_INVOKABLE void setPreInitForTest(bool preinit)
    {
        if (m_preinit == preinit) return;
        m_preinit = preinit;
        Q_EMIT settingsModelsChanged();
    }

Q_SIGNALS:
    void settingsModelsChanged();

private:
    bool m_preinit{false};
    QPointer<QQmlContext> m_context;
};

class QmlTestEnvironment : public QObject
{
public:
    explicit QmlTestEnvironment(QObject* parent = nullptr)
        : QObject(parent)
    {
        other_peer_details_model.m_node_id = 8;
        other_peer_details_model.m_raw_address = QStringLiteral("192.0.2.1");
        other_peer_details_model.m_address = QStringLiteral("192.0.2.1:8333");
        peer_list_model_proxy.setPeerDetailsForTest(&peer_details_model);
        recipients_model.setCurrent(&send_recipient);
        wallet_model.setTransactionActivityModel(&transaction_activity_model);
        wallet_model.setBumpModel(&bump_model);
        wallet_model.setRecipients(&recipients_model);
        wallet_model.setCoinsListModel(&coins_list_model);
        wallet_model.setCurrentTransaction(&wallet_transaction);
        wallet_model.setCurrentPaymentRequest(&payment_request);
        wallet_manager.setSelectedWalletObject(&wallet_model);

        second_recipients_model.setCurrent(&second_send_recipient);
        second_wallet_model.setTransactionActivityModel(&second_transaction_activity_model);
        second_wallet_model.setBumpModel(&second_bump_model);
        second_wallet_model.setRecipients(&second_recipients_model);
        second_wallet_model.setCoinsListModel(&second_coins_list_model);
        second_wallet_model.setCurrentTransaction(&second_wallet_transaction);
        second_wallet_model.setCurrentPaymentRequest(&second_payment_request);
        second_wallet_model.setProperty("name", QStringLiteral("second"));

        for (QObject* object : {
                 static_cast<QObject*>(&test_accessibility),
                 static_cast<QObject*>(&test_image),
                 static_cast<QObject*>(&test_resources),
                 static_cast<QObject*>(&options_model),
                 static_cast<QObject*>(&chain_model),
                 static_cast<QObject*>(&block_clock_model),
                 static_cast<QObject*>(&node_model),
                 static_cast<QObject*>(&peer_table_model),
                 static_cast<QObject*>(&network_traffic_tower),
                 static_cast<QObject*>(&network_status_model),
                 static_cast<QObject*>(&peer_details_model),
                 static_cast<QObject*>(&other_peer_details_model),
                 static_cast<QObject*>(&peer_list_model_proxy),
                 static_cast<QObject*>(&ban_list_model),
                 static_cast<QObject*>(&wallet_transaction),
                 static_cast<QObject*>(&payment_request),
                 static_cast<QObject*>(&send_recipient),
                 static_cast<QObject*>(&recipients_model),
                 static_cast<QObject*>(&coins_list_model),
                 static_cast<QObject*>(&transaction_activity_model),
                 static_cast<QObject*>(&bump_model),
                 static_cast<QObject*>(&wallet_model),
                 static_cast<QObject*>(&wallet_manager),
                 static_cast<QObject*>(&external_signer_model),
                 static_cast<QObject*>(&wallet_list_model),
                 static_cast<QObject*>(&desktop_window_behavior_model),
                 static_cast<QObject*>(&desktop_tray_icon_controller),
                 static_cast<QObject*>(&quit_handler),
                 static_cast<QObject*>(&payment_uri_handler),
                 static_cast<QObject*>(&rpc_console_model),
                 static_cast<QObject*>(&debug_log_model),
                 static_cast<QObject*>(&url_opener),
                 static_cast<QObject*>(&second_wallet_transaction),
                 static_cast<QObject*>(&second_payment_request),
                 static_cast<QObject*>(&second_send_recipient),
                 static_cast<QObject*>(&second_recipients_model),
                 static_cast<QObject*>(&second_coins_list_model),
                 static_cast<QObject*>(&second_transaction_activity_model),
                 static_cast<QObject*>(&second_bump_model),
                 static_cast<QObject*>(&second_wallet_model),
                 static_cast<QObject*>(&test_locale),
             }) {
            QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
        }
    }

    TestAccessibility test_accessibility;
    TestImage test_image;
    TestResources test_resources;
    MockOptionsModel options_model;
    MockChainModel chain_model;
    MockBlockClockModel block_clock_model;
    MockNodeModel node_model;
    MockPeerTableModel peer_table_model;
    MockNetworkTrafficTower network_traffic_tower;
    MockNetworkStatusModel network_status_model;
    MockPeerDetailsModel peer_details_model;
    MockPeerDetailsModel other_peer_details_model;
    MockPeerListModelProxy peer_list_model_proxy;
    MockBanListModel ban_list_model;
    MockWalletQmlModelTransaction wallet_transaction;
    MockPaymentRequest payment_request;
    MockSendRecipient send_recipient;
    MockRecipientsModel recipients_model;
    MockCoinsListModel coins_list_model;
    MockTransactionActivityModel transaction_activity_model;
    MockBumpTransactionModel bump_model;
    MockWalletQmlModel wallet_model;
    MockWalletManager wallet_manager;
    MockExternalSignerModel external_signer_model;
    MockWalletListModel wallet_list_model;
    MockDesktopWindowBehaviorModel desktop_window_behavior_model;
    MockDesktopTrayIconController desktop_tray_icon_controller;
    MockQuitHandler quit_handler;
    TestPaymentUriHandler payment_uri_handler;
    MockRpcConsoleModel rpc_console_model;
    MockDebugLogModel debug_log_model;
    MockUrlOpener url_opener{std::make_shared<MockUrlOpener::State>()};
    // A second, fully independent wallet for per-wallet view tests.
    MockWalletQmlModelTransaction second_wallet_transaction;
    MockPaymentRequest second_payment_request;
    MockSendRecipient second_send_recipient;
    MockRecipientsModel second_recipients_model;
    MockCoinsListModel second_coins_list_model;
    MockTransactionActivityModel second_transaction_activity_model;
    MockBumpTransactionModel second_bump_model;
    MockWalletQmlModel second_wallet_model;
    TestLocale test_locale;
};

class QmlTestsSetup : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool supportsApplicationFonts READ supportsApplicationFonts CONSTANT)

public:
    QmlTestsSetup() { ConfigureQmlCachePolicy(); }
    bool hadWarnings() const { return m_had_warnings; }
    // The minimal platform cannot register application fonts. FontLoader
    // fixtures use the platform's fallback fonts there.
    bool supportsApplicationFonts() const { return QGuiApplication::platformName() != QStringLiteral("minimal"); }

public Q_SLOTS: // NOLINT(readability-redundant-access-specifiers)
    void applicationAvailable()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("BitcoinCoreQmlTests"));
        QCoreApplication::setOrganizationDomain(QStringLiteral("bitcoincore.org"));
        QCoreApplication::setApplicationName(QStringLiteral("bitcoinqml_qmltests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settings.path());
        static ButtonKeyActivation button_key_activation;
        // Exercise the same customizable controls used by the application.
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
        // Register QML types once per process with per-engine singleton
        // factories so no singleton QObject ever crosses destroyed QQmlEngines.
        qmlRegisterSingletonType<MockApplicationModels>("org.bitcoincore.qt", 1, 0, "ApplicationModels",
            [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* { return new MockApplicationModels(qml_engine); });
        qmlRegisterSingletonType<MockAppMode>("org.bitcoincore.qt", 1, 0, "AppMode",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockAppMode; });
        qmlRegisterSingletonType<MockBuildInfo>("org.bitcoincore.qt", 1, 0, "BuildInfo",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new MockBuildInfo; });
        qmlRegisterSingletonType<DateLocale>("org.bitcoincore.qt", 1, 0, "DateLocale",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new DateLocale; });
        qmlRegisterSingletonType<MockUrlOpener>("org.bitcoincore.qt", 1, 0, "UrlOpener",
            [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* {
                auto* opener = qml_engine->rootContext()->contextProperty(QStringLiteral("testUrlOpener")).value<MockUrlOpener*>();
                return opener ? new MockUrlOpener(opener->state()) : new MockUrlOpener;
            });
        qmlRegisterSingletonType<FilePaths>("org.bitcoincore.qt", 1, 0, "FilePaths", [](QQmlEngine*, QJSEngine*) -> QObject* {
            return new FilePaths{QStringLiteral("/tmp/a#b%c")};
        });
        qmlRegisterSingletonType<GlobalPreferences>("org.bitcoincore.qt", 1, 0, "GlobalPreferences", [](QQmlEngine*, QJSEngine*) -> QObject* {
            return new GlobalPreferences;
        });
        qmlRegisterSingletonType<MotionPreference>("org.bitcoincore.qt", 1, 0, "MotionPreference", [](QQmlEngine*, QJSEngine*) -> QObject* {
            return new MotionPreference(QStringLiteral("off"));
        });
        qmlRegisterSingletonType<QmlAppLocale>("org.bitcoincore.qt", 1, 0, "AppLocale", [](QQmlEngine*, QJSEngine*) -> QObject* {
            return new QmlAppLocale;
        });
        qmlRegisterSingletonType<TestLocaleFormat>("org.bitcoincore.qt", 1, 0, "LocaleFormat", [](QQmlEngine*, QJSEngine*) -> QObject* {
            return new TestLocaleFormat;
        });
        qmlRegisterUncreatableType<MockPeerDetailsModel>(
            "org.bitcoincore.qt",
            1,
            0,
            "PeerDetailsModel",
            "Test stub type"
        );
        qmlRegisterType<PaymentUriController>("org.bitcoincore.qt", 1, 0, "PaymentUriController");
        qmlRegisterType<PeerSelectionController>("org.bitcoincore.qt", 1, 0, "PeerSelectionController");
        qmlRegisterType<PostOnboardingWalletRouteController>("org.bitcoincore.qt", 1, 0, "PostOnboardingWalletRouteController");
        qmlRegisterType<WalletNavigationController>("org.bitcoincore.qt", 1, 0, "WalletNavigationController");
        qmlRegisterType<BitcoinAmount>("org.bitcoincore.qt", 1, 0, "BitcoinAmount");
        qmlRegisterType<MockBitcoinAddress>("org.bitcoincore.qt", 1, 0, "BitcoinAddress");
        qmlRegisterType<MockActivityFilterProxyModel>("org.bitcoincore.qt", 1, 0, "ActivityFilterProxyModel");
        qmlRegisterUncreatableType<MockTransactionActivityModel>("org.bitcoincore.qt", 1, 0, "TransactionActivityModel", "Test fixture");
        qmlRegisterType<TransactionActivityDetails>("org.bitcoincore.qt", 1, 0, "TransactionActivityDetails");
        qmlRegisterUncreatableType<MockAddressListModel>("org.bitcoincore.qt", 1, 0, "AddressListModel", "Test stub type");
        qmlRegisterUncreatableType<MockCoreSettingsModel>("org.bitcoincore.qt", 1, 0, "CoreSettingsModel", "Test stub type");
        qmlRegisterUncreatableType<MockCoreSettingEntryModel>("org.bitcoincore.qt", 1, 0, "CoreSettingEntryModel", "Test stub type");
        qmlRegisterUncreatableType<MockWalletDescriptorExportListModel>("org.bitcoincore.qt", 1, 0, "WalletDescriptorExportListModel", "Test stub type");
        qmlRegisterUncreatableType<MockWalletDescriptorExportItem>("org.bitcoincore.qt", 1, 0, "WalletDescriptorExportItem", "Test stub type");
        qmlRegisterType<MockPaymentRequest>("org.bitcoincore.qt", 1, 0, "PaymentRequest");
        qmlRegisterUncreatableType<MockTransaction>("org.bitcoincore.qt", 1, 0, "Transaction", "Test stub type");
        qmlRegisterUncreatableType<MockSendRecipient>("org.bitcoincore.qt", 1, 0, "SendRecipient", "Test stub type");
        qmlRegisterUncreatableType<MockBumpTransactionModel>("org.bitcoincore.qt", 1, 0, "BumpTransactionModel", "Test stub type");
        qmlRegisterUncreatableType<MockReceiveAddressModel>("org.bitcoincore.qt", 1, 0, "ReceiveAddressModel", "Test stub type");
        qmlRegisterUncreatableType<MockExternalSignerModel>("org.bitcoincore.qt", 1, 0, "ExternalSignerModel", "Test stub type");
        qmlRegisterUncreatableType<MockWalletQmlModel>("org.bitcoincore.qt", 1, 0, "WalletQmlModel", "Test stub type");
        qmlRegisterUncreatableType<MockWalletPayment>("org.bitcoincore.qt", 1, 0, "WalletPayment", "Test stub type");
        qmlRegisterUncreatableType<MockWalletListModel>("org.bitcoincore.qt", 1, 0, "WalletListModel", "Test stub type");
        qmlRegisterUncreatableType<MockNodeModel>("org.bitcoincore.qt", 1, 0, "NodeModel", "Test stub type");
        qmlRegisterUncreatableType<MockWalletQmlModelTransaction>(
            "org.bitcoincore.qt",
            1,
            0,
            "WalletQmlModelTransaction",
            "Test stub type"
        );
        qmlRegisterUncreatableType<MockDebugLogModel>(
            "org.bitcoincore.qt",
            1,
            0,
            "DebugLogModel",
            "Test stub type"
        );
        qmlRegisterUncreatableType<MockRpcConsoleModel>(
            "org.bitcoincore.qt",
            1,
            0,
            "RpcConsoleModel",
            "Test stub type"
        );
        qmlRegisterType<MockFileDialog>("org.bitcoincore.qt", 1, 0, "AppFileDialog");
        qmlRegisterType<IntegerInputValidator>("org.bitcoincore.qt", 1, 0, "IntegerInputValidator");
        qmlRegisterType<BlockClockDial>("org.bitcoincore.qt", 1, 0, "BlockClockDial");
        qmlRegisterType<LineGraph>("org.bitcoincore.qt", 1, 0, "LineGraph");
        qmlRegisterType<DescriptorHighlighter>("org.bitcoincore.qt", 1, 0, "DescriptorHighlighter");
    }

    void processDeferredDeletes()
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    int incubatingObjectCount(QObject* object) const
    {
        const auto* engine = qmlEngine(object);
        const auto* controller = engine ? engine->incubationController() : nullptr;
        return controller ? controller->incubatingObjectCount() : 0;
    }

    void cleanupTestCase()
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void qmlEngineAvailable(QQmlEngine* engine);

private:
    QTemporaryDir m_settings;
    bool m_had_warnings{false};
};

class QmlTestSetupProxy : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool supportsApplicationFonts READ supportsApplicationFonts CONSTANT)
public:
    QmlTestSetupProxy(QmlTestsSetup* setup, QObject* parent) : QObject(parent), m_setup(setup) {}
    bool supportsApplicationFonts() const { return m_setup ? m_setup->supportsApplicationFonts() : false; }
    Q_INVOKABLE void processDeferredDeletes() { if (m_setup) m_setup->processDeferredDeletes(); }
    Q_INVOKABLE int incubatingObjectCount(QObject* object) const { return m_setup ? m_setup->incubatingObjectCount(object) : 0; }
private:
    QPointer<QmlTestsSetup> m_setup;
};

void QmlTestsSetup::qmlEngineAvailable(QQmlEngine* engine)
{
        // Keep the component warning policy disabled on Qt 6.2.
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
        // Observe QML engine warnings across loading, execution, and teardown
        // so direct binary runs also fail on binding/type/resource errors.
        connect(engine, &QQmlEngine::warnings, engine, [this](const QList<QQmlError>& warnings) {
            for (const auto& warning : warnings) {
                m_had_warnings = true;
                std::cerr << "Unexpected QML warning: " << warning.toString().toStdString() << '\n';
            }
        });
#endif
        auto* setup_proxy = new QmlTestSetupProxy(this, engine);
        QQmlEngine::setObjectOwnership(setup_proxy, QQmlEngine::CppOwnership);
        engine->rootContext()->setContextProperty(QStringLiteral("testSetup"), setup_proxy);
        engine->addImageProvider(QStringLiteral("images"), new TestIconProvider);
        engine->addImageProvider(QStringLiteral("qr"), new QRImageProvider);
        engine->addImportPath(QStringLiteral(BITCOINQML_QML_TEST_MOCKS_DIR));
        LocaleFormat::setLanguage(QString{});
        auto* env = new QmlTestEnvironment(engine);
        engine->rootContext()->setContextProperty(QStringLiteral("optionsModel"), &env->options_model);
        engine->rootContext()->setContextProperty(QStringLiteral("chainModel"), &env->chain_model);
        engine->rootContext()->setContextProperty(QStringLiteral("blockClockModel"), &env->block_clock_model);
        engine->rootContext()->setContextProperty(QStringLiteral("nodeModel"), &env->node_model);
        engine->rootContext()->setContextProperty(QStringLiteral("debugLogModel"), &env->debug_log_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testUrlOpener"), &env->url_opener);
        engine->rootContext()->setContextProperty(QStringLiteral("peerTableModel"), &env->peer_table_model);
        engine->rootContext()->setContextProperty(QStringLiteral("networkTrafficTower"), &env->network_traffic_tower);
        engine->rootContext()->setContextProperty(QStringLiteral("testNetworkTrafficTower"), &env->network_traffic_tower);
        engine->rootContext()->setContextProperty(QStringLiteral("networkStatusModel"), &env->network_status_model);
        engine->rootContext()->setContextProperty(QStringLiteral("peerListModelProxy"), &env->peer_list_model_proxy);
        engine->rootContext()->setContextProperty(QStringLiteral("banListModel"), &env->ban_list_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testPeerDetailsModel"), &env->peer_details_model);
        engine->rootContext()->setContextProperty(QStringLiteral("otherPeerDetailsModel"), &env->other_peer_details_model);
        engine->rootContext()->setContextProperty(QStringLiteral("walletManager"), &env->wallet_manager);
        engine->rootContext()->setContextProperty(QStringLiteral("externalSignerModel"), &env->external_signer_model);
        engine->rootContext()->setContextProperty(QStringLiteral("walletListModel"), &env->wallet_list_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testWalletModel"), &env->wallet_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testSecondWalletModel"), &env->second_wallet_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testWalletTransaction"), &env->wallet_transaction);
        engine->rootContext()->setContextProperty(QStringLiteral("testPaymentRequest"), &env->payment_request);
        engine->rootContext()->setContextProperty(QStringLiteral("testTransactionActivityModel"), &env->transaction_activity_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testSendRecipient"), &env->send_recipient);
        engine->rootContext()->setContextProperty(QStringLiteral("testAutomationEnabled"), false);
        engine->rootContext()->setContextProperty(QStringLiteral("testRecipientsModel"), &env->recipients_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testCoinsListModel"), &env->coins_list_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testBumpModel"), &env->bump_model);
        engine->rootContext()->setContextProperty(QStringLiteral("desktopWindowBehaviorModel"), &env->desktop_window_behavior_model);
        engine->rootContext()->setContextProperty(QStringLiteral("desktopTrayIconController"), &env->desktop_tray_icon_controller);
        engine->rootContext()->setContextProperty(QStringLiteral("quitHandler"), &env->quit_handler);
        engine->rootContext()->setContextProperty(QStringLiteral("paymentUriHandler"), &env->payment_uri_handler);
        engine->rootContext()->setContextProperty(QStringLiteral("rpcConsoleModel"), &env->rpc_console_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testAccessibility"), &env->test_accessibility);
        engine->rootContext()->setContextProperty(QStringLiteral("testImage"), &env->test_image);
        engine->rootContext()->setContextProperty(QStringLiteral("testResources"), &env->test_resources);
        engine->rootContext()->setContextProperty(QStringLiteral("testDebugLogModel"), &env->debug_log_model);
        engine->rootContext()->setContextProperty(QStringLiteral("testLocale"), &env->test_locale);
        engine->addImportPath(QStringLiteral(BITCOINQML_QML_SOURCE_DIR));
}

int main(int argc, char* argv[])
{
    QmlTestsSetup setup;
    const int status = quick_test_main_with_setup(argc, argv, "bitcoinqml_qmltests", QUICK_TEST_SOURCE_DIR, &setup);
    if (status != 0) return status;
    return setup.hadWarnings() ? EXIT_FAILURE : EXIT_SUCCESS;
}

#include "qml_tests_main.moc"
