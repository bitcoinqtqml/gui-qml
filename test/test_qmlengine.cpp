// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/appmode.h>
#include <qml/localeformat.h>
#include <qml/models/bitcoinurimodel.h>
#include <qml/models/globalpreferences.h>
#include <qml/networkstyle.h>
#include <qml/qmlengine.h>

#include <QHostAddress>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>

#include <memory>

class QmlEngineTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void initErrorEngine_blocksNetwork();
    void initErrorEngine_loadsBundledImage();
    void preInitEngine_blocksNetwork();
    void preInitEngine_loadsLocalImages();
    void mainEngine_blocksNetwork();
    void mainEngine_loadsLocalImages();
    void multipleEngineCreateDestroyCycles();
    void enginesIsolateBoundSingletonServices();

private: // NOLINT(readability-redundant-access-specifiers)
    std::unique_ptr<const NetworkStyle> m_network_style;
};

namespace {

std::unique_ptr<QObject> CreateObject(QQmlApplicationEngine& engine, const QString& qml)
{
    QQmlComponent component{&engine};
    component.setData(qml.toUtf8(), QUrl{});
    std::unique_ptr<QObject> object{component.create()};
    if (!object) {
        qWarning().noquote() << component.errorString();
    }
    return object;
}

void VerifyNetworkBlocked(QQmlApplicationEngine& engine)
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QSignalSpy connections{&server, &QTcpServer::newConnection};
    const QString url{QStringLiteral("http://127.0.0.1:%1/remote.png").arg(server.serverPort())};

