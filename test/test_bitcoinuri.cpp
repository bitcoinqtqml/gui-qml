// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <chainparams.h>
#include <qml/models/bitcoinuri.h>
#include <qml/models/bitcoinurimodel.h>
#include <test/mocks/manualexecutor.h>
#include <util/chaintype.h>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

// A known valid mainnet P2WPKH bech32 address used across most tests.
static const QString TEST_ADDRESS = QStringLiteral("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4");
// A known valid mainnet P2PKH (legacy) address (from bitcoin/src/test/util_tests.cpp).
static const QString P2PKH_ADDRESS = QStringLiteral("1KqbBpLy5FARmTPD4VZnDDpYjkUvkr82Pm");

class BitcoinUriTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void file_import_only_delivers_latest_request();
    void file_import_cancel_before_delivery();
    void file_import_reports_errors();

    void parse_valid_uri_with_amount_label_and_message();
    void parse_valid_uri_address_only();
    void parse_rejects_empty_input();
    void parse_rejects_bitcoin_double_slash_scheme();
    void parse_rejects_invalid_scheme();
    void parse_rejects_invalid_amount();
    void parse_rejects_unknown_required_parameter();
    void parse_rejects_invalid_address();
    void parse_ignores_unknown_optional_parameter();
    void parse_valid_uri_with_zero_amount();
    void parse_valid_uri_uppercase_scheme();
    void parse_valid_uri_with_empty_amount_param();
    void parse_valid_uri_legacy_p2pkh_address();

    // Duplicate / invalid amount edge cases
    void parse_rejects_comma_in_amount();
    void parse_duplicate_amount_last_wins();
    void parse_rejects_invalid_duplicate_amount();

    // req- prefix on known parameters must succeed
    void parse_known_required_label();
    void parse_known_required_message();
    void parse_known_required_amount();

    // Percent-decoding behaviour (QUrl::FullyDecoded — more correct than Bitcoin Core Qt)
    void parse_decodes_percent_encoded_label();
    void parse_rejects_oversized_uri();
};

void BitcoinUriTests::initTestCase()
{
    SelectParams(ChainType::MAIN);
}

void BitcoinUriTests::parse_valid_uri_with_amount_label_and_message()
{
    const QString uri = QStringLiteral("bitcoin:%1?amount=0.12345678&label=Invoice%2019&message=Rent")
        .arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.address, TEST_ADDRESS);
    QCOMPARE(result.amount_sats, CAmount{12345678});
    QVERIFY(result.has_amount);
    QVERIFY(result.has_label);
    QCOMPARE(result.label, QStringLiteral("Invoice 19"));
    QVERIFY(result.has_message);
    QCOMPARE(result.message, QStringLiteral("Rent"));
}

void BitcoinUriTests::parse_valid_uri_address_only()
{
    const QString uri = QStringLiteral("bitcoin:%1").arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.address, TEST_ADDRESS);
    QVERIFY(!result.has_amount);
    QVERIFY(!result.has_label);
    QVERIFY(!result.has_message);
}

void BitcoinUriTests::parse_rejects_empty_input()
{
    const BitcoinUriParseResult result = BitcoinUri::Parse(QString());
    QVERIFY(!result.success);
    QVERIFY(!result.error.isEmpty());
}

void BitcoinUriTests::parse_rejects_bitcoin_double_slash_scheme()
{
    const QString uri = QStringLiteral("bitcoin://%1?amount=0.1").arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("bitcoin://")));
}

void BitcoinUriTests::parse_rejects_invalid_scheme()
{
    const BitcoinUriParseResult result = BitcoinUri::Parse(QStringLiteral("notbitcoin:addr?amount=0.1"));
    QVERIFY(!result.success);
}

void BitcoinUriTests::parse_rejects_invalid_amount()
{
    // More than 8 decimal places is not a valid satoshi amount.
    const QString uri = QStringLiteral("bitcoin:%1?amount=0.123456789").arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Invalid Bitcoin amount")));
}

void BitcoinUriTests::parse_rejects_unknown_required_parameter()
{
    const QString uri = QStringLiteral("bitcoin:%1?req-foo=1").arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Unsupported required parameter")));
}

