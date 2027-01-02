// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>
#include <QSettings>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <qml/models/globalpreferences.h>
#include <qml/models/preferencesstore.h>
#include <test/mocks/manualexecutor.h>

#include <qml/bitcoinunits.h>
#include <qml/models/settings_keys.h>

// Tests for display-settings persistence (language, display unit)
// and the QmlBitcoinUnits SAT/BTC formatting used by Transaction::prettyAmount().
// Persistence tests use SettingsKeys::* constants so that a key-name change in
// the model will immediately break the corresponding test.
class DisplaySettingsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void globalPreferencesMigrateOutsidePerChainSettings();
    void globalPreferencesPreserveOverridesAndDrainWrites();
    void globalPreferencesRejectClosedStore();
    void globalPreferencesBlockclockSizeAndDark();
    void displayUnit_defaultIsBtc();
    void displayUnit_persistsToQSettings();
    void language_persistsToQSettings();
    void qmlBitcoinUnits_satFormat_zero();
    void qmlBitcoinUnits_satFormat_positive();
    void qmlBitcoinUnits_satFormat_negative();
    void qmlBitcoinUnits_btcFormat_roundtrip();

private: // NOLINT(readability-redundant-access-specifiers)
    // Use a test-only settings group to avoid polluting real user settings.
    static const inline QString TEST_GROUP = "DisplaySettingsTest";
};

void DisplaySettingsTests::init()
{
    QSettings settings;
    settings.beginGroup(TEST_GROUP);
    settings.remove("");  // clear all keys in group
    settings.endGroup();
}

void DisplaySettingsTests::cleanup()
{
    QSettings settings;
    settings.beginGroup(TEST_GROUP);
    settings.remove("");
    settings.endGroup();
}

void DisplaySettingsTests::globalPreferencesMigrateOutsidePerChainSettings()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSettings defaults;
    const QString application = QFileInfo(dir.path()).fileName();
    QSettings legacy{defaults.format(), defaults.scope(), defaults.organizationName(), application};
    QSettings shared{defaults.format(), defaults.scope(), defaults.organizationName(), application + QStringLiteral("-global")};
    const auto cleanup = qScopeGuard([&] { legacy.clear(); shared.clear(); });
    legacy.setValue("palette", "core-light");
    legacy.setValue("textScale", 1.2);
    legacy.setValue("reduceMotion", true);
    legacy.setValue("strDataDir", "mainnet-data");
    ManualExecutor executor;
    PreferencesStore store{executor, shared.applicationName(), defaults.organizationName(), defaults.format(), defaults.scope()};
    GlobalPreferences preferences;
    QVERIFY(preferences.initialize(store, application));
    // Saved appearance is available immediately before stepping ManualExecutor.
    QCOMPARE(preferences.paletteId(), QStringLiteral("core-light"));
    QCOMPARE(preferences.textScale(), 1.2);
    QVERIFY(preferences.reduceMotion());
    // Migration write is queued on the global store strand, not written inline.
    QCOMPARE(executor.pending(), 1U);
    QVERIFY(!shared.contains("palette"));

    executor.drain();
    shared.sync();
    QCOMPARE(shared.value("palette").toString(), QStringLiteral("core-light"));
    QCOMPARE(shared.value("textScale").toDouble(), 1.2);
    QVERIFY(shared.value("reduceMotion").toBool());
    QVERIFY(!shared.contains("strDataDir"));
    QCOMPARE(legacy.value("strDataDir").toString(), QStringLiteral("mainnet-data"));

    legacy.clear();
    GlobalPreferences reloaded;
    QVERIFY(reloaded.initialize(store, application));
    QCOMPARE(reloaded.paletteId(), QStringLiteral("core-light"));
    QCOMPARE(reloaded.textScale(), 1.2);
    QVERIFY(reloaded.reduceMotion());
    QCOMPARE(executor.pending(), 0U);
}

