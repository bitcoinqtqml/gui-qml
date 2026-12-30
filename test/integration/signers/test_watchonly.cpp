// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/integration/runner/test_cases.h>
#include <test/integration/fixture/test_wallet.h>
#include <qml/models/psbtqmlmodel.h>

#include <base58.h>
#include <util/fs.h>

#include <QByteArray>
#include <QDateTime>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace {
QString WithKeyVersion(const QString& key, const std::array<unsigned char, 4>& version)
{
    std::vector<unsigned char> data;
    if (!DecodeBase58Check(key.toStdString(), data, 78) || data.size() != 78) return {};
    std::copy(version.begin(), version.end(), data.begin());
    return QString::fromStdString(EncodeBase58Check(data));
}

bool CreateViewOnlyViaUi(BitcoinQmlApplication& app, const QString& name, const QString& import_text,
                         const QString& birth_choice = {}, const QString& address_type = {})
{
    auto* manager = qmltest::Model<WalletManager>(app, "walletManager");
    if (!manager) {
        qWarning() << "CreateViewOnlyViaUi missing walletManager for" << name;
        return false;
    }
    if (!qmltest::Click(app, "walletBadge")) return false;
    QObject* add_button{nullptr};
    QObject* type_page{nullptr};
    if (!QTest::qWaitFor([&] {
            if (!qmltest::TransitionsFinished(app.window())) return false;
            add_button = qmltest::FindVisible(app, "walletSelectAddWalletButton");
            type_page = qmltest::FindVisible(app, "walletCreationTypePage");
            return add_button || type_page;
        }, 10'000)) {
        qWarning() << "CreateViewOnlyViaUi did not open wallet selector or creation page for" << name;
        return false;
    }
    if (add_button) {
        if (!qmltest::Click(add_button)) return false;
    }
    if (!qmltest::WaitForVisible(app, "walletCreationTypePage")) return false;
    if (!qmltest::Click(app, "walletTypeViewOnly")) return false;
    if (!qmltest::WaitForVisible(app, "createWalletFormPage")) return false;
    if (!qmltest::SetText(app, "createWalletNameInput", name)) return false;
    if (!qmltest::SetText(app, "watchOnlyXpubInput", import_text)) return false;

    auto* address_type_section = qmltest::Find(app, "watchOnlyAddressType");
    auto* birth_date_section = qmltest::Find(app, "watchOnlyBirthDate");
    if (!address_type_section || !birth_date_section) {
        qWarning() << "CreateViewOnlyViaUi missing watch-only option sections for" << name;
        return false;
    }
    if (address_type.isEmpty()) {
        if (address_type_section->property("visible").toBool()) {
            qWarning() << "CreateViewOnlyViaUi unexpectedly showed address type section for" << name;
            return false;
        }
    } else {
        if (!QTest::qWaitFor([&] { return address_type_section->property("visible").toBool(); }, 10'000)) {
            qWarning() << "CreateViewOnlyViaUi address type section did not become visible for" << name;
            return false;
        }
        const QByteArray type_name = (QStringLiteral("watchOnlyAddressType_") + address_type).toUtf8();
        if (!qmltest::Click(app, type_name.constData())) return false;
    }
    if (birth_choice.isEmpty()) {
        if (birth_date_section->property("visible").toBool()) {
            qWarning() << "CreateViewOnlyViaUi unexpectedly showed birth date section for" << name;
            return false;
        }
    } else {
        if (!QTest::qWaitFor([&] { return birth_date_section->property("visible").toBool(); }, 10'000)) {
            qWarning() << "CreateViewOnlyViaUi birth date section did not become visible for" << name;
            return false;
        }
        const QByteArray birth_name = (QStringLiteral("watchOnlyBirth_") + birth_choice).toUtf8();
        if (!qmltest::Click(app, birth_name.constData())) return false;
    }
    auto* create_button = qmltest::FindVisible(app, "createWalletFormCreateButton");
    if (!create_button || !QTest::qWaitFor([&] { return create_button->property("enabled").toBool(); }, 10'000)) {
        qWarning() << "CreateViewOnlyViaUi create button did not become enabled for" << name;
        return false;
    }
    if (!qmltest::Click(app, "createWalletFormCreateButton")) return false;
    // Descriptor import with an "unknown" birth date runs a full rescan before
    // emitting walletCreateSucceeded and pushing walletCreationReadyPage.
    bool create_failed{false};
    const bool ready = QTest::qWaitFor([&] {
        if (!manager->walletLoadError().isEmpty() || !manager->walletCreateError().isEmpty()) {
            create_failed = true;
            return true;
        }
        return qmltest::FindVisible(app, "walletCreationReadyPage") && qmltest::TransitionsFinished(app.window());
    }, 30'000);
    if (create_failed) {
        qWarning() << "CreateViewOnlyViaUi failed for" << name
                   << "loadError:" << manager->walletLoadError()
                   << "createError:" << manager->walletCreateError();
        return false;
    }
    if (!ready) {
        qWarning() << "CreateViewOnlyViaUi timed out waiting for walletCreationReadyPage for" << name
                   << "loadInProgress:" << manager->walletLoadInProgress();
        return false;
    }
    if (!qmltest::Click(app, "createWalletReadyDoneButton")) return false;
    return qmltest::WaitForWallet(app, name) != nullptr;
}
} // namespace

class WatchOnlyIntegrationTests : public QObject
{
    Q_OBJECT
    BitcoinQmlApplication& m_app;

public:
    explicit WatchOnlyIntegrationTests(BitcoinQmlApplication& app) : m_app{app} {}

private Q_SLOTS:
    void createFromXpubAndPrepareUnsignedTransaction()
    {
        auto* source = qmltest::CreateWallet(m_app, "source");
        QVERIFY(source);
        const auto descriptors = qmltest::Rpc(m_app, "listdescriptors", {}, source->name());
        QString xpub;
        for (const auto& entry : descriptors.find_value("descriptors").getValues()) {
            const auto descriptor = QString::fromStdString(entry.find_value("desc").get_str());
            if (!descriptor.startsWith("wpkh(") || entry.find_value("internal").get_bool()) continue;
            xpub = QRegularExpression{QStringLiteral("([tx]pub[A-Za-z0-9]+)")}.match(descriptor).captured(1);
            break;
        }
        QVERIFY(!xpub.isEmpty());
        QVERIFY(qmltest::Click(m_app, "walletBadge"));
        QVERIFY(qmltest::Click(m_app, "walletSelectAddWalletButton"));
        QVERIFY(qmltest::Click(m_app, "walletTypeViewOnly"));
        QVERIFY(qmltest::WaitForVisible(m_app, "createWalletFormPage"));
        QVERIFY(qmltest::SetText(m_app, "createWalletNameInput", "watchonly"));
        QVERIFY(qmltest::SetText(m_app, "watchOnlyXpubInput", xpub));
        auto* address_type = qmltest::Find(m_app, "watchOnlyAddressType");
        QVERIFY(address_type);
        QTRY_VERIFY(address_type->property("visible").toBool());
        QVERIFY(qmltest::Click(m_app, "watchOnlyBirth_month"));
        auto* create_button = qmltest::FindVisible(m_app, "createWalletFormCreateButton");
        QVERIFY(create_button);
        QVERIFY(!create_button->property("enabled").toBool());
        QVERIFY(qmltest::Click(m_app, "watchOnlyAddressType_bech32"));
        QTRY_VERIFY(create_button->property("enabled").toBool());
        QVERIFY(qmltest::Click(m_app, "createWalletFormCreateButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationReadyPage"));
        QVERIFY(qmltest::Click(m_app, "createWalletReadyDoneButton"));
        auto* wallet = qmltest::WaitForWallet(m_app, "watchonly");
        QVERIFY(wallet);
        QCOMPARE(wallet->keySchemeKind(), WalletQmlModel::KeyScheme::WatchOnly);
        QVERIFY(!wallet->canManagePassphrase());
        QVERIFY(!qmltest::Rpc(m_app, "getwalletinfo", {}, wallet->name()).find_value("private_keys_enabled").get_bool());
        QVERIFY(qmltest::FundWallet(m_app, *wallet));
        QVERIFY(qmltest::Click(m_app, "sendTabButton"));
        QVERIFY(qmltest::SetText(m_app, "sendAddressInput", qmltest::NewAddress(m_app, source->name())));
        QVERIFY(qmltest::SetText(m_app, "sendAmountInput", "1"));
        wallet->setCustomFeeEnabled(true);
        wallet->setCustomFeeRate("2");
        auto* review = qmltest::FindVisible(m_app, "sendReviewButton");
        QVERIFY(review);
        // macOS buttons normally keep text focus; exercise the Linux focus
        // handoff too, without pre-blurring the amount or bypassing the click.
        QVERIFY(review->setProperty("focusPolicy", Qt::StrongFocus));
        QSignalSpy reviewed{review, SIGNAL(clicked())};
        QVERIFY(qmltest::Click(m_app, "sendReviewButton"));
        QCOMPARE(reviewed.count(), 1);
        QVERIFY(qmltest::WaitForVisible(m_app, "sendTransactionReviewPage"));
        auto* review_popup = qmltest::Find(m_app, "transactionReviewPopup");
        auto* send_button = qmltest::Find(m_app, "sendTransactionReviewSendButton");
        auto* save_button = qmltest::FindVisible(m_app, "sendTransactionReviewSaveButton");
        QVERIFY(review_popup && send_button && save_button);
        QTRY_VERIFY(review_popup->property("opened").toBool());
        QVERIFY(!send_button->property("visible").toBool());
        QVERIFY(save_button->property("visible").toBool());
        QVERIFY(wallet->payment()->currentTransaction());
        QVERIFY(!wallet->payment()->currentTransactionCanSend());
        QVERIFY(!wallet->payment()->currentTransactionCanBroadcast());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("watchonly.psbt");
        auto* save_path = qmltest::Find(m_app, "sendTransactionReviewSavePsbtPathField");
        QVERIFY(save_path && save_path->setProperty("text", path));
        QVERIFY(qmltest::Click(m_app, "sendTransactionReviewSaveButton"));
        QTRY_VERIFY(QFileInfo{path}.size() > 0);
        QVERIFY(!wallet->payment()->sendTransaction());
        QVERIFY(!wallet->payment()->broadcastCurrentTransaction());
        QCOMPARE(qmltest::Rpc(m_app, "getrawmempool").size(), 0U);
        PartiallySignedTransaction psbt{CMutableTransaction{}, /*version=*/2};
        QCOMPARE(PsbtQmlModel::LoadPsbtFromFile(path, psbt), QString{});
        QVERIFY(!psbt.inputs.empty());
        for (const auto& input : psbt.inputs) QVERIFY(input.partial_sigs.empty());
    }

    void listdescriptorsJsonDescriptorLinesAndExtendedKeysRestoreHistory()
    {
        auto* hot = qmltest::CreateWallet(m_app, "hot");
        QVERIFY(hot);
        const QString taproot = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32m\"]"), hot->name()).get_str());
        const QString segwit = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32\"]"), hot->name()).get_str());
        qmltest::Rpc(m_app, "generatetoaddress", qmltest::Json("[101, \"" + taproot.toStdString() + "\"]"));
        UniValue send_params{UniValue::VOBJ};
        send_params.pushKV("address", segwit.toStdString());
        send_params.pushKV("amount", 5);
        send_params.pushKV("fee_rate", 10);
        qmltest::Rpc(m_app, "sendtoaddress", send_params, hot->name());
        qmltest::Rpc(m_app, "generatetoaddress", qmltest::Json("[1, \"" + taproot.toStdString() + "\"]"));

        const UniValue listed = qmltest::Rpc(m_app, "listdescriptors", {}, hot->name());
        const UniValue& descriptors = listed.find_value("descriptors");

        // 1. listdescriptors JSON keeps creation times and restores full balance/history/next addresses.
        QVERIFY(CreateViewOnlyViaUi(m_app, "watch_json", QString::fromStdString(listed.write())));
        QVERIFY(!qmltest::Rpc(m_app, "getwalletinfo", {}, "watch_json").find_value("private_keys_enabled").get_bool());
        const UniValue hot_balances = qmltest::Rpc(m_app, "getbalances", {}, hot->name()).find_value("mine");
        const UniValue watch_balances = qmltest::Rpc(m_app, "getbalances", {}, "watch_json").find_value("mine");
        QVERIFY(hot_balances.find_value("trusted").get_real() > 0);
        QVERIFY(hot_balances.find_value("immature").get_real() > 0);
        QCOMPARE(QString::fromStdString(watch_balances.write()), QString::fromStdString(hot_balances.write()));
        QCOMPARE(
            QString::fromStdString(qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32m\"]"), "watch_json").get_str()),
            QString::fromStdString(qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32m\"]"), hot->name()).get_str()));
        QCOMPARE(
            QString::fromStdString(qmltest::Rpc(m_app, "getrawchangeaddress", qmltest::Json("[\"bech32\"]"), "watch_json").get_str()),
            QString::fromStdString(qmltest::Rpc(m_app, "getrawchangeaddress", qmltest::Json("[\"bech32\"]"), hot->name()).get_str()));

        // 2. Taproot descriptor lines watch only Taproot addresses and find history from chosen birth date.
        QStringList taproot_lines;
        QString taproot_origin_key;
        QString segwit_tpub;
        const QRegularExpression key_rx{QStringLiteral(R"((\[[0-9a-f]{8}[^\]]*\])(tpub[A-Za-z0-9]+))")};
        for (const auto& item : descriptors.getValues()) {
            const QString desc = QString::fromStdString(item.find_value("desc").get_str());
            if (!item.find_value("active").get_bool()) continue;
            if (desc.startsWith("tr(")) {
                taproot_lines.append(desc);
                if (!item.find_value("internal").get_bool()) {
                    const auto match = key_rx.match(desc);
                    QVERIFY(match.hasMatch());
                    taproot_origin_key = match.captured(1) + match.captured(2);
                }
            } else if (desc.startsWith("wpkh(") && !item.find_value("internal").get_bool()) {
                const auto match = key_rx.match(desc);
                QVERIFY(match.hasMatch());
                segwit_tpub = match.captured(2);
            }
        }
        QCOMPARE(taproot_lines.size(), 2);
        QVERIFY(!taproot_origin_key.isEmpty());
        QVERIFY(!segwit_tpub.isEmpty());

        QVERIFY(CreateViewOnlyViaUi(m_app, "watch_taproot", taproot_lines.join('\n'), "unknown"));
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", qmltest::Json("[\"" + taproot.toStdString() + "\"]"), "watch_taproot").find_value("ismine").get_bool());
        QVERIFY(!qmltest::Rpc(m_app, "getaddressinfo", qmltest::Json("[\"" + segwit.toStdString() + "\"]"), "watch_taproot").find_value("ismine").get_bool());
        const double hot_taproot_recv = qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + taproot.toStdString() + "\", 0, true]"), hot->name()).get_real();
        const double watch_taproot_recv = qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + taproot.toStdString() + "\", 0, true]"), "watch_taproot").get_real();
        QVERIFY(hot_taproot_recv > 0);
        QCOMPARE(watch_taproot_recv, hot_taproot_recv);

        // 3. Account key with origin watches Taproot addresses.
        QVERIFY(CreateViewOnlyViaUi(m_app, "watch_taproot_key", taproot_origin_key, "unknown"));
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", qmltest::Json("[\"" + taproot.toStdString() + "\"]"), "watch_taproot_key").find_value("ismine").get_bool());
        QCOMPARE(
            qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + taproot.toStdString() + "\", 0, true]"), "watch_taproot_key").get_real(),
            hot_taproot_recv);

        // 4. SLIP-132 vpub watches SegWit addresses and finds the 5 BTC payment.
        const QString vpub = WithKeyVersion(segwit_tpub, {0x04, 0x5f, 0x1c, 0xf6});
        QVERIFY(!vpub.isEmpty());
        QVERIFY(CreateViewOnlyViaUi(m_app, "watch_vpub", vpub, "unknown"));
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", qmltest::Json("[\"" + segwit.toStdString() + "\"]"), "watch_vpub").find_value("ismine").get_bool());
        QCOMPARE(qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + segwit.toStdString() + "\"]"), "watch_vpub").get_real(), 5.0);
    }

    void interruptedImportResumesWhenReloaded()
    {
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        const auto reset_mocktime = qScopeGuard([&] {
            qmltest::Rpc(m_app, "setmocktime", qmltest::Json("[0]"));
        });
        const qint64 old_time = QDateTime::currentSecsSinceEpoch() - 30 * 24 * 60 * 60;
        qmltest::Rpc(m_app, "setmocktime", qmltest::Json("[" + std::to_string(old_time) + "]"));
        auto* hot = qmltest::CreateWallet(m_app, "hot_resume");
        QVERIFY(hot);
        const QString segwit = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32\"]"), hot->name()).get_str());
        qmltest::Rpc(m_app, "generatetoaddress", qmltest::Json("[101, \"" + segwit.toStdString() + "\"]"));
        qmltest::Rpc(m_app, "setmocktime", qmltest::Json("[0]"));
        // Enough new blocks that the median time, which "now" means to the import, is recent.
        const QString taproot = QString::fromStdString(
            qmltest::Rpc(m_app, "getnewaddress", qmltest::Json("[\"\", \"bech32m\"]"), hot->name()).get_str());
        qmltest::Rpc(m_app, "generatetoaddress", qmltest::Json("[11, \"" + taproot.toStdString() + "\"]"));
        const double expected_received = qmltest::Rpc(
            m_app, "getreceivedbyaddress", qmltest::Json("[\"" + segwit.toStdString() + "\", 0, true]"), hot->name()).get_real();
        QVERIFY(expected_received > 0);

        const UniValue listed = qmltest::Rpc(m_app, "listdescriptors", {}, hot->name()).find_value("descriptors");
        int64_t start = old_time;
        UniValue requests{UniValue::VARR};
        for (const auto& item : listed.getValues()) {
            if (item.exists("timestamp") && item.find_value("timestamp").isNum()) {
                start = std::min(start, item.find_value("timestamp").getInt<int64_t>());
            }
            UniValue req{UniValue::VOBJ};
            for (const char* key : {"desc", "active", "internal", "range", "next_index"}) {
                if (item.exists(key)) req.pushKV(key, item.find_value(key));
            }
            req.pushKV("timestamp", "now");
            requests.push_back(req);
        }

        UniValue create_params{UniValue::VOBJ};
        create_params.pushKV("wallet_name", "watch_resumed");
        create_params.pushKV("disable_private_keys", true);
        create_params.pushKV("blank", true);
        qmltest::Rpc(m_app, "createwallet", create_params);
        QPointer<WalletQmlModel> watch{qmltest::WaitForWallet(m_app, "watch_resumed")};
        QVERIFY(watch);
        qmltest::Rpc(m_app, "importdescriptors", qmltest::Json("[" + requests.write() + "]"), "watch_resumed");
        QCOMPARE(qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + segwit.toStdString() + "\", 0, true]"), "watch_resumed").get_real(), 0.0);

        // Close the wallet, seed the interrupted-import marker, then reopen it.
        manager->closeWallet("watch_resumed");
        QTRY_VERIFY_WITH_TIMEOUT(watch.isNull(), 15'000);

        const std::string wallet_dir = qmltest::Call(m_app, [](interfaces::Node* node) {
            return node->walletLoader().getWalletDir();
        });
        std::error_code ec;
        const fs::path canonical = fs::weakly_canonical(fs::PathFromString(wallet_dir) / fs::PathFromString("watch_resumed"), ec);
        const QString marker_key = QStringLiteral("pendingViewOnlyImports/%1")
            .arg(QString::fromLatin1(QByteArray::fromStdString(fs::PathToString(canonical)).toHex()));
        const auto cleanup = qScopeGuard([marker_key] {
            QSettings settings;
            settings.remove(marker_key);
            settings.sync();
        });
        {
            QSettings settings;
            settings.setValue(marker_key + QStringLiteral("/start"), qlonglong(start));
            settings.setValue(marker_key + QStringLiteral("/installed"), true);
            settings.sync();
        }

        manager->setSelectedWallet("watch_resumed");
        QVERIFY(qmltest::WaitForWallet(m_app, "watch_resumed"));
        QTRY_COMPARE_WITH_TIMEOUT(
            qmltest::Rpc(m_app, "getreceivedbyaddress", qmltest::Json("[\"" + segwit.toStdString() + "\", 0, true]"), "watch_resumed").get_real(),
            expected_received,
            30'000);
        QTRY_VERIFY_WITH_TIMEOUT(!QSettings{}.value(marker_key + QStringLiteral("/start")).isValid(), 10'000);
    }

    void invalidXpubDoesNotCreateWallet()
    {
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QSignalSpy created{manager, &WalletManager::walletCreateSucceeded};

        // Exercise the watch-only creation form's inline validation first.
        QVERIFY(qmltest::Click(m_app, "walletBadge"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationTypePage"));
        QVERIFY(qmltest::Click(m_app, "walletTypeViewOnly"));
        QVERIFY(qmltest::WaitForVisible(m_app, "createWalletFormPage"));
        QVERIFY(qmltest::SetText(m_app, "createWalletNameInput", "invalid"));
        QVERIFY(qmltest::SetText(m_app, "watchOnlyXpubInput", "not an extended public key"));
        auto* xpub_entry = qmltest::FindVisible(m_app, "createWalletXpubEntry");
        QVERIFY(xpub_entry);
        QTRY_COMPARE(xpub_entry->property("errorText").toString(), QStringLiteral("Enter descriptors, or an extended public key (xpub)."));
        auto* create_button = qmltest::FindVisible(m_app, "createWalletFormCreateButton");
        QVERIFY(create_button);
        QVERIFY(!create_button->property("enabled").toBool());

        // Bypassing the UI guard must also fail cleanly and surface the error on the form.
        manager->createWatchOnlyWallet("invalid", "not an extended public key");
        QVERIFY(!manager->walletLoadError().isEmpty());
        QVERIFY(!manager->walletLoadInProgress());
        auto* form_error = qmltest::WaitForVisible(m_app, "createWalletFormErrorText");
        QVERIFY(form_error);
        QTRY_COMPARE(form_error->property("text").toString(), manager->walletLoadError());
        QCOMPARE(created.count(), 0);
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
        QVERIFY(!manager->walletPathExists("invalid"));
    }
};

std::unique_ptr<QObject> CreateWatchOnlyTests(BitcoinQmlApplication& app, WalletMode)
{
    return std::make_unique<WatchOnlyIntegrationTests>(app);
}

#include <test_watchonly.moc>