void BitcoinUriTests::parse_rejects_invalid_address()
{
    const BitcoinUriParseResult result = BitcoinUri::Parse(
        QStringLiteral("bitcoin:not-a-valid-address?amount=0.1"));
    QVERIFY(!result.success);
}

void BitcoinUriTests::parse_ignores_unknown_optional_parameter()
{
    const QString uri = QStringLiteral("bitcoin:%1?unknown=value").arg(TEST_ADDRESS);

    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.address, TEST_ADDRESS);
}

void BitcoinUriTests::parse_valid_uri_with_zero_amount()
{
    const QString uri = QStringLiteral("bitcoin:%1?amount=0").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(result.has_amount);
    QCOMPARE(result.amount_sats, CAmount{0});
}

void BitcoinUriTests::parse_valid_uri_uppercase_scheme()
{
    // BIP21 scheme matching must be case-insensitive.
    const QString uri = QStringLiteral("BITCOIN:%1?amount=0.001").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.address, TEST_ADDRESS);
}

void BitcoinUriTests::parse_valid_uri_with_empty_amount_param()
{
    // An empty amount value must be treated as absent, not an error.
    const QString uri = QStringLiteral("bitcoin:%1?amount=").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(!result.has_amount);
}

void BitcoinUriTests::parse_valid_uri_legacy_p2pkh_address()
{
    const QString uri = QStringLiteral("bitcoin:%1").arg(P2PKH_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.address, P2PKH_ADDRESS);
}

// ---------------------------------------------------------------------------
// Duplicate / invalid amount edge cases
// ---------------------------------------------------------------------------

void BitcoinUriTests::parse_rejects_comma_in_amount()
{
    // ParseMoney only accepts digits and '.'; a comma must be rejected.
    const QString uri = QStringLiteral("bitcoin:%1?amount=1,000").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Invalid Bitcoin amount")));
}

void BitcoinUriTests::parse_duplicate_amount_last_wins()
{
    // When amount appears twice, the last valid value must win — matching
    // the behaviour documented in Bitcoin Core's src/qt/test/uritests.cpp.
    const QString uri = QStringLiteral("bitcoin:%1?amount=1&amount=2").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(result.has_amount);
    QCOMPARE(result.amount_sats, CAmount{200000000}); // 2 BTC
}

void BitcoinUriTests::parse_rejects_invalid_duplicate_amount()
{
    // A valid first amount followed by an invalid second amount must fail.
    // Bitcoin Core documents the same behaviour.
    const QString uri = QStringLiteral("bitcoin:%1?amount=1&amount=bad").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Invalid Bitcoin amount")));
}

// ---------------------------------------------------------------------------
// req- prefix on known parameters must succeed (BIP21 §req-* semantics)
// ---------------------------------------------------------------------------

void BitcoinUriTests::parse_known_required_label()
{
    const QString uri = QStringLiteral("bitcoin:%1?req-label=Merchant").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(result.has_label);
    QCOMPARE(result.label, QStringLiteral("Merchant"));
}

void BitcoinUriTests::parse_known_required_message()
{
    const QString uri = QStringLiteral("bitcoin:%1?req-message=Donation").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(result.has_message);
    QCOMPARE(result.message, QStringLiteral("Donation"));
}

void BitcoinUriTests::parse_known_required_amount()
{
    const QString uri = QStringLiteral("bitcoin:%1?req-amount=0.5").arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QVERIFY(result.has_amount);
    QCOMPARE(result.amount_sats, CAmount{50000000}); // 0.5 BTC
}

// ---------------------------------------------------------------------------
// Percent-decoding behaviour
// ---------------------------------------------------------------------------

void BitcoinUriTests::parse_decodes_percent_encoded_label()
{
    // gui-qml uses QUrl::FullyDecoded, so percent-encoded sequences in label
    // and message are decoded before use. This is more correct per BIP21 /
    // RFC 3986 than Bitcoin Core Qt, which leaves them encoded (documented
    // there with the comment "Escape sequences are not supported").
    const QString uri = QStringLiteral("bitcoin:%1?label=%3F%26test&message=hello%20world")
        .arg(TEST_ADDRESS);
    const BitcoinUriParseResult result = BitcoinUri::Parse(uri);
    QVERIFY(result.success);
    QCOMPARE(result.label,   QStringLiteral("?&test"));
    QCOMPARE(result.message, QStringLiteral("hello world"));
}

