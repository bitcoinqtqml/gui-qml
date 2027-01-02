// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_NETWORKPREFERENCES_H
#define BITCOIN_QML_MODELS_NETWORKPREFERENCES_H

#include <QString>

class QSettings;

// Chain-scoped GUI preferences. Read and save on the PreferencesStore
// strand. A write changes only the field the user edited.
struct NetworkPreferences {
    enum class Field { DisplayUnit, TransactionUrls, MoneyFont, HideAmounts, ActivityGrouping, ActivityDisplayDensity };

    int display_unit{0};
    QString transaction_urls;
    QString money_font;
    bool hide_amounts{false};
    QString activity_grouping{QStringLiteral("month")};
    QString activity_display_density{QStringLiteral("comfortable")};

    static int NormalizeDisplayUnit(int unit);
    static QString NormalizeMoneyFont(const QString& choice);
    static QString NormalizeActivityGrouping(const QString& grouping);
    static QString NormalizeActivityDisplayDensity(const QString& density);
    bool useSystemFont() const;

    static NetworkPreferences Read(QSettings& settings, const QString& chain);
    QString save(QSettings& settings, Field field) const;

    // Language also has a Core override. The GUI key is the fallback.
    static QString ReadLanguage(QSettings& settings, const QString& chain);
    static QString SaveLanguage(QSettings& settings, const QString& language);
};

#endif // BITCOIN_QML_MODELS_NETWORKPREFERENCES_H
