// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <qml/models/desktopwindowbehaviormodel.h>
#include <qml/threadpool.h>
#include <test/mocks/manualexecutor.h>

#include <atomic>
#include <memory>

class DesktopWindowBehaviorModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    // Platform guard
    void nonDesktopPlatform_allSettingsFalse();

    // Defaults on desktop
    void desktopPlatform_showTrayIconDefaultsTrue();
    void desktopPlatform_minimizeToTrayDefaultsFalse();
    void desktopPlatform_minimizeOnCloseDefaultsFalse();

    // Cascade logic
    void setShowTrayIconFalse_cascadesToMinimizeToTrayFalse();
    void setShowTrayIconFalse_doesNotCascadeMinimizeOnClose();
    void setMinimizeToTray_noopWhenTrayIconDisabled();
    void setMinimizeOnClose_worksWithoutTrayIcon();

    // Composite helpers
    void shouldHideToTrayOnMinimize_allConditionsRequired();
    void shouldMinimizeWindowOnClose_requiresDesktopAndMinimizeOnClose();

    // QSettings persistence
    void loadSettings_clampsMinimizeToTrayWhenTrayHidden();
    void settings_persistAcrossInstances();
    void notificationsRequireOptInAndPersist();
    void loadedFlagAndBeginShutdown();
    void startOnLoginPersistsPlatformAutostartEntry();

private: // NOLINT(readability-redundant-access-specifiers)
    // Use a unique org/app name so tests don't pollute the user's real settings.
    void setTestAppName();
    void clearTestSettings();
    void drainPreferences();

    std::unique_ptr<execution::ThreadPool> m_pool;
    std::unique_ptr<PreferencesStore> m_preferences;
};

void DesktopWindowBehaviorModelTests::setTestAppName()
{
    QCoreApplication::setOrganizationName("BitcoinCoreAppTest");
    QCoreApplication::setApplicationName("DesktopWindowBehaviorModelTests");
}

void DesktopWindowBehaviorModelTests::clearTestSettings()
{
    QSettings settings;
    settings.remove("fHideTrayIcon");
    settings.remove("fDesktopNotifications");
    settings.remove("fMinimizeToTray");
    settings.remove("fMinimizeOnClose");
    settings.sync();
}

void DesktopWindowBehaviorModelTests::drainPreferences()
{
    if (!m_preferences) return;
    std::atomic_bool done{false};
    m_preferences->post([&done](QSettings& settings) {
        settings.sync();
        done.store(true, std::memory_order_release);
    });
    QTRY_VERIFY(done.load(std::memory_order_acquire));
}

void DesktopWindowBehaviorModelTests::init()
{
    setTestAppName();
    clearTestSettings();
    m_pool = std::make_unique<execution::ThreadPool>(execution::ThreadPool::Config{.min_threads = 1});
    m_preferences = std::make_unique<PreferencesStore>(*m_pool);
}

void DesktopWindowBehaviorModelTests::cleanup()
{
    m_preferences.reset();
    m_pool.reset();
    clearTestSettings();
}

void DesktopWindowBehaviorModelTests::nonDesktopPlatform_allSettingsFalse()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/false, *m_preferences);
    QCOMPARE(model.desktopPlatform(), false);
    QCOMPARE(model.showTrayIcon(), false);
    QCOMPARE(model.minimizeToTray(), false);
    QCOMPARE(model.minimizeOnClose(), false);
}

void DesktopWindowBehaviorModelTests::desktopPlatform_showTrayIconDefaultsTrue()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
    QCOMPARE(model.desktopPlatform(), true);
    QCOMPARE(model.showTrayIcon(), true);
}

void DesktopWindowBehaviorModelTests::desktopPlatform_minimizeToTrayDefaultsFalse()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
    QCOMPARE(model.minimizeToTray(), false);
}

void DesktopWindowBehaviorModelTests::desktopPlatform_minimizeOnCloseDefaultsFalse()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
    QCOMPARE(model.minimizeOnClose(), false);
}

void DesktopWindowBehaviorModelTests::setShowTrayIconFalse_cascadesToMinimizeToTrayFalse()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);

    // Enable minimize-to-tray first
    model.setMinimizeToTray(true);
    QCOMPARE(model.minimizeToTray(), true);

    // Now disable the tray icon — minimizeToTray must cascade to false
    QSignalSpy spyMinimize(&model, &DesktopWindowBehaviorModel::minimizeToTrayChanged);
    model.setShowTrayIcon(false);
    QCOMPARE(model.showTrayIcon(), false);
    QCOMPARE(model.minimizeToTray(), false);
    QVERIFY(spyMinimize.count() >= 1);
}

