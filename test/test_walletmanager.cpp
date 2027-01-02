// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <QtTest/QtTest>

#include <chainparams.h>
#include <common/args.h>
#include <common/settings.h>
#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <interfaces/wallet.h>
#include <node/context.h>
#include <outputtype.h>
#include <qml/walletmanager.h>
#include <scheduler.h>
#include <test/mocks/fakeurlopener.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mocknode.h>
#include <test/mocks/testsession.h>
#include <util/chaintype.h>
#include <util/fs.h>
#include <util/translation.h>
#include <wallet/context.h>
#include <wallet/db.h>
#include <wallet/imports.h>
#include <wallet/types.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>

#include <QAbstractItemModelTester>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#ifndef BITCOINQML_NO_TEST_MAIN
const TranslateFn G_TRANSLATION_FUN{nullptr};
#endif

namespace {

struct ManagerSessionBase {
    TestNodeSession test_session;
    FakeUrlOpener url_opener;
    explicit ManagerSessionBase(interfaces::Node& node) : test_session(node) {}
};

class DrainingWalletManager : private ManagerSessionBase, public WalletManager
{
public:
    explicit DrainingWalletManager(interfaces::Node& node, WalletManager::ResumeImportFn resume_import = {})
        : ManagerSessionBase(node)
        , WalletManager(test_session.session, test_session.preferences, url_opener, nullptr, std::move(resume_import))
    {
        connect(this, &WalletManager::walletsDrained, this, [this] { m_drained = true; });
    }
    ~DrainingWalletManager()
    {
        disconnect(this, nullptr, nullptr, nullptr);
        QSignalSpy drained{this, &WalletManager::walletsDrained};
        beginShutdown();
        if (!m_drained && drained.empty()) QVERIFY(drained.wait(10000));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    TestNodeSession& testSession() { return test_session; }
    FakeUrlOpener& urlOpener() { return url_opener; }
    void initialize()
    {
        WalletManager::initialize();
        QTRY_VERIFY_WITH_TIMEOUT(initialized(), 5000);
    }
private:
    bool m_drained{false};
};

constexpr auto NOT_INITIALIZED_ERROR{"Wallets are still loading. Try again in a moment."};

std::unique_ptr<interfaces::Handler> MakeNoopHandler()
{
    return interfaces::MakeCleanupHandler([] {});
}

class FakeWalletLoader : public interfaces::WalletLoader
{
public:
    std::atomic<int> create_wallet_calls{0};
    std::atomic<int> migrate_wallet_calls{0};
    std::atomic<int> is_encrypted_calls{0};
    std::atomic<int> handle_load_wallet_calls{0};
    std::atomic<int> get_wallets_calls{0};
    std::atomic<int> list_wallet_dir_calls{0};
    std::atomic<int> load_wallet_calls{0};
    std::string wallet_dir;

    std::function<util::Result<std::unique_ptr<interfaces::Wallet>>(const std::string&, const SecureString&, uint64_t, std::vector<bilingual_str>&)>
        create_wallet_fn = [](const std::string&, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
            return util::Error{Untranslated("Unexpected createWallet call")};
        };
    std::function<util::Result<std::unique_ptr<interfaces::Wallet>>(const std::string&, std::vector<bilingual_str>&)>
        load_wallet_fn = [](const std::string&, std::vector<bilingual_str>&) {
            return util::Error{Untranslated("Unexpected loadWallet call")};
        };
    std::function<util::Result<interfaces::WalletMigrationResult>(const std::string&, const SecureString&, bool)>
        migrate_wallet_fn = [](const std::string&, const SecureString&, bool) {
            return util::Error{Untranslated("Unexpected migrateWallet call")};
        };
    std::function<util::Result<std::unique_ptr<interfaces::Wallet>>()>
        restore_wallet_fn = [] { return util::Error{Untranslated("Unexpected restoreWallet call")}; };
    std::function<util::Result<std::unique_ptr<interfaces::Wallet>>(const fs::path&, const std::string&, std::vector<bilingual_str>&, bool)>
        restore_wallet_with_args_fn;
    std::function<bool(const std::string&)> is_encrypted_fn = [](const std::string&) {
        return false;
    };
    std::function<std::vector<std::unique_ptr<interfaces::Wallet>>()> get_wallets_fn = [] {
        return std::vector<std::unique_ptr<interfaces::Wallet>>{};
    };
    std::vector<std::pair<std::string, std::string>> wallet_dir_entries;
    LoadWalletFn captured_load_wallet_fn;
    wallet::WalletContext* wallet_context{nullptr};

    void registerRpcs() override {}
    bool verify() override { return true; }
    bool load() override { return true; }
    void start(CScheduler&) override {}
    void stop() override {}
    void setMockTime(int64_t) override {}
    void schedulerMockForward(std::chrono::seconds) override {}
    util::Result<std::unique_ptr<interfaces::Wallet>> createWallet(
        const std::string& name,
        const SecureString& passphrase,
        uint64_t wallet_creation_flags,
        std::vector<bilingual_str>& warnings) override
    {
        ++create_wallet_calls;
        return create_wallet_fn(name, passphrase, wallet_creation_flags, warnings);
    }
    util::Result<std::unique_ptr<interfaces::Wallet>> loadWallet(const std::string& name, std::vector<bilingual_str>& warnings) override
    {
        ++load_wallet_calls;
        return load_wallet_fn(name, warnings);
    }
    std::string getWalletDir() override { return wallet_dir; }
    util::Result<std::unique_ptr<interfaces::Wallet>> restoreWallet(const fs::path& backup, const std::string& name, std::vector<bilingual_str>& warnings, bool load_after_restore) override
    {
        if (restore_wallet_with_args_fn) {
            return restore_wallet_with_args_fn(backup, name, warnings, load_after_restore);
        }
        return restore_wallet_fn();
    }
    util::Result<interfaces::WalletMigrationResult> migrateWallet(const std::string& name, const SecureString& passphrase, bool load_wallet) override
    {
        ++migrate_wallet_calls;
        return migrate_wallet_fn(name, passphrase, load_wallet);
    }
    bool isEncrypted(const std::string& name) override
    {
        ++is_encrypted_calls;
        return is_encrypted_fn(name);
    }
    std::vector<std::pair<std::string, std::string>> listWalletDir() override
    {
        ++list_wallet_dir_calls;
        return wallet_dir_entries;
    }
    std::vector<std::unique_ptr<interfaces::Wallet>> getWallets() override
    {
        ++get_wallets_calls;
        return get_wallets_fn();
    }
    std::unique_ptr<interfaces::Handler> handleLoadWallet(LoadWalletFn fn) override
    {
        ++handle_load_wallet_calls;
        captured_load_wallet_fn = std::move(fn);
        return MakeNoopHandler();
    }
    wallet::WalletContext* context() override { return wallet_context; }
};

class FakeWallet : public interfaces::Wallet
{
public:
    struct State {
        std::atomic<int> remove_calls{0};
        std::atomic<CAmount> balance{0};
        std::mutex mutex;
        interfaces::Wallet::UnloadFn unload_fn;
        void setUnload(interfaces::Wallet::UnloadFn fn) { std::lock_guard lock(mutex); unload_fn = std::move(fn); }
        bool hasUnload() { std::lock_guard lock(mutex); return bool(unload_fn); }
        void notifyUnload() { interfaces::Wallet::UnloadFn fn; { std::lock_guard lock(mutex); fn = unload_fn; } if (fn) fn(); }
        std::atomic<bool> import_succeeds{false};
        std::vector<wallet::ImportDescriptorRequest> imported;
        std::function<void()> on_import;
        std::atomic<int> abort_calls{0};
    };

    explicit FakeWallet(std::string wallet_name, State* state)
        : m_wallet_name(std::move(wallet_name)), m_state(state) {}

    bool private_keys_disabled{false};
    bool external_signer{false};

    bool encryptWallet(const SecureString&) override { return true; }
    bool isCrypted() override { return false; }
    bool lock() override { return true; }
    util::Expected<void, wallet::WalletError> unlock(const SecureString&) override { return {}; }
    bool isLocked() override { return false; }
    util::Expected<void, wallet::WalletError> changeWalletPassphrase(const SecureString&, const SecureString&) override { return {}; }
    void abortRescan() override
    {
        if (m_state) ++m_state->abort_calls;
    }
    bool backupWallet(const std::string&) override { return true; }
    std::string getWalletName() override { return m_wallet_name; }
    util::Result<CTxDestination> getNewDestination(const OutputType, const std::string&) override
    {
        return CTxDestination{CNoDestination{}};
    }
    bool getPubKey(const CScript&, const CKeyID&, CPubKey&) override { return false; }
    util::Expected<CExtPubKey, wallet::WalletError> addHDKey(const std::optional<CExtKey>& key) override { return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::GenericError, Untranslated("not implemented")}}; }
    SigningResult signMessage(const std::string&, const PKHash&, std::string&) override
    {
        return SigningResult::PRIVATE_KEY_NOT_AVAILABLE;
    }
    bool isSpendable(const CTxDestination&) override { return false; }
    bool setAddressBook(const CTxDestination&, const std::string&, const std::optional<wallet::AddressPurpose>&) override { return true; }
    bool delAddressBook(const CTxDestination&) override { return true; }
    bool getAddress(const CTxDestination&, std::string*, wallet::AddressPurpose*) override { return false; }
    std::vector<interfaces::WalletAddress> getAddresses() override { return {}; }
    std::vector<std::string> getAddressReceiveRequests() override { return {}; }
    bool setAddressReceiveRequest(const CTxDestination&, const std::string&, const std::string&) override { return true; }
    util::Result<void> displayAddress(const CTxDestination&) override { return {}; }
    bool lockCoin(const COutPoint&, const bool) override { return true; }
    bool unlockCoin(const COutPoint&) override { return true; }
    bool isLockedCoin(const COutPoint&) override { return false; }
    void listLockedCoins(std::vector<COutPoint>& outputs) override { outputs.clear(); }
    util::Result<wallet::CreatedTransactionResult> createTransaction(const std::vector<wallet::CRecipient>&,
                                                    const wallet::CCoinControl&,
                                                    bool,
                                                    std::optional<unsigned int>) override
    {
        return util::Error{Untranslated("Unexpected createTransaction call")};
    }
    void commitTransaction(CTransactionRef, const std::vector<std::string>&) override {}
    bool transactionCanBeAbandoned(const Txid&) override { return false; }
    bool abandonTransaction(const Txid&) override { return false; }
    bool transactionCanBeBroadcast(const Txid&) override { return false; }
    util::Expected<void, wallet::WalletError> rebroadcastTransaction(const Txid&) override { return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::GenericError, Untranslated("not implemented")}}; }
    bool transactionCanBeBumped(const Txid&) override { return false; }
    bool createBumpTransaction(const Txid&, const wallet::CCoinControl&, std::vector<bilingual_str>&, CAmount&, CAmount&, CMutableTransaction&) override
    {
        return false;
    }
    bool signBumpTransaction(CMutableTransaction&) override { return false; }
    bool commitBumpTransaction(const Txid&, CMutableTransaction&&, std::vector<bilingual_str>&, Txid&) override { return false; }
    CTransactionRef getTx(const Txid&) override { return {}; }
    interfaces::WalletTx getWalletTx(const Txid&) override { return {}; }
    std::set<interfaces::WalletTx> getWalletTxs() override { return {}; }
    bool tryGetTxStatus(const Txid&, interfaces::WalletTxStatus&, int&, int64_t&) override { return false; }
    interfaces::WalletTx getWalletTxDetails(const Txid&, interfaces::WalletTxStatus&, std::vector<std::string>&, std::vector<std::string>&, bool&, int&) override { return {}; }
    std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&) override
    {
        return std::nullopt;
    }
    std::vector<wallet::ImportResult> importDescriptors(std::vector<wallet::ImportDescriptorRequest>& requests) override
    {
        if (!m_state || !m_state->import_succeeds) {
            return {wallet::ImportResult{wallet::WalletErrorCode::GenericError, "not implemented", /*warnings=*/{}, /*general_error=*/true}};
        }
        if (m_state->on_import) m_state->on_import();
        std::lock_guard lock(m_state->mutex);
        m_state->imported = requests;
        return std::vector<wallet::ImportResult>(requests.size());
    }
    interfaces::WalletBalances getBalances() override { return {}; }
    bool tryGetBalances(interfaces::WalletBalances&, uint256&) override { return false; }
    CAmount getBalance() override { return m_state ? m_state->balance.load() : 0; }
    CAmount getAvailableBalance(const wallet::CCoinControl&) override { return 0; }
    bool txinIsMine(const CTxIn&) override { return false; }
    bool txoutIsMine(const CTxOut&) override { return false; }
    CAmount getDebit(const CTxIn&) override { return 0; }
    CAmount getCredit(const CTxOut&) override { return 0; }
    CoinsList listCoins() override { return {}; }
    std::vector<interfaces::WalletTxOut> getCoins(const std::vector<COutPoint>&) override { return {}; }
    CAmount getRequiredFee(unsigned int) override { return 0; }
    CAmount getMinimumFee(unsigned int, const wallet::CCoinControl&, std::optional<int>*, FeeReason*) override { return 0; }
    unsigned int getConfirmTarget() override { return 6; }
    bool hdEnabled() override { return true; }
    bool canGetAddresses() override { return true; }
    bool privateKeysDisabled() override { return private_keys_disabled; }
    bool taprootEnabled() override { return true; }
    bool hasExternalSigner() override { return external_signer; }
    OutputType getDefaultAddressType() override { return OutputType::BECH32; }
    CAmount getMaxTxFee() override { return COIN; }
    void remove() override
    {
        if (m_state) {
            ++m_state->remove_calls;
        }
    }
    std::unique_ptr<interfaces::Handler> handleUnload(UnloadFn fn) override
    {
        if (m_state) {
            m_state->setUnload(std::move(fn));
            return interfaces::MakeCleanupHandler([state = m_state] {
                state->setUnload({});
            });
        }
        return MakeNoopHandler();
    }
    std::unique_ptr<interfaces::Handler> handleShowProgress(ShowProgressFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleStatusChanged(StatusChangedFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleAddressBookChanged(AddressBookChangedFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleCanGetAddressesChanged(CanGetAddressesChangedFn) override { return MakeNoopHandler(); }
    util::Result<std::string> exportWatchOnlyWallet(const fs::path&) override { return util::Error{Untranslated("not implemented")}; }

private:
    std::string m_wallet_name;
    State* m_state;
};

// Backed by a wallet with a database on disk, loaded in a wallet context.
class ContextWallet : public FakeWallet
{
public:
    ContextWallet(wallet::WalletContext& context, std::shared_ptr<wallet::CWallet> wallet, State* state)
        : FakeWallet(wallet->GetName(), state), m_context(context), m_wallet(std::move(wallet)) {}
    // RemoveWallet without a chain.
    void remove() override
    {
        FakeWallet::remove();
        LOCK(m_context.wallets_mutex);
        std::erase(m_context.wallets, m_wallet);
    }

private:
    wallet::WalletContext& m_context;
    std::shared_ptr<wallet::CWallet> m_wallet;
};

void ConfigureExpectedManagerInitialization(MockNode& node, FakeWalletLoader& loader)
{
    node.wallet_loader_fn = [&loader]() -> interfaces::WalletLoader& { return loader; };
    node.get_persistent_setting_fn = [](const std::string&) { return common::SettingsValue{}; };
    node.shutdown_requested_fn = [] { return false; };
    node.ExpectAtLeast(node.calls.walletLoader, 2);
    node.ExpectAtLeast(node.calls.getPersistentSetting, 0);
    node.get_dust_relay_fee_fn = [] { return CFeeRate{3000}; };
    // Loading wallets runs no signer command; that waits for a check.
    node.ExpectExactly(node.calls.listExternalSigners, 0);
}

// Where the controller keeps an interrupted import, by the wallet's canonical path.
QString PendingImportKey(const QString& wallet_name, const std::string& wallet_dir = {})
{
    std::error_code error;
    const fs::path path{fs::weakly_canonical(fs::PathFromString(wallet_dir) / fs::PathFromString(wallet_name.toStdString()), error)};
    return QStringLiteral("pendingViewOnlyImports/%1").arg(QString::fromLatin1(QByteArray::fromStdString(fs::PathToString(path)).toHex()));
}

QVariant PendingImportTime(const QString& wallet_name, const std::string& wallet_dir = {})
{
    return QSettings{}.value(PendingImportKey(wallet_name, wallet_dir) + "/start");
}

bool PendingImportInstalled(const QString& wallet_name)
{
    return QSettings{}.value(PendingImportKey(wallet_name) + "/installed").toBool();
}

auto SeedPendingImport(const QString& wallet_name, int64_t start, bool installed = true, const std::string& wallet_dir = {})
{
    QSettings settings;
    settings.setValue(PendingImportKey(wallet_name, wallet_dir) + "/start", qlonglong(start));
    settings.setValue(PendingImportKey(wallet_name, wallet_dir) + "/installed", installed);
    settings.sync();
    return qScopeGuard([key = PendingImportKey(wallet_name, wallet_dir)] {
        QSettings cleanup_settings;
        cleanup_settings.remove(key);
        cleanup_settings.sync();
    });
}

[[nodiscard]] bool DrainPreferences(DrainingWalletManager& controller)
{
    auto done = std::make_shared<std::atomic_bool>(false);
    if (!controller.testSession().preferences.post([done](QSettings&) {
        done->store(true, std::memory_order_release);
    })) {
        return false;
    }
    const bool ok = QTest::qWaitFor([done] { return done->load(std::memory_order_acquire); }, 5000);
    QCoreApplication::processEvents();
    return ok;
}

std::vector<std::unique_ptr<interfaces::Wallet>> OneWallet(const std::string& name, FakeWallet::State& state)
{
    std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
    wallets.emplace_back(std::make_unique<FakeWallet>(name, &state));
    return wallets;
}

QString HistoryRecovery(WalletManager& controller)
{
    const QList<QObject*> wallets{controller.openWallets()};
    return wallets.isEmpty() ? QString{} : wallets.front()->property("historyRecovery").toString();
}

const QString VALID_XPUB{
    "xpub661MyMwAqRbcFtXgS5sYJABqqG9YLmC4Q1Rdap9gSE8NqtwybGhePY2gZ29ESFjqJoCu1Rupje8YtGqsefD265TMg7usUDFdp6W1EGMcet8"};
} // namespace

class WalletManagerTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void shutdownDrainsWalletQueueAndPlaceholder();
    void shutdownDrainsPendingWalletPreferences();
    void walletPreferencesShutdownConcurrentWithInitialLoad();
    void rescanControlCancelAndDelayedAbortDetach();
    void shutdownRetiresQueuedLoadNotificationOffGui();
    void shutdownReleasesNotificationsBeforeMigrationRollback();
    void shutdownWaitsForNotificationRetirement();
    void walletCommandCompletionDuringShutdown_data();
    void walletCommandCompletionDuringShutdown();
    void describeViewOnlyImportReportsInput();
    void createWatchOnlyInvalidXpubSetsError();
    void createWatchOnlyNeedsBirthTimeForUndatedInput();
    void createWatchOnlyImportsFromBirthTime();
    void createWatchOnlyCleansUpWhenDescriptorImportFails();
    void createWatchOnlyKeepsWalletWhenShutdownInterruptsImport();
    void createWatchOnlyDeletesTheFilesOfAFailedImport();
    void createWatchOnlyStopsWhenItCantSaveTheMarker();
    void createWatchOnlyCleansUpWhenImportThrows();
    void createWatchOnlyReportsFilesItCouldntDelete();
    void createdWalletDropsAStaleImportMarker();
    void restoredWalletDropsAStaleImportMarker();
    void reopenedWalletRecoversWhileItsCancelledJobWaits();
    void interruptedImportResumesWhenTheWalletLoads();
    void cancelledImportDiscardsItsWallet();
    void cancelAfterTheLastCheckStillDiscards();
    void interruptedImportStaysPendingWhenItsWalletCloses();
    void interruptedImportContinuesFromWhereItStopped();
    void interruptedImportFailureCanBeRetried();
    void interruptedInstallIsReportedNotRescanned();
    void interruptedImportBelongsToItsWalletDirectory();
    void externalSignerCreationNeedsBuildSupport();
    void externalSignerCreationNeedsACheckedDevice();
    void initializedManagerSignalsMigrationForLegacyWallet();
    void createWalletBeforeInitializationReturnsFalseAndSetsError();
    void importWalletBeforeInitializationSetsLoadError();
    void importWalletLeavesLoadedWalletsSelectable();
    void importWalletWithoutSelectedWalletSelectsIt();
    void importWalletStaysInProgressUntilRestoreReturns();
    void closeImportingWalletIsRefused();
    void migrateWalletDuringImportIsRefused();
    void importWalletFailureEmitsImportFailed();
    void importWalletFailureDuringShutdownIsNotReported();
    void unrelatedLoadErrorDuringImportKeepsImportRunning();
    void migrateWalletBeforeInitializationSetsMigrationError();
    void selectWalletBeforeInitializationSetsLoadError();
    void initializedManagerPropagatesCreateErrors();
    void initializedManagerForwardsMigrationPassphrase();
    void initializedManagerForwardsUtf8CreatePassphrase();
    void initializedManagerEmitsWalletCreateSucceeded();
    void initializedManagerDoesNotCompleteCreateForUnrelatedLoadNotification();
    void initializedManagerDoesNotCompleteLoadForUnrelatedLoadNotification();
    void initializedManagerReportsCreateWarnings();
    void initializedManagerIgnoresDuplicateCreateWhileInProgress();
    void watchOnlyCreateBeforeInitializationSetsLoadError();
    void watchOnlyCreateWhileWalletLoadInProgressIsIgnored();
    void watchOnlyCreateFailureAfterCreateDoesNotPublishWallet();
    void initializedManagerRequestsPassphraseBeforeEncryptedMigration();
    void initializedManagerMigratesUnencryptedWalletWithoutPassphrase();
    void initializedManagerClosesSelectedWalletAndSelectsRemainingLoadedWallet();
    void initializedManagerClosesNonSelectedWalletWithoutChangingSelection();
    void reopeningRetiringWalletReportsLoadErrorAndSucceedsAfterDrain();
    void initializedManagerEmitsWalletLoadStateChanged();
    void initializedManagerHandlesExternalWalletUnload();
    void initializedManagerUnloadWalletsClearsSelectionAndOpenWallets();
    void initializedManagerEmitsLoadingThenLoadErrorOnFailedLoad();
    void publishOpenWalletsInfoEmitsWalletInfoChangedForEachOpenWallet();
    void walletNameAvailabilityErrorRejectsEmptyAndWhitespace();
    void walletNameAvailabilityErrorRejectsExistingNameWithSurroundingWhitespace();
    void walletNameAvailabilityErrorReturnsEmptyForAvailableName();
    void openWalletLocationOpensWalletDirectory();
    void openWalletLocationReportsOpenFailure();
    void openWalletLocationReportsMissingWalletPath();
    void openWalletLocationReportsMissingWallet();
    void openWalletsModelTracksOpenUnloadAndCloseIncrementally();
    void backupFileGuardProtectsWalletsFolderAndLoadedWallets();
    void backupFileGuardProtectsWalletFolderEndingInASpace();
    void loadWalletCallbackDefersHeavyPreparationOffCoreCallback();
    void shutdownWaitsForDelayedInitializationGuiCallbackAndCleansUp();
    void acceptedLoadCompletingAfterClosureRetiresWithoutPublishing();
    void earlyUnloadBeforeAdoptionRetiresWalletWithoutPublishing();
    void migrationRollbackWithoutShutdownUnblocksViaEarlyUnload();
    void duplicateWalletLoadRetiresDuplicateOffGuiAndDrains();
    void lateNotificationAfterFailedWatchOnlyCreateNeverPublishes();
    void watchOnlyCreateCompletingDuringShutdownRetiresSessionBeforeDrain();
    void createWhileBusyEmitsRepeatableFailureSignals();
    void clearStatusDoesNotResetActiveInProgressFlags();
    void migrationFailureSetsTypedPassphraseFlag();
    void legacyImportFailureEnablesRestoreAndMigrate();
    void restoreAndMigrateEncryptedBackupRequestsPassphraseAndCleansUpOnFailure();
    void restoreAndMigrateCleansUpPartialRestoreWithoutTouchingExistingWallet();
    void walletImportCanMigrateIgnoresMigrationSubstringInPath();
};

