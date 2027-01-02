// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <qml/bitcoin.h>
#include <qml/bitcoinqmlapplication.h>
#include <qml/qmlcachepolicy.h>

#include <common/args.h>
#include <common/init.h>
#include <common/system.h>
#include <chainparams.h>
#include <init.h>
#include <interfaces/chain.h>
#include <interfaces/init.h>
#include <interfaces/node.h>
#include <logging.h>
#include <node/context.h>
#include <node/interface_ui.h>
#include <noui.h>
#include <qml/applocale.h>
#include <qml/appmode.h>
#include <qml/applicationmodels.h>
#include <qml/buttonkeyactivation.h>
#include <qml/models/preferencesstore.h>
#include <qml/nodesession.h>
#include <qml/quithandler.h>
#include <qml/shutdowncoordinator.h>
#include <qml/startupdialog.h>
#include <qml/threadpool.h>
#include <qml/bitcoinamount.h>
#include <qml/buildinfo.h>
#include <qml/datelocale.h>
#include <qml/clipboard.h>
#include <qml/datadir.h>
#include <qml/descriptorhighlighter.h>
#include <qml/filepaths.h>
#include <qml/models/globalpreferences.h>
#include <qml/motionpreference.h>
#include <qml/fonts.h>
#include <qml/guiargs.h>
#include <qml/legacy_settings_migration.h>
#include <qml/localeformat.h>
#include <qml/localeinteger.h>
#include <qml/onboarding_settings.h>
#include <qml/controllers/paymenturicontroller.h>
#include <qml/controllers/peerselectioncontroller.h>
#include <qml/controllers/postonboardingwalletroutecontroller.h>
#include <qml/controllers/walletnavigationcontroller.h>
#include <qml/paymenturihandler.h>
#include <qml/paymenturiserver.h>
#include <qml/urlopener.h>
#ifdef __ANDROID__
#include <qml/androidnotifier.h>
#endif
#if defined(Q_OS_WIN)
#include <qml/winshutdownmonitor.h>
#endif
#include <qml/components/blockclockdial.h>
#include <qml/controls/linegraph.h>
#include <qml/guiconstants.h>
#include <qml/initexecutor.h>
#include <qml/models/activityfilterproxymodel.h>
#include <qml/models/addresslistmodel.h>
#include <qml/models/banlistmodel.h>
#include <qml/models/bitcoinaddress.h>
#include <qml/models/bitcoinurimodel.h>
#include <qml/models/blockclockmodel.h>
#include <qml/models/blockclockhistory.h>
#include <qml/models/bumptransactionmodel.h>
#include <qml/models/chainmodel.h>
#include <qml/models/core_settings_model.h>
#include <qml/models/debuglogmodel.h>
#include <qml/models/externalsignermodel.h>
#include <qml/models/networktraffictower.h>
#include <qml/models/networkstatusmodel.h>
#include <qml/models/nodemodel.h>
#include <qml/models/desktoptrayiconcontroller.h>
#include <qml/models/desktopwindowbehaviormodel.h>
#include <qml/models/onboardingoptionsmodel.h>
#include <qml/models/options_model.h>
#include <qml/models/paymentrequest.h>
#include <qml/models/peerdetailsmodel.h>
#include <qml/models/peerlistsortproxy.h>
#include <qml/models/peerlistmodel.h>
#include <qml/models/rpcconsolemodel.h>
#include <qml/models/settings_keys.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/walletdescriptorsmodel.h>
#include <qml/models/walletlistmodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/models/walletqmlmodeltransaction.h>
#include <qml/qmlengine.h>
#include <qml/qmlfiledialog.h>
#include <qml/networkstyle.h>
#include <qml/util.h>
#include <qml/walletmanager.h>
#ifdef ENABLE_TEST_AUTOMATION
#include <qml/test/testbridge.h>
#endif
#include <util/btcsignals.h>
#include <util/check.h>
#include <util/fs.h>
#include <util/fs_helpers.h>
#include <util/string.h>
#include <util/threadnames.h>
#include <util/translation.h>
#ifdef ENABLE_WALLET
#include <wallet/wallet.h>
#endif

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QEventLoop>
#include <QIcon>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QPixmap>
#include <QGuiApplication>
#include <QJSEngine>
#include <QLocale>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QSettings>
#include <QScopeGuard>
#include <QString>
#include <QStringList>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QThread>
#include <QUrl>
#include <QVariant>
#include <QtGlobal>

QT_BEGIN_NAMESPACE
class QMessageLogContext;
QT_END_NAMESPACE

#if defined(QT_STATICPLUGIN)
#include <QtPlugin>
Q_IMPORT_PLUGIN(QtQmlPlugin)
Q_IMPORT_PLUGIN(QtQmlModelsPlugin)
Q_IMPORT_PLUGIN(QtQuick2DialogsPlugin)
Q_IMPORT_PLUGIN(QtQuick2DialogsPrivatePlugin)
Q_IMPORT_PLUGIN(QtQuick2Plugin)
Q_IMPORT_PLUGIN(QtQuick2WindowPlugin)
Q_IMPORT_PLUGIN(QtQuickControls1Plugin)
Q_IMPORT_PLUGIN(QmlFolderListModelPlugin)
Q_IMPORT_PLUGIN(QmlSettingsPlugin)
Q_IMPORT_PLUGIN(QtQuickLayoutsPlugin)
Q_IMPORT_PLUGIN(QtQuickControls2Plugin)
Q_IMPORT_PLUGIN(QtLabsPlatformPlugin)
Q_IMPORT_PLUGIN(QtQuickControls2BasicStylePlugin)
Q_IMPORT_PLUGIN(QtQuickControls2BasicStyleImplPlugin)
Q_IMPORT_PLUGIN(QtQuickTemplates2Plugin)
#endif

// Qt emits "OpenType support missing for ..." warnings when BitcoinCoreSans
// lacks glyphs for a script and Qt falls back to another font. These are
// harmless and noisy, so treat them like debug output rather than printing
// them unconditionally. Defined at global scope (not in the anonymous
// namespace below) so the classification can be unit tested.
bool IsBenignQtFontWarning(const QString& msg)
{
    return msg.startsWith(QLatin1String("OpenType support missing for"));
}

namespace {
Q_LOGGING_CATEGORY(qml_startup_log, "bitcoin.qml.startup", QtWarningMsg)

bool WalletEnabledFromArgs()
{
#ifdef ENABLE_WALLET
    return !gArgs.GetBoolArg("-disablewallet", wallet::DEFAULT_DISABLE_WALLET);
#else
    return false;
#endif
}

AppMode SetupAppMode()
{
    AppMode::Mode mode;
    #ifdef __ANDROID__
        mode = AppMode::MOBILE;
    #else
        mode = AppMode::DESKTOP;
    #endif // __ANDROID__

    return AppMode(mode, WalletEnabledFromArgs());
}

bool InitErrorMessageBox(
    const bilingual_str& message,
    QmlQuitHandler& quit_handler,
    const std::function<void(QQmlApplicationEngine&)>& engine_created)
{
    qCritical().noquote() << QString::fromStdString(message.original);
    AppMode error_app_mode = SetupAppMode();
    GlobalPreferences error_preferences;
    RegisterQmlTypesOnce();

    // Declared after the local models so reverse destruction tears down the
    // engine while every referenced model is still alive.
    const auto engine = CreateInitErrorEngine();
    engine->rootContext()->setContextProperty(QStringLiteral("appMode"), &error_app_mode);
    engine->rootContext()->setContextProperty(QStringLiteral("globalPreferences"), &error_preferences);
    engine_created(*engine);

    engine->rootContext()->setContextProperty("message", QString::fromStdString(message.translated));
    engine->load(QUrl(QStringLiteral("qrc:///qml/pages/initerrormessage.qml")));
    if (engine->rootObjects().isEmpty()) {
        return false;
    }
    auto* window = qobject_cast<QQuickWindow*>(engine->rootObjects().first());
    if (window) ExecStartupDialog(*engine, *window, quit_handler);
    return false;
}

// Shows a startup error as an alert inside a window that is already open (the
// onboarding window) and waits until it is dismissed.
bool StartupErrorInWindow(
    QQuickWindow& window,
    const bilingual_str& message,
    QmlQuitHandler& quit_handler)
{
    qCritical().noquote() << QString::fromStdString(message.original);
    QQuickItem* content{window.contentItem()};
    const bool content_enabled{content->isEnabled()};
    content->setEnabled(true);
    QEventLoop dialog_loop;
    QObject::connect(&window, SIGNAL(startupErrorAcknowledged()), &dialog_loop, SLOT(quit()));
    QObject::connect(&window, SIGNAL(closing(QQuickCloseEvent*)), &dialog_loop, SLOT(quit()));
    QObject::connect(&quit_handler, &QmlQuitHandler::quitRequested, &dialog_loop, &QEventLoop::quit);
    QMetaObject::invokeMethod(&window, "showStartupError",
                              Q_ARG(QVariant, QString::fromStdString(message.translated)));
    if (!quit_handler.isQuitRequested()) dialog_loop.exec();
    content->setEnabled(content_enabled);
    return false;
}

void RecordStartupWarning(QStringList& startup_warnings, const bilingual_str& message)
{
    const QString warning{QString::fromStdString(message.translated).trimmed()};
    if (!warning.isEmpty() && !startup_warnings.contains(warning)) {
        startup_warnings.push_back(warning);
    }
}

/* qDebug() message handler --> debug.log */
void DebugMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
    Q_UNUSED(context);
    if (type == QtDebugMsg || (type == QtWarningMsg && IsBenignQtFontWarning(msg))) {
        LogDebug(BCLog::QT, "GUI: %s\n", msg.toStdString());
    } else {
        LogInfo("GUI: %s\n", msg.toStdString());
    }
}

void StartupDebugMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
    if (type == QtDebugMsg) {
        DebugMessageHandler(type, context, msg);
    } else {
        // Preserve startup diagnostics on stderr until the main window is ready.
        const QByteArray formatted = qFormatLogMessage(type, context, msg).toLocal8Bit() + '\n';
        std::fputs(formatted.constData(), stderr);
        std::fflush(stderr);
    }
}

QString ChainQSettingsName(const QString& chain)
{
    if (chain.compare("MAIN") == 0) {
        return QAPP_APP_NAME_DEFAULT;
    } else if (chain.compare("TEST") == 0) {
        return QAPP_APP_NAME_TESTNET;
    } else if (chain.compare("TESTNET4") == 0) {
        return QAPP_APP_NAME_TESTNET4;
    } else if (chain.compare("SIGNET") == 0) {
        return QAPP_APP_NAME_SIGNET;
    } else if (chain.compare("REGTEST") == 0) {
        return QAPP_APP_NAME_REGTEST;
    }
    return QAPP_APP_NAME_DEFAULT;
}

void setupChainQSettings(QGuiApplication* app, const QString& chain)
{
    app->setApplicationName(ChainQSettingsName(chain));
}

#ifdef ENABLE_TEST_AUTOMATION
void ApplyTestSettingsDir()
{
    const std::string settings_dir{gArgs.GetArg("-test-settings-dir", "")};
    if (settings_dir.empty()) {
        return;
    }

    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QString::fromStdString(settings_dir));
}
#endif

QString StartupMotionMode()
{
#ifdef ENABLE_TEST_AUTOMATION
    QString test_mode{QString::fromStdString(gArgs.GetArg("-test-motion", ""))};
    if (test_mode == QLatin1String("full") || test_mode == QLatin1String("reduced") || test_mode == QLatin1String("off")) return test_mode;
#endif
    return SystemPrefersReducedMotion() ? QStringLiteral("reduced") : QStringLiteral("full");
}

template <typename T>
T* ContextSingleton(QQmlEngine* qml_engine, const char* name)
{
    if (!qml_engine) return nullptr;
    auto* instance = qml_engine->rootContext()->contextProperty(QString::fromLatin1(name)).value<T*>();
    if (instance) QQmlEngine::setObjectOwnership(instance, QQmlEngine::CppOwnership);
    return instance;
}

} // namespace

void RegisterQmlTypesOnce()
{
    static bool registered{false};
    if (registered) return;

    qmlRegisterSingletonType<ApplicationModels>("org.bitcoincore.qt", 1, 0, "ApplicationModels",
        [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* { return new ApplicationModels(qml_engine); });
    qmlRegisterSingletonType<AppMode>("org.bitcoincore.qt", 1, 0, "AppMode", [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* {
        return ContextSingleton<AppMode>(qml_engine, "appMode");
    });
    qmlRegisterSingletonType<BuildInfo>("org.bitcoincore.qt", 1, 0, "BuildInfo", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new BuildInfo;
    });
    qmlRegisterSingletonType<DateLocale>("org.bitcoincore.qt", 1, 0, "DateLocale", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new DateLocale;
    });
    qmlRegisterSingletonType<Clipboard>("org.bitcoincore.qt", 1, 0, "Clipboard", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new Clipboard;
    });
    qmlRegisterSingletonType<UrlOpener>("org.bitcoincore.qt", 1, 0, "UrlOpener", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new UrlOpener;
    });
    qmlRegisterUncreatableType<BitcoinUriFileImport>("org.bitcoincore.qt", 1, 0, "BitcoinUriFileImport", "Created by BitcoinUri");
    qmlRegisterSingletonType<BitcoinUriModel>("org.bitcoincore.qt", 1, 0, "BitcoinUri", [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* {
        return ContextSingleton<BitcoinUriModel>(qml_engine, "bitcoinUriModel");
    });
    qmlRegisterSingletonType<FilePaths>("org.bitcoincore.qt", 1, 0, "FilePaths", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new FilePaths{};
    });
    qmlRegisterSingletonType<GlobalPreferences>("org.bitcoincore.qt", 1, 0, "GlobalPreferences", [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* {
        return ContextSingleton<GlobalPreferences>(qml_engine, "globalPreferences");
    });
    qmlRegisterSingletonType<MotionPreference>("org.bitcoincore.qt", 1, 0, "MotionPreference", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new MotionPreference(StartupMotionMode());
    });
    qmlRegisterSingletonType<QmlAppLocale>("org.bitcoincore.qt", 1, 0, "AppLocale", [](QQmlEngine*, QJSEngine*) -> QObject* {
        return new QmlAppLocale;
    });
    qmlRegisterType<QmlFileDialog>("org.bitcoincore.qt", 1, 0, "AppFileDialog");
    qmlRegisterType<IntegerInputValidator>("org.bitcoincore.qt", 1, 0, "IntegerInputValidator");
    qmlRegisterSingletonType<LocaleFormat>("org.bitcoincore.qt", 1, 0, "LocaleFormat", [](QQmlEngine* qml_engine, QJSEngine*) -> QObject* {
        auto* proxy = LocaleFormat::createEngineProxy(qml_engine);
        QQmlEngine::setObjectOwnership(proxy, QQmlEngine::CppOwnership);
        return proxy;
    });
    qmlRegisterType<BlockClockDial>("org.bitcoincore.qt", 1, 0, "BlockClockDial");
    qmlRegisterType<LineGraph>("org.bitcoincore.qt", 1, 0, "LineGraph");
    qmlRegisterType<DescriptorHighlighter>("org.bitcoincore.qt", 1, 0, "DescriptorHighlighter");
    qmlRegisterUncreatableType<PeerDetailsModel>("org.bitcoincore.qt", 1, 0, "PeerDetailsModel", "");
    qmlRegisterUncreatableType<DebugLogModel>("org.bitcoincore.qt", 1, 0, "DebugLogModel", "");
    qmlRegisterUncreatableType<RpcConsoleModel>("org.bitcoincore.qt", 1, 0, "RpcConsoleModel", "");
    qmlRegisterUncreatableType<NodeModel>("org.bitcoincore.qt", 1, 0, "NodeModel", "Owned by the application");
    qmlRegisterType<PaymentUriController>("org.bitcoincore.qt", 1, 0, "PaymentUriController");
    qmlRegisterType<PeerSelectionController>("org.bitcoincore.qt", 1, 0, "PeerSelectionController");
    qmlRegisterType<PostOnboardingWalletRouteController>("org.bitcoincore.qt", 1, 0, "PostOnboardingWalletRouteController");
    qmlRegisterType<WalletNavigationController>("org.bitcoincore.qt", 1, 0, "WalletNavigationController");
    qmlRegisterType<BitcoinAmount>("org.bitcoincore.qt", 1, 0, "BitcoinAmount");
    qmlRegisterType<BitcoinAddress>("org.bitcoincore.qt", 1, 0, "BitcoinAddress");
    qmlRegisterType<ActivityFilterProxyModel>("org.bitcoincore.qt", 1, 0, "ActivityFilterProxyModel");
    qmlRegisterUncreatableType<TransactionActivityModel>("org.bitcoincore.qt", 1, 0, "TransactionActivityModel", "Owned by WalletQmlModel");
    qmlRegisterType<TransactionActivityDetails>("org.bitcoincore.qt", 1, 0, "TransactionActivityDetails");
    qmlRegisterUncreatableType<AddressListModel>("org.bitcoincore.qt", 1, 0, "AddressListModel", "");
    qmlRegisterUncreatableType<CoreSettingsModel>("org.bitcoincore.qt", 1, 0, "CoreSettingsModel", "Owned by the application");
    qmlRegisterUncreatableType<CoreSettingEntryModel>("org.bitcoincore.qt", 1, 0, "CoreSettingEntryModel", "Owned by CoreSettingsModel");
    qmlRegisterType<PaymentRequest>("org.bitcoincore.qt", 1, 0, "PaymentRequest");
    qmlRegisterUncreatableType<Transaction>("org.bitcoincore.qt", 1, 0, "Transaction", "");
    qmlRegisterUncreatableType<SendRecipient>("org.bitcoincore.qt", 1, 0, "SendRecipient", "");