void DisplaySettingsTests::globalPreferencesPreserveOverridesAndDrainWrites()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSettings defaults;
    const QString application = QFileInfo(dir.path()).fileName();
    QSettings legacy{defaults.format(), defaults.scope(), defaults.organizationName(), application};
    QSettings shared{defaults.format(), defaults.scope(), defaults.organizationName(), application + QStringLiteral("-global")};
    const auto cleanup = qScopeGuard([&] { legacy.clear(); shared.clear(); });
    legacy.setValue("palette", "core-light");
    legacy.setValue("reduceMotion", true);
    legacy.setValue("textScale", 1.3);
    shared.setValue("reduceMotion", false);
    shared.setValue("textScale", 1.0);

    ManualExecutor executor;
    {
        PreferencesStore store{executor, shared.applicationName()};
        GlobalPreferences preferences;
        QVERIFY(preferences.initialize(store, application));
        // Before stepping ManualExecutor: explicit global overrides (false, 1.0)
        // win over legacy values, while missing palette falls back to legacy.
        QCOMPARE(preferences.paletteId(), QStringLiteral("core-light"));
        QVERIFY(!preferences.reduceMotion());
        QCOMPARE(preferences.textScale(), 1.0);
        QCOMPARE(executor.pending(), 1U);
        QVERIFY(!shared.contains("palette"));

        QSignalSpy changed{&preferences, &GlobalPreferences::textScaleChanged};
        preferences.setTextScale(1.0);
        QCOMPARE(executor.pending(), 1U);
        // Queue user edits before migration drains; migration runs first on the
        // strand so existing global overrides (reduceMotion=false) stay intact
        // while later user edits win for palette and textScale.
        preferences.setTextScale(1.1);
        preferences.setTextScale(1.2);
        preferences.setPaletteId(QStringLiteral("core-dark"));
        QCOMPARE(changed.size(), 2);
        QCOMPARE(preferences.textScale(), 1.2);
        QCOMPARE(shared.value("textScale").toDouble(), 1.0);
    }
    // Accepted migration and edits own their arguments and survive teardown.
    executor.drain();
    shared.sync();
    QCOMPARE(shared.value("textScale").toDouble(), 1.2);
    QCOMPARE(shared.value("palette").toString(), QStringLiteral("core-dark"));
    QVERIFY(!shared.value("reduceMotion").toBool());
    QCOMPARE(legacy.value("textScale").toDouble(), 1.3);
    QCOMPARE(legacy.value("palette").toString(), QStringLiteral("core-light"));
    QVERIFY(legacy.value("reduceMotion").toBool());
}

void DisplaySettingsTests::globalPreferencesRejectClosedStore()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSettings defaults;
    const QString application = QFileInfo(dir.path()).fileName();
    QSettings legacy{defaults.format(), defaults.scope(), defaults.organizationName(), application};
    QSettings shared{defaults.format(), defaults.scope(), defaults.organizationName(), application + QStringLiteral("-global")};
    const auto cleanup = qScopeGuard([&] { legacy.clear(); shared.clear(); });
    legacy.setValue("palette", "core-light");

    ManualExecutor executor;
    PreferencesStore store{executor, shared.applicationName()};
    store.close();
    GlobalPreferences preferences;
    QVERIFY(!preferences.initialize(store, application));
    QCOMPARE(preferences.paletteId(), QStringLiteral("core-light"));
    QCOMPARE(executor.pending(), 0U);
    preferences.setPaletteId(QStringLiteral("core-dark"));
    QCOMPARE(executor.pending(), 0U);
}

void DisplaySettingsTests::globalPreferencesBlockclockSizeAndDark()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSettings defaults;
    const QString application = QFileInfo(dir.path()).fileName();
    QSettings legacy{defaults.format(), defaults.scope(), defaults.organizationName(), application};
    QSettings shared{defaults.format(), defaults.scope(), defaults.organizationName(), application + QStringLiteral("-global")};
    const auto cleanup = qScopeGuard([&] { legacy.clear(); shared.clear(); });
    legacy.setValue("blockclocksize", 0.5);
    legacy.setValue("dark", false);

    ManualExecutor executor;
    PreferencesStore store{executor, shared.applicationName(), defaults.organizationName(), defaults.format(), defaults.scope()};
    GlobalPreferences preferences;
    QVERIFY(preferences.initialize(store, application));
    QCOMPARE(preferences.blockclocksize(), 0.5);
    QCOMPARE(preferences.dark(), false);
    QCOMPARE(executor.pending(), 1U);

    // Invalid non-positive size is ignored; valid updates queue writes.
    preferences.setBlockclocksize(0.0);
    preferences.setBlockclocksize(-1.0);
    QCOMPARE(preferences.blockclocksize(), 0.5);
    preferences.setBlockclocksize(1.0 / 3.0);
    preferences.setDark(true);
    executor.drain();
    shared.sync();
    QCOMPARE(shared.value("blockclocksize").toDouble(), 1.0 / 3.0);
    QCOMPARE(shared.value("dark").toBool(), true);

    legacy.clear();
    GlobalPreferences reloaded;
    QVERIFY(reloaded.initialize(store, application));
    QCOMPARE(reloaded.blockclocksize(), 1.0 / 3.0);
    QCOMPARE(reloaded.dark(), true);
}