void WalletManagerTests::initTestCase()
{
    SelectParams(ChainType::MAIN);
}

void WalletManagerTests::shutdownDrainsWalletQueueAndPlaceholder()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.push_back(std::make_unique<FakeWallet>("alpha_wallet", &state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);
    DrainingWalletManager manager(node);
    manager.initialize();
    QSemaphore entered, release;
    const auto session = manager.selectedWallet()->walletSession();
    QVERIFY(session != nullptr);
    const auto gui_thread = QThread::currentThread();
    std::atomic_bool off_gui{false};
    QVERIFY(session->post([&](interfaces::Wallet&) {
        off_gui = QThread::currentThread() != gui_thread;
        entered.release();
        release.acquire();
    }));
    struct Release { QSemaphore& semaphore; ~Release() { semaphore.release(); } } release_on_exit{release};
    QTRY_VERIFY(entered.available() > 0);
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    bool heartbeat{false};
    QTimer::singleShot(0, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(off_gui.load());
    QVERIFY(drained.empty());
    release.release();
    QTRY_COMPARE(drained.size(), 1);
    QVERIFY(session->isClosing());
}

void WalletManagerTests::shutdownDrainsPendingWalletPreferences()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.push_back(std::make_unique<FakeWallet>("alpha_wallet", &state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);
    ManualExecutor manager_executor;
    ManualExecutor preferences_executor;
    NodeSession node_session{manager_executor, node};
    PreferencesStore preferences{preferences_executor};
    FakeUrlOpener url_opener;
    WalletManager manager{node_session, preferences, url_opener};
    manager.initialize();
    manager_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(manager.initialized());

    bool preference_work_ran{false};
    QVERIFY(preferences.strand().post([&preference_work_ran] { preference_work_ran = true; }));

    const auto session = manager.selectedWallet()->walletSession();
    QVERIFY(session != nullptr);
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    manager_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(session->isClosing());
    QVERIFY(!preference_work_ran);
    QVERIFY(drained.empty());
    QVERIFY(!manager.setWalletDisplayName(QStringLiteral("alpha_wallet"), QStringLiteral("Renamed")));

    preferences_executor.drain();
    QCoreApplication::processEvents();
    preferences_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(preference_work_ran);
    QCOMPARE(drained.size(), 1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void WalletManagerTests::shutdownRetiresQueuedLoadNotificationOffGui()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    DrainingWalletManager manager(node);
    manager.initialize();
    struct Probe { std::atomic_bool destroyed{false}, off_gui{false}; };
    const auto probe = std::make_shared<Probe>();
    struct RetiringWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        RetiringWallet(State* state, std::shared_ptr<Probe> result)
            : FakeWallet("late-wallet", state), probe(std::move(result)), gui(QThread::currentThread()) {}
        ~RetiringWallet() override { probe->off_gui = QThread::currentThread() != gui; probe->destroyed = true; }
    };
    QVERIFY(loader.captured_load_wallet_fn);
    loader.captured_load_wallet_fn(std::make_unique<RetiringWallet>(&state, probe));
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    QTRY_COMPARE(drained.size(), 1);
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
    QVERIFY(!manager.isWalletOpen("late-wallet"));
}

void WalletManagerTests::shutdownReleasesNotificationsBeforeMigrationRollback()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    DrainingWalletManager manager(node);
    manager.initialize();
    struct MigrationRollbackProbe {
        QSemaphore notification_queued, rollback_can_finish;
        std::atomic_bool destroyed{false}, off_gui{false}, rollback_finished{false};
    };
    const auto probe = std::make_shared<MigrationRollbackProbe>();
    const auto gui_thread = QThread::currentThread();
    struct RollbackBlockingWallet : FakeWallet {
        std::shared_ptr<MigrationRollbackProbe> probe;
        QThread* gui_thread;
        RollbackBlockingWallet(State* state, std::shared_ptr<MigrationRollbackProbe> probe, QThread* gui_thread)
            : FakeWallet("legacy_wallet_watchonly", state), probe(std::move(probe)), gui_thread(gui_thread) {}
        ~RollbackBlockingWallet() override {
            probe->off_gui = QThread::currentThread() != gui_thread;
            probe->destroyed = true;
            probe->rollback_can_finish.release();
        }
    };
    loader.migrate_wallet_fn = [&, probe, gui_thread](const std::string&, const SecureString&, bool) -> util::Result<interfaces::WalletMigrationResult> {
        loader.captured_load_wallet_fn(std::make_unique<RollbackBlockingWallet>(&state, probe, gui_thread));
        probe->notification_queued.release();
        probe->rollback_can_finish.acquire();
        probe->rollback_finished = true;
        return util::Error{Untranslated("Later migrated wallet failed to load")};
    };
    const auto release_on_failure = qScopeGuard([probe] { probe->rollback_can_finish.release(); });
    manager.migrateWallet("legacy_wallet", "");
    const bool notification_queued_without_gui_dispatch{probe->notification_queued.tryAcquire(1, 5000)};
    QVERIFY(notification_queued_without_gui_dispatch);
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
    QVERIFY(probe->rollback_finished.load());
    QVERIFY(!manager.isWalletOpen("legacy_wallet_watchonly"));
}

void WalletManagerTests::shutdownWaitsForNotificationRetirement()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    DrainingWalletManager manager(node);
    manager.initialize();
    struct Probe { QSemaphore entered, release; std::atomic_bool destroyed{false}; };
    const auto probe = std::make_shared<Probe>();
    struct NotificationWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        NotificationWallet(State* state, std::shared_ptr<Probe> probe)
            : FakeWallet("late-wallet", state), probe(std::move(probe)) {}
        ~NotificationWallet() override {
            probe->entered.release();
            probe->release.acquire();
            probe->destroyed = true;
        }
    };
    const auto release_on_failure = qScopeGuard([probe] { probe->release.release(); });
    loader.captured_load_wallet_fn(std::make_unique<NotificationWallet>(&state, probe));
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    QTRY_VERIFY(probe->entered.available() > 0);
    bool heartbeat{false};
    QTimer::singleShot(50, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(drained.empty());
    QVERIFY(!probe->destroyed.load());
    probe->release.release();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(probe->destroyed.load());
}

void WalletManagerTests::walletCommandCompletionDuringShutdown_data()
{
    QTest::addColumn<QString>("operation");
    QTest::addColumn<bool>("throws");
    for (const auto* operation : {"create", "load", "import", "migrate"}) {
        for (bool throws : {false, true}) {
            const QByteArray tag = QByteArray{operation} + (throws ? "-exception" : "-success");
            QTest::newRow(tag.constData()) << QString::fromLatin1(operation) << throws;
        }
    }
}

void WalletManagerTests::walletCommandCompletionDuringShutdown()
{
    QFETCH(QString, operation);
    QFETCH(bool, throws);
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    if (operation == "migrate") loader.wallet_dir_entries = {{"late-wallet", "bdb"}};
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile backup(directory.filePath("late-wallet.bak"));
    QVERIFY(backup.open(QIODevice::WriteOnly));
    backup.close();
    struct Probe {
        QSemaphore entered, release;
        std::atomic_bool destroyed{false}, off_gui{false};
    };
    auto probe = std::make_shared<Probe>();
    struct ResultWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        ResultWallet(State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet("late-wallet", state), probe(std::move(probe)), gui(gui) {}
        ~ResultWallet() override {
            probe->off_gui = QThread::currentThread() != gui;
            probe->destroyed = true;
        }
    };
    const auto gui_thread = QThread::currentThread();
    const auto complete = [&]() -> std::unique_ptr<interfaces::Wallet> {
        probe->entered.release();
        probe->release.acquire();
        if (throws) throw std::runtime_error{"wallet command failed"};
        return std::make_unique<ResultWallet>(&state, probe, gui_thread);
    };
    loader.create_wallet_fn = [&](const auto&, const auto&, uint64_t, auto&) { return complete(); };
    loader.load_wallet_fn = [&](const auto&, auto&) { return complete(); };
    loader.restore_wallet_fn = [&] { return complete(); };
    loader.migrate_wallet_fn = [&](const auto&, const auto&, bool) {
        interfaces::WalletMigrationResult result;
        result.wallet = complete();
        return result;
    };
    DrainingWalletManager manager(node);
    manager.initialize();
    const auto release_on_failure = qScopeGuard([probe] { probe->release.release(); });
    QSignalSpy created{&manager, &WalletManager::walletCreateSucceeded};
    QSignalSpy loaded{&manager, &WalletManager::walletLoadSucceeded};
    QSignalSpy imported{&manager, &WalletManager::walletImportSucceeded};
    QSignalSpy migrated{&manager, &WalletManager::walletMigrationSucceeded};
    QSignalSpy migration_failed{&manager, &WalletManager::walletMigrationFailed};
    if (operation == "create") manager.createSingleSigWallet("late-wallet", "");
    else if (operation == "load") manager.setSelectedWallet("late-wallet", "sqlite");
    else if (operation == "import") manager.importWallet(backup.fileName());
    else manager.migrateWallet("late-wallet", "");
    QTRY_VERIFY_WITH_TIMEOUT(probe->entered.available() > 0, 5000);
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    manager.beginShutdown();
    bool heartbeat{false};
    QTimer::singleShot(0, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(drained.empty());
    probe->release.release();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QCOMPARE(probe->destroyed.load(), !throws);
    QCOMPARE(probe->off_gui.load(), !throws);
    QVERIFY(!manager.isWalletOpen("late-wallet"));
    QCOMPARE(created.size() + loaded.size() + imported.size() + migrated.size() + migration_failed.size(), 0);
    QVERIFY(manager.walletCreateError().isEmpty());
    QVERIFY(manager.walletLoadError().isEmpty());
    QVERIFY(manager.walletMigrationError().isEmpty());
}

void WalletManagerTests::describeViewOnlyImportReportsInput()
{
    MockNode node;
    DrainingWalletManager manager(node);

    const QVariantMap key{manager.describeViewOnlyImport("  " + VALID_XPUB + "  ")};
    QCOMPARE(key.value("status").toString(), QString{"valid"});
    QCOMPARE(key.value("kind").toString(), QString{"extendedKey"});
    QVERIFY(key.value("needsBirthDate").toBool());
    QVERIFY(key.value("needsAddressType").toBool());
    QCOMPARE(manager.describeViewOnlyImport("").value("status").toString(), QString{"empty"});
    QCOMPARE(manager.describeViewOnlyImport("not-an-xpub").value("status").toString(), QString{"invalid"});
}

void WalletManagerTests::createWatchOnlyInvalidXpubSetsError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy error_spy(&manager, &WalletManager::walletLoadErrorChanged);
    manager.createWatchOnlyWallet("test_wallet", "garbage", 0);

    QCOMPARE(manager.walletLoadError(), QString{"Enter descriptors, or an extended public key (xpub)."});
    QVERIFY(!manager.isWalletLoaded());
    QCOMPARE(error_spy.count(), 1);
}

void WalletManagerTests::createWatchOnlyNeedsBirthTimeForUndatedInput()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();

    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB);
    QCOMPARE(controller.walletLoadError(), QString{"Choose the address type of this key."});

    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, -1, "bech32");
    QCOMPARE(controller.walletLoadError(), QString{"Choose when this wallet was created."});
    QCOMPARE(loader.create_wallet_calls, 0);
    QVERIFY(!controller.walletLoadInProgress());
}

