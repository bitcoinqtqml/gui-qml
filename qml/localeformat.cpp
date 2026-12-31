// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/localeformat.h>

#include <qml/applocale.h>
#include <qml/datelocale.h>

#include <QList>
#include <QStringView>
#include <QVariant>

namespace {
// QLocale ignores @modifiers, so sr@latin would get Cyrillic month names.
QLocale LocaleForLanguage(const QString& language)
{
    const qsizetype at = language.indexOf(u'@');
    const QLocale base(language.left(at));
    if (at < 0) return QmlUtil::GregorianLocale(base);
    const QStringView modifier = QStringView{language}.mid(at + 1);
    const QLocale::Script script = modifier.endsWith(u"latin") ? QLocale::LatinScript : QLocale::codeToScript(modifier);
    if (script == QLocale::AnyScript) return QmlUtil::GregorianLocale(base);
    const QLocale scripted(base.language(), script, base.territory());
    return scripted.language() == base.language() ? scripted : QmlUtil::GregorianLocale(base);
}
} // namespace

LocaleFormat& LocaleFormat::instance()
{
    static LocaleFormat format;
    return format;
}

LocaleFormat* LocaleFormat::createEngineProxy(QObject* parent)
{
    auto* proxy = new LocaleFormat(parent);
    connect(&instance(), &LocaleFormat::localeChanged, proxy, &LocaleFormat::localeChanged);
    return proxy;
}

void LocaleFormat::setLanguage(const QString& language)
{
    LocaleFormat& self = instance();
    if (self.m_language == language) return;
    self.m_language = language;
    Q_EMIT self.localeChanged();
}

QLocale LocaleFormat::locale()
{
    const QString& language = instance().m_language;
    return language.isEmpty() ? QmlUtil::GregorianLocale() : LocaleForLanguage(language);
}

QString LocaleFormat::name() const
{
    const QLocale current = locale();
    // name() drops the script; keep it when QML rebuilds the locale.
    return QLocale(current.name()).script() == current.script() ? current.name() : current.bcp47Name();
}

QString LocaleFormat::shortDateTimePattern() const
{
    return QmlUtil::GregorianLocale().dateTimeFormat(QLocale::ShortFormat);
}

QString LocaleFormat::latinDigits(QString text, const QLocale& locale)
{
    const QList<uint> zero = locale.zeroDigit().toUcs4();
    if (zero.size() != 1 || zero.front() == U'0') return text;
    for (uint digit = 0; digit < 10; ++digit) {
        const char32_t native = zero.front() + digit;
        text.replace(QString::fromUcs4(&native, 1), QString::number(digit));
    }
    return text;
}

QString LocaleFormat::latinDigits(const QString& text, const QVariant& formatting_locale) const
{
    if (formatting_locale.isValid() && formatting_locale.canConvert<QLocale>()) {
        return latinDigits(text, formatting_locale.value<QLocale>());
    }
    return latinDigits(latinDigits(text, locale()), QmlNamesLocale());
}

QString LocaleFormat::format(const QDateTime& date_time, const QString& pattern)
{
    const QLocale current = locale();
    return latinDigits(current.toString(date_time, pattern), current);
}

QString LocaleFormat::format(const QDate& date, const QString& pattern)
{
    const QLocale current = locale();
    return latinDigits(current.toString(date, pattern), current);
}

QString LocaleFormat::formatShortDateTime(const QDateTime& date_time)
{
    if (!date_time.isValid()) return {};
    const QLocale regional = QmlUtil::GregorianLocale();
    return latinDigits(regional.toString(date_time, QLocale::ShortFormat), regional);
}

QString LocaleFormat::formatShortDateTime(const QVariant& date_time) const
{
    return formatShortDateTime(date_time.toDateTime());
}
