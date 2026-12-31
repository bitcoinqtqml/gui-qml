// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/integration/runner/test_cases.h>
#include <test/integration/fixture/test_wallet.h>
#include <qml/models/psbtqmlmodel.h>

#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>

class PsbtIntegrationTests : public QObject
{
    Q_OBJECT
    BitcoinQmlApplication& m_app;

    QString writeFundedPsbt(const QString& wallet_name, const QString& address, const QTemporaryDir& directory, const QString& filename)
    {
        const auto params = qmltest::Json("[[], {\"" + address.toStdString() + "\": 1}, 0, {\"fee_rate\": 2}, true]");
        const auto psbt = qmltest::Rpc(m_app, "walletcreatefundedpsbt", params, wallet_name).find_value("psbt").get_str();
        auto path = directory.filePath(filename);
        QFile file{path};
        if (!file.open(QIODevice::WriteOnly)) return {};
        const auto bytes = QByteArray::fromBase64(QByteArray::fromStdString(psbt));
        if (file.write(bytes) != bytes.size()) return {};
        file.close();
        return path;
    }

public:
    explicit PsbtIntegrationTests(BitcoinQmlApplication& app) : m_app{app} {}

private Q_SLOTS:
    void failedImportPreservesTheDraftAndAllowsRetry_data()
    {
        QTest::addColumn<bool>("create_invalid_file");
        QTest::addColumn<QString>("expected_error");
        QTest::newRow("missing-file") << false << QStringLiteral("Could not open PSBT file");
        QTest::newRow("malformed-file") << true << QStringLiteral("Could not decode PSBT");
    }