void WalletManagerTests::createWatchOnlyImportsFromBirthTime()
{
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();

    uint64_t create_flags{0};
    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t flags,
                                  std::vector<bilingual_str>&) {
        create_flags = flags;
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QVariant pending_during_import;
    bool installed_during_import{true};
    wallet_state.on_import = [&] {
        pending_during_import = PendingImportTime("watch_wallet");
        installed_during_import = PendingImportInstalled("watch_wallet");
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 1'700'000'000, "bech32");

    QTRY_COMPARE_WITH_TIMEOUT(create_spy.count(), 1, 5000);
    QCOMPARE(pending_during_import.toLongLong(), 1'700'000'000);
    // No rescan has started.
    QVERIFY(!installed_during_import);
    QVERIFY(!PendingImportTime("watch_wallet").isValid());
    QVERIFY(create_flags & wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    std::lock_guard lock(wallet_state.mutex);
    QCOMPARE(wallet_state.imported.size(), size_t{1});
    const wallet::ImportDescriptorRequest& request{wallet_state.imported.front()};
    QVERIFY(QString::fromStdString(request.descriptor).startsWith("wpkh(" + VALID_XPUB + "/<0;1>/*)#"));
    QCOMPARE(request.timestamp, std::optional<int64_t>{1'700'000'000});
    QVERIFY(request.active);
    QVERIFY(!request.internal.has_value());
}

void WalletManagerTests::createWatchOnlyCleansUpWhenDescriptorImportFails()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(loader.captured_load_wallet_fn);

    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        // Mimic the real WalletLoader: NotifyWalletLoaded fires synchronously
        // with the new wallet before createWallet returns. The manager's
        // defer-adoption intercept should stash this wallet instead of
        // publishing a model for it.
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>(name, &wallet_state));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&manager, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&manager, &WalletManager::walletLoadErrorChanged);

    // FakeWallet's import fails by default, so the manager must reject the
    // half-created wallet, call remove() on it, and surface a load error
    // without registering a model.
    manager.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");

    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QVERIFY(!manager.walletLoadError().isEmpty());
    QCOMPARE(wallet_state.remove_calls.load(), 1);
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(!manager.isWalletLoaded());
    QVERIFY(!manager.walletLoadInProgress());
}

void WalletManagerTests::createWatchOnlyKeepsWalletWhenShutdownInterruptsImport()
{
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic_bool shutdown{false};
    node.shutdown_requested_fn = [&] { return shutdown.load(); };
    DrainingWalletManager controller(node);
    controller.initialize();

    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &wallet_state)};
    };
    // The rescan returns without an error when shutdown interrupts it.
    wallet_state.on_import = [&] { shutdown = true; };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");

    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    const auto cleanup{qScopeGuard([] {
        QSettings settings;
        settings.remove(PendingImportKey("watch_wallet"));
        settings.sync();
    })};
    // Recovery finishes it on the next start.
    QVERIFY(controller.walletLoadError().contains("next time"));
    QCOMPARE(wallet_state.remove_calls.load(), 0);
    QCOMPARE(PendingImportTime("watch_wallet").toLongLong(), 0);
    QVERIFY(PendingImportInstalled("watch_wallet"));
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(!controller.isWalletLoaded());
}

void WalletManagerTests::createWatchOnlyDeletesTheFilesOfAFailedImport()
{
    QTemporaryDir wallet_dir;
    QVERIFY(wallet_dir.isValid());
    ArgsManager args;
    wallet::WalletContext context;
    context.args = &args;
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_context = &context;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();

    const QString path{wallet_dir.filePath("watch_wallet")};
    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t flags,
                                  std::vector<bilingual_str>& warnings) -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        wallet::DatabaseOptions options;
        options.require_create = true;
        wallet::DatabaseStatus status;
        bilingual_str error;
        auto database{wallet::MakeDatabase(fs::PathFromString(path.toStdString()), options, status, error)};
        if (!database) return util::Error{error};
        auto created{wallet::CWallet::CreateNew(context, name, std::move(database), flags, /*born_encrypted=*/false, error, warnings)};
        if (!created) return util::Error{error};
        wallet::AddWallet(context, created);
        return std::unique_ptr<interfaces::Wallet>{std::make_unique<ContextWallet>(context, created, &wallet_state)};
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QVERIFY(!controller.walletLoadError().isEmpty());
    QCOMPARE(wallet_state.remove_calls.load(), 1);
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(wallet::GetWallets(context).empty());
    QVERIFY(!PendingImportTime("watch_wallet").isValid());

    // The name and its directory are free again.
    wallet_state.import_succeeds = true;
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(create_spy.count(), 1, 5000);
    QVERIFY(QFileInfo::exists(path));
}

void WalletManagerTests::createWatchOnlyStopsWhenItCantSaveTheMarker()
{
    QTemporaryDir settings_dir;
    QVERIFY(settings_dir.isValid());
    QVERIFY(QFile::setPermissions(settings_dir.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settings_dir.path());
    const auto restore{qScopeGuard([&] {
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope,
                           QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        QFile::setPermissions(settings_dir.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    })};
    {
        QSettings probe;
        probe.setValue("probe", 1);
        probe.sync();
        if (probe.status() == QSettings::NoError) QSKIP("The read-only settings directory is still writable.");
    }

    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic_bool imported{false};
    wallet_state.on_import = [&] { imported = true; };
    DrainingWalletManager controller(node);
    controller.initialize();
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QVERIFY(controller.walletLoadError().contains("couldn't save its settings"));
    QVERIFY(!imported);
    QCOMPARE(wallet_state.remove_calls.load(), 1);
}

void WalletManagerTests::createWatchOnlyCleansUpWhenImportThrows()
{
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    // Like a failed cache write while the descriptors are set up.
    wallet_state.on_import = [] [[noreturn]] { throw std::runtime_error{"Could not top up scriptPubKeys"}; };
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QCOMPARE(controller.walletLoadError(), QStringLiteral("Wallet creation failed."));
    QCOMPARE(wallet_state.remove_calls.load(), 1);
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(!controller.walletLoadInProgress());
    QVERIFY(!PendingImportTime("watch_wallet").isValid());
}

void WalletManagerTests::createWatchOnlyReportsFilesItCouldntDelete()
{
#ifdef Q_OS_UNIX
    if (geteuid() == 0) QSKIP("Root can delete files from a read-only directory.");
#else
    QSKIP("The fixture needs POSIX directory permissions to keep files from being deleted.");
#endif
    QTemporaryDir wallet_dir;
    QVERIFY(wallet_dir.isValid());
    ArgsManager args;
    wallet::WalletContext context;
    context.args = &args;
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_context = &context;
    ConfigureExpectedManagerInitialization(node, loader);

    const QString path{wallet_dir.filePath("watch_wallet")};
    const auto restore{qScopeGuard([&] {
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        QSettings settings;
        settings.remove(PendingImportKey("watch_wallet"));
        settings.sync();
    })};
    DrainingWalletManager controller(node);
    controller.initialize();

    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t flags,
                                  std::vector<bilingual_str>& warnings) -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        wallet::DatabaseOptions options;
        options.require_create = true;
        wallet::DatabaseStatus status;
        bilingual_str error;
        auto database{wallet::MakeDatabase(fs::PathFromString(path.toStdString()), options, status, error)};
        if (!database) return util::Error{error};
        auto created{wallet::CWallet::CreateNew(context, name, std::move(database), flags, /*born_encrypted=*/false, error, warnings)};
        if (!created) return util::Error{error};
        wallet::AddWallet(context, created);
        return std::unique_ptr<interfaces::Wallet>{std::make_unique<ContextWallet>(context, created, &wallet_state)};
    };
    wallet_state.on_import = [&] [[noreturn]] {
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        throw std::runtime_error{"Could not top up scriptPubKeys"};
    };

    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QVERIFY2(controller.walletLoadError().contains("couldn't be deleted"), qPrintable(controller.walletLoadError()));
    QVERIFY(controller.walletLoadError().contains(path));
    QCOMPARE(wallet_state.remove_calls.load(), 1);
    QVERIFY(QFileInfo::exists(path + "/wallet.dat"));
    // It loads with a warning, rather than as a finished import.
    QVERIFY(PendingImportTime("watch_wallet").isValid());
    QVERIFY(!PendingImportInstalled("watch_wallet"));
}

void WalletManagerTests::createdWalletDropsAStaleImportMarker()
{
    // Left by a wallet of the same name deleted outside the app.
    const auto cleanup{SeedPendingImport("created_wallet", 1'600'000'000, /*installed=*/false)};
    FakeWallet::State wallet_state;
    FakeWallet::State notified_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        // Core notifies wallet load before createWallet() returns; the manager must
        // defer publishing until the stale pending-import marker has been cleared.
        if (loader.captured_load_wallet_fn) {
            loader.captured_load_wallet_fn(std::make_unique<FakeWallet>(name, &notified_state));
        }
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    controller.createSingleSigWallet("created_wallet", "");
    QTRY_COMPARE_WITH_TIMEOUT(create_spy.count(), 1, 5000);
    QVERIFY(DrainPreferences(controller));
    QCOMPARE(HistoryRecovery(controller), QString{});
    QVERIFY(!PendingImportTime("created_wallet").isValid());
}

void WalletManagerTests::restoredWalletDropsAStaleImportMarker()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile backup(directory.filePath("restored_wallet.bak"));
    QVERIFY(backup.open(QIODevice::WriteOnly));
    backup.close();
    const std::string wallet_dir{directory.filePath("wallets").toStdString()};
    QVERIFY(QDir{}.mkpath(QString::fromStdString(wallet_dir)));
    // Left by a wallet of the same name deleted outside the app.
    const auto cleanup{SeedPendingImport("restored_wallet", 1'600'000'000, /*installed=*/false, wallet_dir)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = wallet_dir;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager controller(node);
    controller.initialize();
    // Restoring over a wallet that is still there fails, and keeps that wallet's marker.
    QVERIFY(QDir{}.mkpath(QString::fromStdString(wallet_dir) + "/restored_wallet"));
    loader.restore_wallet_fn = [] { return util::Error{Untranslated("Database already exists.")}; };
    QSignalSpy fail_spy(&controller, &WalletManager::walletImportFailed);
    controller.importWallet(backup.fileName());
    QTRY_COMPARE_WITH_TIMEOUT(fail_spy.count(), 1, 5000);
    QVERIFY(PendingImportTime("restored_wallet", wallet_dir).isValid());

    QVERIFY(QDir{QString::fromStdString(wallet_dir) + "/restored_wallet"}.removeRecursively());
    bool marker_at_restore{true};
    loader.restore_wallet_fn = [&]() -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        marker_at_restore = PendingImportTime("restored_wallet", wallet_dir).isValid();
        return std::unique_ptr<interfaces::Wallet>{std::make_unique<FakeWallet>("restored_wallet", &wallet_state)};
    };
    QSignalSpy import_spy(&controller, &WalletManager::walletImportSucceeded);
    controller.importWallet(backup.fileName());
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QVERIFY(DrainPreferences(controller));
    // Gone before the restore loads the wallet, which looks for the marker.
    QVERIFY(!marker_at_restore);
    QCOMPARE(HistoryRecovery(controller), QString{});
}

void WalletManagerTests::reopenedWalletRecoversWhileItsCancelledJobWaits()
{
    const auto cleanup_first{SeedPendingImport("first_wallet", 1'600'000'000)};
    const auto cleanup_second{SeedPendingImport("second_wallet", 1'600'000'000)};
    FakeWallet::State first_state;
    FakeWallet::State second_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("first_wallet", &first_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("second_wallet", &second_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    QSemaphore first_started;
    QSemaphore first_release;
    QSemaphore second_started;
    std::atomic_bool second_aborted{false};
    std::atomic<int> second_scans{0};
    const auto release_first{qScopeGuard([&] { first_release.release(); })};
    DrainingWalletManager controller(node, [&](const std::string& name, int64_t, RescanControl& control, const std::function<void(int)>&) {
        if (name == "first_wallet") {
            first_started.release();
            first_release.tryAcquire(1, 10000);
            return ImportRescanResult{ImportRescanResult::Status::Done};
        }
        const int run = ++second_scans;
        if (run == 1) {
            if (!control.attach([&] { second_aborted.store(true); })) return ImportRescanResult{};
            second_started.release();
            while (!second_aborted.load()) QThread::msleep(5);
            control.detach();
            return ImportRescanResult{};
        }
        if (!control.attach([] {})) return ImportRescanResult{};
        control.detach();
        return ImportRescanResult{ImportRescanResult::Status::Done};
    });
    controller.initialize();
    QTRY_VERIFY_WITH_TIMEOUT(first_started.available() > 0, 5000);
    // With WalletSession-owned pool rescans, second_wallet starts concurrently
    // without blocking behind first_wallet.
    QTRY_VERIFY_WITH_TIMEOUT(second_started.available() > 0, 5000);

    QPointer<QObject> closed;
    for (QObject* wallet : controller.openWallets()) {
        if (wallet->property("name").toString() == "second_wallet") closed = wallet;
    }
    QVERIFY(closed);
    QTRY_COMPARE_WITH_TIMEOUT(closed->property("historyRecovery").toString(), QStringLiteral("running"), 5000);
    // Closing aborts and drains second_wallet's rescan before removing its handle.
    controller.closeWallet("second_wallet");
    QTRY_COMPARE_WITH_TIMEOUT(second_state.remove_calls.load(), 1, 5000);
    QVERIFY(second_aborted.load());
    QTRY_VERIFY_WITH_TIMEOUT(!closed, 5000);

    loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("second_wallet", &second_state));
    QTRY_VERIFY_WITH_TIMEOUT(controller.isWalletOpen("second_wallet"), 5000);
    const auto second_recovery = [&] {
        for (QObject* wallet : controller.openWallets()) {
            if (wallet->property("name").toString() == "second_wallet") return wallet->property("historyRecovery").toString();
        }
        return QStringLiteral("closed");
    };
    QTRY_COMPARE_WITH_TIMEOUT(second_scans.load(), 2, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(second_recovery(), QString{}, 5000);
    QVERIFY(!PendingImportTime("second_wallet").isValid());
    first_release.release();
}

void WalletManagerTests::cancelledImportDiscardsItsWallet()
{
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    QSemaphore importing;
    // Like a rescan, it runs until it is aborted.
    wallet_state.on_import = [&] {
        importing.release();
        while (wallet_state.abort_calls == 0) QThread::msleep(5);
    };
    DrainingWalletManager controller(node);
    controller.initialize();
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QVERIFY(importing.tryAcquire(1, 5000));
    controller.cancelViewOnlyImport();

    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QVERIFY(controller.walletLoadError().contains("cancelled"));
    QCOMPARE(wallet_state.remove_calls.load(), 1);
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(!PendingImportTime("watch_wallet").isValid());
}

void WalletManagerTests::cancelAfterTheLastCheckStillDiscards()
{
    FakeWallet::State wallet_state;
    wallet_state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    // The worker asks about shutdown after its last cancel check.
    QSemaphore checked;
    node.shutdown_requested_fn = [&] {
        checked.release();
        return false;
    };
    DrainingWalletManager controller(node);
    controller.initialize();
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&controller, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&controller, &WalletManager::walletLoadErrorChanged);
    controller.createWatchOnlyWallet("watch_wallet", VALID_XPUB, 0, "bech32");
    QVERIFY(checked.tryAcquire(1, 5000));
    controller.cancelViewOnlyImport();

    QTRY_COMPARE_WITH_TIMEOUT(wallet_state.remove_calls.load(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.walletLoadInProgress(), 5000);
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(controller.walletLoadError().contains("cancelled"));
    QVERIFY(!controller.isWalletLoaded());
}

void WalletManagerTests::interruptedImportResumesWhenTheWalletLoads()
{
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("pending_wallet", &wallet_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("other_wallet", &wallet_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    std::mutex mutex;
    std::vector<std::pair<std::string, int64_t>> resumed;
    QSemaphore finish;
    const auto release_finish{qScopeGuard([&] { finish.release(); })};
    DrainingWalletManager controller(node, [&](const std::string& name, int64_t time, RescanControl&, const std::function<void(int)>& progress) {
        {
            std::lock_guard lock{mutex};
            resumed.emplace_back(name, time);
        }
        progress(30);
        finish.tryAcquire(1, 5000);
        return ImportRescanResult{ImportRescanResult::Status::Done};
    });
    controller.initialize();

    QTRY_COMPARE_WITH_TIMEOUT(HistoryRecovery(controller), QString{"running"}, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(controller.openWallets().front()->property("historyRecoveryProgress").toInt(), 30, 5000);
    finish.release();
    QTRY_VERIFY_WITH_TIMEOUT(!PendingImportTime("pending_wallet").isValid(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(HistoryRecovery(controller), QString{}, 5000);
    std::lock_guard lock{mutex};
    QCOMPARE(resumed.size(), size_t{1});
    QCOMPARE(resumed.front().first, std::string{"pending_wallet"});
    QCOMPARE(resumed.front().second, int64_t{1'600'000'000});
}

void WalletManagerTests::interruptedImportStaysPendingWhenItsWalletCloses()
{
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] { return OneWallet("pending_wallet", wallet_state); };
    ConfigureExpectedManagerInitialization(node, loader);

    QSemaphore started;
    std::atomic_bool aborted{false};
    DrainingWalletManager controller(node, [&](const std::string&, int64_t, RescanControl& control, const std::function<void(int)>&) {
        if (!control.attach([&] { aborted = true; })) return ImportRescanResult{};
        started.release();
        // Like a rescan, it runs until it is aborted.
        while (!aborted) QThread::msleep(5);
        control.detach();
        return ImportRescanResult{};
    });
    controller.initialize();
    QTRY_VERIFY_WITH_TIMEOUT(started.available() > 0, 5000);

    controller.closeWallet("pending_wallet");
    QTRY_COMPARE_WITH_TIMEOUT(wallet_state.remove_calls.load(), 1, 5000);
    QVERIFY(aborted);
    QCOMPARE(PendingImportTime("pending_wallet").toLongLong(), 1'600'000'000);
}

void WalletManagerTests::interruptedImportContinuesFromWhereItStopped()
{
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] { return OneWallet("pending_wallet", wallet_state); };
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic<int> calls{0};
    DrainingWalletManager controller(node, [&](const std::string&, int64_t time, RescanControl&, const std::function<void(int)>&) {
        // A stop before the start, as block times allow, keeps the start.
        return ImportRescanResult{ImportRescanResult::Status::Stopped, ++calls == 1 ? 1'650'000'000 : time - 100};
    });
    controller.initialize();

    QTRY_COMPARE_WITH_TIMEOUT(PendingImportTime("pending_wallet").toLongLong(), 1'650'000'000, 5000);
    QVERIFY(PendingImportInstalled("pending_wallet"));
}

void WalletManagerTests::interruptedImportFailureCanBeRetried()
{
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] { return OneWallet("pending_wallet", wallet_state); };
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic<int> calls{0};
    DrainingWalletManager controller(node, [&](const std::string&, int64_t, RescanControl& control, const std::function<void(int)>&) {
        if (++calls == 1) {
            control.attach([] {});
            // Like a failed database write during the rescan.
            throw std::runtime_error{"write failed"};
        }
        return ImportRescanResult{ImportRescanResult::Status::Done};
    });
    controller.initialize();

    QTRY_COMPARE_WITH_TIMEOUT(HistoryRecovery(controller), QString{"failed"}, 5000);
    QCOMPARE(PendingImportTime("pending_wallet").toLongLong(), 1'600'000'000);
    controller.retryHistoryRecovery(qobject_cast<WalletQmlModel*>(controller.openWallets().front()));
    QTRY_COMPARE_WITH_TIMEOUT(HistoryRecovery(controller), QString{}, 5000);
    QCOMPARE(calls.load(), 2);
    QVERIFY(!PendingImportTime("pending_wallet").isValid());
}

void WalletManagerTests::interruptedInstallIsReportedNotRescanned()
{
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000, /*installed=*/false)};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] { return OneWallet("pending_wallet", wallet_state); };
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic<int> calls{0};
    DrainingWalletManager controller(node, [&](const std::string&, int64_t, RescanControl&, const std::function<void(int)>&) {
        ++calls;
        return ImportRescanResult{ImportRescanResult::Status::Done};
    });
    controller.initialize();

    QTRY_COMPARE_WITH_TIMEOUT(HistoryRecovery(controller), QString{"incomplete"}, 5000);
    QCOMPARE(calls.load(), 0);
    QVERIFY(PendingImportTime("pending_wallet").isValid());
}

void WalletManagerTests::interruptedImportBelongsToItsWalletDirectory()
{
    QTemporaryDir other_dir;
    QVERIFY(other_dir.isValid());
    const auto cleanup{SeedPendingImport("pending_wallet", 1'600'000'000, /*installed=*/true, other_dir.path().toStdString())};
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] { return OneWallet("pending_wallet", wallet_state); };
    ConfigureExpectedManagerInitialization(node, loader);

    std::atomic<int> calls{0};
    DrainingWalletManager controller(node, [&](const std::string&, int64_t, RescanControl&, const std::function<void(int)>&) {
        ++calls;
        return ImportRescanResult{ImportRescanResult::Status::Done};
    });
    controller.initialize();

    QVERIFY(DrainPreferences(controller));
    QCOMPARE(HistoryRecovery(controller), QString{});
    QCOMPARE(calls.load(), 0);
    QVERIFY(PendingImportTime("pending_wallet", other_dir.path().toStdString()).isValid());
}

void WalletManagerTests::externalSignerCreationNeedsBuildSupport()
{
    MockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();

    DrainingWalletManager manager(node);
    QVERIFY(!manager.createExternalSignerWallet("Coldcard Mk4"));
#ifdef ENABLE_EXTERNAL_SIGNER
    // Supported builds go on to the usual checks.
    QCOMPARE(manager.walletLoadError(), QString("Wallets are still loading. Try again in a moment."));
#else
    QCOMPARE(manager.walletLoadError(), QString("This build does not support external signers."));
#endif
    QVERIFY(!manager.walletLoadInProgress());
}

// Creation relies on the device found by the signer page's check, not on
// running the signer command again on the GUI thread.
void WalletManagerTests::externalSignerCreationNeedsACheckedDevice()
{
#ifdef ENABLE_EXTERNAL_SIGNER
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    DrainingWalletManager manager(node);
    manager.initialize();

    QVERIFY(!manager.createExternalSignerWallet("Coldcard Mk4"));
    QCOMPARE(manager.walletLoadError(), QString("Set an external signer path in Wallet settings first."));
    QVERIFY(!manager.walletLoadInProgress());
    QCOMPARE(loader.create_wallet_calls, 0);
#else
    QSKIP("External signer support is compiled out.");
#endif
}

void WalletManagerTests::initializedManagerSignalsMigrationForLegacyWallet()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy migration_spy(&manager, &WalletManager::walletMigrationRequired);

    manager.setSelectedWallet("legacy_wallet", "bdb");
    QCOMPARE(migration_spy.count(), 1);
    QCOMPARE(migration_spy.takeFirst().at(0).toString(), QString{"legacy_wallet"});
    QCOMPARE(loader.load_wallet_calls, 0);
    QVERIFY(!manager.walletLoadInProgress());
    QVERIFY(manager.walletLoadError().isEmpty());
}

void WalletManagerTests::createWalletBeforeInitializationReturnsFalseAndSetsError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);

    manager.createSingleSigWallet("test_wallet", "secret");
    QCOMPARE(manager.walletCreateError(), QString{NOT_INITIALIZED_ERROR});
    QVERIFY(!manager.isWalletLoaded());
    QVERIFY(!manager.walletLoadInProgress());
}

void WalletManagerTests::importWalletBeforeInitializationSetsLoadError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);
    QSignalSpy failed_spy(&manager, &WalletManager::walletImportFailed);

    manager.importWallet("/tmp/test_wallet.dat");
    QCOMPARE(failed_spy.count(), 1);
    QVERIFY(manager.walletLoadError().isEmpty());
    QCOMPARE(manager.walletImportErrorHelpText(), QString{NOT_INITIALIZED_ERROR});
}

void WalletManagerTests::importWalletLeavesLoadedWalletsSelectable()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    FakeWallet::State open_state;
    FakeWallet::State closed_state;
    FakeWallet::State imported_state;
    loader.wallet_dir_entries = {{"open_wallet", "sqlite"}, {"closed_wallet", "sqlite"}};
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.push_back(std::make_unique<FakeWallet>("open_wallet", &open_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    // Declared before the manager, so they outlive its drain.
    QSemaphore restore_started;
    QSemaphore allow_restore_return;
    DrainingWalletManager manager(node);
    manager.initialize();
    // A failed check returns early; the worker must not stay blocked while
    // the manager drains.
    const auto unblock_restore = qScopeGuard([&] {
        if (allow_restore_return.available() == 0) allow_restore_return.release();
    });

    int restore_wallet_calls{0};
    loader.restore_wallet_fn = [&] {
        ++restore_wallet_calls;
        restore_started.release();
        allow_restore_return.acquire();
        // Core announces the restored wallet before restoreWallet() returns.
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("imported", &imported_state));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };

    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);

    manager.importWallet(backup_path);
    QVERIFY(restore_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletImportInProgress());
    QCOMPARE(manager.importingWalletName(), QString{"imported"});
    QVERIFY(!manager.walletLoadInProgress());

    manager.importWallet(backup_path);
    manager.createSingleSigWallet("new_wallet", QString());
    manager.setSelectedWallet("closed_wallet", "sqlite");
    manager.setSelectedWallet("open_wallet", "sqlite");
    QCOMPARE(manager.selectedWallet()->name(), QString{"open_wallet"});
    QSignalSpy selected_spy(&manager, &WalletManager::selectedWalletChanged);

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QCoreApplication::processEvents();
    QVERIFY(!manager.walletImportInProgress());
    QVERIFY(manager.importingWalletName().isEmpty());
    QVERIFY(manager.isWalletOpen("imported"));
    QCOMPARE(manager.selectedWallet()->name(), QString{"open_wallet"});
    QCOMPARE(selected_spy.count(), 0);
    QCOMPARE(restore_wallet_calls, 1);
    QCOMPARE(loader.create_wallet_calls, 0);
    QCOMPARE(loader.load_wallet_calls, 0);
}

void WalletManagerTests::importWalletWithoutSelectedWalletSelectsIt()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    FakeWallet::State imported_state;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    DrainingWalletManager manager(node);
    manager.initialize();

    loader.restore_wallet_fn = [&] {
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("imported", &imported_state));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };

    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);
    manager.importWallet(backup_path);
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QCoreApplication::processEvents();
    QCOMPARE(manager.selectedWallet()->name(), QString{"imported"});
}

void WalletManagerTests::importWalletStaysInProgressUntilRestoreReturns()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    FakeWallet::State imported_state;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    // Declared before the manager, so they outlive its drain.
    QSemaphore wallet_announced;
    QSemaphore allow_restore_return;
    DrainingWalletManager manager(node);
    manager.initialize();

    // A failed check returns early; the worker must not stay blocked while
    // the manager drains.
    const auto unblock_restore = qScopeGuard([&] {
        if (allow_restore_return.available() == 0) allow_restore_return.release();
    });
    loader.restore_wallet_fn = [&] {
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("imported", &imported_state));
        wallet_announced.release();
        allow_restore_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };

    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);
    manager.importWallet(backup_path);
    QVERIFY(wallet_announced.tryAcquire(1, 5000));
    QTRY_VERIFY_WITH_TIMEOUT(manager.isWalletOpen("imported"), 5000);

    // Core announces the wallet before restoreWallet() returns, so the worker
    // is still busy and the import has not been reported yet.
    QVERIFY(manager.walletImportInProgress());
    QCOMPARE(import_spy.count(), 0);

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QVERIFY(!manager.walletImportInProgress());
}

void WalletManagerTests::closeImportingWalletIsRefused()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    FakeWallet::State imported_state;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    // Declared before the manager, so they outlive its drain.
    QSemaphore wallet_announced;
    QSemaphore allow_restore_return;
    DrainingWalletManager manager(node);
    manager.initialize();

    const auto unblock_restore = qScopeGuard([&] {
        if (allow_restore_return.available() == 0) allow_restore_return.release();
    });
    loader.restore_wallet_fn = [&] {
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("imported", &imported_state));
        wallet_announced.release();
        allow_restore_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };

    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);
    manager.importWallet(backup_path);
    QVERIFY(wallet_announced.tryAcquire(1, 5000));
    QTRY_VERIFY_WITH_TIMEOUT(manager.isWalletOpen("imported"), 5000);

    manager.closeWallet("imported");
    QVERIFY(manager.isWalletOpen("imported"));

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QVERIFY(manager.isWalletOpen("imported"));

    manager.closeWallet("imported");
    QVERIFY(!manager.isWalletOpen("imported"));
}

