// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/options_model.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/testsession.h>
#include <qml/models/settings_keys.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mocknode.h>
#include <chainparams.h>
#include <init.h>
#include <util/translation.h>

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTranslator>
#include <QtTest/QtTest>

#include <atomic>

#ifndef BITCOINQML_NO_TEST_MAIN
const TranslateFn G_TRANSLATION_FUN{nullptr};
#endif

namespace {
struct ScopedSemaphoreRelease {
    QSemaphore& semaphore;
    ~ScopedSemaphoreRelease() { semaphore.release(); }
};

struct Fixture {
    QTemporaryDir directory;
    ArgsManager args;
    MockNode node;
    QVariantMap saved_settings;

    Fixture()
    {
        QSettings settings;
        for (const auto& key : settings.allKeys()) saved_settings.insert(key, settings.value(key));
        SetupServerArgs(args, false);
        args.ForceSetArg("-datadir", directory.path().toStdString());
        args.ForceSetArg("-settings", directory.filePath("settings.json").toStdString());
        SelectParams(ChainType::REGTEST);
        args.SelectConfigNetwork("regtest");
        node.get_persistent_setting_fn = [this](const std::string& name) { return args.GetPersistentSetting(name); };
    }
    ~Fixture()
    {
        QSettings settings;
        settings.clear();
        for (auto it = saved_settings.cbegin(); it != saved_settings.cend(); ++it) settings.setValue(it.key(), it.value());
        settings.sync();
    }
};
} // namespace

class AsyncOptionsTests : public QObject
{
    Q_OBJECT
    QString m_organization;
    QString m_application;
private Q_SLOTS:
    void initTestCase()
    {
        m_organization = QCoreApplication::organizationName();
        m_application = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName(QStringLiteral("BitcoinQmlTests"));
        QCoreApplication::setApplicationName(QStringLiteral("AsyncOptions"));
    }
    void cleanupTestCase()
    {
        QCoreApplication::setOrganizationName(m_organization);
        QCoreApplication::setApplicationName(m_application);
    }