    void failedImportPreservesTheDraftAndAllowsRetry()
    {
        QFETCH(bool, create_invalid_file);
        QFETCH(QString, expected_error);
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        const auto address = qmltest::NewAddress(m_app, recipient->name());
        auto* wallet = qmltest::CreateWallet(m_app, "signer");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto invalid_path = directory.filePath("invalid.psbt");
        if (create_invalid_file) {
            QFile file{invalid_path};
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray invalid{"not a PSBT"};
            QCOMPARE(file.write(invalid), invalid.size());
        }
        const auto valid_path = writeFundedPsbt(wallet->name(), address, directory, QStringLiteral("valid.psbt"));
        QVERIFY(!valid_path.isEmpty());

        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        auto* draft = wallet->sendRecipientList()->currentRecipient();
        QCOMPARE(draft->address()->address(), address);
        QCOMPARE(draft->amount()->satoshi(), COIN / 4);

        // Inject only the file-picker result; the menu and error handling are production QML.
        auto* path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(path);
        QVERIFY(path->setProperty("text", invalid_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        auto* error = qmltest::WaitForVisible(m_app, "unsupportedPsbtPopup");
        QVERIFY(error);
        QTRY_VERIFY(error->property("opened").toBool());
        auto* error_message = qmltest::FindVisible(m_app, "unsupportedPsbtPopupMessage");
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        auto* address_input = qmltest::FindVisible(m_app, "sendAddressInput");
        auto* amount_input = qmltest::FindVisible(m_app, "sendAmountInput");
        QVERIFY(error_message && review_popup && address_input && amount_input);
        QVERIFY(error_message->property("text").toString().contains(expected_error));
        QVERIFY(!review_popup->property("visible").toBool());
        QVERIFY(!wallet->payment()->currentTransaction());
        QCOMPARE(draft->address()->address(), address);
        QCOMPARE(draft->amount()->satoshi(), COIN / 4);
        QCOMPARE(address_input->property("text").toString(), draft->address()->formattedAddress());
        QCOMPARE(amount_input->property("text").toString(), QStringLiteral("0.25000000"));
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 0U);

        // Closing the error must allow a valid import without restarting or clearing the draft.
        QVERIFY(qmltest::Click(m_app, "unsupportedPsbtPopupOkButton"));
        QTRY_VERIFY(!error->property("visible").toBool());
        QVERIFY(path->setProperty("text", valid_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(wallet->payment()->currentTransaction());
        QVERIFY(wallet->payment()->currentTransactionIsImportedPsbt());
        QVERIFY(wallet->payment()->currentTransactionCanSend());
        QVERIFY(!wallet->payment()->currentTransactionCanBroadcast());
        QVERIFY(wallet->payment()->importedPsbt()->error().isEmpty());
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 0U);
    }

    void importSignBroadcastAndRecognizeKnownTransaction()
    {
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        const auto address = qmltest::NewAddress(m_app, recipient->name());
        auto* wallet = qmltest::CreateWallet(m_app, "psbt");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = writeFundedPsbt(wallet->name(), address, directory, QStringLiteral("unsigned.psbt"));
        QVERIFY(!path.isEmpty());

        // Create an unrelated Send draft before importing the PSBT; importing,
        // exporting, signing, and broadcasting must leave it untouched.
        const auto draft_address = qmltest::NewAddress(m_app, recipient->name());
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", draft_address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        auto* draft = wallet->sendRecipientList()->currentRecipient();
        QCOMPARE(draft->address()->address(), draft_address);
        QCOMPARE(draft->amount()->satoshi(), COIN / 4);

        QFile original_file{path};
        QVERIFY(original_file.open(QIODevice::ReadOnly));
        const QByteArray original_bytes = original_file.readAll();

        // Import the unsigned PSBT through the Send menu, export a copy, and sign+broadcast via the review UI.
        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path && import_path->setProperty("text", path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        QVERIFY(review_popup);
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(wallet->payment()->currentTransaction());
        QVERIFY(wallet->payment()->currentTransactionIsImportedPsbt());
        QVERIFY(wallet->payment()->currentTransactionCanSend());
        QVERIFY(!wallet->payment()->currentTransactionCanBroadcast());
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), draft_address);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 0U);

        const auto exported_path = directory.filePath("exported.psbt");
        auto* save_path = qmltest::Find(m_app, "sendTransactionReviewSavePsbtPathField");
        QVERIFY(save_path && save_path->setProperty("text", exported_path));
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSaveButton"));
        QTRY_VERIFY(QFileInfo{exported_path}.size() > 0);
        QFile exported_file{exported_path};
        QVERIFY(exported_file.open(QIODevice::ReadOnly));
        QCOMPARE(exported_file.readAll(), original_bytes);

        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSendButton"));
        auto* complete = qmltest::WaitForVisible(m_app, "sendCompletePage");
        QVERIFY(complete);
        const auto txid = complete->property("txid").toString();
        QVERIFY(!txid.isEmpty());
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 1U);
        QVERIFY(qmltest::Click(m_app, "sendResultDoneButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());

        // The unrelated Send draft must survive imported PSBT review and broadcast untouched.
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), draft_address);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);

        // Re-importing the already-broadcast PSBT must surface knownPsbtTxPopup.
        QVERIFY(import_path->setProperty("text", exported_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        auto* known_popup = qmltest::WaitForVisible(m_app, "knownPsbtTxPopup");
        QVERIFY(known_popup);
        QTRY_VERIFY(known_popup->property("opened").toBool());
        QCOMPARE(known_popup->property("txid").toString(), txid);
        auto* known_message = qmltest::FindVisible(m_app, "knownPsbtTxPopupMessage");
        QVERIFY(known_message);
        QVERIFY(known_message->property("text").toString().contains(QStringLiteral("already in your wallet")));
        QVERIFY(qmltest::Click(m_app, "knownPsbtTxCloseButton"));
        QTRY_VERIFY(!known_popup->property("visible").toBool());
    }

    void foreignPsbtCanBeReviewedWithoutSigning()
    {
        auto* source = qmltest::CreateWallet(m_app, "source");
        QVERIFY(source);
        QVERIFY(qmltest::FundWallet(m_app, *source));
        auto* reviewer = qmltest::CreateWallet(m_app, "reviewer");
        QVERIFY(reviewer);
        const auto address = qmltest::NewAddress(m_app, reviewer->name());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = writeFundedPsbt(source->name(), address, directory, QStringLiteral("foreign.psbt"));
        QVERIFY(!path.isEmpty());
        const auto draft_address = qmltest::NewAddress(m_app, source->name());
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", draft_address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path && import_path->setProperty("text", path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        QVERIFY(review_popup);
        QTRY_VERIFY(review_popup->property("opened").toBool());
        auto* warning = qmltest::WaitForVisible(m_app, "sendTransactionReviewWarning");
        auto* send_button = qmltest::Find(m_app, "sendTransactionReviewSendButton");
        auto* save_button = qmltest::FindVisible(m_app, "sendTransactionReviewSaveButton");
        QVERIFY(warning && send_button && save_button);
        QCOMPARE(warning->property("message").toString(), QStringLiteral("This wallet does not have the keys to sign this transaction."));
        QVERIFY(!send_button->property("visible").toBool());
        QVERIFY(save_button->property("visible").toBool());
        QVERIFY(reviewer->payment()->currentTransaction());
        QVERIFY(reviewer->payment()->currentTransactionIsImportedPsbt());
        QVERIFY(!reviewer->payment()->currentTransactionCanSend());
        QVERIFY(!reviewer->payment()->currentTransactionCanBroadcast());
        QVERIFY(!reviewer->payment()->sendTransaction());
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 0U);
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QVERIFY(qmltest::WaitForVisible(m_app, "sendOptionsButton"));
        auto* address_input = qmltest::FindVisible(m_app, "sendAddressInput");
        auto* amount_input = qmltest::FindVisible(m_app, "sendAmountInput");
        QVERIFY(address_input && amount_input);
        auto* draft = reviewer->sendRecipientList()->currentRecipient();
        QCOMPARE(draft->address()->address(), draft_address);
        QCOMPARE(draft->amount()->satoshi(), COIN / 4);
        QCOMPARE(address_input->property("text").toString(), draft->address()->formattedAddress());
        QCOMPARE(amount_input->property("text").toString(), QStringLiteral("0.25000000"));
    }

    void feeReplacementRequiresConfirmation()
    {
        auto* wallet = qmltest::CreateWallet(m_app);
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        auto* recipient = wallet->sendRecipientList()->currentRecipient();
        recipient->setAddress(qmltest::NewAddress(m_app, wallet->name()));
        recipient->amount()->setSatoshi(COIN);
        wallet->setCustomFeeEnabled(true);
        wallet->setCustomFeeRate("1");
        QSignalSpy prepared{wallet->payment(), &WalletPayment::prepareTransactionFinished};
        QVERIFY2(wallet->prepareTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30'000);
        QVERIFY2(prepared.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        QSignalSpy sent{wallet->payment(), &WalletPayment::sendTransactionFinished};
        QVERIFY2(wallet->payment()->sendTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 30'000);
        QVERIFY2(sent.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        const auto txid = sent.at(0).at(1).toString();
        QVERIFY(!txid.isEmpty());
        auto* bump = wallet->bumpModel();
        bump->prepareFeeBump(txid, 2);
        QTRY_COMPARE_WITH_TIMEOUT(bump->state(), BumpTransactionModel::NeedsConfirmation, 30'000);
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool")[0].get_str(), txid.toStdString());
        QVERIFY2(bump->confirmFeeBump(), qPrintable(bump->errorText()));
        QTRY_COMPARE_WITH_TIMEOUT(bump->state(), BumpTransactionModel::Succeeded, 30'000);
        QVERIFY(bump->newTxid() != txid);
        const auto pool = qmltest::Rpc(m_app, "getrawmempool");
        QCOMPARE(pool.size(), 1U);
        QCOMPARE(pool[0].get_str(), bump->newTxid().toStdString());
    }

    void savedPsbtClearsUnchangedSendDraftAfterImportAndSend()
    {
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        const auto address = qmltest::NewAddress(m_app, recipient->name());
        auto* wallet = qmltest::CreateWallet(m_app, "exporter");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto saved_path = directory.filePath(QStringLiteral("saved-send.psbt"));

        // 1. Enter 0.25 BTC, open Review, save as PSBT, close Review.
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        QSignalSpy prepared{wallet->payment(), &WalletPayment::prepareTransactionFinished};
        QVERIFY2(wallet->prepareTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30'000);
        QVERIFY2(prepared.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        QVERIFY(review_popup);
        QTRY_VERIFY(review_popup->property("opened").toBool());
        auto* save_path = qmltest::Find(m_app, "sendTransactionReviewSavePsbtPathField");
        QVERIFY(save_path && save_path->setProperty("text", saved_path));
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSaveButton"));
        QTRY_VERIFY(QFileInfo{saved_path}.size() > 0);
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());

        // 2. Import that saved PSBT, send it, press Done -> Send form is cleared and mempool has 1 tx.
        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path && import_path->setProperty("text", saved_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSendButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendCompletePage"));
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 1U);
        QVERIFY(qmltest::Click(m_app, "sendResultDoneButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QVERIFY(wallet->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});

        // 3. Save a second PSBT, edit the Send draft before importing & sending -> edited draft survives.
        const auto second_address = qmltest::NewAddress(m_app, recipient->name());
        const auto second_path = directory.filePath(QStringLiteral("saved-send-2.psbt"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", second_address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        prepared.clear();
        QVERIFY2(wallet->prepareTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30'000);
        QVERIFY2(prepared.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(save_path->setProperty("text", second_path));
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSaveButton"));
        QTRY_VERIFY(QFileInfo{second_path}.size() > 0);
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());

        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.5"));
        QVERIFY(import_path->setProperty("text", second_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSendButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendCompletePage"));
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 2U);
        QVERIFY(qmltest::Click(m_app, "sendResultDoneButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), second_address);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 2);
    }

    void largePsbtWithOwnReceiveAndChangeCanBeReviewed()
    {
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        auto* wallet = qmltest::CreateWallet(m_app, "wallet");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));

        // Build a funded PSBT with 26 external outputs + 1 labeled own receive output.
        std::string outputs_json = "{";
        for (int i = 0; i < 26; ++i) {
            if (i > 0) outputs_json += ", ";
            outputs_json += "\"" + qmltest::NewAddress(m_app, recipient->name()).toStdString() + "\": 0.01";
        }
        const auto own_receive = qmltest::NewAddress(m_app, wallet->name());
        qmltest::Rpc(m_app, "setlabel", qmltest::Json("[\"" + own_receive.toStdString() + "\", \"Savings\"]"), wallet->name());
        outputs_json += ", \"" + own_receive.toStdString() + "\": 0.02}";

        const auto params = qmltest::Json("[[], " + outputs_json + ", 0, {\"fee_rate\": 2}, true]");
        const auto psbt_b64 = qmltest::Rpc(m_app, "walletcreatefundedpsbt", params, wallet->name()).find_value("psbt").get_str();
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("large.psbt"));
        QFile file{path};
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto bytes = QByteArray::fromBase64(QByteArray::fromStdString(psbt_b64));
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();

        // Keep an unrelated Send draft across import and export.
        const auto draft_address = qmltest::NewAddress(m_app, recipient->name());
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", draft_address));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));

        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path && import_path->setProperty("text", path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        QVERIFY(review_popup);
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(wallet->payment()->currentTransaction());
        QVERIFY(wallet->payment()->currentTransactionCanSend());
        // 26 external outputs + 1 labeled own receive output; internal change is hidden from Recipients.
        const QVariantList reviewed = wallet->payment()->currentTransaction()->reviewedRecipients();
        QCOMPARE(reviewed.size(), 27);
        bool saw_own_receive{false};
        for (const QVariant& entry : reviewed) {
            if (entry.toMap().value(QStringLiteral("address")).toString() == own_receive) {
                saw_own_receive = true;
                QCOMPARE(entry.toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Savings"));
            }
        }
        QVERIFY(saw_own_receive);

        const auto exported_path = directory.filePath(QStringLiteral("large-exported.psbt"));
        auto* save_path = qmltest::Find(m_app, "sendTransactionReviewSavePsbtPathField");
        QVERIFY(save_path && save_path->setProperty("text", exported_path));
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSaveButton"));
        QTRY_VERIFY(QFileInfo{exported_path}.size() > 0);
        QFile exported{exported_path};
        QVERIFY(exported.open(QIODevice::ReadOnly));
        QCOMPARE(exported.readAll(), bytes);

        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), draft_address);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);
    }

    void encryptedWalletSeparatesInactiveWalletOutputs()
    {
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        const auto address = qmltest::NewAddress(m_app, recipient->name());
        auto* wallet = qmltest::CreateWallet(m_app, "encryptme");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));

        // 1. In an unencrypted wallet holding 50 BTC, create two PSBTs:
        //    a) 0.25 BTC to external payee + pre-encryption internal change.
        //    b) 0.25 BTC to external payee + 0.10 BTC to an unlabeled pre-encryption external address.
        const auto descriptors = qmltest::Rpc(m_app, "listdescriptors", qmltest::Json("[]"), wallet->name()).find_value("descriptors").get_array();
        std::string bech32_ext_desc;
        for (size_t i{0}; i < descriptors.size(); ++i) {
            const auto& entry = descriptors[i];
            if (!entry.find_value("internal").get_bool() && entry.find_value("active").get_bool()) {
                const std::string desc = entry.find_value("desc").get_str();
                if (desc.starts_with("wpkh(")) {
                    bech32_ext_desc = desc;
                    break;
                }
            }
        }
        QVERIFY(!bech32_ext_desc.empty());
        const auto derived = qmltest::Rpc(m_app, "deriveaddresses", qmltest::Json("[\"" + bech32_ext_desc + "\", [50, 50]]"));
        const std::string unlabeled_ext_addr = derived.get_array()[0].get_str();

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto write_psbt = [&](const std::string& params_json, const QString& filename) -> QString {
            const auto psbt_b64 = qmltest::Rpc(m_app, "walletcreatefundedpsbt", qmltest::Json(params_json), wallet->name()).find_value("psbt").get_str();
            QString path = directory.filePath(filename);
            QFile file{path};
            if (!file.open(QIODevice::WriteOnly)) return {};
            const auto bytes = QByteArray::fromBase64(QByteArray::fromStdString(psbt_b64));
            if (file.write(bytes) != bytes.size()) return {};
            file.close();
            return path;
        };
        const QString change_path = write_psbt(
            "[[], {\"" + address.toStdString() + "\": 0.25}, 0, {\"fee_rate\": 2}, true]",
            QStringLiteral("pre-encrypt-change.psbt"));
        const QString ext_path = write_psbt(
            "[[], {\"" + address.toStdString() + "\": 0.25, \"" + unlabeled_ext_addr + "\": 0.1}, 0, {\"fee_rate\": 2}, true]",
            QStringLiteral("pre-encrypt-ext.psbt"));
        QVERIFY(!change_path.isEmpty() && !ext_path.isEmpty());

        // 2. Encrypt the wallet (deactivates its previous descriptors).
        QSignalSpy encrypted{wallet, &WalletQmlModel::encryptFinished};
        QVERIFY(wallet->encryptWallet(QStringLiteral("pass1234")));
        QTRY_COMPARE_WITH_TIMEOUT(encrypted.count(), 1, 30'000);
        QVERIFY2(encrypted.at(0).at(0).toBool(), qPrintable(encrypted.at(0).at(1).toString()));

        // 3. Import both PSBTs -> uncertain inactive wallet outputs stay separate
        //    from Recipients and excluded from Total amount.
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path);
        const auto check_import = [&](const QString& path, int expected_owned, int expected_flow_outputs) {
            QVERIFY(import_path->setProperty("text", path));
            QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
            QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
            QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
            auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
            QVERIFY(review_popup);
            QTRY_VERIFY(review_popup->property("opened").toBool());
            auto* tx = wallet->payment()->currentTransaction();
            QVERIFY(tx);
            const QVariantList reviewed = tx->reviewedRecipients();
            QCOMPARE(reviewed.size(), 1);
            QCOMPARE(reviewed.at(0).toMap().value(QStringLiteral("address")).toString(), address);
            QCOMPARE(tx->walletOwnedOutputs().size(), expected_owned);
            QCOMPARE(tx->amountAmount()->satoshi(), COIN / 4);
            QVERIFY(tx->totalAmount()->satoshi() < COIN);
            const QVariantList flow_outputs = wallet->payment()->currentTransactionFlow().value(QStringLiteral("outputs")).toList();
            QCOMPARE(flow_outputs.size(), expected_flow_outputs);
            int change_count{0};
            for (const QVariant& entry : flow_outputs) {
                if (entry.toMap().value(QStringLiteral("isChange")).toBool()) ++change_count;
            }
            QCOMPARE(change_count, 0);
            QVERIFY(!wallet->payment()->currentTransactionCanEdit());
            QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
            QTRY_VERIFY(!review_popup->property("visible").toBool());
        };
        check_import(change_path, 1, 2);
        check_import(ext_path, 2, 3);
    }

    void exportImportEditAndSendRoundTrip()
    {
        auto* recipient = qmltest::CreateWallet(m_app, "recipient");
        QVERIFY(recipient);
        const auto addr_a = qmltest::NewAddress(m_app, recipient->name());
        const auto addr_b = qmltest::NewAddress(m_app, recipient->name());
        auto* wallet = qmltest::CreateWallet(m_app, "editor");
        QVERIFY(wallet);
        QVERIFY(qmltest::FundWallet(m_app, *wallet));

        // 1. Prepare an ordinary Send transaction (1 BTC to addr_a, custom fee 2 sat/vB)
        //    and export it through the Review UI as an unsigned PSBT.
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", addr_a));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "1"));
        wallet->setCustomFeeEnabled(true);
        wallet->setCustomFeeRate(QStringLiteral("2"));
        QSignalSpy prepared{wallet->payment(), &WalletPayment::prepareTransactionFinished};
        QVERIFY2(wallet->prepareTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30'000);
        QVERIFY2(prepared.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));

        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        QVERIFY(review_popup);
        QTRY_VERIFY(review_popup->property("opened").toBool());

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto exported_path = directory.filePath(QStringLiteral("roundtrip.psbt"));
        QSignalSpy saved{wallet->payment(), &WalletPayment::psbtSaveFinished};
        QVERIFY(wallet->payment()->saveCurrentTransactionAsPsbt(exported_path));
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 30'000);
        QVERIFY2(saved.at(0).at(0).toString().isEmpty(), qPrintable(saved.at(0).at(0).toString()));
        QVERIFY(QFileInfo{exported_path}.size() > 0);
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        wallet->setCustomFeeEnabled(false);
        wallet->setCustomFeeRate(QString{});
        // Set an explicit draft target override (10 blocks) and verify that
        // after editing and sending the PSBT, the draft resets to Core's default (6).
        wallet->setFeeTargetBlocks(10);

        // 2. Enter an unrelated Send draft (0.25 BTC to addr_b).
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", addr_b));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.25"));
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), addr_b);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);
        QVERIFY(wallet->hasSendDraft());

        // 3. Import the exported PSBT via the Send menu -> eligible for Edit, draft untouched.
        auto* import_path = qmltest::Find(m_app, "psbtImportPathField");
        QVERIFY(import_path && import_path->setProperty("text", exported_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(wallet->payment()->currentTransaction());
        QVERIFY(wallet->payment()->currentTransactionIsImportedPsbt());
        QVERIFY(wallet->payment()->currentTransactionCanEdit());
        auto* edit_button = qmltest::WaitForVisible(m_app, "sendTransactionReviewEditButton");
        QVERIFY(edit_button);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), addr_b);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);

        // 4. Click Edit -> confirmation opens -> Cancel leaves Review and unrelated draft untouched.
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewEditButton"));
        auto* replace_alert = qmltest::WaitForVisible(m_app, "sendEditReplaceAlert");
        QVERIFY(replace_alert);
        QTRY_VERIFY(replace_alert->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "sendEditReplaceCancelButton"));
        QTRY_VERIFY(!replace_alert->property("visible").toBool());
        QVERIFY(review_popup->property("opened").toBool());
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->address()->address(), addr_b);
        QCOMPARE(wallet->sendRecipientList()->currentRecipient()->amount()->satoshi(), COIN / 4);

        // 5. Click Edit -> Confirm -> Review closes and Send form holds addr_a, 1 BTC, selected coins, custom fee.
        QSignalSpy edited_spy{wallet->payment(), &WalletPayment::editPsbtFinished};
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewEditButton"));
        QTRY_VERIFY(replace_alert->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "sendEditReplaceConfirmButton"));
        QTRY_COMPARE_WITH_TIMEOUT(edited_spy.count(), 1, 30'000);
        QVERIFY2(edited_spy.at(0).at(0).toBool(), qPrintable(edited_spy.at(0).at(1).toString()));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QVERIFY(!wallet->payment()->currentTransaction());
        QCOMPARE(wallet->sendRecipientList()->count(), 1);
        auto* edited_recipient = wallet->sendRecipientList()->currentRecipient();
        QCOMPARE(edited_recipient->address()->address(), addr_a);
        QCOMPARE(edited_recipient->amount()->satoshi(), COIN);
        QVERIFY(!wallet->listSelectedCoins().empty());
        QVERIFY(wallet->customFeeEnabled());
        QVERIFY(wallet->customFeeRateValid());

        // 6. Modify amount to 0.5 BTC and send -> fee overrides clear to Core's default target.
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "0.5"));
        QCOMPARE(edited_recipient->amount()->satoshi(), COIN / 2);
        prepared.clear();
        QVERIFY2(wallet->prepareTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30'000);
        QVERIFY2(prepared.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        QSignalSpy sent{wallet->payment(), &WalletPayment::sendTransactionFinished};
        QVERIFY2(wallet->payment()->sendTransaction(), qPrintable(wallet->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 30'000);
        QVERIFY2(sent.at(0).at(0).toBool(), qPrintable(wallet->payment()->transactionError()));
        const auto txid = sent.at(0).at(1).toString();
        QVERIFY(!txid.isEmpty());
        const auto pool = qmltest::Rpc(m_app, "getrawmempool");
        QCOMPARE(pool.size(), 1U);
        QCOMPARE(pool[0].get_str(), txid.toStdString());
        auto* complete_page = qmltest::WaitForVisible(m_app, "sendCompletePage");
        QVERIFY(complete_page);
        QCOMPARE(complete_page->property("targetBlocks").toInt(), 0);
        QCOMPARE(complete_page->property("descriptionText").toString(),
                 QStringLiteral("Your transaction was broadcast. Confirmation depends on its fee rate."));
        QVERIFY(qmltest::Click(m_app, "sendResultDoneButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());
        QVERIFY(!wallet->customFeeEnabled());
        QVERIFY(wallet->customFeeRate().isEmpty());
        QCOMPARE(wallet->feeTargetBlocks(), 6U);
        QVERIFY(!wallet->hasSendDraft());

        // 7. Re-importing a finalized PSBT from the exported bytes must not be editable.
        QFile exported_file{exported_path};
        QVERIFY(exported_file.open(QIODevice::ReadOnly));
        const QByteArray exported_bytes = exported_file.readAll();
        exported_file.close();
        const auto finalized_b64 = qmltest::Rpc(
            m_app, "walletprocesspsbt",
            qmltest::Json("[\"" + exported_bytes.toBase64().toStdString() + "\", true]"),
            wallet->name()).find_value("psbt").get_str();
        const auto finalized_path = directory.filePath(QStringLiteral("finalized.psbt"));
        QFile finalized_file{finalized_path};
        QVERIFY(finalized_file.open(QIODevice::WriteOnly));
        const auto finalized_bytes = QByteArray::fromBase64(QByteArray::fromStdString(finalized_b64));
        QCOMPARE(finalized_file.write(finalized_bytes), finalized_bytes.size());
        finalized_file.close();
        QVERIFY(import_path->setProperty("text", finalized_path));
        QVERIFY(qmltest::Click(m_app, "sendOptionsButton"));
        QVERIFY(qmltest::Click(m_app, "sendImportPsbtFromFileButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(!wallet->payment()->currentTransactionCanEdit());
        auto* hidden_edit = qmltest::Find(m_app, "sendTransactionReviewEditButton");
        QVERIFY(hidden_edit && !hidden_edit->property("visible").toBool());
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewCloseButton"));
        QTRY_VERIFY(!review_popup->property("visible").toBool());

        // 8. Single-recipient no-change (sweep) PSBT edits as Send Max and prepares cleanly.
        auto* sweeper = qmltest::CreateWallet(m_app, "sweeper");
        QVERIFY(sweeper);
        QVERIFY(qmltest::FundWallet(m_app, *sweeper));
        const auto unspent = qmltest::Rpc(m_app, "listunspent", qmltest::Json("[1]"), sweeper->name()).get_array();
        QVERIFY(!unspent.empty());
        const double total_amount = unspent[0].find_value("amount").get_real();
        const auto sweep_psbt_b64 = qmltest::Rpc(
            m_app, "walletcreatefundedpsbt",
            qmltest::Json("[[], {\"" + addr_a.toStdString() + "\": " + QString::number(total_amount, 'f', 8).toStdString()
                          + "}, 0, {\"fee_rate\": 2, \"subtractFeeFromOutputs\": [0]}, true]"),
            sweeper->name()).find_value("psbt").get_str();
        const auto sweep_path = directory.filePath(QStringLiteral("sweep.psbt"));
        QFile sweep_file{sweep_path};
        QVERIFY(sweep_file.open(QIODevice::WriteOnly));
        const auto sweep_bytes = QByteArray::fromBase64(QByteArray::fromStdString(sweep_psbt_b64));
        QCOMPARE(sweep_file.write(sweep_bytes), sweep_bytes.size());
        sweep_file.close();

        QSignalSpy sweep_imported{sweeper->payment(), &WalletPayment::psbtImportFinished};
        QVERIFY(sweeper->payment()->importPsbtFromFile(sweep_path));
        QTRY_COMPARE_WITH_TIMEOUT(sweep_imported.count(), 1, 30'000);
        QVERIFY(sweeper->payment()->currentTransactionCanEdit());
        QVERIFY(sweeper->payment()->editablePsbtDraft().has_value());
        QCOMPARE(sweeper->payment()->editablePsbtDraft()->maximum_index, 0);

        QSignalSpy sweep_edited{sweeper->payment(), &WalletPayment::editPsbtFinished};
        QVERIFY(sweeper->editCurrentPsbt());
        QTRY_COMPARE_WITH_TIMEOUT(sweep_edited.count(), 1, 30'000);
        QVERIFY2(sweep_edited.at(0).at(0).toBool(), qPrintable(sweep_edited.at(0).at(1).toString()));
        QVERIFY(sweeper->maximumRecipient() != nullptr);
        QSignalSpy sweep_prepared{sweeper->payment(), &WalletPayment::prepareTransactionFinished};
        QVERIFY2(sweeper->prepareTransaction(), qPrintable(sweeper->payment()->transactionError()));
        QTRY_COMPARE_WITH_TIMEOUT(sweep_prepared.count(), 1, 30'000);
        QVERIFY2(sweep_prepared.at(0).at(0).toBool(), qPrintable(sweeper->payment()->transactionError()));

        // 9. The edited payment keeps to the PSBT's coin after that coin is spent elsewhere.
        const auto psbt_coins = sweeper->listSelectedCoins();
        QCOMPARE(psbt_coins.size(), 1U);
        QCOMPARE(sweeper->payment()->currentTransaction()->getWtx()->vin.size(), 1U);
        QVERIFY(sweeper->payment()->currentTransaction()->getWtx()->vin[0].prevout == psbt_coins[0]);
        sweeper->payment()->discardCurrentTransaction();
        QVERIFY(qmltest::FundWallet(m_app, *sweeper));
        qmltest::Rpc(m_app, "sendall", qmltest::Json(
            "{\"recipients\":[\"" + addr_a.toStdString() + "\"],\"fee_rate\":2,\"options\":{\"inputs\":[{\"txid\":\"" +
            psbt_coins[0].hash.GetHex() + "\",\"vout\":" + std::to_string(psbt_coins[0].n) + "}]}}"), sweeper->name());
        QTRY_VERIFY(sweeper->listSelectedCoins().empty());
        QTRY_VERIFY(sweeper->availableSendBalanceSatoshi() > 0);
        QVERIFY(sweeper->manualInputs());
        QVERIFY(!sweeper->prepareTransaction());
        QCOMPARE(sweeper->payment()->transactionError(), QStringLiteral("No inputs are selected. Select coins or choose Automatic."));
    }
};

std::unique_ptr<QObject> CreatePsbtTests(BitcoinQmlApplication& app, WalletMode)
{
    return std::make_unique<PsbtIntegrationTests>(app);
}

#include <test_psbt.moc>