void WalletManagerTests::migrateWalletDuringImportIsRefused()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    FakeWallet::State imported_state;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    // Declared before the manager, so they outlive its drain.
    QSemaphore restore_started;
    QSemaphore allow_restore_return;
    DrainingWalletManager manager(node);
    manager.initialize();

    const auto unblock_restore = qScopeGuard([&] {
        if (allow_restore_return.available() == 0) allow_restore_return.release();
    });
    loader.restore_wallet_fn = [&] {
        restore_started.release();
        allow_restore_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };

    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);
    QSignalSpy migration_failed_spy(&manager, &WalletManager::walletMigrationFailed);
    QVERIFY(manager.importWallet(backup_path));
    QVERIFY(restore_started.tryAcquire(1, 5000));

    // Busy rejection returns false without mutating active state or emitting
    // a terminal failure signal.
    QVERIFY(!manager.migrateWallet("legacy_wallet", ""));
    QCOMPARE(migration_failed_spy.count(), 0);
    QVERIFY(manager.walletMigrationError().isEmpty());
    QVERIFY(!manager.walletMigrationInProgress());

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QCoreApplication::processEvents();
    QCOMPARE(loader.migrate_wallet_calls, 0);
}

void WalletManagerTests::importWalletFailureEmitsImportFailed()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("broken.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    DrainingWalletManager manager(node);
    manager.initialize();

    loader.restore_wallet_fn = [] {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{util::Error{Untranslated("Rescan failed")}};
    };

    node.shutdown_requested_fn = [] { return false; };

    QSignalSpy failed_spy(&manager, &WalletManager::walletImportFailed);
    QSignalSpy progress_spy(&manager, &WalletManager::walletImportInProgressChanged);

    manager.importWallet(backup_path);
    QTRY_COMPARE_WITH_TIMEOUT(failed_spy.count(), 1, 5000);
    QCOMPARE(progress_spy.count(), 2);
    QVERIFY(!manager.walletImportInProgress());
    QVERIFY(manager.walletLoadError().isEmpty());
    QCOMPARE(manager.walletImportErrorHelpText(), QString{"Rescan failed"});

    // Synchronous validation failures also emit walletImportFailed without touching walletLoadError.
    manager.importWallet("/nonexistent/path/missing.dat");
    QCOMPARE(failed_spy.count(), 2);
    QVERIFY(manager.walletLoadError().isEmpty());
    QCOMPARE(manager.walletImportErrorHelpText(), QString{"The selected wallet path does not exist."});
}

void WalletManagerTests::importWalletFailureDuringShutdownIsNotReported()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("aborted.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    DrainingWalletManager manager(node);
    manager.initialize();

    loader.restore_wallet_fn = [] {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{util::Error{Untranslated("Rescan aborted")}};
    };
    node.shutdown_requested_fn = [] { return true; };

    QSignalSpy failed_spy(&manager, &WalletManager::walletImportFailed);

    manager.importWallet(backup_path);
    QVERIFY(manager.walletImportInProgress());
    QTRY_VERIFY_WITH_TIMEOUT(!manager.walletImportInProgress(), 5000);
    QCOMPARE(failed_spy.count(), 0);
    QVERIFY(manager.walletLoadError().isEmpty());
}

void WalletManagerTests::unrelatedLoadErrorDuringImportKeepsImportRunning()
{
    FakeWallet::State alpha_state;
    FakeWallet::State imported_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"alpha_wallet", "sqlite"}};
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("imported.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    QSemaphore close_entered, allow_close;
    QSemaphore restore_started, allow_restore_return;
    DrainingWalletManager manager{node};
    manager.initialize();

    const auto session = manager.selectedWallet()->walletSession();
    QVERIFY(session != nullptr);
    QVERIFY(session->post([&](interfaces::Wallet&) { close_entered.release(); allow_close.acquire(); }));
    const auto release_close_on_exit = qScopeGuard([&] { allow_close.release(); });
    QTRY_VERIFY(close_entered.available() > 0);
    manager.closeWallet("alpha_wallet");

    loader.restore_wallet_fn = [&] {
        restore_started.release();
        allow_restore_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("imported", &imported_state)};
    };
    const auto release_restore_on_exit = qScopeGuard([&] { allow_restore_return.release(); });

    QSignalSpy failed_spy(&manager, &WalletManager::walletImportFailed);
    QSignalSpy succeeded_spy(&manager, &WalletManager::walletImportSucceeded);

    manager.importWallet(backup_path);
    QVERIFY(restore_started.tryAcquire(1, 5000));

    manager.setSelectedWallet("alpha_wallet", "sqlite");
    QCOMPARE(manager.walletLoadError(), QStringLiteral("This wallet is still closing."));
    QVERIFY(manager.walletImportInProgress());
    QCOMPARE(failed_spy.count(), 0);

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(succeeded_spy.count(), 1, 5000);
    QVERIFY(!manager.walletImportInProgress());
    QCOMPARE(failed_spy.count(), 0);
}

void WalletManagerTests::migrateWalletBeforeInitializationSetsMigrationError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);

    manager.migrateWallet("legacy_wallet", "secret");
    QCOMPARE(manager.walletMigrationError(), QString{NOT_INITIALIZED_ERROR});
}

void WalletManagerTests::selectWalletBeforeInitializationSetsLoadError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);

    manager.setSelectedWallet("test_wallet");
    QCOMPARE(manager.walletLoadError(), QString{NOT_INITIALIZED_ERROR});
}

void WalletManagerTests::initializedManagerPropagatesCreateErrors()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QVERIFY(manager.initialized());

    bool saw_expected_passphrase{false};
    bool saw_expected_flags{false};
    loader.create_wallet_fn = [&](const std::string&,
                                  const SecureString& passphrase,
                                  uint64_t wallet_creation_flags,
                                  std::vector<bilingual_str>&) {
        saw_expected_passphrase = (passphrase == SecureString{"secret"});
        saw_expected_flags = (wallet_creation_flags == wallet::WALLET_FLAG_DESCRIPTORS);
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated("Wallet creation failed.")}};
    };

    QSignalSpy error_spy(&manager, &WalletManager::walletCreateErrorChanged);
    manager.createSingleSigWallet("test_wallet", "secret");
    QVERIFY(error_spy.wait(5000));
    QVERIFY(saw_expected_passphrase);
    QVERIFY(saw_expected_flags);
    QCOMPARE(loader.create_wallet_calls, 1);
    QCOMPARE(manager.walletCreateError(), QString{"Wallet creation failed."});
    QVERIFY(!manager.isWalletLoaded());
    QVERIFY(!manager.walletLoadInProgress());
}

void WalletManagerTests::initializedManagerForwardsMigrationPassphrase()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy failed_spy(&manager, &WalletManager::walletMigrationFailed);

    bool saw_expected_name{false};
    bool saw_expected_passphrase{false};
    loader.migrate_wallet_fn = [&](const std::string& name, const SecureString& passphrase, bool) {
        saw_expected_name = (name == "legacy_wallet");
        saw_expected_passphrase = (passphrase == SecureString{"secret"});
        return util::Result<interfaces::WalletMigrationResult>{
            util::Error{Untranslated("Migration failed.")}};
    };

    manager.migrateWallet("legacy_wallet", "secret");
    QVERIFY(failed_spy.wait(5000));
    QVERIFY(saw_expected_name);
    QVERIFY(saw_expected_passphrase);
    QCOMPARE(loader.migrate_wallet_calls, 1);
    QCOMPARE(manager.walletMigrationError(), QString{"Migration failed."});
    QVERIFY(!manager.walletMigrationInProgress());
}

void WalletManagerTests::initializedManagerForwardsUtf8CreatePassphrase()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    const QString passphrase{QString::fromUtf8("pässwörd-₿")};
    const std::string expected_passphrase{passphrase.toUtf8().toStdString()};

    bool saw_expected_passphrase{false};
    loader.create_wallet_fn = [&](const std::string&,
                                  const SecureString& passphrase,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        saw_expected_passphrase = (std::string{passphrase.begin(), passphrase.end()} == expected_passphrase);
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated("Wallet creation failed.")}};
    };

    QSignalSpy error_spy(&manager, &WalletManager::walletCreateErrorChanged);
    manager.createSingleSigWallet("test_wallet", passphrase);
    QVERIFY(error_spy.wait(5000));
    QVERIFY(saw_expected_passphrase);
    QCOMPARE(loader.create_wallet_calls, 1);
    QCOMPARE(manager.walletCreateError(), QString{"Wallet creation failed."});
}