    const auto root = CreateObject(engine, QStringLiteral(R"(
        import QtQuick
        Item {
            property bool imageFailed: remoteImage.status === Image.Error
            property bool xhrDone: false
            property int xhrStatus: -1
            Image {
                id: remoteImage
                source: "%1"
            }
            Component.onCompleted: {
                const request = new XMLHttpRequest()
                request.onreadystatechange = function() {
                    if (request.readyState === XMLHttpRequest.DONE) {
                        xhrStatus = request.status
                        xhrDone = true
                    }
                }
                request.open("GET", "%1")
                request.send()
            }
        }
    )").arg(url));
    QVERIFY(root);

    QTRY_VERIFY(connections.count() > 0 ||
                (root->property("imageFailed").toBool() && root->property("xhrDone").toBool()));
    QCOMPARE(connections.count(), 0);
    QCOMPARE(root->property("xhrStatus").toInt(), 0);
    QVERIFY(!server.hasPendingConnections());
}

void VerifyImageLoads(QQmlApplicationEngine& engine, const QString& source)
{
    const auto root = CreateObject(engine, QStringLiteral(R"(
        import QtQuick
        Image {
            property bool loaded: status === Image.Ready
            property bool failed: status === Image.Error
            source: "%1"
            sourceSize: Qt.size(16, 16)
        }
    )").arg(source));
    QVERIFY(root);

    QTRY_VERIFY(root->property("loaded").toBool() || root->property("failed").toBool());
    QVERIFY2(root->property("loaded").toBool(), qPrintable(source));
}

const QString BUNDLED_IMAGE{QStringLiteral("qrc:/icons/alert-filled")};
const QString PROVIDER_IMAGE{QStringLiteral("image://images/alert-filled")};
const QString QR_IMAGE{QStringLiteral("image://qr/bitcoin:test?fg=black&bg=white")};

} // namespace

void QmlEngineTests::initTestCase()
{
    Q_INIT_RESOURCE(bitcoin_qml);
    m_network_style.reset(NetworkStyle::instantiate(ChainType::MAIN));
    QVERIFY(m_network_style);
}

void QmlEngineTests::initErrorEngine_blocksNetwork()
{
    const auto engine = CreateInitErrorEngine();
    VerifyNetworkBlocked(*engine);
}

void QmlEngineTests::initErrorEngine_loadsBundledImage()
{
    const auto engine = CreateInitErrorEngine();
    VerifyImageLoads(*engine, BUNDLED_IMAGE);
}

void QmlEngineTests::preInitEngine_blocksNetwork()
{
    const auto engine = CreatePreInitEngine(m_network_style.get());
    VerifyNetworkBlocked(*engine);
}

void QmlEngineTests::preInitEngine_loadsLocalImages()
{
    const auto engine = CreatePreInitEngine(m_network_style.get());
    VerifyImageLoads(*engine, BUNDLED_IMAGE);
    VerifyImageLoads(*engine, PROVIDER_IMAGE);
}

void QmlEngineTests::mainEngine_blocksNetwork()
{
    const auto engine = CreateMainEngine(m_network_style.get());
    VerifyNetworkBlocked(*engine);
}

void QmlEngineTests::mainEngine_loadsLocalImages()
{
    const auto engine = CreateMainEngine(m_network_style.get());
    VerifyImageLoads(*engine, BUNDLED_IMAGE);
    VerifyImageLoads(*engine, PROVIDER_IMAGE);
    VerifyImageLoads(*engine, QR_IMAGE);
}

void QmlEngineTests::multipleEngineCreateDestroyCycles()
{
    for (int i = 0; i < 3; ++i) {
        auto init_engine = CreateInitErrorEngine();
        VerifyImageLoads(*init_engine, BUNDLED_IMAGE);
        init_engine.reset();

        auto pre_init_engine = CreatePreInitEngine(m_network_style.get());
        VerifyImageLoads(*pre_init_engine, PROVIDER_IMAGE);
        pre_init_engine.reset();

        auto main_engine = CreateMainEngine(m_network_style.get());
        VerifyImageLoads(*main_engine, QR_IMAGE);
        main_engine.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

void QmlEngineTests::enginesIsolateBoundSingletonServices()
{
    RegisterQmlTypesOnce();
    const bool had_language = LocaleFormat::instance().hasLanguage();
    const QString previous_language = LocaleFormat::instance().name();
    const auto restore_locale = qScopeGuard([&] {
        LocaleFormat::setLanguage(had_language ? previous_language : QString{});
    });
    LocaleFormat::setLanguage(QStringLiteral("fr_FR"));

    AppMode mode1{AppMode::DESKTOP, /*wallet_enabled=*/true};
    BitcoinUriModel uri1;
    GlobalPreferences prefs1;
    prefs1.setPaletteId(QStringLiteral("palette-one"));

    AppMode mode2{AppMode::MOBILE, /*wallet_enabled=*/false};
    BitcoinUriModel uri2;
    GlobalPreferences prefs2;
    prefs2.setPaletteId(QStringLiteral("palette-two"));

    // Declared after models so reverse destruction destroys engines first.
    auto engine1 = CreateQmlEngine();
    engine1->rootContext()->setContextProperty(QStringLiteral("appMode"), &mode1);
    engine1->rootContext()->setContextProperty(QStringLiteral("bitcoinUriModel"), &uri1);
    engine1->rootContext()->setContextProperty(QStringLiteral("globalPreferences"), &prefs1);

    auto engine2 = CreateQmlEngine();
    engine2->rootContext()->setContextProperty(QStringLiteral("appMode"), &mode2);
    engine2->rootContext()->setContextProperty(QStringLiteral("bitcoinUriModel"), &uri2);
    engine2->rootContext()->setContextProperty(QStringLiteral("globalPreferences"), &prefs2);

    const QString probe_qml{QStringLiteral(R"(
        import QtQuick
        import org.bitcoincore.qt 1.0
        QtObject {
            readonly property bool isDesktop: AppMode.isDesktop
            readonly property bool walletEnabled: AppMode.walletEnabled
            readonly property string paletteId: GlobalPreferences.paletteId
            readonly property bool hasBuildVersion: BuildInfo.fullClientVersion.length > 0
            readonly property QtObject clipboardObj: Clipboard
            readonly property QtObject urlOpenerObj: UrlOpener
            readonly property bool hasLanguage: LocaleFormat.hasLanguage
            readonly property string localeName: LocaleFormat.name
        }
    )")};

    auto obj1 = CreateObject(*engine1, probe_qml);
    auto obj2 = CreateObject(*engine2, probe_qml);
    QVERIFY(obj1);
    QVERIFY(obj2);

    QCOMPARE(obj1->property("isDesktop").toBool(), true);
    QCOMPARE(obj1->property("walletEnabled").toBool(), true);
    QCOMPARE(obj1->property("paletteId").toString(), QStringLiteral("palette-one"));
    QCOMPARE(obj1->property("hasBuildVersion").toBool(), true);
    QVERIFY(obj1->property("clipboardObj").value<QObject*>() != nullptr);
    QVERIFY(obj1->property("urlOpenerObj").value<QObject*>() != nullptr);
    QCOMPARE(obj1->property("hasLanguage").toBool(), true);
    QCOMPARE(obj1->property("localeName").toString(), QStringLiteral("fr_FR"));

    QCOMPARE(obj2->property("isDesktop").toBool(), false);
    QCOMPARE(obj2->property("walletEnabled").toBool(), false);
    QCOMPARE(obj2->property("paletteId").toString(), QStringLiteral("palette-two"));
    QCOMPARE(obj2->property("hasBuildVersion").toBool(), true);
    QVERIFY(obj2->property("clipboardObj").value<QObject*>() != nullptr);
    QVERIFY(obj2->property("urlOpenerObj").value<QObject*>() != nullptr);
    // Stateless singletons are created independently per QML engine.
    QVERIFY(obj1->property("clipboardObj").value<QObject*>() != obj2->property("clipboardObj").value<QObject*>());
    QVERIFY(obj1->property("urlOpenerObj").value<QObject*>() != obj2->property("urlOpenerObj").value<QObject*>());
    QCOMPARE(obj2->property("hasLanguage").toBool(), true);
    QCOMPARE(obj2->property("localeName").toString(), QStringLiteral("fr_FR"));

    // Destroying engine1 must leave engine2's bound models, per-engine utilities,
    // and LocaleFormat proxy functional.
    obj1.reset();
    engine1.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    prefs2.setPaletteId(QStringLiteral("palette-two-updated"));
    LocaleFormat::setLanguage(QStringLiteral("es_ES"));
    QCOMPARE(obj2->property("paletteId").toString(), QStringLiteral("palette-two-updated"));
    QCOMPARE(obj2->property("isDesktop").toBool(), false);
    QCOMPARE(obj2->property("hasBuildVersion").toBool(), true);
    QVERIFY(obj2->property("clipboardObj").value<QObject*>() != nullptr);
    QCOMPARE(obj2->property("localeName").toString(), QStringLiteral("es_ES"));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(QmlEngineTests)
#else
QTEST_MAIN(QmlEngineTests)
#endif
#include "test_qmlengine.moc"