void DesktopWindowBehaviorModelTests::setShowTrayIconFalse_doesNotCascadeMinimizeOnClose()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);

    model.setMinimizeOnClose(true);
    QCOMPARE(model.minimizeOnClose(), true);

    // Disabling tray icon should NOT affect minimizeOnClose — it works
    // independently (minimizes to taskbar, not tray).
    QSignalSpy spy(&model, &DesktopWindowBehaviorModel::minimizeOnCloseChanged);
    model.setShowTrayIcon(false);
    QCOMPARE(model.showTrayIcon(), false);
    QCOMPARE(model.minimizeOnClose(), true);
    QCOMPARE(spy.count(), 0);
}

void DesktopWindowBehaviorModelTests::setMinimizeToTray_noopWhenTrayIconDisabled()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
    model.setShowTrayIcon(false);
    QCOMPARE(model.showTrayIcon(), false);

    // Trying to enable minimizeToTray without a tray icon must be a no-op
    model.setMinimizeToTray(true);
    QCOMPARE(model.minimizeToTray(), false);
}

void DesktopWindowBehaviorModelTests::setMinimizeOnClose_worksWithoutTrayIcon()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
    model.setShowTrayIcon(false);
    QCOMPARE(model.showTrayIcon(), false);

    // minimizeOnClose works without a tray icon — window minimizes to taskbar
    model.setMinimizeOnClose(true);
    QCOMPARE(model.minimizeOnClose(), true);
    QCOMPARE(model.shouldMinimizeWindowOnClose(), true);
}

void DesktopWindowBehaviorModelTests::shouldHideToTrayOnMinimize_allConditionsRequired()
{
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);

    // desktopPlatform=true, showTrayIcon=true (default), minimizeToTray=false → false
    QCOMPARE(model.shouldHideToTrayOnMinimize(), false);

    // Enable all conditions
    model.setMinimizeToTray(true);
    QCOMPARE(model.shouldHideToTrayOnMinimize(), true);

    // Disable tray icon → false again (cascade also disables minimizeToTray)
    model.setShowTrayIcon(false);
    QCOMPARE(model.shouldHideToTrayOnMinimize(), false);
}

void DesktopWindowBehaviorModelTests::shouldMinimizeWindowOnClose_requiresDesktopAndMinimizeOnClose()
{
    // Non-desktop: always false regardless of minimizeOnClose value
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/false, *m_preferences);
        QCOMPARE(model.shouldMinimizeWindowOnClose(), false);
    }

    // Desktop, minimizeOnClose=false (default)
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
        QCOMPARE(model.shouldMinimizeWindowOnClose(), false);

        model.setMinimizeOnClose(true);
        QCOMPARE(model.shouldMinimizeWindowOnClose(), true);
    }
}

void DesktopWindowBehaviorModelTests::loadSettings_clampsMinimizeToTrayWhenTrayHidden()
{
    // A stale or hand-edited QSettings can hold the otherwise unreachable
    // combination tray-hidden + minimize-to-tray. Loading must clamp
    // minimizeToTray to false and rewrite the persisted value.
    QSettings settings;
    settings.setValue("fHideTrayIcon", true);
    settings.setValue("fMinimizeToTray", true);
    settings.sync();

    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);

    QTRY_COMPARE(model.showTrayIcon(), false);
    QCOMPARE(model.minimizeToTray(), false);
    QCOMPARE(model.shouldHideToTrayOnMinimize(), false);

    drainPreferences();
    QSettings updated_settings;
    QCOMPARE(updated_settings.value("fMinimizeToTray", true).toBool(), false);
}

void DesktopWindowBehaviorModelTests::notificationsRequireOptInAndPersist()
{
    {
        DesktopWindowBehaviorModel model(true, *m_preferences);
        QVERIFY(!model.desktopNotifications());
        QSignalSpy changed{&model, &DesktopWindowBehaviorModel::desktopNotificationsChanged};
        model.setDesktopNotifications(true);
        model.setDesktopNotifications(true);
        model.setShowTrayIcon(false);
        QCOMPARE(changed.count(), 1);
        QVERIFY(model.desktopNotifications());
    }
    DesktopWindowBehaviorModel desktop(true, *m_preferences);
    QTRY_VERIFY(desktop.desktopNotifications());
    QVERIFY(!desktop.showTrayIcon());
    DesktopWindowBehaviorModel mobile(false, *m_preferences);
    mobile.setDesktopNotifications(true);
    QVERIFY(!mobile.desktopNotifications());
}