void WalletManagerTests::initializedManagerEmitsWalletCreateSucceeded()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(loader.captured_load_wallet_fn);

    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    QSignalSpy create_spy(&manager, &WalletManager::walletCreateSucceeded);
    QSignalSpy create_calls_spy(&manager, &WalletManager::walletLoadInProgressChanged);
    manager.createSingleSigWallet("created_wallet", "");

    QTRY_COMPARE_WITH_TIMEOUT(create_spy.count(), 1, 5000);
    QVERIFY(manager.isWalletLoaded());
    QVERIFY(!manager.walletLoadInProgress());
    QCOMPARE(manager.walletCreateError(), QString{});
    auto* created_model = create_spy.at(0).at(0).value<WalletQmlModel*>();
    QVERIFY(created_model);
    QCOMPARE(created_model->name(), QString{"created_wallet"});
    QVERIFY(manager.openWallets().contains(created_model));
}

void WalletManagerTests::initializedManagerDoesNotCompleteCreateForUnrelatedLoadNotification()
{
    FakeWallet::State created_state;
    FakeWallet::State unrelated_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(loader.captured_load_wallet_fn);

    QSemaphore create_started;
    QSemaphore allow_create_return;
    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        create_started.release();
        allow_create_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &created_state)};
    };

    QSignalSpy create_spy(&manager, &WalletManager::walletCreateSucceeded);

    manager.createSingleSigWallet("created_wallet", "");
    QVERIFY(create_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletLoadInProgress());

    loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("unrelated_wallet", &unrelated_state));
    QCoreApplication::processEvents();

    QCOMPARE(create_spy.count(), 0);
    QVERIFY(manager.walletLoadInProgress());

    allow_create_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(create_spy.count(), 1, 5000);
    QVERIFY(!manager.walletLoadInProgress());
    QCOMPARE(manager.selectedWallet()->name(), QString{"created_wallet"});
}

void WalletManagerTests::initializedManagerDoesNotCompleteLoadForUnrelatedLoadNotification()
{
    FakeWallet::State loaded_state;
    FakeWallet::State unrelated_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"target_wallet", "sqlite"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(loader.captured_load_wallet_fn);

    QSemaphore load_started;
    QSemaphore allow_load_return;
    loader.load_wallet_fn = [&](const std::string& name,
                                std::vector<bilingual_str>&) {
        load_started.release();
        allow_load_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &loaded_state)};
    };

    QSignalSpy load_spy(&manager, &WalletManager::walletLoadSucceeded);

    manager.setSelectedWallet("target_wallet", "sqlite");
    QVERIFY(load_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletLoadInProgress());

    loader.captured_load_wallet_fn(std::make_unique<FakeWallet>("unrelated_wallet", &unrelated_state));
    QCoreApplication::processEvents();

    QCOMPARE(load_spy.count(), 0);
    QVERIFY(manager.walletLoadInProgress());

    allow_load_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(load_spy.count(), 1, 5000);
    QVERIFY(!manager.walletLoadInProgress());
    QCOMPARE(manager.selectedWallet()->name(), QString{"target_wallet"});
}

void WalletManagerTests::initializedManagerReportsCreateWarnings()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    loader.create_wallet_fn = [](const std::string&,
                                 const SecureString&,
                                 uint64_t,
                                 std::vector<bilingual_str>& warnings) {
        warnings.push_back(Untranslated("Disk space is low."));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated("Wallet creation failed.")}};
    };

    QSignalSpy warnings_spy(&manager, &WalletManager::walletLoadWarningsChanged);
    manager.createSingleSigWallet("test_wallet", "secret");
    QVERIFY(warnings_spy.wait(5000));
    QCOMPARE(manager.walletLoadWarnings(), QString{"Disk space is low."});
    QCOMPARE(manager.walletCreateError(), QString{"Wallet creation failed."});
}

void WalletManagerTests::initializedManagerIgnoresDuplicateCreateWhileInProgress()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    loader.create_wallet_fn = [](const std::string&,
                                 const SecureString&,
                                 uint64_t,
                                 std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated("Wallet creation failed.")}};
    };

    QSignalSpy error_spy(&manager, &WalletManager::walletCreateErrorChanged);
    manager.createSingleSigWallet("test_wallet", "secret");
    // Second call while the first is in flight must be dropped without
    // touching the loader. The flag is set synchronously before the worker
    // posts, so this check happens before the first call completes.
    manager.createSingleSigWallet("test_wallet", "secret");
    QVERIFY(error_spy.wait(5000));
    QCOMPARE(loader.create_wallet_calls, 1);
}

void WalletManagerTests::watchOnlyCreateBeforeInitializationSetsLoadError()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);

    manager.createWatchOnlyWallet("watch_only", VALID_XPUB, 0, "bech32");

    QCOMPARE(manager.walletLoadError(), QString{NOT_INITIALIZED_ERROR});
    QVERIFY(!manager.walletLoadInProgress());
}

void WalletManagerTests::watchOnlyCreateWhileWalletLoadInProgressIsIgnored()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSemaphore create_started;
    QSemaphore allow_create_return;
    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        create_started.release();
        allow_create_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &wallet_state)};
    };

    manager.createSingleSigWallet("regular_wallet", "");
    QVERIFY(create_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletLoadInProgress());

    manager.createWatchOnlyWallet("watch_only", VALID_XPUB, 0, "bech32");

    QCOMPARE(loader.create_wallet_calls, 1);
    QVERIFY(manager.walletLoadInProgress());

    allow_create_return.release();
    QTRY_VERIFY_WITH_TIMEOUT(!manager.walletLoadInProgress(), 5000);
}

void WalletManagerTests::watchOnlyCreateFailureAfterCreateDoesNotPublishWallet()
{
    FakeWallet::State returned_state;
    FakeWallet::State notified_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(loader.captured_load_wallet_fn);

    loader.create_wallet_fn = [&](const std::string& name,
                                  const SecureString&,
                                  uint64_t,
                                  std::vector<bilingual_str>&) {
        loader.captured_load_wallet_fn(std::make_unique<FakeWallet>(name, &notified_state));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &returned_state)};
    };

    QSignalSpy create_spy(&manager, &WalletManager::walletCreateSucceeded);
    QSignalSpy error_spy(&manager, &WalletManager::walletLoadErrorChanged);

    manager.createWatchOnlyWallet("watch_only", VALID_XPUB, 0, "bech32");

    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QCOMPARE(create_spy.count(), 0);
    QVERIFY(!manager.isWalletLoaded());
    QVERIFY(!manager.walletLoadInProgress());
    QVERIFY(!manager.walletLoadError().isEmpty());
    QCOMPARE(manager.selectedWallet()->name(), QString{});
    QCOMPARE(returned_state.remove_calls.load(), 1);
}

void WalletManagerTests::initializedManagerRequestsPassphraseBeforeEncryptedMigration()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    loader.is_encrypted_fn = [](const std::string& name) {
        return name == "legacy_wallet";
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy passphrase_spy(&manager, &WalletManager::walletMigrationPassphraseRequired);

    manager.migrateWallet("legacy_wallet", "");
    QTRY_COMPARE_WITH_TIMEOUT(passphrase_spy.count(), 1, 5000);
    QCOMPARE(passphrase_spy.takeFirst().at(0).toString(), QString{"legacy_wallet"});
    QCOMPARE(loader.is_encrypted_calls.load(), 1);
    QCOMPARE(loader.migrate_wallet_calls.load(), 0);
    QVERIFY(!manager.walletMigrationInProgress());
    QVERIFY(manager.walletMigrationError().isEmpty());
}

void WalletManagerTests::initializedManagerMigratesUnencryptedWalletWithoutPassphrase()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    loader.is_encrypted_fn = [](const std::string&) {
        return false;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy failed_spy(&manager, &WalletManager::walletMigrationFailed);

    bool saw_empty_passphrase{false};
    loader.migrate_wallet_fn = [&](const std::string& name, const SecureString& passphrase, bool) {
        saw_empty_passphrase = (name == "legacy_wallet" && passphrase.empty());
        return util::Result<interfaces::WalletMigrationResult>{
            util::Error{Untranslated("Migration failed.")}};
    };

    manager.migrateWallet("legacy_wallet", "");
    QVERIFY(failed_spy.wait(5000));
    QVERIFY(saw_empty_passphrase);
    QCOMPARE(loader.is_encrypted_calls, 1);
    QCOMPARE(loader.migrate_wallet_calls, 1);
    QCOMPARE(manager.walletMigrationError(), QString{"Migration failed."});
    QVERIFY(!manager.walletMigrationInProgress());
}

void WalletManagerTests::initializedManagerClosesSelectedWalletAndSelectsRemainingLoadedWallet()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QCOMPARE(manager.selectedWallet()->name(), QString{"alpha_wallet"});
    QVERIFY(manager.isWalletLoaded());
    QVERIFY(manager.isWalletOpen("alpha_wallet"));
    QVERIFY(manager.isWalletOpen("beta_wallet"));
    QCOMPARE(manager.openWallets().size(), 2);
    WalletQmlModel* beta_model = qobject_cast<WalletQmlModel*>(manager.openWallets().at(1));
    QVERIFY(beta_model);

    QSignalSpy selected_spy(&manager, &WalletManager::selectedWalletChanged);
    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);
    QStringList signal_order;
    QObject::connect(&manager, &WalletManager::selectedWalletChanged, [&]() {
        signal_order.append("selectedWalletChanged");
    });
    QObject::connect(&manager, &WalletManager::walletLoadStateChanged, [&]() {
        signal_order.append("walletLoadStateChanged");
    });
    // Views are keyed by the open wallets, so the next wallet must be
    // selected before the closed one leaves the list.
    QObject::connect(&manager, &WalletManager::openWalletsChanged, [&]() {
        signal_order.append("openWalletsChanged");
        QCOMPARE(manager.selectedWallet(), beta_model);
    });

    manager.closeWallet("alpha_wallet");

    QTRY_COMPARE(alpha_state.remove_calls.load(), 1);
    QCOMPARE(beta_state.remove_calls.load(), 0);
    QCOMPARE(selected_spy.count(), 1);
    QCOMPARE(load_state_spy.count(), 1);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toBool(), false);
    QCOMPARE(signal_order, QStringList({"selectedWalletChanged", "openWalletsChanged", "walletLoadStateChanged"}));
    QCOMPARE(manager.selectedWallet()->name(), QString{"beta_wallet"});
    QCOMPARE(manager.openWallets(), QList<QObject*>({beta_model}));
    QVERIFY(manager.isWalletLoaded());
    QVERIFY(!manager.isWalletOpen("alpha_wallet"));
    QVERIFY(manager.isWalletOpen("beta_wallet"));
}

void WalletManagerTests::initializedManagerClosesNonSelectedWalletWithoutChangingSelection()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy selected_spy(&manager, &WalletManager::selectedWalletChanged);
    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);

    manager.closeWallet("beta_wallet");

    QCOMPARE(alpha_state.remove_calls.load(), 0);
    QTRY_COMPARE(beta_state.remove_calls.load(), 1);
    QCOMPARE(selected_spy.count(), 0);
    QCOMPARE(load_state_spy.count(), 1);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"beta_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toBool(), false);
    QCOMPARE(manager.selectedWallet()->name(), QString{"alpha_wallet"});
    QVERIFY(manager.isWalletLoaded());
    QVERIFY(manager.isWalletOpen("alpha_wallet"));
    QVERIFY(!manager.isWalletOpen("beta_wallet"));
}

void WalletManagerTests::reopeningRetiringWalletReportsLoadErrorAndSucceedsAfterDrain()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"alpha_wallet", "sqlite"}};
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &state));
        return wallets;
    };
    loader.load_wallet_fn = [&](const std::string& name, std::vector<bilingual_str>&) -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        return std::unique_ptr<interfaces::Wallet>{std::make_unique<FakeWallet>(name, &state)};
    };
    ConfigureExpectedManagerInitialization(node, loader);
    QSemaphore entered, release;
    DrainingWalletManager manager{node};
    WalletListModel list{manager.testSession().session, manager.testSession().preferences};
    list.listWalletDir();
    QTRY_VERIFY(list.walletDirLoaded());
    connect(&manager, &WalletManager::walletLoadStateChanged, &list, &WalletListModel::setWalletLoadState);
    manager.initialize();
    const auto row = list.index(0);
    QCOMPARE(list.data(row, WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::Open));

    const auto session = manager.selectedWallet()->walletSession();
    QSignalSpy retired{manager.selectedWallet(), &WalletQmlModel::shutdownFinished};
    QVERIFY(session->post([&](interfaces::Wallet&) { entered.release(); release.acquire(); }));
    const auto release_on_exit = qScopeGuard([&] { release.release(); });
    QTRY_VERIFY(entered.available() > 0);
    manager.closeWallet("alpha_wallet");
    QVERIFY(!manager.isWalletOpen("alpha_wallet"));
    QCOMPARE(list.data(row, WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::Closed));

    for (int attempt = 0; attempt < 2; ++attempt) {
        manager.setSelectedWallet("alpha_wallet", "sqlite");
        QCOMPARE(loader.load_wallet_calls, 0);
        QCOMPARE(list.data(row, WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::LoadError));
        QCOMPARE(list.data(row, WalletListModel::ErrorMessageRole).toString(), QStringLiteral("This wallet is still closing."));
        QCOMPARE(manager.walletLoadError(), list.data(row, WalletListModel::ErrorMessageRole).toString());
    }

    release.release();
    QTRY_COMPARE(retired.size(), 1);
    QVERIFY(session->isClosing());
    QSignalSpy loaded{&manager, &WalletManager::walletLoadSucceeded};
    manager.setSelectedWallet("alpha_wallet", "sqlite");
    QCOMPARE(list.data(row, WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::Loading));
    QTRY_COMPARE(loaded.size(), 1);
    QCOMPARE(loader.load_wallet_calls, 1);
    QVERIFY(manager.isWalletOpen("alpha_wallet"));
    QCOMPARE(list.data(row, WalletListModel::LoadStateRole).toInt(), static_cast<int>(WalletListModel::LoadState::Open));
    QVERIFY(list.data(row, WalletListModel::ErrorMessageRole).toString().isEmpty());
    QVERIFY(manager.walletLoadError().isEmpty());
}

void WalletManagerTests::initializedManagerEmitsWalletLoadStateChanged()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);

    manager.initialize();

    QCOMPARE(load_state_spy.count(), 2);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toBool(), true);
    QCOMPARE(load_state_spy.at(1).at(0).toString(), QString{"beta_wallet"});
    QCOMPARE(load_state_spy.at(1).at(1).toBool(), true);
    QCOMPARE(loader.list_wallet_dir_calls.load(), 1);
    QCOMPARE(manager.walletNameAvailabilityError("new_wallet"), QString{});
    QCOMPARE(loader.list_wallet_dir_calls.load(), 1);
}

void WalletManagerTests::initializedManagerHandlesExternalWalletUnload()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QTRY_VERIFY(alpha_state.hasUnload());
    QSignalSpy selected_spy(&manager, &WalletManager::selectedWalletChanged);
    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);
    WalletQmlModel* alpha_model = manager.selectedWallet();
    QVERIFY(alpha_model->available());
    QSignalSpy available_spy(alpha_model, &WalletQmlModel::availableChanged);

    alpha_state.notifyUnload();

    // Actions are refused from the moment the backend reports the unload,
    // before the GUI thread hears about it or drops the wallet.
    QVERIFY(!alpha_model->available());
    QVERIFY(manager.isWalletOpen("alpha_wallet"));
    QVERIFY(!alpha_model->backupWallet(QStringLiteral("/nonexistent/alpha.bak")));
    QCOMPARE(alpha_model->settingsError(), QString{"This wallet is closing."});
    QTRY_COMPARE(available_spy.count(), 1);

    QTRY_COMPARE(load_state_spy.count(), 1);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toBool(), false);
    QCOMPARE(selected_spy.count(), 1);
    QCOMPARE(manager.selectedWallet()->name(), QString{"beta_wallet"});
    QVERIFY(!manager.isWalletOpen("alpha_wallet"));
    QVERIFY(manager.isWalletOpen("beta_wallet"));
    QVERIFY(manager.isWalletLoaded());
    QCOMPARE(alpha_state.remove_calls.load(), 0);
    QCOMPARE(beta_state.remove_calls.load(), 0);
}

void WalletManagerTests::initializedManagerUnloadWalletsClearsSelectionAndOpenWallets()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy selected_spy(&manager, &WalletManager::selectedWalletChanged);
    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);

    manager.unloadWallets();

    QCOMPARE(selected_spy.count(), 1);
    QCOMPARE(load_state_spy.count(), 2);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toBool(), false);
    QCOMPARE(load_state_spy.at(1).at(0).toString(), QString{"beta_wallet"});
    QCOMPARE(load_state_spy.at(1).at(1).toBool(), false);
    QCOMPARE(manager.selectedWallet()->name(), QString{});
    QVERIFY(!manager.isWalletOpen("alpha_wallet"));
    QVERIFY(!manager.isWalletOpen("beta_wallet"));
    QCOMPARE(alpha_state.remove_calls.load(), 0);
    QCOMPARE(beta_state.remove_calls.load(), 0);
}

void WalletManagerTests::initializedManagerEmitsLoadingThenLoadErrorOnFailedLoad()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"alpha_wallet", "sqlite"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QSignalSpy load_state_spy(&manager, &WalletManager::walletLoadStateChanged);
    QSignalSpy load_error_spy(&manager, &WalletManager::walletLoadErrorChanged);
    manager.setSelectedWallet("alpha_wallet", "sqlite");

    // FakeWalletLoader::loadWallet() defaults to returning an error, so
    // startWalletLoad must emit Loading synchronously and LoadError once the
    // worker completes.
    QTRY_COMPARE_WITH_TIMEOUT(load_state_spy.count(), 2, 5000);
    QCOMPARE(load_state_spy.at(0).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(0).at(1).toInt(),
             static_cast<int>(WalletListModel::LoadState::Loading));
    QCOMPARE(load_state_spy.at(0).at(2).toString(), QString{});

    QCOMPARE(load_state_spy.at(1).at(0).toString(), QString{"alpha_wallet"});
    QCOMPARE(load_state_spy.at(1).at(1).toInt(),
             static_cast<int>(WalletListModel::LoadState::LoadError));
    QVERIFY(!load_state_spy.at(1).at(2).toString().isEmpty());

    QVERIFY(load_error_spy.count() >= 1);
    QVERIFY(!manager.walletLoadInProgress());
}

