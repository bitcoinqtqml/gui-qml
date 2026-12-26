// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <test/mocks/fakeurlopener.h>

#include <QMetaObject>
#include <QUrl>

class UrlOpenerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void openUrlAllowsHttpAndHttps_data();
    void openUrlAllowsHttpAndHttps();
    void openUrlRejectsDisallowedOrMalformed_data();
    void openUrlRejectsDisallowedOrMalformed();
    void openUrlPropagatesHandlerFailure();
    void openLocalPathEncodesAndForwardsLocalFile_data();
    void openLocalPathEncodesAndForwardsLocalFile();
    void openLocalPathRejectsEmptyPathAndPropagatesFailure();
    void openLocalPathIsNotInvokableFromQml();
};

void UrlOpenerTests::openUrlAllowsHttpAndHttps_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("expected");

    QTest::newRow("https") << "https://bitcoincore.org" << "https://bitcoincore.org";
    QTest::newRow("http with path") << "http://example.com/tx/abc?v=1#top" << "http://example.com/tx/abc?v=1#top";
    QTest::newRow("uppercase scheme") << "HTTPS://bitcoincore.org/en/" << "https://bitcoincore.org/en/";
}

void UrlOpenerTests::openUrlAllowsHttpAndHttps()
{
    QFETCH(QString, input);
    QFETCH(QString, expected);

    FakeUrlOpener opener;
    QVERIFY(opener.openUrl(input));
    QCOMPARE(opener.openedUrls().size(), 1);
    QCOMPARE(opener.lastOpenedUrl().toString(), expected);
}

void UrlOpenerTests::openUrlRejectsDisallowedOrMalformed_data()
{
    QTest::addColumn<QString>("input");

    QTest::newRow("empty") << "";
    QTest::newRow("file scheme") << "file:///etc/passwd";
    QTest::newRow("javascript scheme") << "javascript:alert(1)";
    QTest::newRow("mailto scheme") << "mailto:user@example.com";
    QTest::newRow("missing host") << "https:///path";
    QTest::newRow("bare path") << "/tmp/debug.log";
    QTest::newRow("malformed spaces") << "https://example.com/a b";
}

void UrlOpenerTests::openUrlRejectsDisallowedOrMalformed()
{
    QFETCH(QString, input);

    FakeUrlOpener opener;
    QVERIFY(!opener.openUrl(input));
    QVERIFY(opener.openedUrls().isEmpty());
}

void UrlOpenerTests::openUrlPropagatesHandlerFailure()
{
    FakeUrlOpener opener{/*open_result=*/false};
    QVERIFY(!opener.openUrl(QStringLiteral("https://bitcoincore.org")));
    QCOMPARE(opener.openedUrls().size(), 1);
    QCOMPARE(opener.lastOpenedUrl(), QUrl(QStringLiteral("https://bitcoincore.org")));
}

void UrlOpenerTests::openLocalPathEncodesAndForwardsLocalFile_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<QString>("expected_encoded");
    QTest::addColumn<QString>("expected_host");
    QTest::addColumn<bool>("drive_letter_path");

    QTest::newRow("unix file") << "/home/alice/debug.log" << "file:///home/alice/debug.log" << "" << false;
    QTest::newRow("hash and percent") << "/home/a#b/100%?c" << "file:///home/a%23b/100%25%3Fc" << "" << false;
    QTest::newRow("spaces") << "/home/alice/My Wallet" << "file:///home/alice/My%20Wallet" << "" << false;
    QTest::newRow("windows drive letter") << "C:/Users/Alice/My Wallet/debug.log"
                                          << "file:///C:/Users/Alice/My%20Wallet/debug.log" << "" << true;
    QTest::newRow("unc network path") << "//server/share/My Wallet #1/debug.log"
                                      << "file://server/share/My%20Wallet%20%231/debug.log" << "server" << false;
    QTest::newRow("unicode filename") << QStringLiteral("/home/alice/\u94b1\u5305/\u0645\u062d\u0641\u0638\u0629.log")
                                      << "file:///home/alice/%E9%92%B1%E5%8C%85/%D9%85%D8%AD%D9%81%D8%B8%D8%A9.log"
                                      << "" << false;
}

void UrlOpenerTests::openLocalPathEncodesAndForwardsLocalFile()
{
    QFETCH(QString, path);
    QFETCH(QString, expected_encoded);
    QFETCH(QString, expected_host);
    QFETCH(bool, drive_letter_path);

    FakeUrlOpener opener;
    QVERIFY(opener.openLocalPath(path));
    QCOMPARE(opener.openedUrls().size(), 1);
    QVERIFY(opener.lastOpenedUrl().isLocalFile());
    QCOMPARE(opener.lastOpenedUrl().host(), expected_host);
    QCOMPARE(opener.lastOpenedUrl().toString(QUrl::FullyEncoded), expected_encoded);
#ifdef Q_OS_WIN
    Q_UNUSED(drive_letter_path);
    QCOMPARE(opener.lastOpenedUrl().toLocalFile(), path);
#else
    if (!drive_letter_path) {
        QCOMPARE(opener.lastOpenedUrl().toLocalFile(), path);
    }
#endif
}

void UrlOpenerTests::openLocalPathRejectsEmptyPathAndPropagatesFailure()
{
    FakeUrlOpener opener;
    QVERIFY(!opener.openLocalPath(QString()));
    QVERIFY(opener.openedUrls().isEmpty());

    opener.setOpenResult(false);
    QVERIFY(!opener.openLocalPath(QStringLiteral("/home/alice/debug.log")));
    QCOMPARE(opener.openedUrls().size(), 1);
    QCOMPARE(opener.lastOpenedUrl().toLocalFile(), QStringLiteral("/home/alice/debug.log"));
}

void UrlOpenerTests::openLocalPathIsNotInvokableFromQml()
{
    QVERIFY(UrlOpener::staticMetaObject.indexOfMethod("openUrl(QString)") >= 0);
    QCOMPARE(UrlOpener::staticMetaObject.indexOfMethod("openLocalPath(QString)"), -1);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(UrlOpenerTests)
#else
QTEST_MAIN(UrlOpenerTests)
#endif
#include "test_urlopener.moc"