#ifdef ENABLE_WALLET
    qmlRegisterUncreatableType<BumpTransactionModel>("org.bitcoincore.qt", 1, 0, "BumpTransactionModel",
                                                      "BumpTransactionModel cannot be instantiated from QML");
    qmlRegisterUncreatableType<ReceiveAddressModel>("org.bitcoincore.qt", 1, 0, "ReceiveAddressModel",
                                                    "ReceiveAddressModel cannot be instantiated from QML");
    qmlRegisterUncreatableType<ExternalSignerModel>("org.bitcoincore.qt", 1, 0, "ExternalSignerModel",
                                                    "ExternalSignerModel cannot be instantiated from QML");
    qmlRegisterUncreatableType<WalletPayment>("org.bitcoincore.qt", 1, 0, "WalletPayment", "Owned by WalletQmlModel");
    qmlRegisterUncreatableType<WalletQmlModel>("org.bitcoincore.qt", 1, 0, "WalletQmlModel",
                                               "WalletQmlModel cannot be instantiated from QML");
    qmlRegisterUncreatableType<WalletQmlModelTransaction>("org.bitcoincore.qt", 1, 0, "WalletQmlModelTransaction",
                                                          "WalletQmlModelTransaction cannot be instantiated from QML");
    qmlRegisterUncreatableType<WalletListModel>("org.bitcoincore.qt", 1, 0, "WalletListModel",
                                                "WalletListModel cannot be instantiated from QML");
    qmlRegisterUncreatableType<WalletDescriptorExportListModel>("org.bitcoincore.qt", 1, 0, "WalletDescriptorExportListModel",
                                                                "Owned by WalletDescriptorsModel");
    qmlRegisterUncreatableType<WalletDescriptorExportItem>("org.bitcoincore.qt", 1, 0, "WalletDescriptorExportItem",
                                                           "Owned by WalletDescriptorsModel");
#endif

    registered = true;
}

namespace {

enum class PreInitOnboardingStatus {
    NOT_SHOWN,
    COMPLETED,
    CANCELED,
    FAILED,
};

bool ErrorSettingsRead(
    const bilingual_str& error,
    const std::vector<std::string>& details,
    std::optional<QmlOnboardingSettings::SettingsFileBackup>& settings_file_backup,
    QString& settings_file_backup_error,
    QmlQuitHandler& quit_handler,
    const std::function<void(QQmlApplicationEngine&)>& engine_created)
{
    const auto capture_backup = [&] {
        QmlOnboardingSettings::SettingsFileBackup backup;
        if (!QmlOnboardingSettings::CaptureSettingsFileBackup(
                gArgs,
                backup,
                &settings_file_backup_error)) {
            return false;
        }
        settings_file_backup = std::move(backup);
        return true;
    };

    if (gArgs.GetBoolArg("-resetguisettings", false)) return !capture_backup();

    qCritical().noquote() << QString::fromStdString(error.original);
    AppMode recovery_app_mode = SetupAppMode();
    GlobalPreferences recovery_preferences;
    RegisterQmlTypesOnce();

    // Declared after local models so reverse destruction tears down the engine
    // while referenced context objects are still alive.
    const auto engine = CreateInitErrorEngine();
    engine->rootContext()->setContextProperty(QStringLiteral("appMode"), &recovery_app_mode);
    engine->rootContext()->setContextProperty(QStringLiteral("globalPreferences"), &recovery_preferences);
    engine->rootContext()->setContextProperty(QStringLiteral("message"), QString::fromStdString(strprintf("%s.", error.translated)));
    engine->rootContext()->setContextProperty(QStringLiteral("details"), QString::fromStdString(util::MakeUnorderedList(details)));
    engine_created(*engine);

    engine->load(QUrl(QStringLiteral("qrc:///qml/pages/settingsrecovery.qml")));
    if (engine->rootObjects().isEmpty()) {
        return true;
    }

#ifdef ENABLE_TEST_AUTOMATION
    std::unique_ptr<TestBridge> test_bridge;
    if (gArgs.IsArgSet("-test-automation")) {
        const QString socket_path = QString::fromStdString(gArgs.GetArg("-test-automation", ""));
        if (!socket_path.isEmpty()) {
            test_bridge = std::make_unique<TestBridge>(engine.get(), socket_path);
        }
    }
#endif

    const QPointer<QQuickWindow> window = qobject_cast<QQuickWindow*>(engine->rootObjects().first());
    if (!window) {
        return true;
    }
    ExecStartupDialog(*engine, *window, quit_handler);
    const bool reset_confirmed = !quit_handler.isQuitRequested()
        && window
        && window->property("resetConfirmed").toBool();
    return reset_confirmed ? !capture_backup() : true;
}

struct PreInitOnboardingContext {
    std::unique_ptr<OnboardingOptionsModel> onboarding_options_model;
    QScopedPointer<const NetworkStyle> network_style;
    std::unique_ptr<QQmlApplicationEngine> engine;
#ifdef ENABLE_TEST_AUTOMATION
    std::unique_ptr<TestBridge> test_bridge;
#endif
    QPointer<QQuickWindow> window;