void WalletManagerTests::publishOpenWalletsInfoEmitsWalletInfoChangedForEachOpenWallet()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    alpha_state.balance = 13900000000LL;
    beta_state.balance = 1;
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    manager.setSelectedWallet("alpha_wallet", "sqlite");
    manager.setSelectedWallet("beta_wallet", "sqlite");
    QSignalSpy info_spy(&manager, &WalletManager::walletInfoChanged);
    manager.publishOpenWalletsInfo();

    QCOMPARE(info_spy.count(), 2);
    QStringList names;
    names << info_spy.at(0).at(0).toString() << info_spy.at(1).at(0).toString();
    names.sort();
    QCOMPARE(names, QStringList({"alpha_wallet", "beta_wallet"}));
    const auto verify_raw_balances = [&info_spy]() {
        QCOMPARE(info_spy.count(), 2);
        for (const auto& args : info_spy) {
            QCOMPARE(args.at(1).metaType().id(), QMetaType::LongLong);
            QCOMPARE(args.at(1).toLongLong(), args.at(0).toString() == "alpha_wallet" ? 13900000000LL : 1LL);
        }
    };
    verify_raw_balances();
    manager.setSelectedWallet("alpha_wallet", "sqlite");
    manager.selectedWallet()->setDisplayUnit(3);
    manager.setSelectedWallet("beta_wallet", "sqlite");
    info_spy.clear();
    manager.publishOpenWalletsInfo();
    verify_raw_balances();
}

void WalletManagerTests::walletNameAvailabilityErrorRejectsEmptyAndWhitespace()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QCOMPARE(manager.walletNameAvailabilityError(""), QString{"Enter a wallet name."});
    QCOMPARE(manager.walletNameAvailabilityError("   "), QString{"Enter a wallet name."});
    QCOMPARE(manager.walletNameAvailabilityError("\t\n"), QString{"Enter a wallet name."});
}

void WalletManagerTests::walletNameAvailabilityErrorRejectsExistingNameWithSurroundingWhitespace()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"alpha_wallet", "sqlite"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QCOMPARE(manager.walletNameAvailabilityError("alpha_wallet"),
             QString{"A wallet with this name already exists"});
    QCOMPARE(manager.walletNameAvailabilityError("  alpha_wallet  "),
             QString{"A wallet with this name already exists"});
    QCOMPARE(manager.walletNameAvailabilityError("ALPHA_WALLET"),
             QString{"A wallet with this name already exists"});
}

void WalletManagerTests::walletNameAvailabilityErrorReturnsEmptyForAvailableName()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"alpha_wallet", "sqlite"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QCOMPARE(manager.walletNameAvailabilityError("brand_new_wallet"), QString{});
}

void WalletManagerTests::openWalletLocationOpensWalletDirectory()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    QTemporaryDir wallet_dir;
    QVERIFY(wallet_dir.isValid());
    QVERIFY(QDir{wallet_dir.path()}.mkpath("created_wallet"));
    loader.wallet_dir = wallet_dir.path().toStdString();
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("created_wallet", &wallet_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QVERIFY(manager.openWalletLocation(manager.selectedWallet()));
    QCOMPARE(manager.urlOpener().openedUrls().size(), 1);
    QCOMPARE(manager.urlOpener().lastOpenedUrl().toLocalFile(), QFileInfo{wallet_dir.filePath("created_wallet")}.absoluteFilePath());
    QVERIFY(manager.walletLocationOpenError().isEmpty());
}

void WalletManagerTests::openWalletLocationReportsOpenFailure()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    QTemporaryDir wallet_dir;
    QVERIFY(wallet_dir.isValid());
    QVERIFY(QDir{wallet_dir.path()}.mkpath("created_wallet"));
    loader.wallet_dir = wallet_dir.path().toStdString();
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("created_wallet", &wallet_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    manager.urlOpener().setOpenResult(false);

    QVERIFY(!manager.openWalletLocation(manager.selectedWallet()));
    QCOMPARE(manager.urlOpener().openedUrls().size(), 1);
    QCOMPARE(manager.urlOpener().lastOpenedUrl().toLocalFile(), QFileInfo{wallet_dir.filePath("created_wallet")}.absoluteFilePath());
    QCOMPARE(manager.walletLocationOpenError(), QString{"Could not open wallet file location."});
}

void WalletManagerTests::openWalletLocationReportsMissingWalletPath()
{
    FakeWallet::State wallet_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    QTemporaryDir wallet_dir;
    QVERIFY(wallet_dir.isValid());
    loader.wallet_dir = wallet_dir.path().toStdString();
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("missing_wallet", &wallet_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();

    QVERIFY(!manager.openWalletLocation(manager.selectedWallet()));
    QVERIFY(manager.urlOpener().openedUrls().isEmpty());
    QCOMPARE(manager.walletLocationOpenError(), QString{"Wallet file not found: %1"}.arg(QFileInfo{wallet_dir.filePath("missing_wallet")}.absoluteFilePath()));
}

void WalletManagerTests::openWalletLocationReportsMissingWallet()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    DrainingWalletManager manager(node);

    QVERIFY(!manager.openWalletLocation(nullptr));
    QCOMPARE(manager.walletLocationOpenError(), QString{"No wallet file is available to view."});
}

void WalletManagerTests::openWalletsModelTracksOpenUnloadAndCloseIncrementally()
{
    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    FakeWallet::State gamma_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"gamma_wallet", "sqlite"}};
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        wallets.emplace_back(std::make_unique<FakeWallet>("beta_wallet", &beta_state));
        return wallets;
    };
    loader.load_wallet_fn = [&](const std::string& name, std::vector<bilingual_str>&) -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        if (name == "gamma_wallet") {
            return std::unique_ptr<interfaces::Wallet>{std::make_unique<FakeWallet>("gamma_wallet", &gamma_state)};
        }
        return util::Error{Untranslated("Unexpected loadWallet call")};
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    OpenWalletsModel* model = manager.openWalletsModel();
    QVERIFY(model != nullptr);
    QCOMPARE(QQmlEngine::objectOwnership(model), QQmlEngine::CppOwnership);
    QCOMPARE(model->roleNames().value(OpenWalletsModel::WalletRole), QByteArrayLiteral("wallet"));

    QAbstractItemModelTester tester(model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy inserted_spy(model, &QAbstractItemModel::rowsInserted);
    QSignalSpy removed_spy(model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy reset_spy(model, &QAbstractItemModel::modelReset);

    manager.initialize();
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(removed_spy.count(), 0);
    QCOMPARE(inserted_spy.count(), 2);
    QCOMPARE(inserted_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(inserted_spy.at(0).at(2).toInt(), 0);
    QCOMPARE(inserted_spy.at(1).at(1).toInt(), 1);
    QCOMPARE(inserted_spy.at(1).at(2).toInt(), 1);
    QCOMPARE(model->rowCount(), 2);

    auto* alpha_model = model->data(model->index(0, 0), OpenWalletsModel::WalletRole).value<WalletQmlModel*>();
    auto* beta_model = model->data(model->index(1, 0), OpenWalletsModel::WalletRole).value<WalletQmlModel*>();
    QVERIFY(alpha_model != nullptr);
    QVERIFY(beta_model != nullptr);
    QCOMPARE(alpha_model->name(), QStringLiteral("alpha_wallet"));
    QCOMPARE(beta_model->name(), QStringLiteral("beta_wallet"));
    QCOMPARE(QQmlEngine::objectOwnership(alpha_model), QQmlEngine::CppOwnership);
    QCOMPARE(QQmlEngine::objectOwnership(beta_model), QQmlEngine::CppOwnership);

    // Opening another wallet inserts a single row at the end without resetting.
    inserted_spy.clear();
    QSignalSpy load_succeeded(&manager, &WalletManager::walletLoadSucceeded);
    manager.setSelectedWallet("gamma_wallet", "sqlite");
    QTRY_COMPARE_WITH_TIMEOUT(load_succeeded.count(), 1, 5000);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(inserted_spy.count(), 1);
    QCOMPARE(inserted_spy.at(0).at(1).toInt(), 2);
    QCOMPARE(inserted_spy.at(0).at(2).toInt(), 2);
    QCOMPARE(model->rowCount(), 3);
    auto* gamma_model = model->data(model->index(2, 0), OpenWalletsModel::WalletRole).value<WalletQmlModel*>();
    QVERIFY(gamma_model != nullptr);
    QCOMPARE(gamma_model->name(), QStringLiteral("gamma_wallet"));
    QCOMPARE(QQmlEngine::objectOwnership(gamma_model), QQmlEngine::CppOwnership);

    QPersistentModelIndex alpha_index(model->index(0, 0));
    QPersistentModelIndex beta_index(model->index(1, 0));
    QPersistentModelIndex gamma_index(model->index(2, 0));
    QVERIFY(alpha_index.isValid());
    QVERIFY(beta_index.isValid());
    QVERIFY(gamma_index.isValid());

    // External unload removes the wallet immediately when available flips false,
    // before the queued walletUnloaded handler drops it from openWallets.
    QTRY_VERIFY(alpha_state.hasUnload());
    removed_spy.clear();
    bool saw_removed_while_still_open{false};
    QMetaObject::Connection unload_check = QObject::connect(
        model, &QAbstractItemModel::rowsRemoved, &manager,
        [&](const QModelIndex&, int first, int last) {
            if (first == 0 && last == 0 && !alpha_model->available() && manager.isWalletOpen("alpha_wallet")) {
                saw_removed_while_still_open = true;
            }
        });
    alpha_state.notifyUnload();
    QTRY_COMPARE(removed_spy.count(), 1);
    QVERIFY(saw_removed_while_still_open);
    QObject::disconnect(unload_check);
    QTRY_VERIFY(!manager.isWalletOpen("alpha_wallet"));
    QCOMPARE(removed_spy.count(), 1);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(model->rowCount(), 2);
    QVERIFY(!alpha_index.isValid());
    QVERIFY(beta_index.isValid());
    QCOMPARE(beta_index.row(), 0);
    QCOMPARE(model->data(beta_index, OpenWalletsModel::WalletRole).value<WalletQmlModel*>(), beta_model);
    QVERIFY(gamma_index.isValid());
    QCOMPARE(gamma_index.row(), 1);
    QCOMPARE(model->data(gamma_index, OpenWalletsModel::WalletRole).value<WalletQmlModel*>(), gamma_model);

    // Closing the selected wallet updates selection before removing its row.
    manager.setSelectedWallet("beta_wallet", "sqlite");
    QCOMPARE(manager.selectedWallet(), beta_model);
    removed_spy.clear();
    WalletQmlModel* selected_during_remove{nullptr};
    QMetaObject::Connection close_check = QObject::connect(
        model, &QAbstractItemModel::rowsRemoved, &manager,
        [&](const QModelIndex&, int, int) {
            selected_during_remove = manager.selectedWallet();
        });
    manager.closeWallet("beta_wallet");
    QObject::disconnect(close_check);
    QCOMPARE(removed_spy.count(), 1);
    QCOMPARE(removed_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(removed_spy.at(0).at(2).toInt(), 0);
    QCOMPARE(selected_during_remove, gamma_model);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(model->rowCount(), 1);
    QVERIFY(!beta_index.isValid());
    QVERIFY(gamma_index.isValid());
    QCOMPARE(gamma_index.row(), 0);
    QCOMPARE(model->data(gamma_index, OpenWalletsModel::WalletRole).value<WalletQmlModel*>(), gamma_model);

    // WalletManager exposes no UI navigation relay methods or signals.
    const QMetaObject& meta = WalletManager::staticMetaObject;
    QCOMPARE(meta.indexOfMethod("requestOpenWalletSettings(WalletQmlModel*)"), -1);
    QCOMPARE(meta.indexOfMethod("requestOpenReceive(WalletQmlModel*)"), -1);
    QCOMPARE(meta.indexOfMethod("requestClosePaymentRequestDetail(WalletQmlModel*)"), -1);
    QCOMPARE(meta.indexOfSignal("openWalletSettingsRequested(WalletQmlModel*)"), -1);
    QCOMPARE(meta.indexOfSignal("openReceiveRequested(WalletQmlModel*)"), -1);
    QCOMPARE(meta.indexOfSignal("closePaymentRequestDetailRequested(WalletQmlModel*)"), -1);

    // Unloading all wallets removes remaining rows incrementally without reset.
    removed_spy.clear();
    manager.unloadWallets();
    QCOMPARE(removed_spy.count(), 1);
    QCOMPARE(removed_spy.at(0).at(1).toInt(), 0);
    QCOMPARE(removed_spy.at(0).at(2).toInt(), 0);
    QCOMPARE(reset_spy.count(), 0);
    QCOMPARE(model->rowCount(), 0);
}

void WalletManagerTests::backupFileGuardProtectsWalletsFolderAndLoadedWallets()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wallets{dir.filePath(QStringLiteral("wallets"))};
    const QString elsewhere{dir.filePath(QStringLiteral("elsewhere"))};
    QVERIFY(QDir{}.mkpath(wallets));
    QVERIFY(QDir{}.mkpath(elsewhere));

    FakeWallet::State alpha_state;
    FakeWallet::State beta_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = wallets.toStdString();
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> loaded;
        loaded.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        loaded.emplace_back(std::make_unique<FakeWallet>(elsewhere.toStdString(), &beta_state));
        return loaded;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    WalletQmlModel* alpha = manager.selectedWallet();
    QVERIFY(alpha && alpha->backup());
    QCOMPARE(alpha->name(), QStringLiteral("alpha_wallet"));

    QSignalSpy finished{alpha->backup(), &WalletBackupModel::saveFinished};
    // Saving into the wallets folder is refused.
    QVERIFY(alpha->backup()->backupWallet(QDir{wallets}.filePath(QStringLiteral("copy.bak"))));
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).toBool(), false);
    QVERIFY(finished.at(0).at(3).toString().contains(QStringLiteral("wallets folder")));

    // Saving into another loaded wallet's folder outside wallets dir is refused.
    QVERIFY(alpha->backup()->backupWallet(QDir{elsewhere}.filePath(QStringLiteral("wallet.dat"))));
    QTRY_COMPARE(finished.count(), 2);
    QCOMPARE(finished.at(1).at(0).toBool(), false);
    QVERIFY(finished.at(1).at(3).toString().contains(QStringLiteral("wallets folder")));

    // Saving to a sibling outside protected folders passes screening.
    QVERIFY(alpha->backup()->backupWallet(dir.filePath(QStringLiteral("copy.bak"))));
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(!finished.at(2).at(3).toString().contains(QStringLiteral("wallets folder")));
}

void WalletManagerTests::backupFileGuardProtectsWalletFolderEndingInASpace()
{
#ifdef Q_OS_WIN
    QSKIP("Windows folder names can't end in a space.");
#else
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wallets{dir.filePath(QStringLiteral("wallets"))};
    const QString spaced{dir.filePath(QStringLiteral("external "))};
    QVERIFY(QDir{}.mkpath(wallets));
    QVERIFY(QDir{}.mkpath(spaced));
    QVERIFY(QDir{}.mkpath(dir.filePath(QStringLiteral("external"))));

    FakeWallet::State alpha_state;
    FakeWallet::State spaced_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = wallets.toStdString();
    loader.get_wallets_fn = [&]() {
        std::vector<std::unique_ptr<interfaces::Wallet>> loaded;
        loaded.emplace_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        loaded.emplace_back(std::make_unique<FakeWallet>(spaced.toStdString(), &spaced_state));
        return loaded;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QVERIFY(manager.isWalletOpen(spaced));
    WalletQmlModel* alpha = manager.selectedWallet();
    QVERIFY(alpha && alpha->backup());

    QSignalSpy finished{alpha->backup(), &WalletBackupModel::saveFinished};
    QVERIFY(alpha->backup()->backupWallet(QDir{spaced}.filePath(QStringLiteral("wallet.dat"))));
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).toBool(), false);
    QVERIFY(finished.at(0).at(3).toString().contains(QStringLiteral("wallets folder")));

    // Sibling without trailing space is not blocked as a protected directory.
    QVERIFY(alpha->backup()->backupWallet(dir.filePath(QStringLiteral("external/copy.bak"))));
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(!finished.at(1).at(3).toString().contains(QStringLiteral("wallets folder")));
#endif
}

