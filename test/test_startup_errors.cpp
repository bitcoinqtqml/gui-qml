// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/bitcoinqmlapplication.h>
#include <qml/models/nodemodel.h>
#include <qml/models/onboardingoptionsmodel.h>
#include <qml/quithandler.h>
#include <qml/test/click_helpers.h>
#include <qml/test/object_lookup.h>
#include <util/translation.h>

#include <QCoreApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

const TranslateFn G_TRANSLATION_FUN{nullptr};

// Run once per process: Core startup and the QApplication have process lifetime.
class StartupErrorApplication : public BitcoinQmlApplication
{
public:
    bool observed_error{false};
    bool observed_settings_recovery{false};
    bool clicked_recovery_action{false};
    bool reached_main_window{false};
    bool stayed_running_after_reset{false};
    bool spurious_quit_observed{false};

protected:
    void qmlEngineCreated(QQmlApplicationEngine& engine) override
    {
        QTimer::singleShot(0, &engine, [this, &engine] {
            auto* window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow*>(engine.rootObjects().first());
            if (window && window->objectName() == QLatin1String("settingsRecoveryWindow")) {
                const auto message = engine.rootContext()->contextProperty("message").toString();
                const auto details = engine.rootContext()->contextProperty("details").toString();
                observed_settings_recovery = window->isVisible() && !message.isEmpty();
                std::fprintf(stderr, "SETTINGS_RECOVERY: %s | %s\n", qPrintable(message), qPrintable(details));
                const QByteArray action = qgetenv("BITCOIN_QML_SETTINGS_RECOVERY_ACTION");
                if (action == "close") {
                    clicked_recovery_action = true;
                    window->close();
                    return;
                }
                const QString button_name = action == "reset"
                    ? QStringLiteral("settingsRecoveryResetButton")
                    : QStringLiteral("settingsRecoveryQuitButton");
                const auto found = qmltest::FindNamedObject(engine.rootObjects(), button_name);
                auto* button = qobject_cast<QQuickItem*>(found.object);
                QString click_error;
                if (!button || !qmltest::ClickQuickItem(button, &click_error)) {
                    std::fprintf(stderr, "SETTINGS_RECOVERY_CLICK_FAILED: %s (%s)\n",
                                 qPrintable(button_name),
                                 qPrintable(click_error.isEmpty() ? found.error : click_error));
                    window->close();
                    return;
                }
                clicked_recovery_action = true;
                return;
            }
            const auto message = engine.rootContext()->contextProperty("message").toString();
            if (message.isEmpty()) return;
            observed_error = window && window->isVisible();
            std::fprintf(stderr, "STARTUP_ERROR: %s\n", qPrintable(message));
            Q_EMIT engine.quit();
        });
    }

    void windowCreated() override
    {
        if (!observed_settings_recovery || qgetenv("BITCOIN_QML_SETTINGS_RECOVERY_ACTION") != "reset") {
            return;
        }
        reached_main_window = true;
        auto* quit_handler = qobject_cast<QmlQuitHandler*>(
            engine().rootContext()->contextProperty("quitHandler").value<QObject*>());
        if (!quit_handler) {
            spurious_quit_observed = true;
            requestShutdown();
            return;
        }
        if (quit_handler->isQuitRequested()) {
            spurious_quit_observed = true;
        }
        QObject::connect(quit_handler, &QmlQuitHandler::quitRequested, &engine(), [this] {
            if (!m_shutdown_initiated_by_test) {
                spurious_quit_observed = true;
            }
        });
        QObject::connect(&nodeModel(), &NodeModel::requestedShutdown, &engine(), [this] {
            if (!m_shutdown_initiated_by_test) {
                spurious_quit_observed = true;
            }
        });
        // Keep the main event loop running long enough to catch any leaked
        // quit event from the recovery dialog before requesting shutdown.
        QTimer::singleShot(1500, &engine(), [this, quit_handler] {
            auto* main_window = window();
            if (!spurious_quit_observed && !quit_handler->isQuitRequested() && main_window && main_window->isVisible()) {
                stayed_running_after_reset = true;
            }
            m_shutdown_initiated_by_test = true;
            requestShutdown();
        });
    }

    void onboardingCreated(QQmlApplicationEngine& engine) override
    {
        auto* model = qobject_cast<OnboardingOptionsModel*>(engine.rootContext()->contextProperty("optionsModel").value<QObject*>());
        auto* root = engine.rootObjects().first();
        auto* error_timer = new QTimer(&engine);
        QObject::connect(error_timer, &QTimer::timeout, &engine, [this, root, error_timer] {
            auto* popup = root->findChild<QObject*>(QStringLiteral("preInitStartupErrorPopup"));
            if (!popup || !popup->property("visible").toBool()) return;
            error_timer->stop();
            const auto message = popup->property("message").toString();
            observed_error = !message.isEmpty();
            std::fprintf(stderr, "STARTUP_ERROR: %s\n", qPrintable(message));
            QMetaObject::invokeMethod(popup, "close");
        });
        error_timer->start(10);

        auto* timer = new QTimer(&engine);
        QObject::connect(timer, &QTimer::timeout, &engine, [model, timer, root] {
            if (model->validationPending()) return;
            timer->stop();
            model->setPrune(true);
            root->setProperty("completed", true);
            QMetaObject::invokeMethod(root, "finished");
        });
        timer->start(10);
    }

private:
    bool m_shutdown_initiated_by_test{false};
};

int main(int argc, char* argv[])
{
    StartupErrorApplication app;
    const int status = app.run(argc, argv);
    const QByteArray recovery_action = qgetenv("BITCOIN_QML_SETTINGS_RECOVERY_ACTION");
    if (recovery_action == "quit" || recovery_action == "close") {
        return status == EXIT_FAILURE
            && app.observed_settings_recovery
            && app.clicked_recovery_action
            && !app.reached_main_window
            ? EXIT_SUCCESS
            : EXIT_FAILURE;
    }
    if (recovery_action == "reset") {
        return status == EXIT_SUCCESS
            && app.observed_settings_recovery
            && app.clicked_recovery_action
            && app.reached_main_window
            && app.stayed_running_after_reset
            && !app.spurious_quit_observed
            ? EXIT_SUCCESS
            : EXIT_FAILURE;
    }
    return status == EXIT_FAILURE && app.observed_error ? EXIT_SUCCESS : EXIT_FAILURE;
}