    void close()
    {
#ifdef ENABLE_TEST_AUTOMATION
        test_bridge.reset();
#endif
        if (window) {
            window->close();
        }
        engine.reset();
        network_style.reset();
        onboarding_options_model.reset();
    }
};

PreInitOnboardingStatus RunPreInitOnboarding(execution::Executor& executor, PreInitOnboardingContext& context, const std::vector<std::string>& argv, bool can_listen_ipc, QmlQuitHandler& quit_handler,
    const std::function<void(QQmlApplicationEngine&)>& engine_created,
    const std::function<void(QQmlApplicationEngine&)>& window_created)
{
    // Let InitConfig report invalid explicit datadirs with Core's standard
    // error instead of entering an onboarding preview that cannot override
    // the command line.
    if (!QmlDataDir::ValidateExplicitDataDir(gArgs).isEmpty()) {
        return PreInitOnboardingStatus::NOT_SHOWN;
    }
    const auto status = QmlOnboardingSettings::ResolveOnboardingStartupStatus(argv, can_listen_ipc);
    if (!status.ok && !status.settings_file_unreadable) {
        InitError(Untranslated(status.error.toStdString()));
        return PreInitOnboardingStatus::FAILED;
    }
    const bool show_onboarding = status.ok && status.should_show_onboarding;
    if (quit_handler.isQuitRequested()) return PreInitOnboardingStatus::CANCELED;
    if (!show_onboarding) {
        QmlDataDir::ApplyGuiDataDirSetting(gArgs);
        return quit_handler.isQuitRequested() ? PreInitOnboardingStatus::CANCELED : PreInitOnboardingStatus::NOT_SHOWN;
    }

    try {
        SelectParams(gArgs.GetChainType());
    } catch (const std::exception& e) {
        InitError(Untranslated(e.what()));
        return PreInitOnboardingStatus::FAILED;
    }

    context.onboarding_options_model = std::make_unique<OnboardingOptionsModel>(executor, argv, can_listen_ipc);

    context.network_style.reset(NetworkStyle::instantiate(Params().GetChainType()));
    assert(!context.network_style.isNull());

    context.engine = CreatePreInitEngine(context.network_style.data());
    engine_created(*context.engine);
    context.engine->rootContext()->setContextProperty("optionsModel", context.onboarding_options_model.get());
    context.engine->load(QUrl(QStringLiteral("qrc:///qml/pages/preinit.qml")));
    if (context.engine->rootObjects().isEmpty()) {
        return PreInitOnboardingStatus::FAILED;
    }

#ifdef ENABLE_TEST_AUTOMATION
    if (gArgs.IsArgSet("-test-automation")) {
        const QString socket_path = QString::fromStdString(gArgs.GetArg("-test-automation", ""));
        if (!socket_path.isEmpty()) {
            context.test_bridge = std::make_unique<TestBridge>(context.engine.get(), socket_path);
        }
    }
#endif

    context.window = qobject_cast<QQuickWindow*>(context.engine->rootObjects().first());
    if (!context.window) {
        return PreInitOnboardingStatus::FAILED;
    }

    qCInfo(qml_startup_log, "QML preinit window ready");

    QEventLoop loop;
    QObject::connect(context.engine->rootObjects().first(), SIGNAL(finished()), &loop, SLOT(quit()));
    QObject::connect(context.window, SIGNAL(closing(QQuickCloseEvent*)), &loop, SLOT(quit()));
    QObject::connect(&quit_handler, &QmlQuitHandler::quitRequested, &loop, &QEventLoop::quit);
    if (window_created) window_created(*context.engine);
    if (!quit_handler.isQuitRequested()) loop.exec();

    const bool completed = context.engine->rootObjects().first()->property("completed").toBool();
    if (!completed || quit_handler.isQuitRequested()) {
        context.close();
        return PreInitOnboardingStatus::CANCELED;
    }

    if (context.window) context.window->contentItem()->setEnabled(false);
    return PreInitOnboardingStatus::COMPLETED;
}

const QLatin1String PAYMENT_URI_PREFIX{"bitcoin:"};

constexpr std::chrono::milliseconds PAYMENT_URI_CONNECT_TIMEOUT{1000};
constexpr std::chrono::milliseconds PAYMENT_URI_REPLY_TIMEOUT{10000};
constexpr std::chrono::milliseconds PAYMENT_URI_OWNER_WAIT{3000};
constexpr qsizetype MAX_PENDING_PAYMENT_URIS{256};

QString PaymentUriServerName(const fs::path& network_data_dir)
{
    return PaymentUriIpc::ServerName(QString::fromStdString(fs::PathToString(network_data_dir)));
}

std::optional<int> PaymentUriHandOffExitCode(const PaymentUriIpc::SendResult& result)
{
    switch (result.status) {
    case PaymentUriIpc::SendStatus::NoReceiver:
        return std::nullopt;
    case PaymentUriIpc::SendStatus::Queued:
        return EXIT_SUCCESS;
    case PaymentUriIpc::SendStatus::Failed:
        InitError(Untranslated(strprintf("Payment request could not be handed to the running instance: %s",
                                         result.error.toStdString())));
        return EXIT_FAILURE;
    }
    AssertUnreachable();
}

// Collect bitcoin: URIs from the command line and reject every other loose token.
// ArgsManager moves the first dashless token and everything after it into
// m_command, which the GUI never reads, and splits that token on '=', which
// truncates a URI carrying parameters. Mirrors src/qt/bitcoin.cpp.
bool ParsePaymentUriArgs(int argc, char* argv[], QStringList& uris, std::string& error)
{
    bool uri_seen{false};
    for (int i = 1; i < argc; ++i) {
        const QString arg{QString::fromUtf8(argv[i])};
        // ArgsManager rewrites a leading '/' to '-' on Windows.
#ifdef WIN32
        const bool is_option{arg.startsWith(QLatin1Char('-')) || arg.startsWith(QLatin1Char('/'))};
#else
        const bool is_option{arg.startsWith(QLatin1Char('-'))};
#endif
        if (arg.startsWith(PAYMENT_URI_PREFIX, Qt::CaseInsensitive)) {
            uris.append(arg);
            uri_seen = true;
        } else if (is_option) {
            if (uri_seen) {
                error = strprintf("Options ('%s') cannot follow a BIP-21 payment URI", arg.section(QLatin1Char('='), 0, 0).toStdString());
                return false;
            }
        } else {
            error = strprintf("Command line contains unexpected token '%s'.", argv[i]);
            return false;
        }
    }
    return true;
}
} // namespace


int QmlGuiMain(int argc, char* argv[])
{
    BitcoinQmlApplication app;
    return app.run(argc, argv);
}

int BitcoinQmlApplication::run(int argc, char* argv[])
{
    ConfigureQmlCachePolicy();

    noui_connect();
    Q_INIT_RESOURCE(bitcoin_qml);
    qRegisterMetaType<interfaces::BlockAndHeaderTipInfo>("interfaces::BlockAndHeaderTipInfo");
    qRegisterMetaType<NodeSession::NotificationBatch>("NodeSession::NotificationBatch");
    qRegisterMetaType<Txid>("Txid");
    qRegisterMetaType<ChangeType>("ChangeType");

    QGuiApplication::styleHints()->setTabFocusBehavior(Qt::TabFocusAllControls);
    // Qt gets a synthetic argument list so it never parses the process command line:
    // a bitcoin: URI from a desktop handler can smuggle options that Qt would consume
    // before Bitcoin Core rejects them. See https://achow101.com/2021/02/0.18-uri-vuln.
    int qt_argc = 1;
    char qt_application_name[]{"bitcoin-core-app"};
    char* qt_argv[]{qt_application_name, nullptr};
    QApplication app(qt_argc, qt_argv);
    // Route onboarding worker diagnostics to Core's logger as soon as logging is configured.
    qInstallMessageHandler(StartupDebugMessageHandler);
    QmlQuitHandler quit_handler;
#if defined(Q_OS_WIN)
    QmlWinShutdownMonitor win_shutdown_monitor{[&quit_handler] { quit_handler.requestQuit(); }};
    app.installNativeEventFilter(&win_shutdown_monitor);
    const auto remove_win_shutdown_monitor = qScopeGuard([&app, &win_shutdown_monitor] {
        app.removeNativeEventFilter(&win_shutdown_monitor);
    });
#endif
    ButtonKeyActivation button_key_activation;
    app.setQuitOnLastWindowClosed(false);
    const auto drain_deferred_deletes_before_application_destruction = qScopeGuard([] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    });
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    std::unique_ptr<interfaces::Init> init = interfaces::MakeGuiInit(argc, argv);
    std::unique_ptr<interfaces::Node> node;
    std::unique_ptr<interfaces::Chain> chain;
    // Declared after init/node/chain so reverse-order RAII destruction always
    // drains and joins every pool thread while Core objects are still alive,
    // even on early error/cancel returns.
    execution::ThreadPool thread_pool;
    QStringList startup_warnings;
    bool startup_canceled{false};
    // Set while the onboarding window is open, so errors show inside it.
    QPointer<QQuickWindow> startup_error_window;
    btcsignals::scoped_connection gui_startup_message_handler{::uiInterface.ThreadSafeMessageBox.connect(
        [&](const bilingual_str& message, unsigned int style) {
            bool result{false};
            const auto handle_message = [&] {
                if (style & CClientUIInterface::ICON_WARNING) {
                    RecordStartupWarning(startup_warnings, message);
                } else if (!startup_canceled && !quit_handler.isQuitRequested()) {
                    result = startup_error_window
                        ? StartupErrorInWindow(*startup_error_window, message, quit_handler)
                        : InitErrorMessageBox(message, quit_handler,
                                              [this](QQmlApplicationEngine& engine) { qmlEngineCreated(engine); });
                }
            };
            if (QThread::currentThread() == app.thread()) {
                handle_message();
            } else {
                QMetaObject::invokeMethod(&app, handle_message, Qt::BlockingQueuedConnection);
            }
            return result;
        })};

    SetupEnvironment();
    util::ThreadSetInternalName("main");

    // must be set before parsing command-line options; otherwise,
    // if invalid parameters were passed, QSetting initialization would fail
    // and the error will be displayed on terminal.
    // must be set before OptionsModel is initialized or translations are loaded,
    // as it is used to locate QSettings
    app.setOrganizationName(QAPP_ORG_NAME);
    app.setOrganizationDomain(QAPP_ORG_DOMAIN);
    app.setApplicationName(QAPP_APP_NAME_DEFAULT);

    QmlTranslations translations;
    QString installed_language;
    const auto install_language = [&](const QString& lang) {
        installed_language = lang;
        translations.install(lang);
        LocaleFormat::setLanguage(QmlLocaleName(QmlNamesLocale()));
        QGuiApplication::setLayoutDirection(translations.layoutDirection(gArgs.GetBoolArg("-reverselayout", false)));
    };

    // Parse command-line options. We do this after qt in order to show an error if there are problems parsing these.
    SetupServerArgs(gArgs, init->canListenIpc());

    SetupQmlGuiArgs(gArgs);
    std::string error;
    if (!gArgs.ParseParameters(argc, argv, error)) {
        InitError(Untranslated(strprintf("Cannot parse command line arguments: %s\n", error)));
        return EXIT_FAILURE;
    }

    QStringList payment_uri_args;
    if (!ParsePaymentUriArgs(argc, argv, payment_uri_args, error)) {
        InitError(Untranslated(error + "\n"));
        return EXIT_FAILURE;
    }