void WalletManagerTests::loadWalletCallbackDefersHeavyPreparationOffCoreCallback()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    ManualExecutor manager_executor;
    ManualExecutor preferences_executor;
    NodeSession node_session{manager_executor, node};
    PreferencesStore preferences{preferences_executor};
    FakeUrlOpener url_opener;
    WalletManager manager{node_session, preferences, url_opener};
    manager.initialize();
    manager_executor.drain();
    preferences_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(manager.initialized());
    QVERIFY(loader.captured_load_wallet_fn);
    QCOMPARE(preferences_executor.pending(), size_t{0});

    std::atomic_bool heavy_called{false};
    struct RecordingWallet : FakeWallet {
        std::atomic_bool& heavy;
        RecordingWallet(State* state, std::atomic_bool& heavy)
            : FakeWallet("deferred_wallet", state), heavy(heavy) {}
        bool isCrypted() override { heavy = true; return false; }
        bool isLocked() override { heavy = true; return false; }
        CAmount getBalance() override { heavy = true; return 0; }
        CAmount getAvailableBalance(const wallet::CCoinControl&) override { heavy = true; return 0; }
        bool canGetAddresses() override { heavy = true; return true; }
        bool taprootEnabled() override { heavy = true; return true; }
        OutputType getDefaultAddressType() override { heavy = true; return OutputType::BECH32; }
        wallet::CWallet* wallet() override { heavy = true; return nullptr; }
    };

    loader.captured_load_wallet_fn(std::make_unique<RecordingWallet>(&state, heavy_called));
    QVERIFY(!heavy_called.load());
    QCOMPARE(preferences_executor.pending(), size_t{0});
    QVERIFY(state.hasUnload());
    QVERIFY(!manager.isWalletOpen("deferred_wallet"));

    manager_executor.drain();
    QCOMPARE(preferences_executor.pending(), size_t{1});
    QCoreApplication::processEvents();
    preferences_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(heavy_called.load());
    QVERIFY(manager.isWalletOpen("deferred_wallet"));

    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    for (int i = 0; i < 4 && drained.empty(); ++i) {
        manager_executor.drain();
        preferences_executor.drain();
        QCoreApplication::processEvents();
    }
    QCOMPARE(drained.size(), 1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void WalletManagerTests::shutdownWaitsForDelayedInitializationGuiCallbackAndCleansUp()
{
    struct InitHandlerLoader : FakeWalletLoader {
        std::atomic_bool disconnected{false};
        std::unique_ptr<interfaces::Handler> handleLoadWallet(LoadWalletFn fn) override
        {
            ++handle_load_wallet_calls;
            captured_load_wallet_fn = std::move(fn);
            return interfaces::MakeCleanupHandler([this] { disconnected = true; });
        }
    };
    struct Probe { std::atomic_bool destroyed{false}; };
    const auto probe = std::make_shared<Probe>();
    struct TrackedWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        TrackedWallet(State* state, std::shared_ptr<Probe> probe)
            : FakeWallet("init_wallet", state), probe(std::move(probe)) {}
        ~TrackedWallet() override { probe->destroyed = true; }
    };

    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    InitHandlerLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.push_back(std::make_unique<TrackedWallet>(&state, probe));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    ManualExecutor manager_executor;
    ManualExecutor preferences_executor;
    NodeSession node_session{manager_executor, node};
    PreferencesStore preferences{preferences_executor};
    FakeUrlOpener url_opener;
    WalletManager manager{node_session, preferences, url_opener};

    manager.initialize();
    manager_executor.drain();
    // Intentionally do not process GUI events yet so initialize()'s PostToGui is delayed.
    QVERIFY(!manager.initialized());

    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    manager_executor.drain();
    QVERIFY(drained.empty());
    QVERIFY(loader.disconnected.load());
    QVERIFY(probe->destroyed.load());

    QCoreApplication::processEvents();
    manager_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(drained.empty());

    preferences_executor.drain();
    QCoreApplication::processEvents();
    preferences_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(drained.size(), 1);
    QVERIFY(!manager.initialized());
    QVERIFY(manager.openWallets().isEmpty());
    QVERIFY(!manager.isWalletOpen("init_wallet"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void WalletManagerTests::acceptedLoadCompletingAfterClosureRetiresWithoutPublishing()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    loader.wallet_dir_entries = {{"late-load", "sqlite"}};

    struct Probe {
        QSemaphore load_entered, load_release, dtor_entered, dtor_release;
        std::atomic_bool destroyed{false}, off_gui{false};
    };
    const auto probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    struct BlockingDtorWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        BlockingDtorWallet(State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet("late-load", state), probe(std::move(probe)), gui(gui) {}
        ~BlockingDtorWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->dtor_entered.release();
            probe->dtor_release.acquire();
            probe->destroyed = true;
        }
    };
    const auto unblock = qScopeGuard([probe] {
        probe->load_release.release();
        probe->dtor_release.release();
    });
    loader.load_wallet_fn = [&, probe, gui_thread](const std::string&, std::vector<bilingual_str>&) -> util::Result<std::unique_ptr<interfaces::Wallet>> {
        probe->load_entered.release();
        probe->load_release.acquire();
        return std::unique_ptr<interfaces::Wallet>{std::make_unique<BlockingDtorWallet>(&state, probe, gui_thread)};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy loaded_spy{&manager, &WalletManager::walletLoadSucceeded};
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};

    manager.setSelectedWallet("late-load", "sqlite");
    QTRY_VERIFY_WITH_TIMEOUT(probe->load_entered.available() > 0, 5000);

    manager.beginShutdown();
    probe->load_release.release();
    QTRY_VERIFY_WITH_TIMEOUT(probe->dtor_entered.available() > 0, 5000);

    bool heartbeat{false};
    QTimer::singleShot(0, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(drained.empty());

    probe->dtor_release.release();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
    QVERIFY(!manager.isWalletOpen("late-load"));
    QCOMPARE(loaded_spy.count(), 0);
}

void WalletManagerTests::earlyUnloadBeforeAdoptionRetiresWalletWithoutPublishing()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    struct Probe {
        QSemaphore prep_entered, prep_release;
        std::atomic_bool destroyed{false}, off_gui{false};
    };
    const auto probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    const auto unblock = qScopeGuard([probe] { probe->prep_release.release(); });
    struct EarlyUnloadWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        EarlyUnloadWallet(State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet("early-unload", state), probe(std::move(probe)), gui(gui) {}
        CAmount getBalance() override
        {
            probe->prep_entered.release();
            probe->prep_release.acquire();
            return 0;
        }
        ~EarlyUnloadWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->destroyed = true;
        }
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy open_wallets_spy{&manager, &WalletManager::openWalletsChanged};

    QVERIFY(loader.captured_load_wallet_fn);
    loader.captured_load_wallet_fn(std::make_unique<EarlyUnloadWallet>(&state, probe, gui_thread));
    QTRY_VERIFY_WITH_TIMEOUT(probe->prep_entered.available() > 0, 5000);
    QVERIFY(state.hasUnload());

    state.notifyUnload();
    probe->prep_release.release();
    QTRY_VERIFY_WITH_TIMEOUT(probe->destroyed.load(), 5000);
    QVERIFY(probe->off_gui.load());

    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(!manager.isWalletOpen("early-unload"));
    QVERIFY(manager.openWallets().isEmpty());
    QCOMPARE(open_wallets_spy.count(), 0);
}

void WalletManagerTests::migrationRollbackWithoutShutdownUnblocksViaEarlyUnload()
{
    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};

    struct Probe {
        QSemaphore rollback_unblocked;
        std::atomic_bool destroyed{false}, off_gui{false}, unblocked{false};
    };
    const auto probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    struct RollbackWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        RollbackWallet(State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet("legacy_wallet_watchonly", state), probe(std::move(probe)), gui(gui) {}
        ~RollbackWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->destroyed = true;
            probe->rollback_unblocked.release();
        }
    };
    loader.migrate_wallet_fn = [&, probe, gui_thread](const std::string&, const SecureString&, bool) -> util::Result<interfaces::WalletMigrationResult> {
        loader.captured_load_wallet_fn(std::make_unique<RollbackWallet>(&state, probe, gui_thread));
        state.notifyUnload();
        probe->unblocked = probe->rollback_unblocked.tryAcquire(1, 5000);
        return util::Error{Untranslated("Migration rolled back")};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy migration_failed{&manager, &WalletManager::walletMigrationFailed};

    manager.migrateWallet("legacy_wallet", "");
    QTRY_COMPARE_WITH_TIMEOUT(migration_failed.count(), 1, 5000);
    QVERIFY(probe->unblocked.load());
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
    QVERIFY(!manager.isWalletOpen("legacy_wallet_watchonly"));
}

void WalletManagerTests::duplicateWalletLoadRetiresDuplicateOffGuiAndDrains()
{
    FakeWallet::State alpha_state;
    FakeWallet::State duplicate_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.get_wallets_fn = [&] {
        std::vector<std::unique_ptr<interfaces::Wallet>> wallets;
        wallets.push_back(std::make_unique<FakeWallet>("alpha_wallet", &alpha_state));
        return wallets;
    };
    ConfigureExpectedManagerInitialization(node, loader);

    struct Probe {
        QSemaphore dtor_entered, dtor_release;
        std::atomic_bool destroyed{false}, off_gui{false};
    };
    const auto probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    const auto unblock = qScopeGuard([probe] { probe->dtor_release.release(); });
    struct DuplicateWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        DuplicateWallet(State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet("alpha_wallet", state), probe(std::move(probe)), gui(gui) {}
        ~DuplicateWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->dtor_entered.release();
            probe->dtor_release.acquire();
            probe->destroyed = true;
        }
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QCOMPARE(manager.openWallets().size(), 1);

    loader.captured_load_wallet_fn(std::make_unique<DuplicateWallet>(&duplicate_state, probe, gui_thread));
    QTRY_VERIFY_WITH_TIMEOUT(probe->dtor_entered.available() > 0, 5000);
    QCOMPARE(manager.openWallets().size(), 1);

    QSignalSpy drained{&manager, &WalletManager::walletsDrained};
    manager.beginShutdown();
    bool heartbeat{false};
    QTimer::singleShot(0, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(drained.empty());

    probe->dtor_release.release();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
}

void WalletManagerTests::lateNotificationAfterFailedWatchOnlyCreateNeverPublishes()
{
    FakeWallet::State returned_state;
    FakeWallet::State notified_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    struct Probe { std::atomic_bool destroyed{false}, off_gui{false}; };
    const auto notified_probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    struct NotifiedWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        NotifiedWallet(const std::string& name, State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet(name, state), probe(std::move(probe)), gui(gui) {}
        ~NotifiedWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->destroyed = true;
        }
    };

    loader.create_wallet_fn = [&, notified_probe, gui_thread](const std::string& name,
                                                              const SecureString&,
                                                              uint64_t,
                                                              std::vector<bilingual_str>&) {
        loader.captured_load_wallet_fn(std::make_unique<NotifiedWallet>(name, &notified_state, notified_probe, gui_thread));
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &returned_state)};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy create_spy{&manager, &WalletManager::walletCreateSucceeded};
    QSignalSpy error_spy{&manager, &WalletManager::walletLoadErrorChanged};

    manager.createWatchOnlyWallet("watch_only", VALID_XPUB, 0, "bech32");
    QTRY_COMPARE_WITH_TIMEOUT(error_spy.count(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!manager.walletLoadInProgress(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(notified_probe->destroyed.load(), 5000);
    QVERIFY(notified_probe->off_gui.load());
    QCOMPARE(returned_state.remove_calls.load(), 1);
    QVERIFY(!manager.isWalletLoaded());
    QVERIFY(!manager.isWalletOpen("watch_only"));
    QCOMPARE(create_spy.count(), 0);
}

void WalletManagerTests::watchOnlyCreateCompletingDuringShutdownRetiresSessionBeforeDrain()
{
    FakeWallet::State state;
    state.import_succeeds = true;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    struct Probe {
        QSemaphore import_entered, import_release, dtor_entered, dtor_release;
        std::atomic_bool destroyed{false}, off_gui{false};
    };
    const auto probe = std::make_shared<Probe>();
    const auto gui_thread = QThread::currentThread();
    const auto unblock = qScopeGuard([probe] {
        probe->import_release.release();
        probe->dtor_release.release();
    });
    state.on_import = [probe] {
        probe->import_entered.release();
        probe->import_release.acquire();
    };
    struct BlockingDtorWallet : FakeWallet {
        std::shared_ptr<Probe> probe;
        QThread* gui;
        BlockingDtorWallet(const std::string& name, State* state, std::shared_ptr<Probe> probe, QThread* gui)
            : FakeWallet(name, state), probe(std::move(probe)), gui(gui) {}
        ~BlockingDtorWallet() override
        {
            probe->off_gui = QThread::currentThread() != gui;
            probe->dtor_entered.release();
            probe->dtor_release.acquire();
            probe->destroyed = true;
        }
    };

    loader.create_wallet_fn = [&, probe, gui_thread](const std::string& name,
                                                     const SecureString&,
                                                     uint64_t,
                                                     std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<BlockingDtorWallet>(name, &state, probe, gui_thread)};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy create_spy{&manager, &WalletManager::walletCreateSucceeded};
    QSignalSpy drained{&manager, &WalletManager::walletsDrained};

    manager.createWatchOnlyWallet("watch_only", VALID_XPUB, 0, "bech32");
    QTRY_VERIFY_WITH_TIMEOUT(probe->import_entered.available() > 0, 5000);

    manager.beginShutdown();
    probe->import_release.release();
    QTRY_VERIFY_WITH_TIMEOUT(probe->dtor_entered.available() > 0, 5000);

    bool heartbeat{false};
    QTimer::singleShot(0, &manager, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(drained.empty());

    probe->dtor_release.release();
    QTRY_COMPARE_WITH_TIMEOUT(drained.size(), 1, 5000);
    QVERIFY(probe->destroyed.load());
    QVERIFY(probe->off_gui.load());
    QVERIFY(!manager.isWalletOpen("watch_only"));
    QCOMPARE(create_spy.count(), 0);
}

void WalletManagerTests::walletPreferencesShutdownConcurrentWithInitialLoad()
{
    ManualExecutor executor;
    PreferencesStore store{executor};
    WalletPreferences prefs{QStringLiteral("concurrent_prefs"), store};
    bool ready_called{false};
    prefs.whenReady([&ready_called] { ready_called = true; });
    QVERIFY(!prefs.isReady());

    // Simulate initial worker load posting GUI delivery concurrently with
    // beginShutdown() invoked from a worker thread.
    std::thread worker([&prefs] { prefs.beginShutdown(); });
    executor.drain();
    worker.join();
    QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);

    QVERIFY(prefs.isReady());
    QVERIFY(!ready_called);
    bool late_called{false};
    prefs.whenReady([&late_called] { late_called = true; });
    QVERIFY(!late_called);
}

void WalletManagerTests::rescanControlCancelAndDelayedAbortDetach()
{
    // Cancel before attach prevents late attachment and marks cancelled.
    RescanControl cancelled_first;
    cancelled_first.cancel();
    QVERIFY(cancelled_first.cancelled());
    QVERIFY(!cancelled_first.attach([] {}));

    // Repeated cancel invokes abort at most once and exposes cancelled() inside abort().
    RescanControl repeated;
    int abort_calls{0};
    bool saw_cancelled{false};
    QVERIFY(repeated.attach([&] {
        ++abort_calls;
        saw_cancelled = repeated.cancelled();
    }));
    repeated.cancel();
    repeated.cancel();
    QCOMPARE(abort_calls, 1);
    QVERIFY(saw_cancelled);
    QVERIFY(repeated.cancelled());
    QVERIFY(!repeated.attach([] {}));

    // Verify detach() from another thread waits until an in-flight abort() finishes.
    RescanControl concurrent;
    QSemaphore abort_entered;
    QSemaphore allow_abort_exit;
    QSemaphore detacher_entered;
    QSemaphore detach_done;
    std::atomic_bool abort_finished{false};
    std::atomic_bool detach_returned{false};
    std::atomic_bool abort_finished_when_detach_returned{false};
    std::atomic_bool saw_detach_done_in_abort{false};
    QVERIFY(concurrent.attach([&] {
        abort_entered.release();
        allow_abort_exit.acquire();
        saw_detach_done_in_abort.store(detach_returned.load(std::memory_order_acquire), std::memory_order_release);
        abort_finished.store(true, std::memory_order_release);
    }));
    std::thread canceller([&] { concurrent.cancel(); });
    std::thread detacher;
    const auto cleanup = qScopeGuard([&] {
        allow_abort_exit.release();
        if (canceller.joinable()) canceller.join();
        if (detacher.joinable()) detacher.join();
    });
    QVERIFY(abort_entered.tryAcquire(1, 5000));
    detacher = std::thread([&] {
        detacher_entered.release();
        concurrent.detach();
        detach_returned.store(true, std::memory_order_release);
        abort_finished_when_detach_returned.store(abort_finished.load(std::memory_order_acquire), std::memory_order_release);
        detach_done.release();
    });
    QVERIFY(detacher_entered.tryAcquire(1, 5000));
    allow_abort_exit.release();
    QVERIFY(detach_done.tryAcquire(1, 5000));
    canceller.join();
    detacher.join();
    QVERIFY(abort_finished.load(std::memory_order_acquire));
    QVERIFY(abort_finished_when_detach_returned.load(std::memory_order_acquire));
    QVERIFY(!saw_detach_done_in_abort.load(std::memory_order_acquire));
}

void WalletManagerTests::createWhileBusyEmitsRepeatableFailureSignals()
{
    FakeWallet::State imported_state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    ConfigureExpectedManagerInitialization(node, loader);

    QTemporaryDir backup_dir;
    QVERIFY(backup_dir.isValid());
    const QString backup_path = backup_dir.filePath("busy.dat");
    QFile backup_file(backup_path);
    QVERIFY(backup_file.open(QIODevice::WriteOnly));
    backup_file.close();

    QSemaphore restore_started;
    QSemaphore allow_restore_return;
    DrainingWalletManager manager(node);
    manager.initialize();
    const auto unblock_restore = qScopeGuard([&] {
        if (allow_restore_return.available() == 0) allow_restore_return.release();
    });
    loader.restore_wallet_fn = [&] {
        restore_started.release();
        allow_restore_return.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>("busy", &imported_state)};
    };

    QSignalSpy busy_spy(&manager, &WalletManager::walletOperationInProgressChanged);
    QSignalSpy create_failed_spy(&manager, &WalletManager::walletCreateFailed);
    QSignalSpy load_failed_spy(&manager, &WalletManager::walletLoadFailed);
    QSignalSpy import_spy(&manager, &WalletManager::walletImportSucceeded);

    QVERIFY(!manager.walletOperationInProgress());
    QVERIFY(manager.importWallet(backup_path));
    QVERIFY(restore_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletOperationInProgress());
    QCOMPARE(busy_spy.count(), 1);

    // Busy rejections return false synchronously without mutating active
    // operation state or emitting terminal failure signals.
    QVERIFY(!manager.createSingleSigWallet("first", ""));
    QVERIFY(!manager.createSingleSigWallet("second", ""));
    QCOMPARE(create_failed_spy.count(), 0);
    QVERIFY(manager.walletCreateError().isEmpty());

    QVERIFY(!manager.createWatchOnlyWallet("watch1", VALID_XPUB, 0, "bech32"));
    QVERIFY(!manager.createWatchOnlyWallet("watch2", VALID_XPUB, 0, "bech32"));
    QCOMPARE(load_failed_spy.count(), 0);
    QVERIFY(manager.walletLoadError().isEmpty());

    allow_restore_return.release();
    QTRY_COMPARE_WITH_TIMEOUT(import_spy.count(), 1, 5000);
    QVERIFY(!manager.walletOperationInProgress());
    QCOMPARE(busy_spy.count(), 2);

    // Repeated identical validation failures while idle still emit each time.
    QVERIFY(!manager.createSingleSigWallet("", ""));
    QVERIFY(!manager.createSingleSigWallet("", ""));
    QCOMPARE(create_failed_spy.count(), 2);

    // Retry after failures succeeds.
    loader.create_wallet_fn = [&](const std::string& name, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            std::make_unique<FakeWallet>(name, &imported_state)};
    };
    QSignalSpy create_succeeded_spy(&manager, &WalletManager::walletCreateSucceeded);
    QVERIFY(manager.createSingleSigWallet("retry_ok", ""));
    QTRY_COMPARE_WITH_TIMEOUT(create_succeeded_spy.count(), 1, 5000);
    QVERIFY(!manager.walletOperationInProgress());
    QVERIFY(manager.walletCreateError().isEmpty());
}

