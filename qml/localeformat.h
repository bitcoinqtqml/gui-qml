// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_LOCALEFORMAT_H
#define BITCOIN_QML_LOCALEFORMAT_H

#include <QDateTime>
#include <QLocale>
#include <QObject>
#include <QString>
#include <QVariant>

// Dates use the in-app language for month and day names but always Latin
// digits, matching amounts, addresses and heights.
class LocaleFormat : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString name READ name NOTIFY localeChanged)
    Q_PROPERTY(bool hasLanguage READ hasLanguage NOTIFY localeChanged)
    // The regional short date and time pattern, for formatDate().
    Q_PROPERTY(QString shortDateTimePattern READ shortDateTimePattern NOTIFY localeChanged)

public:
    static LocaleFormat& instance();
    static LocaleFormat* createEngineProxy(QObject* parent);

    // An empty language falls back to the Gregorian system/default locale.
    static void setLanguage(const QString& language);
    static QLocale locale();
    static QString latinDigits(QString text, const QLocale& locale);
    static QString format(const QDateTime& date_time, const QString& pattern);
    static QString format(const QDate& date, const QString& pattern);
    static QString formatShortDateTime(const QDateTime& date_time);

    bool hasLanguage() const { return !instance().m_language.isEmpty(); }
    QString name() const;
    QString shortDateTimePattern() const;

    Q_INVOKABLE QString formatDate(const QDateTime& date_time, const QString& pattern) const
    {
        return format(date_time, pattern);
    }
    Q_INVOKABLE QString formatShortDateTime(const QVariant& date_time) const;
    Q_INVOKABLE QString latinDigits(const QString& text, const QVariant& locale = {}) const;

Q_SIGNALS:
    void localeChanged();

private:
    explicit LocaleFormat(QObject* parent = nullptr) : QObject(parent) {}
    QString m_language;
};

#endif // BITCOIN_QML_LOCALEFORMAT_H