void DisplaySettingsTests::displayUnit_defaultIsBtc()
{
    // Verify the default value using the same key the model reads.
    QCOMPARE(QString::fromUtf8(SettingsKeys::DISPLAY_UNIT), QStringLiteral("DisplayBitcoinUnit"));
    QSettings settings;
    settings.beginGroup(TEST_GROUP);
    int unit = settings.value(SettingsKeys::DISPLAY_UNIT, 0).toInt();
    settings.endGroup();
    QCOMPARE(unit, 0);
}

void DisplaySettingsTests::displayUnit_persistsToQSettings()
{
    // Write using the model's key constant, read back in a fresh QSettings instance.
    {
        QSettings settings;
        settings.beginGroup(TEST_GROUP);
        settings.setValue(SettingsKeys::DISPLAY_UNIT, 3);
        settings.endGroup();
    }
    {
        QSettings settings;
        settings.beginGroup(TEST_GROUP);
        int unit = settings.value(SettingsKeys::DISPLAY_UNIT, 0).toInt();
        settings.endGroup();
        QCOMPARE(unit, 3);
    }
}

void DisplaySettingsTests::language_persistsToQSettings()
{
    // Write using the model's key constant, read back in a fresh QSettings instance.
    {
        QSettings settings;
        settings.beginGroup(TEST_GROUP);
        settings.setValue(SettingsKeys::LANGUAGE, QStringLiteral("de"));
        settings.endGroup();
    }
    {
        QSettings settings;
        settings.beginGroup(TEST_GROUP);
        QString lang = settings.value(SettingsKeys::LANGUAGE, "").toString();
        settings.endGroup();
        QCOMPARE(lang, QStringLiteral("de"));
    }
}

void DisplaySettingsTests::qmlBitcoinUnits_satFormat_zero()
{
    QCOMPARE(QmlBitcoinUnits::format(QmlBitcoinUnits::Unit::SAT, 0),
             QStringLiteral("0"));
}

void DisplaySettingsTests::qmlBitcoinUnits_satFormat_positive()
{
    // 1 BTC = 100,000,000 sat
    QString result = QmlBitcoinUnits::format(QmlBitcoinUnits::Unit::SAT, 100000000);
    QVERIFY(!result.isEmpty());
    // Strip thin-space separators (U+2009) before checking the digit content.
    QString digits = result;
    digits.remove(QChar(0x2009));
    digits.remove(QLatin1Char(','));
    QVERIFY(digits.contains(QStringLiteral("100000000")));
}

void DisplaySettingsTests::qmlBitcoinUnits_satFormat_negative()
{
    QString result = QmlBitcoinUnits::format(QmlBitcoinUnits::Unit::SAT, -1, false);
    QCOMPARE(result, QStringLiteral("-1"));
}

void DisplaySettingsTests::qmlBitcoinUnits_btcFormat_roundtrip()
{
    // 1 BTC = 100,000,000 sat; format() uses '.' separator (not locale-dependent).
    QString result = QmlBitcoinUnits::format(QmlBitcoinUnits::Unit::BTC, 100000000);
    QCOMPARE(result, QStringLiteral("1.00000000"));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(DisplaySettingsTests)
#else
QTEST_MAIN(DisplaySettingsTests)
#endif
#include "test_display_settings.moc"