void WalletManagerTests::clearStatusDoesNotResetActiveInProgressFlags()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    ConfigureExpectedManagerInitialization(node, loader);

    QSemaphore started;
    QSemaphore release;
    DrainingWalletManager manager(node);
    manager.initialize();
    const auto unblock = qScopeGuard([&] {
        if (release.available() == 0) release.release();
    });
    loader.create_wallet_fn = [&](const std::string&, const SecureString&, uint64_t, std::vector<bilingual_str>&) {
        started.release();
        release.acquire();
        return util::Result<std::unique_ptr<interfaces::Wallet>>{util::Error{Untranslated("boom")}};
    };

    QSignalSpy create_failed(&manager, &WalletManager::walletCreateFailed);
    manager.createSingleSigWallet("slow_wallet", "");
    QVERIFY(started.tryAcquire(1, 5000));
    QVERIFY(manager.walletLoadInProgress());
    manager.clearWalletLoadStatus();
    QVERIFY(manager.walletLoadInProgress());
    QVERIFY(manager.walletOperationInProgress());
    release.release();
    QTRY_COMPARE_WITH_TIMEOUT(create_failed.count(), 1, 5000);
    QVERIFY(!manager.walletLoadInProgress());

    QSemaphore migrate_started;
    QSemaphore migrate_release;
    const auto unblock_migrate = qScopeGuard([&] {
        if (migrate_release.available() == 0) migrate_release.release();
    });
    loader.migrate_wallet_fn = [&](const std::string&, const SecureString&, bool) {
        migrate_started.release();
        migrate_release.acquire();
        return util::Result<interfaces::WalletMigrationResult>{util::Error{Untranslated("failed")}};
    };

    QSignalSpy migrate_failed(&manager, &WalletManager::walletMigrationFailed);
    manager.migrateWallet("legacy_wallet", "secret");
    QVERIFY(migrate_started.tryAcquire(1, 5000));
    QVERIFY(manager.walletMigrationInProgress());
    manager.clearWalletMigrationStatus();
    QVERIFY(manager.walletMigrationInProgress());
    QVERIFY(manager.walletOperationInProgress());
    migrate_release.release();
    QTRY_COMPARE_WITH_TIMEOUT(migrate_failed.count(), 1, 5000);
    QVERIFY(!manager.walletMigrationInProgress());
}

void WalletManagerTests::migrationFailureSetsTypedPassphraseFlag()
{
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir_entries = {{"legacy_wallet", "bdb"}};
    ConfigureExpectedManagerInitialization(node, loader);

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy failed_spy(&manager, &WalletManager::walletMigrationFailed);

    loader.migrate_wallet_fn = [](const std::string&, const SecureString&, bool) {
        bilingual_str err;
        err.original = "Error: The wallet passphrase entered was incorrect.";
        err.translated = "Erreur: mot de passe incorrect.";
        return util::Result<interfaces::WalletMigrationResult>{util::Error{err}};
    };
    manager.migrateWallet("legacy_wallet", "wrong");
    QTRY_COMPARE_WITH_TIMEOUT(failed_spy.count(), 1, 5000);
    QVERIFY(manager.walletMigrationNeedsPassphrase());

    loader.migrate_wallet_fn = [](const std::string&, const SecureString&, bool) {
        return util::Result<interfaces::WalletMigrationResult>{
            util::Error{Untranslated("Error: Unable to make a backup of your wallet")}};
    };
    manager.migrateWallet("legacy_wallet", "secret");
    QTRY_COMPARE_WITH_TIMEOUT(failed_spy.count(), 2, 5000);
    QVERIFY(!manager.walletMigrationNeedsPassphrase());
}

void WalletManagerTests::legacyImportFailureEnablesRestoreAndMigrate()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString backup_path = temp_dir.filePath("legacy_backup.bak");
    {
        QFile f(backup_path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("bdb-stub");
    }

    ArgsManager args;
    args.AddArg("-datadir", "", ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);
    args.AddArg("-settings", "", ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);
    args.AddArg("-wallet", "", ArgsManager::ALLOW_ANY, OptionsCategory::WALLET);
    args.ForceSetArg("-datadir", temp_dir.path().toStdString());
    args.SelectConfigNetwork(ChainTypeToString(ChainType::MAIN));
    node::NodeContext node_context;
    node_context.args = &args;
    auto chain = interfaces::MakeChain(node_context);
    wallet::WalletContext wallet_context;
    wallet_context.args = &args;
    wallet_context.chain = chain.get();

    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = temp_dir.filePath("wallets").toStdString();
    loader.wallet_context = &wallet_context;
    QDir().mkpath(QString::fromStdString(loader.wallet_dir));
    ConfigureExpectedManagerInitialization(node, loader);

    const QString expected_legacy_bak = QString::fromStdString(loader.wallet_dir) + "/legacy_backup_1700000000.legacy.bak";
    bool saw_load_after_restore_true{false};
    bool saw_load_after_restore_false{false};
    loader.restore_wallet_with_args_fn = [&](const fs::path&, const std::string& name, std::vector<bilingual_str>&, bool load_after_restore) {
        if (load_after_restore) {
            saw_load_after_restore_true = true;
            return util::Result<std::unique_ptr<interfaces::Wallet>>{
                util::Error{Untranslated(
                    "Wallet file verification failed. Failed to open database path '/tmp/wallets/legacy_backup'. "
                    "The wallet appears to be a Legacy wallet, please use the wallet migration tool (migratewallet RPC or the GUI option).")}};
        }
        saw_load_after_restore_false = true;
        const QString restored_dir = QString::fromStdString(loader.wallet_dir) + "/" + QString::fromStdString(name);
        QDir().mkpath(restored_dir);
        QFile restored_file(restored_dir + "/wallet.dat");
        if (restored_file.open(QIODevice::WriteOnly)) restored_file.write("bdb-stub");
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::unique_ptr<interfaces::Wallet>{}};
    };
    loader.is_encrypted_fn = [](const std::string&) { return false; };
    loader.migrate_wallet_fn = [&](const std::string& name, const SecureString& pass, bool load_wallet) {
        Q_UNUSED(pass);
        if (!load_wallet) {
            return util::Result<interfaces::WalletMigrationResult>{util::Error{Untranslated("expected load_wallet=true")}};
        }
        QFile bak_file(expected_legacy_bak);
        if (bak_file.open(QIODevice::WriteOnly)) bak_file.write("bdb-backup");
        interfaces::WalletMigrationResult res;
        res.wallet = std::make_unique<FakeWallet>(name, &state);
        res.backup_path = fs::PathFromString(expected_legacy_bak.toStdString());
        return util::Result<interfaces::WalletMigrationResult>{std::move(res)};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy import_failed(&manager, &WalletManager::walletImportFailed);
    QSignalSpy import_succeeded(&manager, &WalletManager::walletImportSucceeded);

    QVERIFY(manager.importWallet(backup_path));
    QTRY_COMPARE_WITH_TIMEOUT(import_failed.count(), 1, 5000);
    QVERIFY(saw_load_after_restore_true);
    QVERIFY(manager.walletImportCanMigrate());
    QCOMPARE(manager.walletImportErrorBackupPath(), backup_path);

    QVERIFY(manager.restoreAndMigrateWallet());
    QTRY_COMPARE_WITH_TIMEOUT(import_succeeded.count(), 1, 5000);
    QVERIFY(saw_load_after_restore_false);
    QVERIFY(!manager.walletImportCanMigrate());
    QVERIFY(manager.walletImportErrorBackupPath().isEmpty());
    QCOMPARE(manager.lastImportedWalletName(), QStringLiteral("legacy_backup"));
    QCOMPARE(manager.lastImportedWalletBackupPath(), expected_legacy_bak);
    QVERIFY(manager.selectedWallet() != nullptr);
    QCOMPARE(manager.selectedWallet()->name(), QStringLiteral("legacy_backup"));

    // Migrated wallet must be registered in settings.json so it reloads on the next start.
    const common::SettingsValue startup_wallets = chain->getRwSetting("wallet");
    QVERIFY(startup_wallets.isArray());
    QCOMPARE(startup_wallets.size(), size_t{1});
    QCOMPARE(QString::fromStdString(startup_wallets[0].get_str()), QStringLiteral("legacy_backup"));
    QVERIFY(QFileInfo::exists(temp_dir.filePath("settings.json")));
}

void WalletManagerTests::restoreAndMigrateEncryptedBackupRequestsPassphraseAndCleansUpOnFailure()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString backup_path = temp_dir.filePath("enc_legacy.bak");
    {
        QFile f(backup_path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("bdb-enc");
    }

    FakeWallet::State state;
    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = temp_dir.filePath("wallets").toStdString();
    QDir().mkpath(QString::fromStdString(loader.wallet_dir));
    ConfigureExpectedManagerInitialization(node, loader);

    // Pre-existing legacy backups must never be deleted by failed migration cleanup.
    const QString preexisting_legacy_bak = QString::fromStdString(loader.wallet_dir) + "/enc_legacy_1000000000.legacy.bak";
    {
        QFile f(preexisting_legacy_bak);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("preexisting-backup");
    }

    const QString restored_dir = QString::fromStdString(loader.wallet_dir) + "/enc_legacy";
    const QString failed_attempt_bak = QString::fromStdString(loader.wallet_dir) + "/enc_legacy_2000000001.legacy.bak";
    const QString success_attempt_bak = QString::fromStdString(loader.wallet_dir) + "/enc_legacy_2000000002.legacy.bak";
    loader.restore_wallet_with_args_fn = [&](const fs::path&, const std::string& name, std::vector<bilingual_str>&, bool load_after_restore) {
        if (load_after_restore) {
            return util::Result<std::unique_ptr<interfaces::Wallet>>{
                util::Error{Untranslated(
                    "Failed to open database path '/tmp/wallets/enc_legacy'. "
                    "The wallet appears to be a Legacy wallet, please use the wallet migration tool (migratewallet RPC or the GUI option).")}};
        }
        const QString dir = QString::fromStdString(loader.wallet_dir) + "/" + QString::fromStdString(name);
        QDir().mkpath(dir);
        QFile restored_file(dir + "/wallet.dat");
        if (restored_file.open(QIODevice::WriteOnly)) restored_file.write("bdb-enc");
        return util::Result<std::unique_ptr<interfaces::Wallet>>{std::unique_ptr<interfaces::Wallet>{}};
    };
    loader.is_encrypted_fn = [](const std::string&) { return true; };
    loader.migrate_wallet_fn = [&](const std::string& name, const SecureString& pass, bool) {
        // Core writes <name>_<timestamp>.legacy.bak before checking the passphrase.
        if (std::string(pass.begin(), pass.end()) != "right-pass") {
            QFile bak_file(failed_attempt_bak);
            if (bak_file.open(QIODevice::WriteOnly)) bak_file.write("failed-attempt-bak");
            bilingual_str err;
            err.original = "Error: The wallet passphrase entered was incorrect.";
            err.translated = err.original;
            return util::Result<interfaces::WalletMigrationResult>{util::Error{err}};
        }
        QFile bak_file(success_attempt_bak);
        if (bak_file.open(QIODevice::WriteOnly)) bak_file.write("success-attempt-bak");
        interfaces::WalletMigrationResult res;
        res.wallet = std::make_unique<FakeWallet>(name, &state);
        res.backup_path = fs::PathFromString(success_attempt_bak.toStdString());
        return util::Result<interfaces::WalletMigrationResult>{std::move(res)};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy pass_req(&manager, &WalletManager::walletImportMigrationPassphraseRequired);
    QSignalSpy mig_failed(&manager, &WalletManager::walletImportMigrationFailed);
    QSignalSpy import_succeeded(&manager, &WalletManager::walletImportSucceeded);

    QVERIFY(manager.restoreAndMigrateWallet(backup_path, ""));
    QTRY_COMPARE_WITH_TIMEOUT(pass_req.count(), 1, 5000);
    QVERIFY(manager.walletMigrationNeedsPassphrase());
    QVERIFY(!QDir(restored_dir).exists());
    QVERIFY(QFileInfo::exists(preexisting_legacy_bak));

    QVERIFY(manager.restoreAndMigrateWallet(backup_path, "wrong-pass"));
    QTRY_COMPARE_WITH_TIMEOUT(mig_failed.count(), 1, 5000);
    QVERIFY(manager.walletMigrationNeedsPassphrase());
    QVERIFY(!QDir(restored_dir).exists());
    QVERIFY(!QFileInfo::exists(failed_attempt_bak));
    QVERIFY(QFileInfo::exists(preexisting_legacy_bak));

    QVERIFY(manager.restoreAndMigrateWallet(backup_path, "right-pass"));
    QTRY_COMPARE_WITH_TIMEOUT(import_succeeded.count(), 1, 5000);
    QVERIFY(QDir(restored_dir).exists());
    QVERIFY(QFileInfo::exists(success_attempt_bak));
    QVERIFY(QFileInfo::exists(preexisting_legacy_bak));
    QCOMPARE(manager.lastImportedWalletName(), QStringLiteral("enc_legacy"));
    QCOMPARE(manager.lastImportedWalletBackupPath(), success_attempt_bak);
}

void WalletManagerTests::restoreAndMigrateCleansUpPartialRestoreWithoutTouchingExistingWallet()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString partial_backup = temp_dir.filePath("partial_legacy.bak");
    const QString clash_backup = temp_dir.filePath("existing_legacy.bak");
    for (const QString& path : {partial_backup, clash_backup}) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("bdb-data");
    }

    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = temp_dir.filePath("wallets").toStdString();
    QDir().mkpath(QString::fromStdString(loader.wallet_dir));
    ConfigureExpectedManagerInitialization(node, loader);

    const QString partial_dir = QString::fromStdString(loader.wallet_dir) + "/partial_legacy";
    const QString existing_dir = QString::fromStdString(loader.wallet_dir) + "/existing_legacy";
    const QString existing_dat = existing_dir + "/wallet.dat";
    QVERIFY(QDir().mkpath(existing_dir));
    {
        QFile f(existing_dat);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("existing-wallet-data");
    }

    loader.restore_wallet_with_args_fn = [&](const fs::path&, const std::string& name, std::vector<bilingual_str>&, bool load_after_restore) {
        Q_UNUSED(load_after_restore);
        if (name == "partial_legacy") {
            // Simulate mid-copy failure (e.g., disk full) leaving a partial wallet.dat.
            QDir().mkpath(partial_dir);
            QFile partial_file(partial_dir + "/wallet.dat");
            if (partial_file.open(QIODevice::WriteOnly)) partial_file.write("truncated");
            return util::Result<std::unique_ptr<interfaces::Wallet>>{
                util::Error{Untranslated("Unexpected exception: No space left on device")}};
        }
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated("Failed to restore wallet. Database file exists in '" + existing_dat.toStdString() + "'.")}};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy mig_failed(&manager, &WalletManager::walletImportMigrationFailed);

    // Newly created partial directory and wallet.dat must be cleaned up on !restored failure.
    QVERIFY(manager.restoreAndMigrateWallet(partial_backup, ""));
    QTRY_COMPARE_WITH_TIMEOUT(mig_failed.count(), 1, 5000);
    QVERIFY(!QFileInfo::exists(partial_dir + "/wallet.dat"));
    QVERIFY(!QDir(partial_dir).exists());

    // Pre-existing wallet must NEVER be deleted on a name-clash !restored failure.
    QVERIFY(manager.restoreAndMigrateWallet(clash_backup, ""));
    QTRY_COMPARE_WITH_TIMEOUT(mig_failed.count(), 2, 5000);
    QVERIFY(QFileInfo::exists(existing_dat));
    QFile verify_existing(existing_dat);
    QVERIFY(verify_existing.open(QIODevice::ReadOnly));
    QCOMPARE(verify_existing.readAll(), QByteArray("existing-wallet-data"));
}

void WalletManagerTests::walletImportCanMigrateIgnoresMigrationSubstringInPath()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString clash_backup = temp_dir.filePath("pre-migration.bak");
    const QString legacy_backup = temp_dir.filePath("real_legacy.bak");
    for (const QString& path : {clash_backup, legacy_backup}) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("wallet-bytes");
    }

    StrictMockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    FakeWalletLoader loader;
    loader.wallet_dir = temp_dir.filePath("wallets").toStdString();
    QDir().mkpath(QString::fromStdString(loader.wallet_dir));
    ConfigureExpectedManagerInitialization(node, loader);

    loader.restore_wallet_with_args_fn = [&](const fs::path&, const std::string& name, std::vector<bilingual_str>&, bool) {
        if (name == "pre-migration") {
            return util::Result<std::unique_ptr<interfaces::Wallet>>{
                util::Error{Untranslated("Failed to restore wallet. Database file exists in '/tmp/wallets/pre-migration/wallet.dat'.")}};
        }
        return util::Result<std::unique_ptr<interfaces::Wallet>>{
            util::Error{Untranslated(
                "Wallet file verification failed. Failed to open database path '/tmp/wallets/real_legacy'. "
                "The wallet appears to be a Legacy wallet, please use the wallet migration tool (migratewallet RPC or the GUI option).")}};
    };

    DrainingWalletManager manager(node);
    manager.initialize();
    QSignalSpy import_failed(&manager, &WalletManager::walletImportFailed);

    // "migrat" inside the wallet path/name must not falsely trigger the migration prompt.
    QVERIFY(manager.importWallet(clash_backup));
    QTRY_COMPARE_WITH_TIMEOUT(import_failed.count(), 1, 5000);
    QVERIFY(!manager.walletImportCanMigrate());
    QCOMPARE(manager.walletImportErrorTitle(), QStringLiteral("A wallet with this name already exists"));

    // Core's actual legacy-wallet error must enable in-app migration.
    QVERIFY(manager.importWallet(legacy_backup));
    QTRY_COMPARE_WITH_TIMEOUT(import_failed.count(), 2, 5000);
    QVERIFY(manager.walletImportCanMigrate());
    QCOMPARE(manager.walletImportErrorTitle(), QStringLiteral("This wallet needs to be migrated"));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletManagerTests)
#else
QTEST_MAIN(WalletManagerTests)
#endif

#include "test_walletmanager.moc"