    void blockedInitialReadLeavesGuiAndGettersResponsive()
    {
        Fixture fixture;
        QSemaphore gate;
        std::atomic<bool> entered{false};
        std::atomic<bool> gui_call{false};
        std::atomic<int> calls{0};
        QThread* gui = QThread::currentThread();
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            if (QThread::currentThread() == gui) gui_call = true;
            if (++calls == 1) { entered = true; gate.acquire(); }
            return fixture.args.GetPersistentSetting(name);
        };
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        ScopedSemaphoreRelease release{gate};
        QTRY_VERIFY(entered.load());
        QVERIFY(!model.settingsReady());
        int heartbeats{0};
        QTimer timer;
        connect(&timer, &QTimer::timeout, [&] { ++heartbeats; });
        timer.start(0);
        QTRY_VERIFY(heartbeats > 2);
        for (int i = 0; i < 10; ++i) {
            model.coreSettingStatus(QStringLiteral("unknown"));
            model.coreSettingStatuses();
            model.dataDir();
            model.externalSignerPathValidationError(QStringLiteral("/missing"));
            model.validateCustomDataDir(QStringLiteral("/missing"));
        }
        QCOMPARE(calls.load(), 1);
        gate.release();
        QTRY_VERIFY(model.settingsReady());
        QVERIFY(!gui_call.load());
        const int loaded_calls = calls.load();
        model.coreSettingStatus(QStringLiteral("unknown"));
        model.coreSettingStatuses();
        QCOMPARE(calls.load(), loaded_calls);
    }

    void restartSignalsFollowCurrentPropertiesAcrossQueuedEdits()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model{session, preferences, fixture.args};
        executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(model.settingsReady());
        QVERIFY(!model.restartRequired());
        const bool listen = model.listen();
        const int mempool = model.maxMempoolSizeMB();
        QSignalSpy connection(&model, &OptionsQmlModel::connectionSettingsDirtyChanged);
        QSignalSpy memory(&model, &OptionsQmlModel::mempoolSettingsDirtyChanged);
        QSignalSpy restart(&model, &OptionsQmlModel::restartRequiredChanged);

        model.setListen(!listen);
        model.setMaxMempoolSizeMB(mempool + 1);
        model.setListen(listen);
        QVERIFY(model.settingsPending());
        QVERIFY(!model.connectionSettingsDirty());
        QVERIFY(model.mempoolSettingsDirty());
        QVERIFY(model.restartRequired());
        QCOMPARE(connection.size(), 2);
        QCOMPARE(memory.size(), 1);
        QCOMPARE(restart.size(), 1);

        executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(!model.settingsPending());
        QVERIFY2(model.settingsError().isEmpty(), qPrintable(model.settingsError()));
        QCOMPARE(model.maxMempoolSizeMB(), mempool + 1);
        QCOMPARE(model.listen(), listen);
        QCOMPARE(connection.size(), 2);
        QCOMPARE(memory.size(), 1);
        QCOMPARE(restart.size(), 1);

        model.setMaxMempoolSizeMB(mempool);
        QVERIFY(!model.restartRequired());
        executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(memory.size(), 2);
        QCOMPARE(restart.size(), 2);
    }

    void amountsHiddenConcealsUntilSettingsReady()
    {
        {
            Fixture fixture;
            ManualExecutor executor;
            NodeSession session{executor, fixture.node};
            PreferencesStore preferences{executor};
            OptionsQmlModel model{session, preferences, fixture.args};
            QSignalSpy hidden_spy(&model, &OptionsQmlModel::amountsHiddenChanged);

            QVERIFY(!model.settingsReady());
            QVERIFY(!model.hideAmounts());
            QVERIFY(model.amountsHidden());

            executor.drain();
            QCoreApplication::processEvents();
            QVERIFY(model.settingsReady());
            QVERIFY(!model.hideAmounts());
            QVERIFY(!model.amountsHidden());
            QCOMPARE(hidden_spy.size(), 1);

            model.setHideAmounts(true);
            QVERIFY(model.amountsHidden());
            QCOMPARE(hidden_spy.size(), 2);
            executor.drain();
            QCoreApplication::processEvents();
        }
        {
            Fixture fixture;
            QSettings settings;
            settings.setValue(SettingsKeys::HIDE_AMOUNTS, true);
            settings.sync();
            ManualExecutor executor;
            NodeSession session{executor, fixture.node};
            PreferencesStore preferences{executor};
            OptionsQmlModel model{session, preferences, fixture.args};
            QSignalSpy hidden_spy(&model, &OptionsQmlModel::amountsHiddenChanged);

            QVERIFY(!model.settingsReady());
            QVERIFY(model.amountsHidden());

            executor.drain();
            QCoreApplication::processEvents();
            QVERIFY(model.settingsReady());
            QVERIFY(model.hideAmounts());
            QVERIFY(model.amountsHidden());
            QCOMPARE(hidden_spy.size(), 0);
        }
    }

    void failedLanguageSavePreservesGuiFallback()
    {
        Fixture fixture;
        QSettings settings;
        settings.setValue(SettingsKeys::LANGUAGE, QStringLiteral("es"));
        settings.sync();
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model{session, preferences, fixture.args};
        executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.language(), QStringLiteral("es"));

        const QString blocked = fixture.directory.filePath("blocked-settings");
        QVERIFY(QDir().mkpath(blocked));
        fixture.args.ForceSetArg("-settings", blocked.toStdString());
        model.setLanguage(QStringLiteral("fr"));
        QCOMPARE(model.language(), QStringLiteral("fr"));
        executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(!model.settingsPending());
        QVERIFY(!model.settingsError().isEmpty());
        QCOMPARE(model.language(), QStringLiteral("es"));
        QCOMPARE(settings.value(SettingsKeys::LANGUAGE).toString(), QStringLiteral("es"));
    }

    void failedWriteRestoresCacheAndPersistentState()
    {
        Fixture fixture;
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady());
        const int initial = model.maxMempoolSizeMB();
        const QString blocked = fixture.directory.filePath("blocked-settings");
        QVERIFY(QDir().mkpath(blocked));
        fixture.args.ForceSetArg("-settings", blocked.toStdString());
        QSignalSpy mempool_changed(&model, &OptionsQmlModel::maxMempoolSizeMBChanged);
        QSignalSpy language_changed(&model, &OptionsQmlModel::languageChanged);
        model.setMaxMempoolSizeMB(initial + 10);
        QVERIFY(model.settingsPending());
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY(!model.settingsError().isEmpty());
        QCOMPARE(model.maxMempoolSizeMB(), initial);
        QVERIFY(fixture.args.GetPersistentSetting("maxmempool").isNull());
        QVERIFY(!model.mempoolSettingsDirty());
        QCOMPARE(mempool_changed.size(), 2); // Optimistic edit followed by rollback.
        QCOMPARE(mempool_changed.last().first().toInt(), initial);
        QVERIFY(language_changed.empty());
    }

    void savingSettingsOnlyNotifiesChangedValues()
    {
        Fixture fixture;
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY(model.settingsReady());
        QSignalSpy dbcache(&model, &OptionsQmlModel::dbcacheSizeMiBChanged);
        QSignalSpy mempool(&model, &OptionsQmlModel::maxMempoolSizeMBChanged);
        QSignalSpy threads(&model, &OptionsQmlModel::scriptThreadsChanged);
        QSignalSpy signer(&model, &OptionsQmlModel::externalSignerPathChanged);
        QSignalSpy data_dir(&model, &OptionsQmlModel::dataDirChanged);
        QSignalSpy defaults(&model, &OptionsQmlModel::dataDirDefaultsChanged);
        QSignalSpy custom_data_dir(&model, &OptionsQmlModel::customDataDirStringChanged);
        QSignalSpy language(&model, &OptionsQmlModel::languageChanged);
        QSignalSpy display_unit(&model, &OptionsQmlModel::displayUnitChanged);
        QSignalSpy urls(&model, &OptionsQmlModel::thirdPartyTransactionUrlsChanged);
        QSignalSpy font_choice(&model, &OptionsQmlModel::moneyFontChoiceChanged);
        QSignalSpy font(&model, &OptionsQmlModel::moneyFontChanged);

        const int unit = (model.displayUnit() + 1) % 4;
        model.setDisplayUnit(unit);
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY2(model.settingsError().isEmpty(), qPrintable(model.settingsError()));
        QCOMPARE(model.displayUnit(), unit);
        QCOMPARE(display_unit.size(), 1); // Saving the optimistic value adds no notification.
        for (const auto* spy : {&dbcache, &mempool, &threads, &signer, &data_dir, &defaults,
                               &custom_data_dir, &language, &urls, &font_choice, &font}) {
            QVERIFY(spy->empty());
        }
    }

    void displayPreferencesDoNotReadNodeSettings()
    {
        Fixture fixture;
        std::atomic<int> reads{0};
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            ++reads;
            return fixture.args.GetPersistentSetting(name);
        };
        TestNodeSession ts{fixture.node};
        OptionsQmlModel model(ts.session, ts.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady() && !model.settingsPending());
        const int initial_reads = reads.load();
        QVERIFY(initial_reads > 0);
        const int unit = (model.displayUnit() + 1) % 4;
        const bool hide = !model.hideAmounts();
        const QString font = model.moneyFontChoice() == QStringLiteral("embedded")
            ? QStringLiteral("best_system") : QStringLiteral("embedded");
        const QString urls = QStringLiteral("https://example.org/tx/%s");
        model.setDisplayUnit(unit);
        model.setHideAmounts(hide);
        model.setMoneyFontChoice(font);
        model.setThirdPartyTransactionUrls(urls);
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY2(model.settingsError().isEmpty(), qPrintable(model.settingsError()));
        QCOMPARE(reads.load(), initial_reads);
        QSettings settings;
        QCOMPARE(settings.value(SettingsKeys::DISPLAY_UNIT).toInt(), unit);
        QCOMPARE(settings.value(SettingsKeys::HIDE_AMOUNTS).toBool(), hide);
        QCOMPARE(settings.value(SettingsKeys::MONEY_FONT_CHOICE).toString(), font);
        QCOMPARE(settings.value(SettingsKeys::THIRD_PARTY_TRANSACTION_URLS).toString(), urls);
        QVERIFY(!QFile::exists(fixture.directory.filePath("settings.json")));
    }

    void displayEditDoesNotDiscardPendingConnectionRollback()
    {
        Fixture fixture;
        TestNodeSession ts{fixture.node};
        OptionsQmlModel model(ts.session, ts.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady() && !model.settingsPending());
        const bool listen = model.listen();
        const bool hide = !model.hideAmounts();
        QVERIFY(QDir{}.mkdir(fixture.directory.filePath("settings.json.tmp")));
        model.setListen(!listen);
        QCOMPARE(model.listen(), !listen);
        model.setHideAmounts(hide);
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY(!model.settingsError().isEmpty());
        QCOMPARE(model.listen(), listen);
        QVERIFY(!model.connectionSettingsDirty());
        QCOMPARE(model.hideAmounts(), hide);
        QCOMPARE(QSettings{}.value(SettingsKeys::HIDE_AMOUNTS).toBool(), hide);
    }

    void mappingDrainDoesNotBlockGuiOrAcceptMoreCommands()
    {
        Fixture fixture;
        QSemaphore gate;
        std::atomic<bool> entered{false};
        std::atomic<bool> gui_call{false};
        std::atomic<int> calls{0};
        QThread* gui = QThread::currentThread();
        fixture.node.map_port_fn = [&](bool) {
            gui_call = QThread::currentThread() == gui;
            ++calls;
            entered = true;
            gate.acquire();
        };
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        ScopedSemaphoreRelease release{gate};
        QTRY_VERIFY(model.settingsReady());
        const bool initial = model.natpmp();
        model.setNatpmp(!initial);
        QTRY_VERIFY(entered.load());
        QVERIFY(model.settingsPending());
        QSignalSpy drained(&model, &OptionsQmlModel::shutdownFinished);
        model.beginShutdown();
        model.setNatpmp(initial);
        int heartbeats{0};
        QTimer timer;
        connect(&timer, &QTimer::timeout, [&] { ++heartbeats; });
        timer.start(0);
        QTRY_VERIFY(heartbeats > 2);
        QCOMPARE(drained.size(), 0);
        gate.release();
        QTRY_COMPARE(drained.size(), 1);
        QCOMPARE(calls.load(), 1);
        QVERIFY(!gui_call.load());
    }

    void queuedTogglesKeepLastRequestedValue()
    {
        Fixture fixture;
        int calls{0};
        fixture.node.map_port_fn = [&](bool) { ++calls; };
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());
        const bool initial = model.natpmp();
        model.setNatpmp(!initial);
        // Hold the first reply while the user reverses the toggle.
        executor.drain();
        QCOMPARE(calls, 1);
        QVERIFY(model.settingsPending());
        model.setNatpmp(initial);
        QCOMPARE(model.natpmp(), initial);
        executor.drainWithGui();
        QVERIFY(!model.settingsPending());
        QCOMPARE(calls, 2);
        QCOMPARE(model.natpmp(), initial);
        QVERIFY(model.settingsError().isEmpty());
        QVERIFY(!model.restartRequired());
    }

    void legacyLanguageMatchesStartupFallback_data()
    {
        QTest::addColumn<QString>("chain_language");
        QTest::addColumn<QVariant>("gui_language");
        QTest::addColumn<QString>("cli_language");
        QTest::addColumn<QString>("expected");
        QTest::newRow("legacy-chain") << QStringLiteral("es") << QVariant{} << QString{} << QStringLiteral("es");
        QTest::newRow("legacy-default") << QString{} << QVariant{} << QString{} << QStringLiteral("es");
        QTest::newRow("explicit-system-default") << QStringLiteral("es") << QVariant{QString{}} << QString{} << QString{};
        QTest::newRow("explicit-current-language") << QStringLiteral("es") << QVariant{QStringLiteral("fr")} << QString{} << QStringLiteral("fr");
        QTest::newRow("command-line") << QStringLiteral("es") << QVariant{} << QStringLiteral("de") << QStringLiteral("de");
    }

    void legacyLanguageMatchesStartupFallback()
    {
        QFETCH(QString, chain_language);
        QFETCH(QVariant, gui_language);
        QFETCH(QString, cli_language);
        QFETCH(QString, expected);
        Fixture fixture;
        fixture.args.ForceSetArg("-regtest", "1");
        if (!cli_language.isEmpty()) fixture.args.ForceSetArg("-lang", cli_language.toStdString());
        QSettings current;
        current.remove(SettingsKeys::LANGUAGE);
        if (gui_language.isValid()) current.setValue(SettingsKeys::LANGUAGE, gui_language);
        current.sync();
        QSettings legacy_chain(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Bitcoin"), QStringLiteral("Bitcoin-Qt-regtest"));
        QSettings legacy_default(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Bitcoin"), QStringLiteral("Bitcoin-Qt"));
        const QVariant old_chain = legacy_chain.value(SettingsKeys::LANGUAGE);
        const QVariant old_default = legacy_default.value(SettingsKeys::LANGUAGE);
        const auto restore_legacy = qScopeGuard([&] {
            if (old_chain.isValid()) legacy_chain.setValue(SettingsKeys::LANGUAGE, old_chain);
            else legacy_chain.remove(SettingsKeys::LANGUAGE);
            if (old_default.isValid()) legacy_default.setValue(SettingsKeys::LANGUAGE, old_default);
            else legacy_default.remove(SettingsKeys::LANGUAGE);
            legacy_chain.sync();
            legacy_default.sync();
        });
        if (chain_language.isEmpty()) legacy_chain.remove(SettingsKeys::LANGUAGE);
        else legacy_chain.setValue(SettingsKeys::LANGUAGE, chain_language);
        legacy_default.setValue(SettingsKeys::LANGUAGE, QStringLiteral("es"));
        legacy_chain.sync();
        legacy_default.sync();
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QSignalSpy changed(&model, &OptionsQmlModel::languageChanged);
        QTRY_VERIFY(model.settingsReady());
        QCOMPARE(model.language(), expected);
        QCOMPARE(changed.size(), expected.isEmpty() ? 0 : 1);
        if (gui_language.isValid() || !cli_language.isEmpty()) return;

        model.setLanguage(QString{});
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY2(model.settingsError().isEmpty(), qPrintable(model.settingsError()));
        QCOMPARE(model.language(), QString{});
        QCOMPARE(changed.size(), 2);
        QVERIFY(current.contains(SettingsKeys::LANGUAGE));
        QCOMPARE(current.value(SettingsKeys::LANGUAGE).toString(), QString{});
        QCOMPARE(QString::fromStdString(fixture.args.GetArg("-lang", "")), QString{});

        ArgsManager restarted_args;
        SetupServerArgs(restarted_args, false);
        restarted_args.ForceSetArg("-datadir", fixture.directory.path().toStdString());
        restarted_args.ForceSetArg("-settings", fixture.directory.filePath("settings.json").toStdString());
        restarted_args.ForceSetArg("-regtest", "1");
        restarted_args.SelectConfigNetwork("regtest");
        std::vector<std::string> errors;
        QVERIFY(restarted_args.ReadSettingsFile(&errors));
        MockNode restarted_node;
        restarted_node.get_persistent_setting_fn = [&](const std::string& name) { return restarted_args.GetPersistentSetting(name); };
        TestNodeSession ts_restarted{restarted_node};
        OptionsQmlModel restarted(ts_restarted.session, ts_restarted.preferences, restarted_args);
        QTRY_VERIFY(restarted.settingsReady());
        QCOMPARE(restarted.language(), QString{});
    }

    void signerErrorsKeepSpanishTranslations_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("expected");
        QTest::newRow("missing") << QStringLiteral("missing") << QStringLiteral("La ruta configurada del firmante no existe.");
        QTest::newRow("directory") << QStringLiteral("directory") << QStringLiteral("La ruta configurada del firmante no es un archivo.");
        QTest::newRow("not-executable") << QStringLiteral("not-executable") << QStringLiteral("La ruta configurada del firmante no es ejecutable.");
    }

    void signerErrorsKeepSpanishTranslations()
    {
        QFETCH(QString, kind);
        QFETCH(QString, expected);
        Q_INIT_RESOURCE(qml_gui_translations);
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/translations/bitcoin_qml_es.qm")));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        struct RemoveTranslator {
            QTranslator& translator;
            ~RemoveTranslator() { QCoreApplication::removeTranslator(&translator); }
        } remove_translator{translator};
        Fixture fixture;
        const QString path = fixture.directory.filePath(kind);
        if (kind == QStringLiteral("directory")) {
            QVERIFY(QDir().mkpath(path));
        } else if (kind == QStringLiteral("not-executable")) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
            QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        }
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady());
        model.requestExternalSignerPathValidation(path);
        QTRY_VERIFY(!model.signerPathValidationPending());
        QCOMPARE(model.signerPathError(), expected);
        model.setExternalSignerPath(path);
        QTRY_VERIFY(!model.settingsPending());
        QCOMPARE(model.settingsError(), expected);
        QVERIFY(model.externalSignerPath().isEmpty());
    }

    void signerValidationAndDataDirectoryReturnOwnedResults()
    {
        Fixture fixture;
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady());
        model.setExternalSignerPath(QStringLiteral("/definitely/missing/signer"));
        QTRY_VERIFY(!model.settingsPending());
        QVERIFY(!model.settingsError().isEmpty());
        QVERIFY(model.externalSignerPath().isEmpty());
        model.requestExternalSignerPathValidation(QStringLiteral("/definitely/missing/signer"));
        model.requestExternalSignerPathValidation(QStringLiteral("hwi"));
        QTRY_VERIFY(!model.signerPathValidationPending());
        QVERIFY(model.signerPathError().isEmpty());
        QSignalSpy selected(&model, &OptionsQmlModel::dataDirSelectionFinished);
        const QString path = fixture.directory.filePath("new-directory");
        QVERIFY(model.selectCustomDataDir(path));
        QVERIFY(model.validationPending());
        QTRY_COMPARE(selected.size(), 1);
        QVERIFY(selected.front().front().toBool());
        QCOMPARE(model.dataDir(), path);
        QVERIFY(QDir(path).exists());
    }

    void failedProxyDraftPostEmitsFailure()
    {
        Fixture fixture;
        TestNodeSession ts_model{fixture.node};
        OptionsQmlModel model(ts_model.session, ts_model.preferences, fixture.args);
        QTRY_VERIFY(model.settingsReady() && !model.settingsPending());

        // Closing PreferencesStore's strand forces m_runtime.post() to reject subsequent saves.
        ts_model.preferences.close();

        QSignalSpy saved_spy(&model, &OptionsQmlModel::proxyDraftSaved);
        QVERIFY(!model.commitProxyDraft(true, QStringLiteral("127.0.0.1:9050"), false, QString{}));
        QVERIFY(!model.settingsPending());
        QCOMPARE(saved_spy.size(), 1);
        QCOMPARE(saved_spy.front().front().toBool(), false);
    }

    void failedSettingSubmissionDoesNotMutateDisplayedValues()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        QVERIFY(executor.step());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(model.settingsReady() && !model.settingsPending());

        const int initial_dbcache = model.dbcacheSizeMiB();
        const int initial_mempool = model.maxMempoolSizeMB();
        const int initial_threads = model.scriptThreads();
        const QString initial_signer = model.externalSignerPath();
        const QString initial_language = model.language();
        const bool initial_server = model.server();

        // Closing PreferencesStore's strand rejects all subsequent saves.
        preferences.close();

        QSignalSpy dbcache_spy(&model, &OptionsQmlModel::dbcacheSizeMiBChanged);
        QSignalSpy mempool_spy(&model, &OptionsQmlModel::maxMempoolSizeMBChanged);
        QSignalSpy threads_spy(&model, &OptionsQmlModel::scriptThreadsChanged);
        QSignalSpy signer_spy(&model, &OptionsQmlModel::externalSignerPathChanged);
        QSignalSpy language_spy(&model, &OptionsQmlModel::languageChanged);
        QSignalSpy server_spy(&model, &OptionsQmlModel::serverChanged);
        QSignalSpy restart_spy(&model, &OptionsQmlModel::restartRequiredChanged);

        model.setDbcacheSizeMiB(initial_dbcache + 100);
        model.setMaxMempoolSizeMB(initial_mempool + 50);
        model.setScriptThreads(initial_threads == model.minScriptThreads() ? initial_threads + 1 : initial_threads - 1);
        model.setExternalSignerPath(QStringLiteral("/bin/signer"));
        model.setLanguage(QStringLiteral("de"));
        model.setServer(!initial_server);

        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache);
        QCOMPARE(model.maxMempoolSizeMB(), initial_mempool);
        QCOMPARE(model.scriptThreads(), initial_threads);
        QCOMPARE(model.externalSignerPath(), initial_signer);
        QCOMPARE(model.language(), initial_language);
        QCOMPARE(model.server(), initial_server);
        QVERIFY(!model.restartRequired());
        QVERIFY(!model.settingsPending());
        QCOMPARE(dbcache_spy.size(), 0);
        QCOMPARE(mempool_spy.size(), 0);
        QCOMPARE(threads_spy.size(), 0);
        QCOMPARE(signer_spy.size(), 0);
        QCOMPARE(language_spy.size(), 0);
        QCOMPARE(server_spy.size(), 0);
        QCOMPARE(restart_spy.size(), 0);
    }

    void commandFailureRollsBackOptimisticStateAndPreferenceRejectionRestores()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const int initial_dbcache = model.dbcacheSizeMiB();
        const int initial_unit = model.displayUnit();
        bool should_throw = false;
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            if (should_throw) throw std::runtime_error("readback boom");
            return fixture.args.GetPersistentSetting(name);
        };

        should_throw = true;
        model.setDbcacheSizeMiB(initial_dbcache + 64);
        executor.drainWithGui();
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache);
        QVERIFY(!model.restartRequired());
        QVERIFY(model.settingsError().contains(QStringLiteral("readback boom")));

        should_throw = false;
        preferences.close();
        const int next_unit = (initial_unit == 0) ? 1 : 0;
        model.setDisplayUnit(next_unit);
        QCOMPARE(model.displayUnit(), initial_unit);
        QVERIFY(!model.settingsError().isEmpty());
    }

    void orderedDisplayWritesPreserveEarlierSuccessWhenLaterWriteThrows()
    {
        struct InMemoryFormatState {
            QSettings::SettingsMap map;
            bool throw_on_hide_amounts{false};
        };
        static InMemoryFormatState* active_state{nullptr};
        static const QSettings::Format format = QSettings::registerFormat(
            QStringLiteral("bitcoinqmltestthrow"),
            [](QIODevice&, QSettings::SettingsMap& out) {
                if (active_state) out = active_state->map;
                return true;
            },
            [](QIODevice&, const QSettings::SettingsMap& in) {
                if (!active_state) return true;
                if (active_state->throw_on_hide_amounts && in.contains(SettingsKeys::HIDE_AMOUNTS)) {
                    throw std::runtime_error("hideAmounts write boom");
                }
                active_state->map = in;
                return true;
            });

        InMemoryFormatState state;
        active_state = &state;
        const auto reset_state = qScopeGuard([] { active_state = nullptr; });

        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor, QStringLiteral("OrderedDisplay"), QStringLiteral("BitcoinQmlTests"),
                                     format, QSettings::UserScope};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const int initial_unit = model.displayUnit();
        const int next_unit = (initial_unit == 0) ? 1 : 0;
        const bool initial_hide = model.hideAmounts();

        // Queue two ordered display writes before either GUI completion runs.
        model.setDisplayUnit(next_unit);
        model.setHideAmounts(!initial_hide);
        QVERIFY(executor.step()); // Run displayUnit write successfully.
        state.throw_on_hide_amounts = true;
        QVERIFY(executor.step()); // Run hideAmounts write, throwing before readback.
        executor.drainWithGui();

        QCOMPARE(model.displayUnit(), next_unit);
        QCOMPARE(model.hideAmounts(), initial_hide);
        QVERIFY(model.settingsError().contains(QStringLiteral("hideAmounts write boom")));
    }

    void orderedCoreCommandsPreserveEarlierSuccessWhenLaterCommandThrows()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const int initial_dbcache = model.dbcacheSizeMiB();
        const int initial_mempool = model.maxMempoolSizeMB();
        bool should_throw{false};
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            if (should_throw) throw std::runtime_error("mempool readback boom");
            return fixture.args.GetPersistentSetting(name);
        };

        // Queue two ordered Core writes before either GUI completion runs.
        model.setDbcacheSizeMiB(initial_dbcache + 64);
        model.setMaxMempoolSizeMB(initial_mempool + 32);
        QVERIFY(executor.step()); // First write succeeds and posts its GUI callback.
        should_throw = true;
        QVERIFY(executor.step()); // Second write throws before readback.
        executor.drainWithGui();

        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache + 64);
        QCOMPARE(model.maxMempoolSizeMB(), initial_mempool);
        QVERIFY(model.settingsError().contains(QStringLiteral("mempool readback boom")));
    }

    void proxySaveRetryAfterFailureSucceedsAndClearsPending()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const QString tmp_blocker = fixture.directory.filePath(QStringLiteral("settings.json.tmp"));
        QVERIFY(QDir().mkdir(tmp_blocker));

        QSignalSpy saved_spy{&model, &OptionsQmlModel::proxyDraftSaved};
        QSignalSpy pending_spy{&model, &OptionsQmlModel::proxySavePendingChanged};
        QVERIFY(model.commitProxyDraft(true, QStringLiteral("10.0.0.7:9050"), false, QString{}));
        QVERIFY(model.proxySavePending());
        executor.drainWithGui();
        QCOMPARE(saved_spy.count(), 1);
        QCOMPARE(saved_spy.takeFirst().at(0).toBool(), false);
        QVERIFY(!model.proxySavePending());
        QVERIFY(!model.settingsError().isEmpty());

        QVERIFY(QDir().rmdir(tmp_blocker));
        QVERIFY(model.commitProxyDraft(true, QStringLiteral("10.0.0.7:9050"), false, QString{}));
        QVERIFY(model.proxySavePending());
        executor.drainWithGui();
        QCOMPARE(saved_spy.count(), 1);
        QCOMPARE(saved_spy.takeFirst().at(0).toBool(), true);
        QVERIFY(!model.proxySavePending());
        QVERIFY(model.settingsError().isEmpty());
        QCOMPARE(pending_spy.count(), 4);
        QVERIFY(model.proxyEnabled());
        QCOMPARE(model.proxyAddress(), QStringLiteral("10.0.0.7:9050"));
    }

    void rejectedSubmissionPreservesEarlierAcceptedWriteAndRollbackBaseline()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const int initial_dbcache = model.dbcacheSizeMiB();
        const int initial_mempool = model.maxMempoolSizeMB();
        const int initial_unit = model.displayUnit();
        const int next_unit = (initial_unit == 0) ? 1 : 0;
        const bool initial_hide = model.hideAmounts();

        // Queue one accepted Core write and one accepted display write.
        model.setDbcacheSizeMiB(initial_dbcache + 64);
        model.setDisplayUnit(next_unit);
        QVERIFY(model.settingsPending());
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache + 64);
        QCOMPARE(model.displayUnit(), next_unit);

        // Close the preferences strand so subsequent writes are rejected while
        // the already-accepted writes remain queued on the executor.
        preferences.close();

        QSignalSpy mempool_spy(&model, &OptionsQmlModel::maxMempoolSizeMBChanged);
        QSignalSpy hide_spy(&model, &OptionsQmlModel::hideAmountsChanged);
        model.setMaxMempoolSizeMB(initial_mempool + 32);
        model.setHideAmounts(!initial_hide);

        // Rejected submissions must not disturb earlier optimistic values,
        // pending state, or rollback baselines.
        QCOMPARE(mempool_spy.size(), 0);
        QCOMPARE(hide_spy.size(), 0);
        QCOMPARE(model.maxMempoolSizeMB(), initial_mempool);
        QCOMPARE(model.hideAmounts(), initial_hide);
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache + 64);
        QCOMPARE(model.displayUnit(), next_unit);
        QVERIFY(model.settingsPending());

        // Fail the first Core write on readback so it must roll back to its
        // original baseline while the accepted display write still commits.
        bool throw_core = true;
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            if (throw_core) throw std::runtime_error("queued core boom");
            return fixture.args.GetPersistentSetting(name);
        };
        executor.drainWithGui();

        QVERIFY(!model.settingsPending());
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache);
        QCOMPARE(model.maxMempoolSizeMB(), initial_mempool);
        QCOMPARE(model.displayUnit(), next_unit);
        QCOMPARE(model.hideAmounts(), initial_hide);
        QVERIFY(model.settingsError().contains(QStringLiteral("queued core boom")));
    }

    void displayEditDoesNotInterfereWithInFlightCoreRollback()
    {
        Fixture fixture;
        ManualExecutor executor;
        NodeSession session{executor, fixture.node};
        PreferencesStore preferences{executor};
        OptionsQmlModel model(session, preferences, fixture.args);
        executor.drainWithGui();
        QVERIFY(model.settingsReady());

        const int initial_dbcache = model.dbcacheSizeMiB();
        const int initial_unit = model.displayUnit();
        const int next_unit = (initial_unit == 0) ? 1 : 0;

        bool throw_core = true;
        fixture.node.get_persistent_setting_fn = [&](const std::string& name) {
            if (throw_core) throw std::runtime_error("core rollback boom");
            return fixture.args.GetPersistentSetting(name);
        };

        // Queue a failing Core write followed by an independent display write.
        model.setDbcacheSizeMiB(initial_dbcache + 64);
        model.setDisplayUnit(next_unit);
        QVERIFY(model.settingsPending());

        // Finish only the Core write first; its rollback must happen immediately
        // even though the independent display preference write is still pending.
        QVERIFY(executor.step());
        QCoreApplication::processEvents();
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache);
        QCOMPARE(model.displayUnit(), next_unit);
        QVERIFY(model.settingsPending());
        QVERIFY(model.settingsError().contains(QStringLiteral("core rollback boom")));

        // Finish the display write; it must commit without clearing the Core error.
        throw_core = false;
        executor.drainWithGui();
        QVERIFY(!model.settingsPending());
        QCOMPARE(model.dbcacheSizeMiB(), initial_dbcache);
        QCOMPARE(model.displayUnit(), next_unit);
        QVERIFY(model.settingsError().contains(QStringLiteral("core rollback boom")));
    }
};

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(AsyncOptionsTests)
#else
QTEST_MAIN(AsyncOptionsTests)
#endif
#include "test_async_options.moc"
