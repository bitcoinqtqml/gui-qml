// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/integration/runner/test_cases.h>
#include <test/integration/fixture/test_wallet.h>
#include <wallet/db.h>
#include <wallet/wallet.h>

#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>

class WalletIntegrationTests : public QObject
{
    Q_OBJECT
    BitcoinQmlApplication& m_app;

    bool openSelector()
    {
        auto* popup = qmltest::Find(m_app, "walletSelectPopup");
        if (popup && popup->property("opened").toBool()) return true;
        if (popup && popup->property("visible").toBool() &&
            !QTest::qWaitFor([&] { return !popup->property("visible").toBool(); }, 10'000)) {
            return false;
        }
        if (!qmltest::Click(m_app, "walletBadge")) return false;
        popup = qmltest::WaitForVisible(m_app, "walletSelectPopup");
        return popup && QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 10'000);
    }

    bool selectWallet(const QString& name)
    {
        return openSelector() && qmltest::Click(m_app, qPrintable("walletSelectItem_" + name)) &&
               qmltest::WaitForWallet(m_app, name);
    }

    bool walletAction(const QString& name, const char* action)
    {
        return openSelector() && qmltest::Click(m_app, qPrintable("walletSelectActions_" + name)) &&
               qmltest::Click(m_app, qPrintable(QString{"walletSelect%1_%2"}.arg(QString::fromLatin1(action), name)));
    }

public:
    explicit WalletIntegrationTests(BitcoinQmlApplication& app) : m_app{app} {}

private Q_SLOTS:
    void namesRejectLoadedClosedAndAliasedWallets()
    {
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QVERIFY(qmltest::CreateWallet(m_app, "closed"));
        manager->closeWallet("closed");
        QTRY_VERIFY(!manager->isWalletOpen("closed"));
        QVERIFY(qmltest::CreateWallet(m_app, "loaded"));
        QVERIFY(qmltest::CreateWallet(m_app, "alias_target"));
        QVERIFY(manager->setWalletDisplayName("alias_target", "Savings"));
        QVERIFY(qmltest::Click(m_app, "walletBadge"));
        QVERIFY(qmltest::Click(m_app, "walletSelectAddWalletButton"));
        QVERIFY(qmltest::Click(m_app, "walletTypeRegular"));
        QVERIFY(qmltest::SetText(m_app, "createWalletPasswordInput", "test wallet password"));
        QVERIFY(qmltest::SetText(m_app, "createWalletPasswordRepeatInput", "test wallet password"));
        QVERIFY(qmltest::Click(m_app, "createWalletPasswordConfirmToggle"));
        auto* error = qmltest::Find(m_app, "createWalletFormErrorText");
        QVERIFY(error);
        for (const auto* name : {"closed", "loaded", "Savings", "savings"}) {
            QVERIFY2(manager->walletNameAvailabilityError(name).contains("already exists"), name);
            QVERIFY(qmltest::SetText(m_app, "createWalletNameInput", name));
            QTRY_COMPARE(error->property("text").toString(), QString{});
            QVERIFY(qmltest::Click(m_app, "createWalletFormCreateButton"));
            QTRY_VERIFY(error->property("text").toString().contains("already exists"));
        }
        QCOMPARE(manager->walletNameAvailabilityError("My new wallet"), QString{});
        QSignalSpy created{manager, &WalletManager::walletCreateSucceeded};
        QVERIFY(qmltest::SetText(m_app, "createWalletNameInput", "My new wallet"));
        QVERIFY(qmltest::Click(m_app, "createWalletFormCreateButton"));
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 30'000);
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationReadyPage"));
        QVERIFY(qmltest::Click(m_app, "createWalletReadyDoneButton"));
        auto* wallet = qmltest::WaitForWallet(m_app, "My new wallet");
        QVERIFY(wallet);
        QVERIFY(wallet->isEncrypted());
        QVERIFY(wallet->isLocked());
        const auto info = qmltest::Rpc(m_app, "getwalletinfo", {}, wallet->name());
        QVERIFY(info.find_value("private_keys_enabled").get_bool());
        QCOMPARE(info.find_value("unlocked_until").getInt<int64_t>(), 0);
    }

    void closingAndReloadingReplacesTheModel()
    {
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QPointer<WalletQmlModel> original{qmltest::CreateWallet(m_app, "reload")};
        QVERIFY(original);
        QSignalSpy selected{manager, &WalletManager::selectedWalletChanged};
        manager->closeWallet("reload");
        QTRY_VERIFY(!manager->isWalletLoaded());
        QTRY_VERIFY(original.isNull());
        QVERIFY(!selected.isEmpty());
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
        manager->setSelectedWallet("reload");
        QVERIFY(qmltest::WaitForWallet(m_app, "reload"));
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 1U);
        auto* list = qmltest::Model<WalletListModel>(m_app, "walletListModel");
        QVERIFY(list);
        QTRY_COMPARE(list->rowCount(), 1);
        QCOMPARE(list->data(list->index(0), WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::Open));
    }