void DesktopWindowBehaviorModelTests::settings_persistAcrossInstances()
{
    // minimizeOnClose persists when tray icon stays enabled
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
        model.setMinimizeOnClose(true);
    }
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
        QTRY_COMPARE(model.minimizeOnClose(), true);
        QCOMPARE(model.showTrayIcon(), true);
    }

    // Disabling tray icon does NOT cascade to minimizeOnClose
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
        QTRY_COMPARE(model.minimizeOnClose(), true);
        model.setShowTrayIcon(false);
    }
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences);
        QTRY_COMPARE(model.minimizeOnClose(), true);
        QTRY_COMPARE(model.showTrayIcon(), false);
    }
}

void DesktopWindowBehaviorModelTests::loadedFlagAndBeginShutdown()
{
    ManualExecutor executor;
    PreferencesStore prefs{executor};
    DesktopWindowBehaviorModel model(/*desktop_platform=*/true, prefs);
    QVERIFY(!model.loaded());
    QVERIFY(model.showTrayIcon());

    QSignalSpy loaded_spy{&model, &DesktopWindowBehaviorModel::loadedChanged};
    executor.drainWithGui();
    QVERIFY(model.loaded());
    QCOMPARE(loaded_spy.count(), 1);

    model.beginShutdown();
    model.setShowTrayIcon(false);
    model.setMinimizeOnClose(true);
    QVERIFY(model.showTrayIcon());
    QVERIFY(!model.minimizeOnClose());
}

void DesktopWindowBehaviorModelTests::startOnLoginPersistsPlatformAutostartEntry()
{
#if defined(Q_OS_WIN)
    const QString test_chain = QStringLiteral("regtest-test-autostart");
    const auto cleanup_registry = qScopeGuard([&] {
        DesktopWindowBehaviorModel cleanup_model(/*desktop_platform=*/true, *m_preferences, test_chain);
        cleanup_model.setStartOnLogin(false);
        drainPreferences();
        QCoreApplication::processEvents();
    });
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences, test_chain);
        QVERIFY(model.startOnLoginSupported());
        QTRY_VERIFY(model.loaded());
        QVERIFY(!model.startOnLogin());

        model.setStartOnLogin(true);
        drainPreferences();
        QCoreApplication::processEvents();
        QVERIFY(model.startOnLogin());
        QVERIFY(model.startOnLoginError().isEmpty());
    }
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences, test_chain);
        QTRY_VERIFY(model.loaded());
        QVERIFY(model.startOnLogin());

        model.setStartOnLogin(false);
        drainPreferences();
        QCoreApplication::processEvents();
        QVERIFY(!model.startOnLogin());
        QVERIFY(model.startOnLoginError().isEmpty());
    }
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    QTemporaryDir temp_config;
    QVERIFY(temp_config.isValid());
    const bool had_xdg = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    const QByteArray orig_xdg = qgetenv("XDG_CONFIG_HOME");
    const auto restore_env = qScopeGuard([&] {
        if (had_xdg) qputenv("XDG_CONFIG_HOME", orig_xdg);
        else qunsetenv("XDG_CONFIG_HOME");
    });
    qputenv("XDG_CONFIG_HOME", temp_config.path().toLocal8Bit());

    const QString expected_file = temp_config.filePath(QStringLiteral("autostart/bitcoin-core-app-regtest.desktop"));
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences, QStringLiteral("regtest"));
        QVERIFY(model.startOnLoginSupported());
        QTRY_VERIFY(model.loaded());
        QVERIFY(!model.startOnLogin());

        model.setStartOnLogin(true);
        drainPreferences();
        QCoreApplication::processEvents();
        QVERIFY(model.startOnLogin());
        QVERIFY(model.startOnLoginError().isEmpty());
        QVERIFY(QFile::exists(expected_file));

        QFile desktop(expected_file);
        QVERIFY(desktop.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString text = QString::fromUtf8(desktop.readAll());
        QVERIFY(text.contains(QStringLiteral("Name=Bitcoin Core App (regtest)")));
        QVERIFY(text.contains(QStringLiteral("-chain=regtest")));
    }

    // A second instance reads the persisted autostart entry and can disable it.
    {
        DesktopWindowBehaviorModel model(/*desktop_platform=*/true, *m_preferences, QStringLiteral("regtest"));
        QTRY_VERIFY(model.loaded());
        QVERIFY(model.startOnLogin());

        model.setStartOnLogin(false);
        drainPreferences();
        QCoreApplication::processEvents();
        QVERIFY(!model.startOnLogin());
        QVERIFY(!QFile::exists(expected_file));
    }
#else
    QSKIP("Linux XDG autostart test only applies on Linux desktop.");
#endif
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(DesktopWindowBehaviorModelTests)
#else
QTEST_MAIN(DesktopWindowBehaviorModelTests)
#endif
#include "test_desktopwindowbehaviormodel.moc"