#ifdef ENABLE_TEST_AUTOMATION
    ApplyTestSettingsDir();
#endif

    try {
        setupChainQSettings(&app, QString::fromStdString(gArgs.GetChainTypeString()).toUpper());
    } catch (const std::exception& e) {
        InitError(Untranslated(e.what()));
        return EXIT_FAILURE;
    }
    const QmlOnboardingSettings::GuiSettingsStore bootstrap_gui_settings{
        QmlOnboardingSettings::CurrentGuiSettingsStore()
    };

    LoadBundledFonts();

    AppMode app_mode = SetupAppMode();
    UrlOpener url_opener;
    BitcoinUriModel bitcoin_uri_model{thread_pool};
    PreferencesStore global_store{thread_pool, QStringLiteral(QAPP_APP_NAME_DEFAULT "-global"),
                                  bootstrap_gui_settings.organization_name, bootstrap_gui_settings.format, bootstrap_gui_settings.scope};
    GlobalPreferences global_preferences;
    RegisterQmlTypesOnce();
    const auto attach_app_engine = [this, &app_mode, &bitcoin_uri_model, &global_preferences](QQmlApplicationEngine& engine) {
        engine.rootContext()->setContextProperty(QStringLiteral("appMode"), &app_mode);
        engine.rootContext()->setContextProperty(QStringLiteral("bitcoinUriModel"), &bitcoin_uri_model);
        engine.rootContext()->setContextProperty(QStringLiteral("globalPreferences"), &global_preferences);
        qmlEngineCreated(engine);
    };

    PaymentUriHandler payment_uri_handler;
    payment_uri_handler.queueRequests(payment_uri_args);

    const QString cli_lang = QString::fromStdString(gArgs.GetArg("-lang", ""));
    const QString startup_language = cli_lang.isEmpty()
        ? QSettings().value(SettingsKeys::LANGUAGE, QmlLegacySettings::ReadLegacyGuiLanguage(QString::fromStdString(gArgs.GetChainTypeString()))).toString()
        : cli_lang;
    if (quit_handler.isQuitRequested()) return EXIT_SUCCESS;
    install_language(startup_language);

    std::vector<std::string> command_line_args;
    command_line_args.reserve(argc);
    for (int i = 0; i < argc; ++i) {
        command_line_args.emplace_back(argv[i]);
    }

    // Before onboarding, which a second instance must not show.
    if (!payment_uri_args.isEmpty()) {
        const QmlOnboardingSettings::OnboardingStartupStatus startup_status{
            QmlOnboardingSettings::ResolveOnboardingStartupStatus(command_line_args, init->canListenIpc())};
        if (startup_status.ok && !startup_status.network_data_dir.isEmpty()) {
            const QString server_name{PaymentUriIpc::ServerName(startup_status.network_data_dir)};
            if (auto exit_code{PaymentUriHandOffExitCode(PaymentUriIpc::SendRequests(
                    server_name, payment_uri_args, PAYMENT_URI_CONNECT_TIMEOUT, PAYMENT_URI_REPLY_TIMEOUT))}) {
                return *exit_code;
            }
        }
    }

    // Read saved appearance synchronously before creating either QML engine so
    // the first frame uses it without spinning a nested event loop; any legacy
    // key migration and later edits run asynchronously on global_store's strand.
    if (quit_handler.isQuitRequested()) return EXIT_SUCCESS;
    global_preferences.initialize(global_store, QStringLiteral(QAPP_APP_NAME_DEFAULT));

    PreInitOnboardingContext pre_init_onboarding_context;
    const PreInitOnboardingStatus pre_init_onboarding_status{
        RunPreInitOnboarding(thread_pool, pre_init_onboarding_context, command_line_args, init->canListenIpc(), quit_handler,
                            attach_app_engine,
                            [this](QQmlApplicationEngine& engine) { onboardingCreated(engine); })
    };
    switch (pre_init_onboarding_status) {
    case PreInitOnboardingStatus::COMPLETED:
        break;
    case PreInitOnboardingStatus::CANCELED:
        return EXIT_SUCCESS;
    case PreInitOnboardingStatus::FAILED:
        return EXIT_FAILURE;
    case PreInitOnboardingStatus::NOT_SHOWN:
        break;
    }

    std::optional<int> payment_uri_exit_code;
    const auto prepare_node = [&](const QmlOnboardingSettings::PendingApply* pending = nullptr) {
        QString settings_directory_error;
        if (pending && !QmlOnboardingSettings::PrepareSettingsDirectory(*pending, &settings_directory_error)) {
            return InitError(Untranslated(settings_directory_error.toStdString()));
        }
        std::optional<QmlOnboardingSettings::SettingsFileBackup> settings_file_backup;
        QString settings_file_backup_error;
        const auto read_error = [&](const bilingual_str& message, const std::vector<std::string>& details) {
            bool abort{true};
            const auto show_error = [&] {
                abort = ErrorSettingsRead(
                    message, details, settings_file_backup, settings_file_backup_error, quit_handler,
                    [this](QQmlApplicationEngine& engine) { qmlEngineCreated(engine); });
            };
            if (QThread::currentThread() == app.thread()) show_error();
            else QMetaObject::invokeMethod(&app, show_error, Qt::BlockingQueuedConnection);
            return abort;
        };
        if (auto error = common::InitConfig(gArgs, read_error)) {
            if (!settings_file_backup_error.isEmpty()) InitError(Untranslated(settings_file_backup_error.toStdString()));
            else if (error->status != common::ConfigStatus::ABORTED) InitError(error->message, error->details);
            return false;
        }
        const auto setup_settings = [&] {
            setupChainQSettings(&app, QString::fromStdString(gArgs.GetChainTypeString()).toUpper());
        };
        if (QThread::currentThread() == app.thread()) setup_settings();
        else QMetaObject::invokeMethod(&app, setup_settings, Qt::BlockingQueuedConnection);
        // Hold the locks through startup, rather than probing and leaving a
        // race before committing wizard choices to another node's profile.
        // Core accepts locks already held by this process in baseInitialize.
        // GetBlocksDirPath returns an empty path for an invalid -blocksdir;
        // locking that path would otherwise target the working directory.
        // GetBlocksDirPath also creates <datadir>/<network>/blocks and throws
        // if that is a regular file or a dangling symlink. Report it like
        // bitcoind instead of aborting without a window.
        try {
            if (!fs::is_directory(gArgs.GetBlocksDirPath())) {
                return InitError(strprintf(_("Specified blocks directory \"%s\" does not exist."), gArgs.GetArg("-blocksdir", "")));
            }
        } catch (const fs::filesystem_error& e) {
            return InitError(Untranslated(e.what()));
        }
        if (!payment_uri_args.isEmpty()) {
            payment_uri_exit_code = PaymentUriHandOffExitCode(PaymentUriIpc::LockDataDirOrHandOver(
                gArgs.GetDataDirNet(), payment_uri_args,
                PAYMENT_URI_OWNER_WAIT, PAYMENT_URI_CONNECT_TIMEOUT, PAYMENT_URI_REPLY_TIMEOUT));
            if (payment_uri_exit_code) return false;
        }
        if (!AppInitLockDirectories()) return false;
        QString finalize_settings_error;
        if (!QmlOnboardingSettings::FinalizeStartupSettings(
                gArgs, bootstrap_gui_settings, pending, nullptr, &finalize_settings_error,
                settings_file_backup ? &*settings_file_backup : nullptr)) {
            return InitError(Untranslated(finalize_settings_error.toStdString()));
        }
        // GUI programs should not print to the console unnecessarily.
        gArgs.SoftSetBoolArg("-printtoconsole", false);
        InitLogging(gArgs);
        InitParameterInteraction(gArgs);
        // Screen and style information belongs to the GUI thread.
        if (QThread::currentThread() == app.thread()) {
            QmlUtil::LogQtInfo();
        } else {
            QMetaObject::invokeMethod(&app, QmlUtil::LogQtInfo, Qt::BlockingQueuedConnection);
        }
        node = init->makeNode();
        chain = init->makeChain();
        if (!node->baseInitialize()) return false;

        return true;
    };

    bool prepared{false};
    if (pre_init_onboarding_status == PreInitOnboardingStatus::COMPLETED) {
        // The onboarding window stays visible until MainWindow is ready.
        // Its model owns the settings write, node preparation and worker cleanup.
        auto& context = pre_init_onboarding_context;
        startup_error_window = context.window;
        QEventLoop preparation_loop;
        bool preparation_finished{false};
        QObject::connect(context.window, &QWindow::visibleChanged, &preparation_loop,
                         [&](bool visible) { if (!visible) startup_canceled = true; });
        QObject::connect(context.onboarding_options_model.get(), &OnboardingOptionsModel::nodePrepared,
                         &preparation_loop, [&](bool success, const QString& error) {
            if (!error.isEmpty()) InitError(Untranslated(error.toStdString()));
            prepared = success;
            preparation_finished = true;
            preparation_loop.quit();
        });
        context.onboarding_options_model->prepareNode(gArgs, [&](const QmlOnboardingSettings::PendingApply& pending) {
            return prepare_node(&pending);
        });
        while (!preparation_finished) preparation_loop.exec();
        startup_error_window.clear();
        if (startup_canceled || quit_handler.isQuitRequested()) return EXIT_SUCCESS;
    } else {
        // No window is visible, so retain the original synchronous startup path.
        prepared = prepare_node();
    }
    if (payment_uri_exit_code) {
        pre_init_onboarding_context.close();
        return *payment_uri_exit_code;
    }
    if (!prepared) return EXIT_FAILURE;

    PaymentUriServer payment_uri_server;
    {
        QString listen_error;
        if (payment_uri_server.listen(PaymentUriServerName(gArgs.GetDataDirNet()), listen_error)) {
            payment_uri_server.setRequestSink([&payment_uri_handler](const QStringList& uris) {
                if (payment_uri_handler.pendingCount() + uris.size() > MAX_PENDING_PAYMENT_URIS) return false;
                payment_uri_handler.queueRequests(uris);
                return true;
            });
        } else {
            LogWarning("Payment requests from other instances are disabled: %s", listen_error.toStdString());
            RecordStartupWarning(startup_warnings, Untranslated(strprintf(
                "Payment requests opened while the application is running cannot be received: %s",
                listen_error.toStdString())));
        }
    }

    gui_startup_message_handler.disconnect();

    const bool wallet_enabled = WalletEnabledFromArgs();
    app_mode.setWalletEnabled(wallet_enabled);

    ChainModel chain_model{QString::fromStdString(gArgs.GetChainTypeString())};
    setupChainQSettings(&app, chain_model.networkName());

    NodeSession node_session{thread_pool, *node};
    PreferencesStore network_store{thread_pool};

    constexpr bool backend_ready{false};
    NodeModel node_model{node_session, backend_ready};
    node_model.addStartupWarnings(startup_warnings);
    auto block_clock_history{std::make_shared<BlockClockHistory>()};
    QmlInitExecutor init_executor{node_session, *node, [history = block_clock_history, node = node.get(), chain = chain.get()] {
        return SubscribeBlockClockHistory(*node, *chain, history);
    }};
    QmlShutdownCoordinator shutdown_coordinator{init_executor};
    QPointer<QQuickWindow> main_window;
    QPointer<OptionsQmlModel> options_model_ptr;
    bool shutdown_requested{false};
    bool shutdown_finished{false};
    bool initialization_failed{false};
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::finished, &app, [&] { shutdown_finished = true; });
    // Read the file the node actually writes, so -debuglogfile=<file> and
    // -nodebuglogfile are honoured rather than assuming <datadir>/debug.log.
    DebugLogModel debug_log_model{thread_pool, LogInstance().m_file_path, url_opener, LogInstance().m_print_to_file};
