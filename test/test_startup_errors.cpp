// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/bitcoinqmlapplication.h>
#include <qml/models/onboardingoptionsmodel.h>
#include <util/translation.h>

#include <QCoreApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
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
                if (action == "reset") {
                    window->setProperty("resetConfirmed", true);
                } else {
                    window->setProperty("resetConfirmed", false);
                }
                Q_EMIT engine.quit();
                return;
            }
            if (observed_settings_recovery && qgetenv("BITCOIN_QML_SETTINGS_RECOVERY_ACTION") == "reset") {
                if (auto* quit_handler = engine.rootContext()->contextProperty("quitHandler").value<QObject*>()) {
                    QMetaObject::invokeMethod(quit_handler, "requestQuit");
                } else {
                    Q_EMIT engine.quit();
                }
                return;
            }
            const auto message = engine.rootContext()->contextProperty("message").toString();
            if (message.isEmpty()) return;
            observed_error = window && window->isVisible();
            std::fprintf(stderr, "STARTUP_ERROR: %s\n", qPrintable(message));
            Q_EMIT engine.quit();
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
};

int main(int argc, char* argv[])
{
    StartupErrorApplication app;
    const int status = app.run(argc, argv);
    const QByteArray recovery_action = qgetenv("BITCOIN_QML_SETTINGS_RECOVERY_ACTION");
    if (recovery_action == "quit") {
        return status == EXIT_FAILURE && app.observed_settings_recovery ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (recovery_action == "reset") {
        return status == EXIT_SUCCESS && app.observed_settings_recovery ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    return status == EXIT_FAILURE && app.observed_error ? EXIT_SUCCESS : EXIT_FAILURE;
}
