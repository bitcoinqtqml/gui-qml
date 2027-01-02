// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/networkpreferences.h>

#include <qml/legacy_settings_migration.h>
#include <qml/models/preferencesstore.h>
#include <qml/models/settings_keys.h>

namespace {
constexpr const char* MONEY_FONT_EMBEDDED{"embedded"};
constexpr const char* MONEY_FONT_BEST_SYSTEM{"best_system"};
constexpr const char* ACTIVITY_GROUPING_MONTH{"month"};
constexpr const char* ACTIVITY_GROUPING_DAY{"day"};
constexpr const char* ACTIVITY_DENSITY_COMFORTABLE{"comfortable"};
constexpr const char* ACTIVITY_DENSITY_COMPACT{"compact"};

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

int NetworkPreferences::NormalizeDisplayUnit(int unit)
{
    return unit >= 0 && unit <= 3 ? unit : 0;
}

QString NetworkPreferences::NormalizeMoneyFont(const QString& choice)
{
    return choice == MONEY_FONT_BEST_SYSTEM ? QString{MONEY_FONT_BEST_SYSTEM} : QString{MONEY_FONT_EMBEDDED};
}

QString NetworkPreferences::NormalizeActivityGrouping(const QString& grouping)
{
    return grouping == ACTIVITY_GROUPING_DAY ? QString{ACTIVITY_GROUPING_DAY} : QString{ACTIVITY_GROUPING_MONTH};
}

QString NetworkPreferences::NormalizeActivityDisplayDensity(const QString& density)
{
    return density == ACTIVITY_DENSITY_COMPACT ? QString{ACTIVITY_DENSITY_COMPACT} : QString{ACTIVITY_DENSITY_COMFORTABLE};
}

bool NetworkPreferences::useSystemFont() const
{
    return money_font == MONEY_FONT_BEST_SYSTEM;
}

NetworkPreferences NetworkPreferences::Read(QSettings& settings, const QString& chain)
{
    NetworkPreferences result;
    const int fallback = QmlLegacySettings::ReadLegacyGuiDisplayUnit(chain, 0);
    result.display_unit = NormalizeDisplayUnit(settings.value(SettingsKeys::DISPLAY_UNIT, fallback).toInt());
    result.transaction_urls = settings.value(SettingsKeys::THIRD_PARTY_TRANSACTION_URLS).toString();
    result.money_font = NormalizeMoneyFont(settings.value(SettingsKeys::MONEY_FONT_CHOICE).toString());
    result.hide_amounts = settings.value(SettingsKeys::HIDE_AMOUNTS, false).toBool();
    result.activity_grouping = NormalizeActivityGrouping(settings.value(SettingsKeys::ACTIVITY_GROUPING).toString());
    result.activity_display_density = NormalizeActivityDisplayDensity(
        settings.value(SettingsKeys::ACTIVITY_DISPLAY_DENSITY).toString());
    return result;
}

QString NetworkPreferences::save(QSettings& settings, Field field) const
{
    switch (field) {
    case Field::DisplayUnit: return SaveGuiSetting(settings, SettingsKeys::DISPLAY_UNIT, display_unit);
    case Field::TransactionUrls: return SaveGuiSetting(settings, SettingsKeys::THIRD_PARTY_TRANSACTION_URLS, transaction_urls);
    case Field::MoneyFont: return SaveGuiSetting(settings, SettingsKeys::MONEY_FONT_CHOICE, money_font);
    case Field::HideAmounts: return SaveGuiSetting(settings, SettingsKeys::HIDE_AMOUNTS, hide_amounts);
    case Field::ActivityGrouping: return SaveGuiSetting(settings, SettingsKeys::ACTIVITY_GROUPING, activity_grouping);
    case Field::ActivityDisplayDensity: return SaveGuiSetting(settings, SettingsKeys::ACTIVITY_DISPLAY_DENSITY, activity_display_density);
    }
    Q_UNREACHABLE();
}

QString NetworkPreferences::ReadLanguage(QSettings& settings, const QString& chain)
{
    return settings.value(SettingsKeys::LANGUAGE, QmlLegacySettings::ReadLegacyGuiLanguage(chain)).toString();
}

QString NetworkPreferences::SaveLanguage(QSettings& settings, const QString& language)
{
    return SaveGuiSetting(settings, SettingsKeys::LANGUAGE, language);
}