#ifdef ENABLE_WALLET
    std::unique_ptr<WalletManager> wallet_manager;
    if (wallet_enabled) {
        wallet_manager = std::make_unique<WalletManager>(node_session, network_store, url_opener);
        QObject::connect(
            &init_executor, &QmlInitExecutor::initializeResult, wallet_manager.get(),
            [wallet_manager = wallet_manager.get(), &shutdown_requested](bool success, interfaces::BlockAndHeaderTipInfo, bool, bool backend_shutdown_requested) {
                if (success && !shutdown_requested && !backend_shutdown_requested) {
                    wallet_manager->initialize();
                }
            });
    }
#endif
    QObject::connect(&node_model, &NodeModel::requestedInitialize, &init_executor, &QmlInitExecutor::initialize);
    QObject::connect(&init_executor, &QmlInitExecutor::backendShutdownRequested,
                     &node_model, &NodeModel::requestShutdown);
    QObject::connect(&node_model, &NodeModel::requestedShutdown,
                     &shutdown_coordinator, &QmlShutdownCoordinator::requestShutdown);
#if defined(Q_OS_WIN)
    win_shutdown_monitor.setShutdownCallback([&node_model] { node_model.requestShutdown(); });
    const auto clear_win_shutdown_callback = qScopeGuard([&win_shutdown_monitor] {
        win_shutdown_monitor.setShutdownCallback({});
    });
#endif
    QObject::connect(&node_model, &NodeModel::fatalExitRequested, &app, [](int exit_code) {
        std::_Exit(exit_code);
    });
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted, &node_model, [&] {
        shutdown_requested = true;
        init_executor.stopShutdownPolling();
        payment_uri_server.stopAccepting();
        // Stop settings persistence before disabling windows so focus loss on
        // an edited field during quit does not commit an unconfirmed draft.
        if (options_model_ptr) options_model_ptr->closeAdmission();
        for (auto* window : QGuiApplication::allWindows()) {
            if (auto* quick_window = qobject_cast<QQuickWindow*>(window)) quick_window->contentItem()->setEnabled(false);
        }
        node_model.requestShutdown();
        node_model.beginShutdown();
    });
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                     &debug_log_model, &DebugLogModel::stop);
#ifdef ENABLE_WALLET
    if (wallet_manager) {
        shutdown_coordinator.addParticipant(wallet_manager.get(), &WalletManager::walletsDrained,
                                            [&] { wallet_manager->beginShutdown(); });
    }