void BitcoinUriTests::parse_rejects_oversized_uri()
{
    const QString prefix = QStringLiteral("bitcoin:%1?message=").arg(TEST_ADDRESS);
    const QString oversized = prefix + QString(BitcoinUri::MAX_URI_LENGTH - prefix.size() + 1, QLatin1Char('a'));
    const BitcoinUriParseResult result = BitcoinUri::Parse(oversized);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("too long")));

    const QString at_limit = prefix + QString(BitcoinUri::MAX_URI_LENGTH - prefix.size(), QLatin1Char('a'));
    const BitcoinUriParseResult ok_result = BitcoinUri::Parse(at_limit);
    QVERIFY(ok_result.success);
}

void BitcoinUriTests::file_import_only_delivers_latest_request()
{
    ManualExecutor executor;
    BitcoinUriModel parser{executor};
    QObject owner;
    auto* importer = parser.createFileImport(&owner);
    QVERIFY(importer);
    QSignalSpy finished(importer, &BitcoinUriFileImport::finished);
    QSignalSpy pending(importer, &BitcoinUriFileImport::pendingChanged);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file{dir.filePath(QStringLiteral("payment request.txt"))};
    importer->load(file.fileName());
    QVERIFY(importer->pending());
    QVERIFY(executor.step()); // Missing file, error has not reached the GUI yet.
    importer->load(dir.filePath(QStringLiteral("superseded")));
    importer->load(QUrl::fromLocalFile(file.fileName()).toString());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(finished.isEmpty());
    QVERIFY(importer->pending());

    // Create the file after submission to prove the read is deferred.
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray uri = ("bitcoin:" + TEST_ADDRESS + "?label=latest\n").toUtf8();
    QCOMPARE(file.write(uri), uri.size());
    file.close();
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(!importer->pending());
    QCOMPARE(pending.size(), 2);
    QCOMPARE(finished.size(), 1);
    const auto result = finished.first().first().toMap();
    QVERIFY(result.value("success").toBool());
    QCOMPARE(result.value("label").toString(), QStringLiteral("latest"));
}

void BitcoinUriTests::file_import_cancel_before_delivery()
{
    ManualExecutor executor;
    BitcoinUriFileImport importer{executor};
    QSignalSpy finished(&importer, &BitcoinUriFileImport::finished);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    importer.load(dir.filePath(QStringLiteral("missing")));
    QVERIFY(executor.step());
    importer.cancel();
    QVERIFY(!importer.pending());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(finished.isEmpty());
}

void BitcoinUriTests::file_import_reports_errors()
{
    ManualExecutor executor;
    BitcoinUriFileImport importer{executor};
    QSignalSpy finished(&importer, &BitcoinUriFileImport::finished);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file{dir.filePath(QStringLiteral("request"))};
    importer.load(file.fileName());
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.takeFirst().first().toMap().value("success").toBool());

    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(1024 * 1024 + 1));
    file.close();
    importer.load(file.fileName());
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.takeFirst().first().toMap().value("error").toString(),
             BitcoinUriModel::tr("File is too large to be a payment URI."));

    importer.load(dir.path());
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.takeFirst().first().toMap().value("error").toString(),
             BitcoinUriModel::tr("Cannot read payment request: not a regular file."));

#ifdef Q_OS_UNIX
    const QString fifo_path = dir.filePath(QStringLiteral("payment.fifo"));
    QCOMPARE(::mkfifo(QFile::encodeName(fifo_path).constData(), 0600), 0);
    importer.load(fifo_path);
    QVERIFY(executor.step());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.takeFirst().first().toMap().value("error").toString(),
             BitcoinUriModel::tr("Cannot read payment request: not a regular file."));
#endif

    executor.close();
    importer.load(file.fileName());
    QVERIFY(!importer.pending());
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.first().first().toMap().value("error").toString().isEmpty());
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(BitcoinUriTests)
#else
QTEST_MAIN(BitcoinUriTests)
#endif
#include "test_bitcoinuri.moc"
