// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <QLocale>
#include <QScopeGuard>

#include <qml/bitcoinamount.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>
#include <qml/models/walletqmlmodeltransaction.h>
#include <qml/paymentdraft.h>

#include <chainparams.h>
#include <consensus/amount.h>
#include <key_io.h>
#include <addresstype.h>

class WalletQmlModelTransactionTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void singleRecipientReviewAmountsInheritRecipientUnit();
    void multipleRecipientReviewAmountsInheritSharedUnit();
    void recipientRolesExposeFormattedAddressAndUnitLabel();
    void reviewDisplayStringsUseLocale();
    void removingRecipientUpdatesTotalOnce();
    void txidTracksAssignedTransaction();
    void reviewedRecipientsStayBoundToPreparedOutputs();
    void isReviewedRecipientMatchesBech32CaseInsensitively();
    void reviewedRecipientsConstructorUsesDisplayUnitWithoutDraft();
    void nonAddressAndDuplicateOutputsMatchByIndex();
    void draftIgnoresTheAmountThatFollowsTheFee();
};

void WalletQmlModelTransactionTests::draftIgnoresTheAmountThatFollowsTheFee()
{
    SendRecipientsListModel form;
    form.currentRecipient()->amount()->setSatoshi(1'000);
    form.add();
    const auto* maximum = form.currentRecipient();
    maximum->amount()->setSatoshi(5'000);

    const auto draft = PaymentDraft::Of(form, maximum);
    QCOMPARE(draft.maximum_index, 1);
    QCOMPARE(draft.total(), CAmount{1'000});
    maximum->amount()->setSatoshi(4'900);
    QVERIFY(draft == PaymentDraft::Of(form, maximum));
    // Typing an amount turns it into a fixed payment.
    QVERIFY(draft != PaymentDraft::Of(form));
    form.recipients().at(0)->amount()->setSatoshi(1'001);
    QVERIFY(draft != PaymentDraft::Of(form, maximum));
}

void WalletQmlModelTransactionTests::singleRecipientReviewAmountsInheritRecipientUnit()
{
    SendRecipientsListModel recipients;
    auto* recipient = recipients.currentRecipient();
    recipient->amount()->setUnit(BitcoinAmount::Unit::SAT);
    recipient->amount()->setSatoshi(1250);

    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    transaction.setTransactionFee(50);

    QCOMPARE(transaction.feeAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.totalAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.feeAmount()->toDisplay(), QString("50"));
    QCOMPARE(transaction.totalAmount()->toDisplay(), QString("1300"));
}

void WalletQmlModelTransactionTests::multipleRecipientReviewAmountsInheritSharedUnit()
{
    SendRecipientsListModel recipients;
    auto* first = recipients.currentRecipient();
    first->amount()->setUnit(BitcoinAmount::Unit::BTC);
    first->amount()->setSatoshi(COIN / 2);

    recipients.add();
    auto* second = recipients.currentRecipient();
    second->amount()->setUnit(BitcoinAmount::Unit::SAT);
    second->amount()->setSatoshi(2000);

    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    transaction.setTransactionFee(1000);

    QCOMPARE(first->amount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.feeAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.totalAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.feeAmount()->toDisplay(), QString("1000"));
    QCOMPARE(transaction.totalAmount()->toDisplay(), QString("50003000"));
}

void WalletQmlModelTransactionTests::recipientRolesExposeFormattedAddressAndUnitLabel()
{
    SendRecipientsListModel recipients;
    auto* recipient = recipients.currentRecipient();
    recipient->address()->setAddress("abcd1234efgh5678", 0);
    recipient->amount()->setUnit(BitcoinAmount::Unit::SAT);
    recipient->amount()->setSatoshi(42);

    const QModelIndex index = recipients.index(0, 0);
    QCOMPARE(
        recipients.data(index, SendRecipientsListModel::FormattedAddressRole).toString(),
        QString("abcd 1234 efgh 5678"));
    QCOMPARE(
        recipients.data(index, SendRecipientsListModel::AmountUnitLabelRole).toString(),
        QString("sats"));
}

void WalletQmlModelTransactionTests::reviewDisplayStringsUseLocale()
{
    const QLocale previous;
    const auto restore_locale = qScopeGuard([previous] { QLocale::setDefault(previous); });
    QLocale::setDefault(QLocale{"de_DE"});

    SendRecipientsListModel recipients;
    recipients.currentRecipient()->amount()->setSatoshi(123'456'789);
    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    transaction.setTransactionFee(1'000);

    QCOMPARE(transaction.amount(), QStringLiteral("1,23456789 BTC"));
    QCOMPARE(transaction.fee(), QStringLiteral("0,00001000 BTC"));
    QCOMPARE(transaction.total(), QStringLiteral("1,23457789 BTC"));
}

void WalletQmlModelTransactionTests::removingRecipientUpdatesTotalOnce()
{
    SendRecipientsListModel recipients;
    recipients.currentRecipient()->amount()->setSatoshi(1000);
    recipients.add();
    recipients.currentRecipient()->amount()->setSatoshi(2000);

    QSignalSpy total_changed_spy{&recipients, &SendRecipientsListModel::totalAmountChanged};
    recipients.remove();

    QCOMPARE(recipients.totalAmountSatoshi(), 1000);
    QCOMPARE(total_changed_spy.count(), 1);
}

void WalletQmlModelTransactionTests::txidTracksAssignedTransaction()
{
    SendRecipientsListModel recipients;
    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    QVERIFY(transaction.txid().isEmpty());

    CMutableTransaction mutable_transaction;
    mutable_transaction.vout.emplace_back(1'000, CScript{});
    const CTransactionRef wallet_transaction = MakeTransactionRef(std::move(mutable_transaction));
    QSignalSpy txid_changed_spy{&transaction, &WalletQmlModelTransaction::txidChanged};

    transaction.setWtx(wallet_transaction);
    QCOMPARE(transaction.txid(), QString::fromStdString(wallet_transaction->GetHash().ToString()));
    QCOMPARE(txid_changed_spy.count(), 1);

    transaction.setWtx(wallet_transaction);
    QCOMPARE(txid_changed_spy.count(), 1);
}

void WalletQmlModelTransactionTests::reviewedRecipientsStayBoundToPreparedOutputs()
{
    SelectParams(ChainType::MAIN);
    const QString address{QStringLiteral("1BoatSLRHtKNngkdXEeobR76b53LETtpyT")};
    const QString edited_address{QStringLiteral("1BitcoinEaterAddressDontSendf59kuE")};
    SendRecipientsListModel recipients;
    auto* recipient = recipients.currentRecipient();
    recipient->setAddress(address);
    recipient->setLabel(QStringLiteral("Original note"));
    recipient->amount()->setSatoshi(1'000);

    CMutableTransaction prepared;
    prepared.vout.emplace_back(900, GetScriptForDestination(DecodeDestination(address.toStdString())));
    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    transaction.setWtx(MakeTransactionRef(std::move(prepared)));
    QVERIFY(transaction.captureReviewedRecipients(PaymentDraft::Of(recipients)));

    recipient->setAddress(edited_address);
    recipient->setLabel(QStringLiteral("Edited note"));
    recipient->amount()->setSatoshi(1'500);

    const QVariantMap snapshot{transaction.reviewedRecipients().at(0).toMap()};
    QCOMPARE(snapshot.value(QStringLiteral("address")).toString(), address);
    QCOMPARE(snapshot.value(QStringLiteral("label")).toString(), QStringLiteral("Original note"));
    QCOMPARE(snapshot.value(QStringLiteral("amount")).toString(), QStringLiteral("0.00000900 BTC"));
    QVERIFY(transaction.isReviewedRecipient(address));
    QVERIFY(!transaction.isReviewedRecipient(edited_address));
}

void WalletQmlModelTransactionTests::isReviewedRecipientMatchesBech32CaseInsensitively()
{
    SelectParams(ChainType::REGTEST);
    const CTxDestination dest{WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 7)}}};
    const QString lower{QString::fromStdString(EncodeDestination(dest))};
    const QString upper{lower.toUpper()};
    QVERIFY(lower != upper);

    SendRecipientsListModel recipients;
    auto* recipient = recipients.currentRecipient();
    recipient->setAddress(upper);
    recipient->amount()->setSatoshi(5'000);

    CMutableTransaction prepared;
    prepared.vout.emplace_back(5'000, GetScriptForDestination(dest));
    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipients.recipients().at(0)->amount()->unit()};
    transaction.setWtx(MakeTransactionRef(std::move(prepared)));
    QVERIFY(transaction.captureReviewedRecipients(PaymentDraft::Of(recipients)));
    QVERIFY(transaction.isReviewedRecipient(lower));
    QVERIFY(transaction.isReviewedRecipient(upper));
}

void WalletQmlModelTransactionTests::reviewedRecipientsConstructorUsesDisplayUnitWithoutDraft()
{
    SelectParams(ChainType::REGTEST);
    const CTxDestination dest{WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 9)}}};
    const QString address{QString::fromStdString(EncodeDestination(dest))};
    const std::vector<WalletQmlModelTransaction::ReviewedRecipient> recipients{
        {address, QStringLiteral("Imported recipient"), 2'500, /*payment_request=*/false},
    };

    CMutableTransaction tx;
    tx.vout.emplace_back(2'500, GetScriptForDestination(dest));

    WalletQmlModelTransaction transaction{recipients, /*display_unit=*/3};
    transaction.setWtx(MakeTransactionRef(std::move(tx)));
    transaction.setTransactionFee(250);
    QVERIFY(transaction.captureReviewedRecipients(recipients));

    QCOMPARE(transaction.amountAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.feeAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.totalAmount()->unit(), BitcoinAmount::Unit::SAT);
    QCOMPARE(transaction.amountAmount()->satoshi(), 2'500);
    QCOMPARE(transaction.feeAmount()->satoshi(), 250);
    QCOMPARE(transaction.totalAmount()->satoshi(), 2'750);
    QCOMPARE(transaction.reviewedRecipients().size(), 1);
    const QVariantMap row{transaction.reviewedRecipients().at(0).toMap()};
    QCOMPARE(row.value(QStringLiteral("address")).toString(), address);
    QCOMPARE(row.value(QStringLiteral("label")).toString(), QStringLiteral("Imported recipient"));
    QCOMPARE(row.value(QStringLiteral("amount")).toString(), QLocale().toString(2500) + QStringLiteral(" sats"));
    QCOMPARE(transaction.recipientLabels().value(address), QStringLiteral("Imported recipient"));
    QVERIFY(transaction.isReviewedRecipient(address));
}

void WalletQmlModelTransactionTests::nonAddressAndDuplicateOutputsMatchByIndex()
{
    SelectParams(ChainType::REGTEST);
    const CTxDestination dest{WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 11)}}};
    const QString address{QString::fromStdString(EncodeDestination(dest))};
    const CScript op_return_script{CScript{} << OP_RETURN << std::vector<unsigned char>{0xde, 0xad, 0xbe, 0xef}};

    CMutableTransaction tx;
    tx.vout.emplace_back(1'000, GetScriptForDestination(dest));
    tx.vout.emplace_back(2'000, GetScriptForDestination(dest));
    tx.vout.emplace_back(300, op_return_script);

    const std::vector<WalletQmlModelTransaction::ReviewedRecipient> recipients{
        {address, QStringLiteral("First"), 1'000, false, {}, size_t{0}},
        {address, QStringLiteral("Second"), 2'000, false, {}, size_t{1}},
        {{}, QStringLiteral("Unspendable (OP_RETURN)"), 300, false, QStringLiteral("6a04deadbeef"), size_t{2}, QStringLiteral("6a04deadbeef")},
    };

    WalletQmlModelTransaction transaction{recipients, /*display_unit=*/3};
    transaction.setWtx(MakeTransactionRef(std::move(tx)));
    QVERIFY(transaction.captureReviewedRecipients(recipients));

    const QVariantList rows = transaction.reviewedRecipients();
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows.at(0).toMap().value(QStringLiteral("amount")).toString(), QLocale().toString(1000) + QStringLiteral(" sats"));
    QCOMPARE(rows.at(1).toMap().value(QStringLiteral("amount")).toString(), QLocale().toString(2000) + QStringLiteral(" sats"));
    QCOMPARE(rows.at(2).toMap().value(QStringLiteral("address")).toString(), QString{});
    QCOMPARE(rows.at(2).toMap().value(QStringLiteral("formattedAddress")).toString(), QStringLiteral("6a04deadbeef"));
    QCOMPARE(rows.at(2).toMap().value(QStringLiteral("scriptHex")).toString(), QStringLiteral("6a04deadbeef"));
    QCOMPARE(rows.at(2).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Unspendable (OP_RETURN)"));
    QCOMPARE(rows.at(2).toMap().value(QStringLiteral("amount")).toString(), QLocale().toString(300) + QStringLiteral(" sats"));
    QVERIFY(!transaction.recipientLabels().contains(QString{}));
    QVERIFY(transaction.isReviewedRecipient(address));
    QVERIFY(!transaction.isReviewedRecipient(QString{}));

    // Separate wallet-owned and data outputs do not alter recipient amount or total.
    QSignalSpy spy{&transaction, &WalletQmlModelTransaction::reviewedRecipientsChanged};
    const CAmount amount_before = transaction.amountAmount()->satoshi();
    const CAmount total_before = transaction.totalAmount()->satoshi();
    QVERIFY(transaction.setWalletOwnedOutputs({{address, QString{}, 1'000, false, {}, size_t{0}}}));
    QVERIFY(transaction.setDataOutputs({{{}, QStringLiteral("Unspendable (OP_RETURN)"), 300, false, QStringLiteral("6a04deadbeef"), size_t{2}, QStringLiteral("6a04deadbeef")}}));
    QCOMPARE(spy.count(), 2);
    QCOMPARE(transaction.walletOwnedOutputs().size(), 1);
    QCOMPARE(transaction.dataOutputs().size(), 1);
    QCOMPARE(transaction.dataOutputs().at(0).toMap().value(QStringLiteral("scriptHex")).toString(), QStringLiteral("6a04deadbeef"));
    QCOMPARE(transaction.amountAmount()->satoshi(), amount_before);
    QCOMPARE(transaction.totalAmount()->satoshi(), total_before);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletQmlModelTransactionTests)
#else
QTEST_MAIN(WalletQmlModelTransactionTests)
#endif
#include "test_walletqmlmodeltransaction.moc"