#endif
    QObject::connect(&init_executor, &QmlInitExecutor::initializeResult, &node_model, &NodeModel::initializeResult);
    QObject::connect(&init_executor, &QmlInitExecutor::initializeResult, &app,
                     [&](bool success, interfaces::BlockAndHeaderTipInfo, bool, bool backend_shutdown_requested) {
                         if (!success && !shutdown_requested && !backend_shutdown_requested) {
                             initialization_failed = true;
                         }
                     });
    QObject::connect(&init_executor, &QmlInitExecutor::runawayException, &node_model, [&](const QString& message) {
        initialization_failed = true;
        if (main_window) main_window->contentItem()->setEnabled(true);
        node_model.handleRunawayException(message);
        if (!main_window) {
            InitErrorMessageBox(Untranslated(node_model.startupError().toStdString()), quit_handler,
                                [this](QQmlApplicationEngine& engine) { qmlEngineCreated(engine); });
            node_model.requestShutdown();
        }
    });

    NetworkTrafficTower network_traffic_tower{node_session};
    QObject::connect(&node_model, &NodeModel::chainStateReady,
                     &network_traffic_tower, &NetworkTrafficTower::startSampling);
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                     &network_traffic_tower, &NetworkTrafficTower::beginShutdown);
    NetworkStatusModel network_status_model;
#ifdef __ANDROID__
    AndroidNotifier android_notifier{node_model};
#endif

    BlockClockModel block_clock_model{block_clock_history};

    DesktopWindowBehaviorModel desktop_window_behavior_model{network_store};
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                     &desktop_window_behavior_model, &DesktopWindowBehaviorModel::beginShutdown);
    DesktopTrayIconController desktop_tray_icon_controller;
    QObject::connect(&payment_uri_server, &PaymentUriServer::requestsReceived,
                     &desktop_tray_icon_controller, &DesktopTrayIconController::showMainWindow);

    qGuiApp->setQuitOnLastWindowClosed(false);
    QObject::connect(qGuiApp, &QGuiApplication::lastWindowClosed, &desktop_tray_icon_controller, [&] {
        // When the tray icon is visible the node keeps running in the background.
        if (desktop_tray_icon_controller.visible()) return;
        node_model.requestShutdown();
    });

    PeerListModel peer_model{node_session, nullptr, backend_ready};
    QObject::connect(&node_model, &NodeModel::chainStateReady,
                     &peer_model, &PeerListModel::backendInitialized);
    PeerListSortProxy peer_model_sort_proxy{nullptr};
    peer_model_sort_proxy.setSourceModel(&peer_model);

    BanListModel ban_list_model{node_session, nullptr, backend_ready};
    QObject::connect(&node_model, &NodeModel::bannedListChanged,
                     &ban_list_model, &BanListModel::refresh);
    QObject::connect(&node_model, &NodeModel::chainStateReady,
                     &ban_list_model, &BanListModel::backendInitialized);

    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted, &peer_model, [&] {
        peer_model.beginShutdown();
        ban_list_model.beginShutdown();
        block_clock_model.stop();
        QObject::disconnect(&node_model, nullptr, &ban_list_model, nullptr);
        QObject::disconnect(&node_model, nullptr, &block_clock_model, nullptr);
    });

    QScopedPointer<const NetworkStyle> network_style{NetworkStyle::instantiate(Params().GetChainType())};
    assert(!network_style.isNull());
    auto engine = CreateMainEngine(network_style.data());
    attach_app_engine(*engine);

    engine->rootContext()->setContextProperty("networkTrafficTower", &network_traffic_tower);
    engine->rootContext()->setContextProperty("networkStatusModel", &network_status_model);
    engine->rootContext()->setContextProperty("nodeModel", &node_model);
    engine->rootContext()->setContextProperty("chainModel", &chain_model);
    engine->rootContext()->setContextProperty("blockClockModel", &block_clock_model);
    engine->rootContext()->setContextProperty("peerTableModel", &peer_model);
    engine->rootContext()->setContextProperty("peerListModelProxy", &peer_model_sort_proxy);
    engine->rootContext()->setContextProperty("banListModel", &ban_list_model);
    engine->rootContext()->setContextProperty("debugLogModel", &debug_log_model);
    engine->rootContext()->setContextProperty("paymentUriHandler", &payment_uri_handler);

    RpcConsoleModel rpc_console_model{node_session};
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                     &rpc_console_model, &RpcConsoleModel::beginShutdown);
    QObject::connect(&node_model, &NodeModel::nodeInitialized,
                     &rpc_console_model, &RpcConsoleModel::onNodeInitialized);
    QObject::connect(&rpc_console_model, &RpcConsoleModel::quitRequested,
                     &node_model, &NodeModel::requestShutdown);
    engine->rootContext()->setContextProperty("rpcConsoleModel", &rpc_console_model);

#ifdef ENABLE_WALLET
    std::unique_ptr<WalletListModel> wallet_list_model;
    if (wallet_enabled) {
        wallet_list_model = std::make_unique<WalletListModel>(node_session, network_store, nullptr);
        QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                         wallet_list_model.get(), &WalletListModel::beginShutdown);
        QObject::connect(wallet_manager.get(), &WalletManager::walletLoadStateChanged,
                         wallet_list_model.get(), &WalletListModel::setWalletLoadState);
        QObject::connect(wallet_manager.get(), &WalletManager::walletImportInProgressChanged,
                         wallet_list_model.get(), [manager = wallet_manager.get(), list_model = wallet_list_model.get()]() {
                             list_model->setImportingWallet(manager->importingWalletName());
                         });
        QObject::connect(wallet_manager.get(), &WalletManager::walletInfoChanged,
                         wallet_list_model.get(), &WalletListModel::setWalletInfo);
        QObject::connect(wallet_manager.get(), &WalletManager::walletDisplayNamesChanged,
                         wallet_list_model.get(), &WalletListModel::refreshDisplayNames);
        QObject::connect(wallet_list_model.get(), &WalletListModel::walletListChanged,
                         wallet_manager.get(), [manager = wallet_manager.get()](bool has_wallets) {
                             manager->setNoWalletsFound(!has_wallets);
                         });
        // Re-publish open wallets' info whenever listWalletDir() updates rows so
        // newly discovered rows pick up already-open wallet balances/key schemes.
        QObject::connect(wallet_list_model.get(), &WalletListModel::walletListChanged,
                         wallet_manager.get(), &WalletManager::publishOpenWalletsInfo);
        QObject::connect(wallet_manager.get(), &WalletManager::initializedChanged,
                         wallet_list_model.get(), [manager = wallet_manager.get(), list_model = wallet_list_model.get()]() {
                             if (manager->initialized()) {
                                 list_model->listWalletDir();
                             }
                         });
        engine->rootContext()->setContextProperty("walletManager", wallet_manager.get());
        engine->rootContext()->setContextProperty("walletListModel", wallet_list_model.get());
    }
#endif

    OptionsQmlModel options_model(node_session, network_store);
    options_model_ptr = &options_model;
    shutdown_coordinator.addBeforeInterruptParticipant(&options_model, &OptionsQmlModel::shutdownFinished,
                                        [&] { options_model.beginShutdown(); });
#ifdef ENABLE_WALLET
    if (wallet_list_model) {
        wallet_list_model->setDisplayUnit(options_model.displayUnit());
        QObject::connect(&options_model, &OptionsQmlModel::displayUnitChanged,
                         wallet_list_model.get(), &WalletListModel::setDisplayUnit);
    }
    // Runs the signer command on NodeSession's signer executor, drained before Core shutdown.
    std::unique_ptr<ExternalSignerModel> external_signer_model;
    if (wallet_manager) {
        external_signer_model = std::make_unique<ExternalSignerModel>(node_session, gArgs, options_model);
        QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted,
                         external_signer_model.get(), &ExternalSignerModel::beginShutdown);
        wallet_manager->setExternalSignerModel(external_signer_model.get());
        engine->rootContext()->setContextProperty("externalSignerModel", external_signer_model.get());
    }
