// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/guithread.h>
#include <qml/quithandler.h>
#include <qml/startupdialog.h>
#include <qml/strand.h>
#include <qml/threadpool.h>
#include <test/mocks/manualexecutor.h>

#include <QApplication>
#include <QEventLoop>
#include <QMessageBox>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStyleFactory>
#include <QTimer>
#include <QtTest/QtTest>

#include <atomic>

namespace {
void SendApplicationQuitEvent()
{
    QEvent quit{QEvent::Quit};
    QCoreApplication::sendEvent(QCoreApplication::instance(), &quit);
}
}

class BootstrapBeforeExecTests : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase()
    {
        QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
        qApp->setQuitOnLastWindowClosed(false);
    }
    void dismissedStartupDialogAllowsFinalDrain_data();
    void dismissedStartupDialogAllowsFinalDrain();
    void repeatedNativeQuitAllowsOnboardingExitAndFinalDrain();
    void nativeQuitRejectsSettingsRecoveryDialog();
    void preQuitSkipsQmlStartupDialogEventLoop();
};

void BootstrapBeforeExecTests::nativeQuitRejectsSettingsRecoveryDialog()
{
    QmlQuitHandler quit_handler;
    QMessageBox dialog{QMessageBox::Critical, "Settings", "Unreadable settings", QMessageBox::Reset | QMessageBox::Abort};
    QTimer::singleShot(0, this, SendApplicationQuitEvent);
    QCOMPARE(ExecStartupDialog(dialog, quit_handler), int(QDialog::Rejected));
    QVERIFY(quit_handler.isQuitRequested());
    // A subsequent prompt must not enter another event loop after quitting.
    QCOMPARE(ExecStartupDialog(dialog, quit_handler), int(QDialog::Rejected));
}

void BootstrapBeforeExecTests::preQuitSkipsQmlStartupDialogEventLoop()
{
    QmlQuitHandler quit_handler;
    SendApplicationQuitEvent();
    QVERIFY(quit_handler.isQuitRequested());
    QQmlApplicationEngine engine;
    QQuickWindow window;
    // Must return immediately without entering a nested event loop.
    ExecStartupDialog(engine, window, quit_handler);
}

void BootstrapBeforeExecTests::dismissedStartupDialogAllowsFinalDrain_data()
{
    QTest::addColumn<QString>("action");
    QTest::newRow("native-quit") << QStringLiteral("quit");
    QTest::newRow("qml-close-button") << QStringLiteral("qml");
    QTest::newRow("window-close") << QStringLiteral("close");
}

void BootstrapBeforeExecTests::dismissedStartupDialogAllowsFinalDrain()
{
    QFETCH(QString, action);
    QmlQuitHandler quit_handler;
    QQmlApplicationEngine engine;
    QQuickWindow window;
    window.show();
    QTimer::singleShot(0, this, [&] {
        if (action == "quit") SendApplicationQuitEvent();
        else if (action == "qml") Q_EMIT engine.quit();
        else window.close();
    });
    ExecStartupDialog(engine, window, quit_handler);
    std::atomic_bool work_finished{false};
    execution::ThreadPool pool;
    execution::Strand strand{pool};
    strand.post([&] { work_finished = true; });
    strand.close();
    QEventLoop drain;
    bool drained{false};
    strand.whenDrained([&] {
        guithread::PostToGui([&] { drained = true; drain.quit(); });
    });
    while (!drained) drain.exec();
    QVERIFY(work_finished.load());
    if (action == "close") {
        QVERIFY(!quit_handler.isQuitRequested());
    }
}

void BootstrapBeforeExecTests::repeatedNativeQuitAllowsOnboardingExitAndFinalDrain()
{
    QmlQuitHandler quit_handler;
    QSignalSpy requested{&quit_handler, &QmlQuitHandler::quitRequested};
    QEventLoop onboarding;
    connect(&quit_handler, &QmlQuitHandler::quitRequested, &onboarding, &QEventLoop::quit);
    QTimer::singleShot(0, this, SendApplicationQuitEvent);
    onboarding.exec();

    bool work_finished{false};
    ManualExecutor executor;
    execution::Strand strand{executor};
    QVERIFY(strand.post([&] { work_finished = true; }));
    QTimer::singleShot(0, this, [&] {
        SendApplicationQuitEvent();
        QTimer::singleShot(0, this, [&] { executor.drain(); });
    });
    strand.close();
    QEventLoop drain;
    bool drained{false};
    strand.whenDrained([&] {
        guithread::PostToGui([&] { drained = true; drain.quit(); });
    });
    while (!drained) drain.exec();
    QVERIFY(work_finished);
    QCOMPARE(requested.size(), 2);
}

QTEST_MAIN(BootstrapBeforeExecTests)
#include "test_bootstrap.moc"
