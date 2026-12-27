// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_APPLICATIONPREFERENCES_H
#define BITCOIN_QML_MODELS_APPLICATIONPREFERENCES_H

#include <QString>

class QSettings;

// Chain-scoped GUI preferences. Read and save on the PreferencesStore
// strand. A write changes only the field the user edited.
struct ApplicationPreferences {
    enum class Field { DisplayUnit, TransactionUrls, MoneyFont, HideAmounts };

    int display_unit{0};
    QString transaction_urls;
    QString money_font;
    bool hide_amounts{false};

    static int NormalizeDisplayUnit(int unit);
    static QString NormalizeMoneyFont(const QString& choice);
    bool useSystemFont() const;

    static ApplicationPreferences Read(QSettings& settings, const QString& chain);
    QString save(QSettings& settings, Field field) const;

    // Language also has a Core override. The GUI key is the fallback.
    static QString ReadLanguage(QSettings& settings, const QString& chain);
    static QString SaveLanguage(QSettings& settings, const QString& language);
};

#endif // BITCOIN_QML_MODELS_APPLICATIONPREFERENCES_H