#endif
    engine->rootContext()->setContextProperty("optionsModel", &options_model);
    // Keep the startup language until the settings snapshot is ready, then
    // re-sync in case reset or chain switching changed the persisted language.
    const auto sync_ui_language = [&]() {
        const QString desired_language{options_model.language()};
        if (desired_language == installed_language) return;
        install_language(desired_language);
        engine->setUiLanguage(QmlLocaleName(QmlNamesLocale()));
        engine->retranslate();
    };
    if (options_model.settingsReady()) install_language(options_model.language());
    engine->setUiLanguage(QmlLocaleName(QmlNamesLocale()));

    // Retranslate the QML UI when settings finish loading or the user picks a new language.
    QObject::connect(&options_model, &OptionsQmlModel::languageChanged, &options_model, sync_ui_language);
    QObject::connect(&options_model, &OptionsQmlModel::settingsReadyChanged, &options_model, [&]() {
        if (options_model.settingsReady()) sync_ui_language();
    });

    desktop_tray_icon_controller.setBasePixmap(
        network_style->getTrayAndWindowIcon().pixmap(QSize(256, 256)));
    desktop_tray_icon_controller.setToolTip(
        QString(QObject::tr("%1 client").arg(CLIENT_NAME) + " " + network_style->getTitleAddText()).trimmed());
    const auto sync_tray_visibility = [&] {
        desktop_tray_icon_controller.setVisible(
            app_mode.isDesktop() && desktop_window_behavior_model.loaded() && desktop_window_behavior_model.showTrayIcon());
    };
    sync_tray_visibility();
    QObject::connect(&desktop_window_behavior_model, &DesktopWindowBehaviorModel::loadedChanged,
                     &desktop_tray_icon_controller, sync_tray_visibility);
    QObject::connect(&desktop_tray_icon_controller, &DesktopTrayIconController::supportedChanged,
        [&desktop_window_behavior_model](bool supported) {
            if (!supported) desktop_window_behavior_model.setShowTrayIcon(false);
    });

    if (app_mode.isDesktop()) {
        node_model.setRuntimeNotificationHandler(
            [tray = QPointer{&desktop_tray_icon_controller}, behavior = QPointer{&desktop_window_behavior_model}]
            (const QString& title, const QString& message, unsigned int style) {
                if (!tray || !behavior || !behavior->desktopNotifications()) return false;
                const auto icon = (style & CClientUIInterface::ICON_ERROR) ? QSystemTrayIcon::Critical :
                                  (style & CClientUIInterface::ICON_WARNING) ? QSystemTrayIcon::Warning :
                                                                             QSystemTrayIcon::Information;
                return tray->showNotification(title, message, icon);
            });
#ifdef ENABLE_WALLET
        if (wallet_manager) {
            // Subscribe every open wallet, independent of the selected wallet
            // and lazy activity views. Only cached GUI state is read here.
            const auto update_notifications = [&] {
                std::optional<int> unit;
                if (!shutdown_coordinator.isStopping() && !options_model.amountsHidden() &&
                    node_model.initialSyncComplete() && !node_model.blockSyncActive() &&
                    desktop_window_behavior_model.desktopNotifications() && desktop_tray_icon_controller.notificationsAvailable()) {
                    unit = options_model.displayUnit();
                }
                const auto wallets = wallet_manager->openWallets();
                for (auto* object : wallets) {
                    auto* wallet = qobject_cast<WalletQmlModel*>(object);
                    if (!wallet) continue;
                    wallet->setTransactionNotifications(unit, wallets.size() > 1);
                    QObject::connect(wallet, &WalletQmlModel::transactionNotification,
                                     &desktop_tray_icon_controller, &DesktopTrayIconController::showTransactionNotification,
                                     Qt::UniqueConnection);
                }
            };
            const auto watch = [&](auto* sender, auto signal) {
                QObject::connect(sender, signal, &options_model, update_notifications);
            };
            watch(wallet_manager.get(), &WalletManager::openWalletsChanged);
            watch(&options_model, &OptionsQmlModel::settingsReadyChanged);
            watch(&options_model, &OptionsQmlModel::displayUnitChanged);
            watch(&options_model, &OptionsQmlModel::amountsHiddenChanged);
            watch(&node_model, &NodeModel::initialSyncCompleteChanged);
            watch(&node_model, &NodeModel::blockSyncActiveChanged);
            watch(&desktop_window_behavior_model, &DesktopWindowBehaviorModel::desktopNotificationsChanged);
            watch(&desktop_tray_icon_controller, &DesktopTrayIconController::notificationsAvailableChanged);
            watch(&shutdown_coordinator, &QmlShutdownCoordinator::shutdownStarted);
            update_notifications();
        }
#endif
    }

    engine->rootContext()->setContextProperty("desktopWindowBehaviorModel", &desktop_window_behavior_model);
    engine->rootContext()->setContextProperty("desktopTrayIconController", &desktop_tray_icon_controller);
    engine->rootContext()->setContextProperty("quitHandler", &quit_handler);

    engine->setInitialProperties({
        {QStringLiteral("walletAvailableForUi"), wallet_enabled},
        {QStringLiteral("appModeDesktopForUi"), app_mode.mode() == AppMode::DESKTOP},
        {QStringLiteral("preInitOnboardingRanForUi"), pre_init_onboarding_status == PreInitOnboardingStatus::COMPLETED},
    });
    const auto shutdown_before_startup_return = [&] {
        pre_init_onboarding_context.close();
        QEventLoop loop;
        QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::finished, &loop, &QEventLoop::quit);
        node_model.requestShutdown();
        while (!shutdown_finished) loop.exec();
    };
    if (quit_handler.isQuitRequested()) {
        shutdown_before_startup_return();
        return EXIT_SUCCESS;
    }
    engine->load(QUrl(QStringLiteral("qrc:///qml/pages/MainWindow.qml")));
    if (engine->rootObjects().isEmpty()) {
        shutdown_before_startup_return();
        return EXIT_FAILURE;
    }

    main_window = qobject_cast<QQuickWindow*>(engine->rootObjects().first());
    if (!main_window) {
        shutdown_before_startup_return();
        return EXIT_FAILURE;
    }
    desktop_tray_icon_controller.setMainWindow(main_window);
#if defined(Q_OS_WIN)
    QmlWinShutdownMonitor::registerShutdownBlockReason(
        //: Shown by Windows while waiting for Bitcoin Core App to finish shutting down before OS logout or restart.
        QObject::tr("%1 didn't yet exit safely…").arg(CLIENT_NAME),
        main_window->winId());
#endif
    if (pre_init_onboarding_context.window) {
        main_window->setGeometry(pre_init_onboarding_context.window->geometry());
    }
    pre_init_onboarding_context.close();

    if (quit_handler.isQuitRequested() || shutdown_requested) {
        shutdown_before_startup_return();
        return EXIT_SUCCESS;
    }
    const auto exit_main_event_loop = [&initialization_failed] {
        QCoreApplication::exit(initialization_failed ? EXIT_FAILURE : EXIT_SUCCESS);
    };
    QObject::connect(&shutdown_coordinator, &QmlShutdownCoordinator::finished,
                     qGuiApp, exit_main_event_loop, Qt::QueuedConnection);

#ifdef ENABLE_TEST_AUTOMATION
    std::unique_ptr<TestBridge> test_bridge;
    if (gArgs.IsArgSet("-test-automation")) {
        QString socket_path = QString::fromStdString(gArgs.GetArg("-test-automation", ""));
        if (socket_path.isEmpty()) {
            // Default to a socket in the data directory.
            socket_path = QString::fromStdString(
                (gArgs.GetDataDirNet() / "test_bridge.sock").utf8string());
        }
        test_bridge = std::make_unique<TestBridge>(engine.get(), socket_path);
    }
#endif

    // Install qDebug() message handler to route to debug.log
    qInstallMessageHandler(DebugMessageHandler);

    qInfo() << "Graphics API in use:" << QmlUtil::GraphicsApi(main_window);

    init_executor.startShutdownPolling();
    m_node = node.get();
    m_node_model = &node_model;
    m_engine = engine.get();
    const auto clear_runtime = qScopeGuard([this] {
        m_node = nullptr;
        m_node_model = nullptr;
        m_engine = nullptr;
    });
    windowCreated();
    const int exit_code{qGuiApp->exec()};
#ifdef ENABLE_TEST_AUTOMATION
    test_bridge.reset();
#endif
    engine.reset();
    return exit_code;
}

interfaces::Node& BitcoinQmlApplication::node() const
{
    assert(m_node);
    return *m_node;
}

NodeModel& BitcoinQmlApplication::nodeModel() const
{
    assert(m_node_model);
    return *m_node_model;
}

QQmlApplicationEngine& BitcoinQmlApplication::engine() const
{
    assert(m_engine);
    return *m_engine;
}

QQuickWindow* BitcoinQmlApplication::window() const
{
    return qobject_cast<QQuickWindow*>(engine().rootObjects().constFirst());
}

void BitcoinQmlApplication::requestShutdown()
{
    nodeModel().requestShutdown();
}