    void passwordChangesRelockAndPreserveTheWallet()
    {
        auto* wallet = qmltest::CreateWallet(m_app);
        QVERIFY(wallet);
        QVERIFY(qmltest::EncryptWallet(*wallet, "old password"));
        QSignalSpy passphrase_changed{wallet, &WalletQmlModel::passphraseChangeFinished};
        QVERIFY(wallet->changeWalletPassphrase("wrong password", "new password"));
        QTRY_COMPARE_WITH_TIMEOUT(passphrase_changed.count(), 1, 30'000);
        QVERIFY(!passphrase_changed.at(0).at(0).toBool());
        QVERIFY(!wallet->settingsError().isEmpty());
        QVERIFY(wallet->isLocked());
        QVERIFY(wallet->changeWalletPassphrase("old password", "new password"));
        QTRY_COMPARE_WITH_TIMEOUT(passphrase_changed.count(), 2, 30'000);
        QVERIFY(passphrase_changed.at(1).at(0).toBool());
        QVERIFY(wallet->settingsError().isEmpty());
        QVERIFY(wallet->isLocked());
        qmltest::Rpc(m_app, "walletpassphrase", qmltest::Json("[\"new password\", 10]"), wallet->name());
        QTRY_VERIFY_WITH_TIMEOUT(!wallet->isLocked(), 30'000);
        qmltest::Rpc(m_app, "walletlock", {}, wallet->name());
        QTRY_VERIFY_WITH_TIMEOUT(wallet->isLocked(), 30'000);
    }

    void settingsExposeReadOnlyNameAndBackUpToTheChosenDirectory()
    {
        QVERIFY(qmltest::CreateWallet(m_app, "settings"));
        QVERIFY(qmltest::SelectSettings(m_app, "wallet"));
        auto* settings_page = qmltest::WaitForVisible(m_app, "walletSettingsPage");
        QVERIFY(settings_page);
        auto* name_value = qmltest::FindVisible(m_app, "walletNameRowValue");
        QVERIFY(name_value);
        QCOMPARE(name_value->property("text").toString(), QStringLiteral("settings"));
        QVERIFY(!qmltest::Find(m_app, "walletNameInput"));

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString backup_path = directory.filePath(QStringLiteral("settings.bak"));
        auto* path = qmltest::Find(m_app, "walletSettingsBackupPathField");
        QVERIFY(path);
        QVERIFY(path->setProperty("text", backup_path));
        QVERIFY(qmltest::Click(m_app, "walletBackupRow"));
        auto* popup = qmltest::WaitForVisible(m_app, "backupWalletPopup");
        QVERIFY(popup);
        QTRY_VERIFY(popup->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "backupSaveButton"));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo{backup_path}.size() > 0, 15'000);
        auto* result_text = qmltest::Find(m_app, "walletSettingsResultText");
        QVERIFY(result_text);
        QTRY_COMPARE_WITH_TIMEOUT(result_text->property("text").toString(), QStringLiteral("Backup saved to ") + backup_path, 10'000);
        QCOMPARE(settings_page->property("errorText").toString(), QString{});

        // A watch-only copy aimed at the backup must not replace it unasked.
        QFile original_file{backup_path};
        QVERIFY(original_file.open(QIODevice::ReadOnly));
        const QByteArray original_bytes = original_file.readAll();
        QVERIFY(path->setProperty("text", backup_path));
        QVERIFY(qmltest::Click(m_app, "walletBackupRow"));
        QTRY_VERIFY(popup->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "backupTypeWatchOnly"));
        QVERIFY(qmltest::Click(m_app, "backupSaveButton"));
        auto* alert = qmltest::WaitForVisible(m_app, "backupReplaceAlert");
        QVERIFY(alert);
        QTRY_VERIFY(alert->property("opened").toBool());
        QCOMPARE(alert->property("title").toString(), QStringLiteral("Replace wallet file?"));
        auto* keep_both_name_item = qmltest::Find(m_app, "backupReplaceKeepBothName");
        QVERIFY(keep_both_name_item);
        const QString keep_both_name = keep_both_name_item->property("text").toString();
        QVERIFY(keep_both_name.startsWith(QStringLiteral("settings-watchonly-")));
        QVERIFY(keep_both_name.endsWith(QStringLiteral(".dat")));
        QVERIFY(qmltest::Click(m_app, "backupReplaceKeepBoth"));
        const QString keep_both_path = directory.filePath(keep_both_name);
        QTRY_COMPARE_WITH_TIMEOUT(result_text->property("text").toString(),
                                  QStringLiteral("Watch-only copy saved to ") + keep_both_path, 20'000);
        QVERIFY(QFileInfo{keep_both_path}.size() > 0);
        QFile reread_file{backup_path};
        QVERIFY(reread_file.open(QIODevice::ReadOnly));
        QCOMPARE(reread_file.readAll(), original_bytes);
    }

    void wrongCurrentPasswordClearsFieldsAndPreservesWallet()
    {
        auto* wallet = qmltest::CreateWallet(m_app);
        QVERIFY(wallet);
        QVERIFY(qmltest::EncryptWallet(*wallet, "old password"));
        QVERIFY(qmltest::SelectSettings(m_app, "wallet"));
        QVERIFY(qmltest::Click(m_app, "walletPasswordRow"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletPasswordSettingsPage"));
        QVERIFY(qmltest::SetText(m_app, "walletPasswordCurrentField", "wrong password"));
        QVERIFY(qmltest::SetText(m_app, "walletPasswordNewField", "new integration password"));
        QVERIFY(qmltest::SetText(m_app, "walletPasswordConfirmField", "new integration password"));
        QVERIFY(qmltest::Click(m_app, "walletPasswordSaveButton"));
        auto* error_text = qmltest::Find(m_app, "walletPasswordErrorText");
        QVERIFY(error_text);
        QTRY_VERIFY_WITH_TIMEOUT(error_text->property("text").toString().contains("incorrect", Qt::CaseInsensitive), 30'000);
        auto* current_field = qmltest::FindVisible(m_app, "walletPasswordCurrentField");
        auto* new_field = qmltest::FindVisible(m_app, "walletPasswordNewField");
        auto* confirm_field = qmltest::FindVisible(m_app, "walletPasswordConfirmField");
        QVERIFY(current_field);
        QVERIFY(new_field);
        QVERIFY(confirm_field);
        QCOMPARE(current_field->property("text").toString(), QString{});
        QCOMPARE(new_field->property("text").toString(), QString{});
        QCOMPARE(confirm_field->property("text").toString(), QString{});
        QVERIFY(wallet->isLocked());
    }

    void walletChangesUnwindPasswordSettings_data()
    {
        QTest::addColumn<bool>("close_wallet");
        QTest::newRow("close-selected-wallet") << true;
        QTest::newRow("select-another-wallet") << false;
    }

    void walletChangesUnwindPasswordSettings()
    {
        QFETCH(bool, close_wallet);
        auto* alpha = qmltest::CreateWallet(m_app, "alpha");
        QVERIFY(alpha);
        QVERIFY(qmltest::EncryptWallet(*alpha, "alpha password"));
        if (!close_wallet) {
            QVERIFY(qmltest::CreateWallet(m_app, "beta"));
            QVERIFY(selectWallet("alpha"));
        }
        QVERIFY(qmltest::SelectSettings(m_app, "wallet"));
        QVERIFY(qmltest::Click(m_app, "walletPasswordRow"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletPasswordSettingsPage"));

        if (close_wallet) {
            QVERIFY(walletAction("alpha", "Close"));
            QVERIFY(qmltest::Click(m_app, "walletCloseConfirmationConfirmButton"));
            QTRY_COMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
            auto* badge = qmltest::FindVisible(m_app, "walletBadge");
            QVERIFY(badge);
            QTRY_VERIFY(badge->property("noWalletLoaded").toBool());
        } else {
            QVERIFY(selectWallet("beta"));
        }
        QVERIFY(qmltest::WaitForVisible(m_app, "walletSettingsPage"));
        QVERIFY(!qmltest::Find(m_app, "walletPasswordSettingsPage") ||
                !qmltest::Find(m_app, "walletPasswordSettingsPage")->property("visible").toBool());
        if (close_wallet) {
            QVERIFY(selectWallet("alpha"));
            auto* badge = qmltest::FindVisible(m_app, "walletBadge");
            QVERIFY(badge);
            QTRY_VERIFY(!badge->property("noWalletLoaded").toBool());
        }
        QVERIFY(qmltest::WaitForVisible(m_app, "walletNameRow"));
    }

    void selectorActionsTargetTheirOwnRowAndRequireCloseConfirmation()
    {
        QVERIFY(qmltest::CreateWallet(m_app, "alpha"));
        qmltest::Rpc(m_app, "createwallet", qmltest::Json("{\"wallet_name\":\"beta\",\"disable_private_keys\":true}"));
        QVERIFY(qmltest::WaitForWallet(m_app, "beta"));
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QSignalSpy loading{manager, &WalletManager::walletLoadInProgressChanged};
        QVERIFY(selectWallet("alpha"));
        QVERIFY(loading.isEmpty());
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 2U);

        QVERIFY(openSelector());
        auto* alpha_status = qmltest::WaitForVisible(m_app, "walletSelectStatus_alpha");
        QVERIFY(alpha_status);
        QTRY_COMPARE(alpha_status->property("text").toString(), QStringLiteral("0.00000000 BTC"));
        QVERIFY(qmltest::Click(m_app, "walletSelectActions_beta"));
        auto* badge = qmltest::FindVisible(m_app, "walletBadge");
        QVERIFY(badge);
        QCOMPARE(badge->property("text").toString(), QStringLiteral("alpha"));
        QVERIFY(qmltest::Click(m_app, "walletSelectSettings_beta"));
        QVERIFY(qmltest::WaitForWallet(m_app, "beta"));
        auto* settings_tab = qmltest::FindVisible(m_app, "desktopWalletSettingsTabButton");
        QVERIFY(settings_tab);
        QVERIFY(settings_tab->property("checked").toBool());

        QVERIFY(walletAction("beta", "Close"));
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 2U);
        QVERIFY(qmltest::Click(m_app, "walletCloseConfirmationCancelButton"));
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 2U);
        QVERIFY(walletAction("beta", "Close"));
        QVERIFY(qmltest::Click(m_app, "walletCloseConfirmationConfirmButton"));
        QTRY_COMPARE(qmltest::Rpc(m_app, "listwallets").size(), 1U);
        QVERIFY(qmltest::WaitForWallet(m_app, "alpha"));
        QVERIFY(openSelector());
        auto* row = qmltest::WaitForVisible(m_app, "walletSelectItem_beta");
        QVERIFY(row);
        QTRY_COMPARE(row->property("loadState").toInt(), static_cast<int>(WalletListModel::LoadState::Closed));
        QCOMPARE(row->property("iconSource").toString(), QStringLiteral("image://images/wallet"));
        auto* menu = qmltest::Find(m_app, "walletSelectActionsMenu_beta");
        QVERIFY(!menu || !menu->property("visible").toBool());
    }

    void selectorLoadFailureRemainsVisibleAfterDismissingTheAlert()
    {
        QPointer<WalletQmlModel> wallet{qmltest::CreateWallet(m_app, "broken")};
        QVERIFY(wallet);
        const auto database_path = QDir(QString::fromStdString(m_app.node().walletLoader().getWalletDir())).filePath(QStringLiteral("broken/wallet.dat"));
        QFile database{database_path};
        QVERIFY(database.open(QIODevice::ReadOnly));
        const auto header = database.read(32);
        database.close();
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        auto* wallets = qmltest::Model<WalletListModel>(m_app, "walletListModel");
        QVERIFY(wallets);
        wallets->listWalletDir();
        QTRY_VERIFY(wallets->walletDirLoaded());
        manager->closeWallet("broken");
        QTRY_VERIFY(wallet.isNull());
        QTRY_COMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
        QVERIFY(openSelector());

        // Keep SQLite's format signature so directory discovery still lists it,
        // while opening the truncated database produces a real load error.
        QVERIFY(database.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(database.write(header), header.size());
        database.close();
        QVERIFY(qmltest::Click(m_app, "walletSelectItem_broken"));
        auto* error_popup = qmltest::WaitForVisible(m_app, "walletLoadErrorPopup");
        QVERIFY(error_popup);
        auto* error_popup_text = qmltest::FindVisible(m_app, "walletLoadErrorPopupText");
        QVERIFY(error_popup_text);
        QVERIFY(!error_popup_text->property("text").toString().isEmpty());
        auto* row = qmltest::FindVisible(m_app, "walletSelectItem_broken");
        QVERIFY(row);
        QTRY_COMPARE(row->property("loadState").toInt(), static_cast<int>(WalletListModel::LoadState::LoadError));
        auto* status = qmltest::WaitForVisible(m_app, "walletSelectStatus_broken");
        QVERIFY(status);
        QTRY_VERIFY(status->property("text").toString().contains("failed", Qt::CaseInsensitive));
        QVERIFY(qmltest::Click(m_app, "walletLoadErrorPopupDismissButton"));
        QTRY_VERIFY(!error_popup->property("visible").toBool());
        QCOMPARE(row->property("loadState").toInt(), static_cast<int>(WalletListModel::LoadState::LoadError));
    }

    void walletTypeSelectorRejectsInvalidBackups()
    {
        QVERIFY(qmltest::Click(m_app, "walletBadge"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationTypePage"));
        QVERIFY(!qmltest::Find(m_app, "walletTypeMultiKey"));
        QVERIFY(!qmltest::Find(m_app, "walletTypeCustom"));
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile invalid{directory.filePath("invalid.bak")};
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        QVERIFY(invalid.write("not a wallet backup") > 0);
        invalid.close();
        auto* wizard = qmltest::FindVisible(m_app, "createWalletWizard");
        QVERIFY(wizard);
        QVERIFY(QMetaObject::invokeMethod(wizard, "importFile", Q_ARG(QVariant, invalid.fileName())));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletImportErrorPage"));
        QVERIFY(!manager->walletImportErrorHelpText().isEmpty());
        QVERIFY(manager->walletLoadError().isEmpty());
        auto* error_title = qmltest::FindVisible(m_app, "importWalletErrorTitle");
        QVERIFY(error_title);
        QCOMPARE(error_title->property("text").toString(), QStringLiteral("This wallet type is not supported"));
        auto* error_help = qmltest::FindVisible(m_app, "importWalletErrorHelpText");
        QVERIFY(error_help);
        QVERIFY(error_help->property("text").toString().contains("Data is not in recognized format."));
        QVERIFY(!QFileInfo::exists(QString::fromStdString(m_app.node().walletLoader().getWalletDir()) + "/invalid"));
        QCOMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
    }

    void backupRestoresAddressesAndRejectsInvalidFiles()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "original");
        QVERIFY(wallet);
        const auto address = qmltest::NewAddress(m_app, wallet->name());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto backup = directory.filePath(QString::fromUtf8("wallet backup ü.dat"));
        QVERIFY(qmltest::BackupWallet(*wallet, backup));
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        manager->closeWallet("original");
        QTRY_VERIFY(!manager->isWalletLoaded());
        QSignalSpy imported{manager, &WalletManager::walletImportSucceeded};
        manager->importWallet(backup);
        QTRY_COMPARE_WITH_TIMEOUT(imported.count(), 1, 30'000);
        QVERIFY(manager->isWalletLoaded());
        UniValue params{UniValue::VARR};
        params.push_back(address.toStdString());
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", params, manager->selectedWallet()->name()).find_value("ismine").get_bool());
        manager->importWallet(directory.filePath("missing.dat"));
        QTRY_VERIFY(!manager->walletImportErrorHelpText().isEmpty());
        QVERIFY(manager->walletLoadError().isEmpty());
        QCOMPARE(imported.count(), 1);
        QVERIFY(manager->isWalletLoaded());
    }

    void encryptedBackupRestoresLockedAndRetainsItsSigningKeys()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "encrypted_source");
        QVERIFY(wallet);
        const auto address = qmltest::NewAddress(m_app, wallet->name(), "legacy");
        QVERIFY(qmltest::EncryptWallet(*wallet, "backup password"));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto backup = directory.filePath("encrypted_restore.bak");
        QVERIFY(qmltest::BackupWallet(*wallet, backup));
        auto* manager = qmltest::Model<WalletManager>(m_app, "walletManager");
        QVERIFY(manager);
        manager->closeWallet(wallet->name());
        QTRY_VERIFY(!manager->isWalletLoaded());
        QTRY_COMPARE(qmltest::Rpc(m_app, "listwallets").size(), 0U);
        manager->importWallet(backup);
        auto* restored = qmltest::WaitForWallet(m_app, "encrypted_restore");
        QVERIFY(restored);
        QVERIFY(restored->isEncrypted());
        QVERIFY(restored->isLocked());
        auto* signer = restored->signVerifyMessageModel();
        QSignalSpy signed_spy{signer, &SignVerifyMessageModel::signingFinished};
        QVERIFY(signer->signMessageWithPassphrase(address, "restored wallet", "backup password"));
        QTRY_COMPARE_WITH_TIMEOUT(signed_spy.count(), 1, 30'000);
        QVERIFY(signed_spy.at(0).at(0).toBool());
        QVERIFY(signer->verifyMessage(address, "restored wallet", signer->signature()));
        QVERIFY(restored->isLocked());
    }

    void unencryptedWalletCreationRequiresWarningConfirmation()
    {
        QVERIFY(qmltest::Click(m_app, "walletBadge"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationTypePage"));
        QVERIFY(qmltest::Click(m_app, "walletTypeRegular"));
        QVERIFY(qmltest::WaitForVisible(m_app, "createWalletFormPage"));
        QVERIFY(qmltest::SetText(m_app, "createWalletNameInput", "unencrypted"));
        QVERIFY(qmltest::Click(m_app, "createWalletEncryptCheckBox"));
        QVERIFY(qmltest::Click(m_app, "createWalletUnencryptedConfirmToggle"));
        QVERIFY(qmltest::Click(m_app, "createWalletFormCreateButton"));
        auto* warning = qmltest::WaitForVisible(m_app, "createWalletUnencryptedWarning");
        QVERIFY(warning);
        QTRY_VERIFY(warning->property("opened").toBool());
        QVERIFY(qmltest::Click(m_app, "createWalletWarningConfirmButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletCreationReadyPage"));
        QVERIFY(qmltest::Click(m_app, "createWalletReadyDoneButton"));
        auto* wallet = qmltest::WaitForWallet(m_app, "unencrypted");
        QVERIFY(wallet);
        QVERIFY(!wallet->isEncrypted());
        QVERIFY(!wallet->isLocked());
        const auto info = qmltest::Rpc(m_app, "getwalletinfo", {}, wallet->name());
        QVERIFY(info.find_value("private_keys_enabled").get_bool());
        QVERIFY(info.find_value("unlocked_until").isNull());
    }

    void descriptorExportImportsIntoWatchOnlyWallet()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "descriptors_source");
        QVERIFY(wallet && wallet->descriptors());
        QTRY_VERIFY_WITH_TIMEOUT(wallet->descriptors()->canShow(), 10'000);

        QVERIFY(qmltest::Click(m_app, "desktopWalletSettingsTabButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletDescriptorsRow"));
        QVERIFY(qmltest::Click(m_app, "walletDescriptorsRow"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletDescriptorsPage"));
        QVERIFY(qmltest::Click(m_app, "descriptorsType_bech32"));
        auto* detail = qmltest::WaitForVisible(m_app, "walletDescriptorDetailPage");
        QVERIFY(detail);
        QTRY_COMPARE(detail->property("addressType").toString(), QStringLiteral("bech32"));
        const QString descriptor = detail->property("payload").toString();
        QVERIFY(descriptor.startsWith(QStringLiteral("wpkh(")));
        QVERIFY(descriptor.contains(QStringLiteral("/<0;1>/*")));

        QVERIFY(qmltest::Click(m_app, "descriptorsFormatPickerOption_1"));
        QTRY_COMPARE(detail->property("extendedKeyFormat").toBool(), true);
        QVERIFY(detail->property("payload").toString().startsWith(QStringLiteral("vpub")));

        QVERIFY(qmltest::Click(m_app, "walletDescriptorDetailBackButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletDescriptorsPage"));
        QVERIFY(qmltest::Click(m_app, "walletDescriptorsBackButton"));
        QVERIFY(qmltest::WaitForVisible(m_app, "walletDescriptorsRow"));

        UniValue create_params{UniValue::VARR};
        create_params.push_back("descriptors_watch_only");
        create_params.push_back(true);  // disable_private_keys
        create_params.push_back(true);  // blank
        create_params.push_back("");    // passphrase
        create_params.push_back(false); // avoid_reuse
        create_params.push_back(true);  // descriptors
        create_params.push_back(false); // load_on_startup
        qmltest::Rpc(m_app, "createwallet", create_params);

        UniValue req{UniValue::VOBJ};
        req.pushKV("desc", descriptor.toStdString());
        req.pushKV("timestamp", "now");
        req.pushKV("active", true);
        UniValue reqs{UniValue::VARR};
        reqs.push_back(std::move(req));
        UniValue import_params{UniValue::VARR};
        import_params.push_back(std::move(reqs));
        const auto imported = qmltest::Rpc(m_app, "importdescriptors", import_params, "descriptors_watch_only");
        QVERIFY(imported.isArray() && !imported.empty());
        for (const UniValue& item : imported.getValues()) {
            QVERIFY(item.find_value("success").get_bool());
        }

        UniValue addr_params{UniValue::VARR};
        addr_params.push_back("");
        addr_params.push_back("bech32");
        QCOMPARE(qmltest::Rpc(m_app, "getnewaddress", addr_params, "descriptors_source").get_str(),
                 qmltest::Rpc(m_app, "getnewaddress", addr_params, "descriptors_watch_only").get_str());
        UniValue change_params{UniValue::VARR};
        change_params.push_back("bech32");
        QCOMPARE(qmltest::Rpc(m_app, "getrawchangeaddress", change_params, "descriptors_source").get_str(),
                 qmltest::Rpc(m_app, "getrawchangeaddress", change_params, "descriptors_watch_only").get_str());
    }

    void watchOnlyCopyExportsAndRestoresOnCore()
    {
        auto* wallet = qmltest::CreateWallet(m_app, "watch_only_export_source");
        QVERIFY(wallet && wallet->backup() && wallet->descriptors());
        const QString old_address = qmltest::NewAddress(m_app, wallet->name(), "bech32");
        UniValue mine_params{UniValue::VARR};
        mine_params.push_back(1);
        mine_params.push_back(old_address.toStdString());
        qmltest::Rpc(m_app, "generatetoaddress", mine_params);
        // Encrypting replaces active descriptors with a new seed, leaving the funded descriptor inactive.
        QVERIFY(qmltest::EncryptWallet(*wallet, "watch-export-pass"));

        QTRY_VERIFY_WITH_TIMEOUT(!wallet->descriptors()->inactiveExports()->isEmpty(), 10'000);
        wallet->descriptors()->ensureImportData();
        QTRY_VERIFY_WITH_TIMEOUT(!wallet->descriptors()->importJson().isEmpty(), 10'000);
        const QString import_json = wallet->descriptors()->importJson();

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString export_path = directory.filePath(QStringLiteral("watch_only_copy.dat"));
        QSignalSpy saved{wallet->backup(), &WalletBackupModel::saveFinished};
        QVERIFY(wallet->backup()->exportWatchOnlyWallet(export_path));
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 30'000);
        QVERIFY2(saved.at(0).at(0).toBool(), qPrintable(saved.at(0).at(3).toString()));
        QVERIFY(saved.at(0).at(1).toBool());
        QVERIFY(QFileInfo::exists(export_path));

        UniValue restore_params{UniValue::VARR};
        restore_params.push_back("watch_only_restored");
        restore_params.push_back(export_path.toStdString());
        qmltest::Rpc(m_app, "restorewallet", restore_params);

        const auto info = qmltest::Rpc(m_app, "getwalletinfo", {}, "watch_only_restored");
        QCOMPARE(info.find_value("private_keys_enabled").get_bool(), false);
        UniValue addr_check{UniValue::VARR};
        addr_check.push_back(old_address.toStdString());
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", addr_check, "watch_only_restored").find_value("ismine").get_bool());
        const auto orig_balances = qmltest::Rpc(m_app, "getbalances", {}, "watch_only_export_source").find_value("mine").write();
        const auto watch_balances = qmltest::Rpc(m_app, "getbalances", {}, "watch_only_restored").find_value("mine").write();
        QCOMPARE(orig_balances, watch_balances);

        UniValue create_imported{UniValue::VARR};
        create_imported.push_back("watch_only_imported");
        create_imported.push_back(true);
        create_imported.push_back(true);
        qmltest::Rpc(m_app, "createwallet", create_imported);
        UniValue parsed_import;
        QVERIFY(parsed_import.read(import_json.toStdString()));
        UniValue import_params{UniValue::VARR};
        import_params.push_back(std::move(parsed_import));
        const auto import_results = qmltest::Rpc(m_app, "importdescriptors", import_params, "watch_only_imported");
        QVERIFY(import_results.isArray() && !import_results.empty());
        for (const UniValue& item : import_results.getValues()) {
            QVERIFY(item.find_value("success").get_bool());
        }
        QVERIFY(qmltest::Rpc(m_app, "getaddressinfo", addr_check, "watch_only_imported").find_value("ismine").get_bool());
        const auto imported_balances = qmltest::Rpc(m_app, "getbalances", {}, "watch_only_imported").find_value("mine").write();
        QCOMPARE(orig_balances, imported_balances);
    }
};

std::unique_ptr<QObject> CreateWalletTests(BitcoinQmlApplication& app, WalletMode)
{
    return std::make_unique<WalletIntegrationTests>(app);
}

#include <test_wallet.moc>
