// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/applicationpreferences.h>

#include <qml/legacy_settings_migration.h>
#include <qml/models/preferencesstore.h>
#include <qml/models/settings_keys.h>

namespace {
constexpr const char* MONEY_FONT_EMBEDDED{"embedded"};
constexpr const char* MONEY_FONT_BEST_SYSTEM{"best_system"};

QString SaveGuiSetting(QSettings& settings, const QString& key, const QVariant& value)
{
    const QVariant previous = settings.value(key);
    if (value.isValid()) settings.setValue(key, value);
    else settings.remove(key);
    settings.sync();
    if (settings.status() == QSettings::NoError) return {};
    if (previous.isValid()) settings.setValue(key, previous);
    else settings.remove(key);
    settings.sync();
    return QObject::tr("Unable to save application settings.");
}
} // namespace

int ApplicationPreferences::NormalizeDisplayUnit(int unit)
{
    return unit >= 0 && unit <= 3 ? unit : 0;
}

QString ApplicationPreferences::NormalizeMoneyFont(const QString& choice)
{
    return choice == MONEY_FONT_BEST_SYSTEM ? QString{MONEY_FONT_BEST_SYSTEM} : QString{MONEY_FONT_EMBEDDED};
}

bool ApplicationPreferences::useSystemFont() const
{
    return money_font == MONEY_FONT_BEST_SYSTEM;
}

ApplicationPreferences ApplicationPreferences::Read(QSettings& settings, const QString& chain)
{
    ApplicationPreferences result;
    const int fallback = QmlLegacySettings::ReadLegacyGuiDisplayUnit(chain, 0);
    result.display_unit = NormalizeDisplayUnit(settings.value(SettingsKeys::DISPLAY_UNIT, fallback).toInt());
    result.transaction_urls = settings.value(SettingsKeys::THIRD_PARTY_TRANSACTION_URLS).toString();
    result.money_font = NormalizeMoneyFont(settings.value(SettingsKeys::MONEY_FONT_CHOICE).toString());
    result.hide_amounts = settings.value(SettingsKeys::HIDE_AMOUNTS, false).toBool();
    return result;
}

QString ApplicationPreferences::save(QSettings& settings, Field field) const
{
    switch (field) {
    case Field::DisplayUnit: return SaveGuiSetting(settings, SettingsKeys::DISPLAY_UNIT, display_unit);
    case Field::TransactionUrls: return SaveGuiSetting(settings, SettingsKeys::THIRD_PARTY_TRANSACTION_URLS, transaction_urls);
    case Field::MoneyFont: return SaveGuiSetting(settings, SettingsKeys::MONEY_FONT_CHOICE, money_font);
    case Field::HideAmounts: return SaveGuiSetting(settings, SettingsKeys::HIDE_AMOUNTS, hide_amounts);
    }
    Q_UNREACHABLE();
}

QString ApplicationPreferences::ReadLanguage(QSettings& settings, const QString& chain)
{
    return settings.value(SettingsKeys::LANGUAGE, QmlLegacySettings::ReadLegacyGuiLanguage(chain)).toString();
}

QString ApplicationPreferences::SaveLanguage(QSettings& settings, const QString& language)
{
    return SaveGuiSetting(settings, SettingsKeys::LANGUAGE, language);
}
