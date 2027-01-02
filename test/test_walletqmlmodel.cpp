// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <chainparams.h>
#include <common/args.h>
#include <common/messages.h>
#include <common/signmessage.h>
#include <init.h>
#include <interfaces/handler.h>
#include <interfaces/chain.h>
#include <interfaces/wallet.h>
#include <key.h>
#include <key_io.h>
#include <outputtype.h>
#include <node/context.h>
#include <primitives/transaction.h>
#include <psbt.h>
#include <qml/core_settings.h>
#include <qml/models/activityfilterproxymodel.h>
#include <qml/models/transactionactivitymodel.h>
#include <qml/psbtutil.h>
#include <qml/models/receiverequesthistorymodel.h>
#include <qml/models/sendrecipient.h>
#include <qml/models/sendrecipientslistmodel.h>
#include <qml/models/walletqmlmodel.h>
#include <qml/wallethistory.h>
#include <qml/models/walletqmlmodeltransaction.h>
#include <qml/walletspend.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <test/mocks/manualexecutor.h>
#include <test/mocks/mocknode.h>
#include <test/mocks/mockwallet.h>
#include <test/mocks/testsession.h>
#include <txmempool.h>
#include <validation.h>
#include <wallet/coincontrol.h>
#include <wallet/sqlite.h>
#include <wallet/types.h>
#include <wallet/wallet.h>

#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <QLocale>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>
#include <QtTest/QtTest>

#include <util/rbf.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {
std::unique_ptr<interfaces::Handler> MakeNoopHandler()
{
    return interfaces::MakeCleanupHandler([] {});
}

constexpr auto NON_P2PKH_ADDRESS{"bcrt1qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq3xueyj"};

constexpr auto FEE_ESTIMATE_TIMEOUT_MS{3'000};
constexpr char RECEIVE_ADDRESS_TYPES_SETTING[]{"qml_receive_address_types"};
constexpr char TEST_WALLET_NAME[]{"fake-wallet"};
constexpr char OTHER_WALLET_NAME[]{"other-wallet"};
const auto VALID_MAINNET_ADDRESS = QStringLiteral("1BoatSLRHtKNngkdXEeobR76b53LETtpyT");
const auto VALID_MAINNET_P2SH_ADDRESS = QStringLiteral("3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy");
const auto VALID_REGTEST_ADDRESS = QStringLiteral("bcrt1qdavt4j2sd7dlhqsavtnfxvzppw6k7qy97tmnu9");

class ChainSelectionGuard
{
public:
    explicit ChainSelectionGuard(const ChainType chain_type)
        : m_previous_chain_type{Params().GetChainType()}
    {
        SelectParams(chain_type);
    }

    ~ChainSelectionGuard()
    {
        SelectParams(m_previous_chain_type);
    }

private:
    ChainType m_previous_chain_type;
};

struct FeeEstimateCall {
    unsigned int target;
    bool sign;
    bool selected_inputs;
    std::optional<CAmount> fee_rate;
    size_t recipient_count;
};

struct SelectedCoinEstimateCall {
    unsigned int target;
    bool sign;
    bool expected_coin_selected;
    bool allow_other_inputs;
    size_t selected_count;
};

template <typename T>
class ThreadSafeCallLog
{
public:
    void Append(T call)
    {
        std::lock_guard<std::mutex> lock{m_mutex};
        m_calls.push_back(std::move(call));
    }

    size_t Size() const
    {
        std::lock_guard<std::mutex> lock{m_mutex};
        return m_calls.size();
    }

    std::vector<T> Snapshot() const
    {
        std::lock_guard<std::mutex> lock{m_mutex};
        return m_calls;
    }

private:
    mutable std::mutex m_mutex;
    std::vector<T> m_calls;
};

void CompareFeeEstimateCalls(const std::vector<FeeEstimateCall>& actual, const std::vector<FeeEstimateCall>& expected)
{
    QCOMPARE(actual.size(), expected.size());
    for (size_t index{0}; index < std::min(actual.size(), expected.size()); ++index) {
        QCOMPARE(actual[index].target, expected[index].target);
        QCOMPARE(actual[index].sign, expected[index].sign);
        QCOMPARE(actual[index].selected_inputs, expected[index].selected_inputs);
        QCOMPARE(actual[index].fee_rate.has_value(), expected[index].fee_rate.has_value());
        if (actual[index].fee_rate && expected[index].fee_rate) {
            QCOMPARE(*actual[index].fee_rate, *expected[index].fee_rate);
        }
        QCOMPARE(actual[index].recipient_count, expected[index].recipient_count);
    }
}

struct DrainWalletModel {
    void operator()(WalletQmlModel* model) const
    {
        QSignalSpy drained{model, &WalletQmlModel::shutdownFinished};
        model->beginShutdown();
        if (drained.empty()) QVERIFY(drained.wait(10000));
        delete model;
    }
};

struct OwnedWalletModel {
    std::unique_ptr<TestWalletSession> test_session;
    std::unique_ptr<WalletQmlModel, DrainWalletModel> model;

    explicit operator bool() const { return model != nullptr; }
    WalletQmlModel* operator->() const { return model.get(); }
    WalletQmlModel& operator*() const { return *model; }
    WalletQmlModel* get() const { return model.get(); }
    void reset()
    {
        model.reset();
        test_session.reset();
    }
};

template <typename Wallet>
struct WalletModelHarness {
    Wallet* wallet;
    OwnedWalletModel model;
};

class ReviewMockWallet : public MockWallet
{
public:
    explicit ReviewMockWallet(wallet::CWallet* raw_wallet = nullptr) : m_raw_wallet{raw_wallet} {}
    int list_coins_calls{0};
    std::function<std::vector<interfaces::WalletTxOut>(const std::vector<COutPoint>&)> get_coins_fn;
    std::function<bool(const COutPoint&)> is_locked_coin_fn;
    wallet::CWallet* wallet() override { return m_raw_wallet; }
    CoinsList listCoins() override
    {
        ++list_coins_calls;
        return MockWallet::listCoins();
    }
    std::vector<interfaces::WalletTxOut> getCoins(const std::vector<COutPoint>& outputs) override
    {
        if (get_coins_fn) return get_coins_fn(outputs);
        return MockWallet::getCoins(outputs);
    }
    bool isLockedCoin(const COutPoint& output) override
    {
        if (is_locked_coin_fn) return is_locked_coin_fn(output);
        return MockWallet::isLockedCoin(output);
    }
    bool canGetAddresses() override { return m_raw_wallet ? m_raw_wallet->CanGetAddresses() : MockWallet::canGetAddresses(); }
    std::unique_ptr<interfaces::Handler> handleCanGetAddressesChanged(CanGetAddressesChangedFn fn) override
    {
        if (!m_raw_wallet) return MockWallet::handleCanGetAddressesChanged(std::move(fn));
        return interfaces::MakeSignalHandler(m_raw_wallet->NotifyCanGetAddressesChanged.connect(fn));
    }
    util::Result<wallet::CreatedTransactionResult> createTransaction(const std::vector<wallet::CRecipient>& recipients,
        const wallet::CCoinControl& coin_control, bool sign, std::optional<unsigned int> change_pos) override
    {
        auto result = MockWallet::createTransaction(recipients, coin_control, sign, change_pos);
        if (!result) return result;
        const bool missing_outputs = result->tx->vout.empty();
        const bool missing_scripts = result->tx->vout.size() == recipients.size()
            && std::all_of(result->tx->vout.begin(), result->tx->vout.end(), [](const CTxOut& output) {
                return output.scriptPubKey.empty();
            });
        if (missing_outputs || missing_scripts) {
            CMutableTransaction completed{*result->tx};
            for (size_t i = 0; i < recipients.size(); ++i) {
                const CScript script{GetScriptForDestination(recipients[i].dest)};
                if (missing_outputs) completed.vout.emplace_back(recipients[i].nAmount, script);
                else completed.vout[i].scriptPubKey = script;
            }
            result->tx = MakeTransactionRef(std::move(completed));
        }
        return result;
    }
private:
    wallet::CWallet* m_raw_wallet;
};

void AddActiveDescriptor(wallet::CWallet& wallet, const std::string& descriptor, bool internal)
{
    FlatSigningProvider keys;
    std::string error;
    auto parsed{Parse(descriptor, keys, error, /*require_checksum=*/false)};
    QVERIFY2(parsed.size() == 1, error.c_str());
    const OutputType type{*parsed.front()->GetOutputType()};
    LOCK(wallet.cs_wallet);
    wallet::WalletDescriptor w_desc{std::move(parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
    const auto spk_manager{wallet.AddWalletDescriptor(w_desc, keys, /*label=*/"", internal)};
    QVERIFY(spk_manager);
    wallet.AddActiveScriptPubKeyMan(spk_manager->get().GetID(), type, internal);
}

[[nodiscard]] bool DrainWalletStrand(WalletQmlModel& model)
{
    auto session = model.walletSession();
    if (!session) return false;
    auto done = std::make_shared<std::atomic_bool>(false);
    if (!session->post([done](interfaces::Wallet&) { done->store(true, std::memory_order_release); })) {
        return false;
    }
    const bool drained = QTest::qWaitFor([done] { return done->load(std::memory_order_acquire); }, 5'000);
    QCoreApplication::processEvents();
    return drained;
}

[[nodiscard]] bool DrainWalletPreferences(const OwnedWalletModel& model)
{
    auto done = std::make_shared<std::atomic_bool>(false);
    if (!model.test_session->preferences.post([done](QSettings&) {
            guithread::PostToGui([done] { done->store(true, std::memory_order_release); });
        })) {
        return false;
    }
    const bool drained = QTest::qWaitFor([done] { return done->load(std::memory_order_acquire); }, 5'000);
    QCoreApplication::processEvents();
    return drained;
}

[[nodiscard]] bool WaitForWalletModelReady(WalletQmlModel& model)
{
    if (!QTest::qWaitFor([&] { return !model.receiveRequestReconciliationPending(); }, 5'000)) {
        qWarning("Timed out waiting for receive request reconciliation");
        return false;
    }
    if (!DrainWalletStrand(model)) {
        qWarning("Timed out draining wallet strand");
        return false;
    }
    return true;
}

std::unique_ptr<MockWallet> MakeReviewWallet(wallet::CWallet* raw_wallet = nullptr)
{
    auto wallet = std::make_unique<ReviewMockWallet>(raw_wallet);

    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->get_new_destination_fn = [](OutputType, const std::string&) {
        return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    };
    return wallet;
}

WalletModelHarness<MockWallet> MakeWalletModel(
    interfaces::Node* node = nullptr,
    wallet::CWallet* raw_wallet = nullptr,
    std::function<void(MockWallet&)> configure = {})
{
    auto wallet = MakeReviewWallet(raw_wallet);
    MockWallet* const wallet_view{wallet.get()};
    if (configure) configure(*wallet_view);

    auto test_session = std::make_unique<TestWalletSession>(std::move(wallet), node);
    WalletPreferences preferences{test_session->session->walletName(), test_session->preferences};
    std::unique_ptr<WalletQmlModel, DrainWalletModel> model{new WalletQmlModel(test_session->session, std::move(preferences))};
    if (!WaitForWalletModelReady(*model)) return {nullptr, {}};
    return {wallet_view, OwnedWalletModel{std::move(test_session), std::move(model)}};
}

void SetValidRecipient(WalletQmlModel& model,
                       const QString& address = VALID_MAINNET_ADDRESS)
{
    auto* recipient = model.sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);

    recipient->address()->setAddress(address, 0);
    recipient->amount()->setSatoshi(50'000);

    QVERIFY2(recipient->isValid(), "Recipient must be valid before scheduling fee estimates");
}

class FakePasswordWallet : public StubWallet
{
private:
    std::mutex m_transaction_mutex;
    std::function<std::set<interfaces::WalletTx>()> m_get_wallet_txs_fn;
    std::map<Txid, interfaces::WalletTxStatus> m_transaction_statuses;
    std::map<Txid, bool> m_transaction_in_mempool;
    std::map<Txid, interfaces::WalletTx> m_transaction_details;

public:
    void setWalletTxsFn(std::function<std::set<interfaces::WalletTx>()> fn)
    {
        std::lock_guard lock{m_transaction_mutex};
        m_get_wallet_txs_fn = std::move(fn);
    }
    std::set<interfaces::WalletTx> getWalletTxs() override
    {
        std::function<std::set<interfaces::WalletTx>()> callback_snapshot;
        {
            std::lock_guard lock{m_transaction_mutex};
            callback_snapshot = m_get_wallet_txs_fn;
        }
        auto txs = callback_snapshot ? callback_snapshot() : std::set<interfaces::WalletTx>{};
        std::lock_guard lock{m_transaction_mutex};
        for (const auto& tx : txs) m_transaction_details[tx.tx->GetHash()] = tx;
        return txs;
    }
    void setTransactionDetails(const interfaces::WalletTx& tx)
    {
        std::lock_guard lock{m_transaction_mutex};
        m_transaction_details[tx.tx->GetHash()] = tx;
    }
    void setTransactionInMempool(const Txid& txid, bool in_mempool)
    {
        std::lock_guard lock{m_transaction_mutex};
        m_transaction_in_mempool[txid] = in_mempool;
    }
    void setTransactionDepth(const Txid& txid, int depth)
    {
        std::lock_guard lock{m_transaction_mutex};
        m_transaction_statuses[txid].depth_in_main_chain = depth;
    }
    void setTransactionAbandoned(const Txid& txid, bool abandoned)
    {
        std::lock_guard lock{m_transaction_mutex};
        m_transaction_statuses[txid].is_abandoned = abandoned;
    }
    mutable std::mutex handler_mutex;
    ShowProgressFn progress_fn;
    std::vector<UnloadFn> unload_fns;
    std::vector<TransactionChangedFn> transaction_changed_fns;
    void notifyUnload()
    {
        std::vector<UnloadFn> fns;
        {
            std::lock_guard lock(handler_mutex);
            fns = unload_fns;
        }
        for (const auto& fn : fns) {
            if (fn) fn();
        }
    }
    bool hasTransactionChanged() const
    {
        std::lock_guard lock(handler_mutex);
        return !transaction_changed_fns.empty();
    }
    void notifyTransactionChanged(const Txid& txid, ChangeType status)
    {
        std::vector<TransactionChangedFn> fns;
        {
            std::lock_guard lock(handler_mutex);
            fns = transaction_changed_fns;
        }
        for (const auto& fn : fns) {
            if (fn) fn(txid, status);
        }
    }
    interfaces::WalletTx getWalletTx(const Txid& txid) override
    {
        std::lock_guard lock{m_transaction_mutex};
        const auto it = m_transaction_details.find(txid);
        return it == m_transaction_details.end() ? interfaces::WalletTx{} : it->second;
    }
    interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& status,
                                            std::vector<std::string>&, std::vector<std::string>&, bool& in_mempool, int&) override
    {
        std::lock_guard lock{m_transaction_mutex};
        status = m_transaction_statuses[txid];
        in_mempool = m_transaction_in_mempool.contains(txid) ? m_transaction_in_mempool[txid] : true;
        const auto it = m_transaction_details.find(txid);
        return it == m_transaction_details.end() ? interfaces::WalletTx{} : it->second;
    }

    std::atomic<bool> encrypted{true};
    std::atomic<bool> locked{true};
    std::atomic<bool> private_keys_disabled{false};
    std::atomic<bool> external_signer{false};
    std::atomic<bool> taproot_enabled{true};
    OutputType default_address_type{OutputType::BECH32};
    std::atomic<CAmount> balance{50'000};
    std::atomic<int> encrypt_calls{0};
    std::atomic<int> change_passphrase_calls{0};
    std::atomic<int> backup_calls{0};
    std::string last_backup_path;
    std::vector<std::pair<std::string, std::string>> changed_passphrases;
    std::atomic<int> unlock_calls{0};
    std::atomic<int> lock_calls{0};
    std::atomic<int> commit_calls{0};
    std::atomic<int> create_bump_calls{0};
    std::atomic<int> sign_bump_calls{0};
    std::atomic<int> commit_bump_calls{0};
    std::atomic<int> get_new_destination_calls{0};
    std::atomic<int> set_address_receive_request_calls{0};
    std::vector<std::string> unlock_passphrases;
    std::vector<OutputType> new_destination_types;
    std::vector<std::string> new_destination_labels;
    std::vector<interfaces::WalletAddress> wallet_addresses;
    std::vector<std::string> receive_request_ids;
    std::vector<bool> create_transaction_sign_args;
    std::vector<bool> fill_psbt_sign_args;
    std::atomic<bool> get_address_result{false};
    std::string get_address_label;
    std::string last_set_address_book_label;
    std::atomic<int> set_address_book_calls{0};
    std::atomic<int> sign_message_calls{0};
    std::string last_signed_message;
    std::atomic<bool> can_bump_transaction{true};
    std::atomic<bool> sign_bump_result{true};
    std::atomic<bool> commit_bump_result{true};

    std::function<util::Result<CTransactionRef>(const std::vector<wallet::CRecipient>&,
                                                const wallet::CCoinControl&,
                                                bool,
                                                int&,
                                                CAmount&)>
        create_transaction_fn = [](const std::vector<wallet::CRecipient>&,
                                   const wallet::CCoinControl&,
                                   bool,
                                   int& change_pos,
                                   CAmount& fee) {
            change_pos = -1;
            fee = 250;
            return MakeTransactionRef(CMutableTransaction{});
        };
    std::function<util::Expected<void, wallet::WalletError>(const SecureString&)> unlock_fn = [this](const SecureString& passphrase) -> util::Expected<void, wallet::WalletError> {
        ++unlock_calls;
        unlock_passphrases.emplace_back(passphrase.begin(), passphrase.end());
        locked = false;
        return {};
    };
    std::function<util::Result<CTxDestination>(OutputType, const std::string&)> get_new_destination_fn = [this](OutputType type, const std::string& label) -> util::Result<CTxDestination> {
        ++get_new_destination_calls;
        new_destination_types.push_back(type);
        new_destination_labels.push_back(label);
        return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    };
    std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&,
                                                   size_t*,
                                                   PartiallySignedTransaction&,
                                                   bool&)>
        fill_psbt_fn = [this](const common::PSBTFillOptions& options,
                              size_t*,
                              PartiallySignedTransaction&,
                              bool& complete) {
            fill_psbt_sign_args.push_back(options.sign);
            complete = options.sign;
            return std::nullopt;
        };
    std::map<Txid, CTransactionRef> known_transactions;
    bool tx_status_available{true};
    int list_coins_calls{0};
    std::function<std::vector<interfaces::WalletTxOut>(const std::vector<COutPoint>&)> get_coins_fn;
    std::function<bool(const COutPoint&)> is_locked_coin_fn;
    std::function<bool(const CTxIn&)> txin_is_mine_fn = [](const CTxIn&) {
        return false;
    };
    std::function<bool(const CTxOut&)> txout_is_mine_fn = [](const CTxOut&) {
        return false;
    };
    std::function<SigningResult(const std::string&, const PKHash&, std::string&)>
        sign_message_fn = [this](const std::string& message, const PKHash&, std::string& signature) {
            ++sign_message_calls;
            last_signed_message = message;
            signature = "fake-signature";
            return SigningResult::OK;
        };

    bool encryptWallet(const SecureString& passphrase) override
    {
        ++encrypt_calls;
        encrypted = true;
        locked = true;
        unlock_passphrases.emplace_back(passphrase.begin(), passphrase.end());
        return !passphrase.empty();
    }
    bool isCrypted() override { return encrypted; }
    bool lock() override
    {
        ++lock_calls;
        locked = true;
        return true;
    }
    util::Expected<void, wallet::WalletError> unlock(const SecureString& wallet_passphrase) override { return unlock_fn(wallet_passphrase); }
    bool isLocked() override { return locked; }
    util::Result<CTxDestination> getNewDestination(const OutputType type, const std::string& label) override
    {
        return get_new_destination_fn(type, label);
    }
    util::Expected<void, wallet::WalletError> changeWalletPassphrase(const SecureString& old_passphrase, const SecureString& new_passphrase) override
    {
        ++change_passphrase_calls;
        changed_passphrases.emplace_back(
            std::string(old_passphrase.begin(), old_passphrase.end()),
            std::string(new_passphrase.begin(), new_passphrase.end()));
        if (!old_passphrase.empty() && !new_passphrase.empty() && old_passphrase == SecureString{"secret"}) {
            return {};
        }
        return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("not implemented")}};
    }
    void abortRescan() override {}
    bool backupWallet(const std::string& path) override
    {
        ++backup_calls;
        last_backup_path = path;
        if (path.empty()) return false;
        QFile file(QString::fromStdString(path));
        return file.open(QIODevice::WriteOnly) && file.write("backup-data") == 11;
    }
    std::string wallet_name{"fake-wallet"};
    std::string getWalletName() override { return wallet_name; }
    bool getPubKey(const CScript&, const CKeyID&, CPubKey&) override { return false; }
    SigningResult signMessage(const std::string& message, const PKHash& pkhash, std::string& signature) override
    {
        return sign_message_fn(message, pkhash, signature);
    }
    bool isSpendable(const CTxDestination&) override { return false; }
    bool setAddressBook(const CTxDestination&, const std::string& name, const std::optional<wallet::AddressPurpose>&) override
    {
        last_set_address_book_label = name;
        ++set_address_book_calls;
        return true;
    }
    bool delAddressBook(const CTxDestination&) override { return true; }
    bool getAddress(const CTxDestination& dest, std::string* name, wallet::AddressPurpose* purpose) override
    {
        if (get_address_fn) {
            return get_address_fn(dest, name, purpose);
        }
        if (purpose) *purpose = wallet::AddressPurpose::RECEIVE;
        if (name) {
            *name = get_address_label;
        }
        return get_address_result;
    }
    std::function<bool(const CTxDestination&, std::string*, wallet::AddressPurpose*)> get_address_fn;
    std::vector<interfaces::WalletAddress> getAddresses() override { return wallet_addresses; }
    std::map<std::string, std::string> saved_receive_requests;
    std::vector<std::string> getAddressReceiveRequests() override
    {
        std::vector<std::string> requests;
        requests.reserve(saved_receive_requests.size());
        for (const auto& [id, blob] : saved_receive_requests) requests.push_back(blob);
        return requests;
    }
    bool setAddressReceiveRequest(const CTxDestination&, const std::string& id, const std::string& blob) override
    {
        ++set_address_receive_request_calls;
        receive_request_ids.push_back(id);
        if (set_address_receive_request_result) {
            if (blob.empty()) saved_receive_requests.erase(id);
            else saved_receive_requests[id] = blob;
        }
        return set_address_receive_request_result;
    }
    bool set_address_receive_request_result{true};
    util::Result<void> displayAddress(const CTxDestination&) override { return {}; }
    bool lockCoin(const COutPoint&, const bool) override { return true; }
    bool unlockCoin(const COutPoint&) override { return true; }
    bool isLockedCoin(const COutPoint& output) override
    {
        return is_locked_coin_fn ? is_locked_coin_fn(output) : false;
    }
    void listLockedCoins(std::vector<COutPoint>& outputs) override { outputs.clear(); }
    util::Result<wallet::CreatedTransactionResult> createTransaction(const std::vector<wallet::CRecipient>& recipients,
                                                    const wallet::CCoinControl& coin_control,
                                                    bool sign,
                                                    std::optional<unsigned int>) override
    {
        create_transaction_sign_args.push_back(sign);
        int change_pos{-1};
        CAmount fee{0};
        auto result = create_transaction_fn(recipients, coin_control, sign, change_pos, fee);
        if (!result) {
            return util::Error{util::ErrorString(result)};
        }
        // Test callbacks often omit output scripts when they only exercise fee
        // or signing behavior. Supply the requested destinations so review can
        // verify its snapshot against a transaction-shaped result.
        CTransactionRef transaction{*result};
        const bool missing_outputs = transaction->vout.empty();
        const bool missing_scripts = transaction->vout.size() == recipients.size()
            && std::all_of(transaction->vout.begin(), transaction->vout.end(), [](const CTxOut& output) {
                return output.scriptPubKey.empty();
            });
        if (missing_outputs || missing_scripts) {
            CMutableTransaction completed{*transaction};
            for (size_t i = 0; i < recipients.size(); ++i) {
                const CScript script{GetScriptForDestination(recipients[i].dest)};
                if (missing_outputs) completed.vout.emplace_back(recipients[i].nAmount, script);
                else completed.vout[i].scriptPubKey = script;
            }
            transaction = MakeTransactionRef(std::move(completed));
        }
        return wallet::CreatedTransactionResult{
            transaction,
            fee,
            change_pos >= 0 ? std::optional<unsigned int>{static_cast<unsigned int>(change_pos)} : std::nullopt,
            FeeReason::FEE_RATE_ESTIMATOR};
    }
    void commitTransaction(CTransactionRef, const std::vector<std::string>&) override
    {
        ++commit_calls;
    }
    bool transactionCanBeBumped(const Txid&) override { return can_bump_transaction; }
    bool createBumpTransaction(const Txid& txid,
                               const wallet::CCoinControl&,
                               std::vector<bilingual_str>&,
                               CAmount& old_fee,
                               CAmount& new_fee,
                               CMutableTransaction& mtx) override
    {
        ++create_bump_calls;
        old_fee = 100;
        new_fee = 200;
        mtx.vin.emplace_back(COutPoint{txid, 0});
        return true;
    }
    bool signBumpTransaction(CMutableTransaction&) override
    {
        ++sign_bump_calls;
        return sign_bump_result;
    }
    bool commitBumpTransaction(const Txid&, CMutableTransaction&&, std::vector<bilingual_str>&, Txid& bumped_txid) override
    {
        ++commit_bump_calls;
        bumped_txid = Txid::FromUint256(uint256::ONE);
        return commit_bump_result;
    }
    std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                              size_t* n_signed,
                                              PartiallySignedTransaction& psbtx,
                                              bool& complete) override
    {
        return fill_psbt_fn(options, n_signed, psbtx, complete);
    }
    CAmount getBalance() override { return balance; }
    CAmount getAvailableBalance(const wallet::CCoinControl&) override { return balance; }
    bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn(txin); }
    bool txoutIsMine(const CTxOut& txout) override { return txout_is_mine_fn(txout); }
    bool tryGetTxStatus(const Txid& txid, interfaces::WalletTxStatus&, int&, int64_t&) override
    {
        return tx_status_available && known_transactions.contains(txid);
    }
    CTransactionRef getTx(const Txid& txid) override
    {
        const auto it = known_transactions.find(txid);
        return it == known_transactions.end() ? nullptr : it->second;
    }
    CAmount getDebit(const CTxIn&) override { return 0; }
    CAmount getCredit(const CTxOut&) override { return 0; }
    CoinsList listCoins() override
    {
        ++list_coins_calls;
        return {};
    }
    std::vector<interfaces::WalletTxOut> getCoins(const std::vector<COutPoint>& outputs) override
    {
        return get_coins_fn ? get_coins_fn(outputs) : std::vector<interfaces::WalletTxOut>{};
    }
    CAmount getRequiredFee(unsigned int) override { return 0; }
    CAmount getMinimumFee(unsigned int, const wallet::CCoinControl&, std::optional<int>*, FeeReason*) override { return 0; }
    unsigned int getConfirmTarget() override { return 6; }
    bool hdEnabled() override { return true; }
    bool canGetAddresses() override { return true; }
    bool privateKeysDisabled() override { return private_keys_disabled; }
    bool taprootEnabled() override { return taproot_enabled; }
    bool hasExternalSigner() override { return external_signer; }
    OutputType getDefaultAddressType() override { return default_address_type; }
    CAmount getMaxTxFee() override { return COIN; }
    void remove() override {}
    std::unique_ptr<interfaces::Handler> handleUnload(UnloadFn fn) override
    {
        std::lock_guard lock(handler_mutex);
        unload_fns.push_back(std::move(fn));
        return MakeNoopHandler();
    }
    std::unique_ptr<interfaces::Handler> handleShowProgress(ShowProgressFn fn) override
    {
        std::lock_guard lock(handler_mutex);
        progress_fn = std::move(fn);
        return MakeNoopHandler();
    }
    std::unique_ptr<interfaces::Handler> handleStatusChanged(StatusChangedFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleAddressBookChanged(AddressBookChangedFn) override { return MakeNoopHandler(); }
    std::unique_ptr<interfaces::Handler> handleTransactionChanged(TransactionChangedFn fn) override
    {
        std::lock_guard lock(handler_mutex);
        transaction_changed_fns.push_back(std::move(fn));
        return MakeNoopHandler();
    }
    std::unique_ptr<interfaces::Handler> handleCanGetAddressesChanged(CanGetAddressesChangedFn) override { return MakeNoopHandler(); }
};

WalletModelHarness<FakePasswordWallet> MakePasswordWalletModel(
    interfaces::Node* node = nullptr,
    std::function<void(FakePasswordWallet&)> configure = {},
    ArgsManager* args = nullptr)
{
    auto wallet = std::make_unique<FakePasswordWallet>();
    if (configure) configure(*wallet);
    FakePasswordWallet* const wallet_view{wallet.get()};
    auto test_session = std::make_unique<TestWalletSession>(std::move(wallet), node);
    WalletPreferences preferences{test_session->session->walletName(), test_session->preferences, args};
    std::unique_ptr<WalletQmlModel, DrainWalletModel> model{new WalletQmlModel(test_session->session, std::move(preferences))};
    if (!WaitForWalletModelReady(*model)) return {nullptr, {}};
    return {wallet_view, OwnedWalletModel{std::move(test_session), std::move(model)}};
}

void SetSegwitDestinationGenerator(FakePasswordWallet* wallet)
{
    wallet->get_new_destination_fn = [wallet](OutputType type, const std::string&) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        wallet->new_destination_types.push_back(type);
        return CTxDestination{WitnessV0KeyHash{}};
    };
}

struct ReceiveAddressSettings {
    QTemporaryDir directory;
    ArgsManager args;
    MockNode node;
    QVariantMap saved_gui_settings;

    ReceiveAddressSettings()
    {
        SetupServerArgs(args, false);
        args.ForceSetArg("-datadir", directory.path().toStdString());
        args.ForceSetArg("-settings", path().toStdString());
        QSettings settings;
        settings.beginGroup("receiveAddressReservations");
        for (const auto& key : settings.allKeys()) {
            saved_gui_settings.insert(key, settings.value(key));
        }
        settings.remove("");
        settings.sync();
    }
    ~ReceiveAddressSettings()
    {
        QSettings settings;
        settings.beginGroup("receiveAddressReservations");
        settings.remove("");
        for (auto it = saved_gui_settings.cbegin(); it != saved_gui_settings.cend(); ++it) {
            settings.setValue(it.key(), it.value());
        }
        settings.sync();
    }
    QString path() const { return directory.filePath("settings.json"); }
    common::SettingsValue preferences() const { return args.GetPersistentSetting(RECEIVE_ADDRESS_TYPES_SETTING); }
    bool readSavedPreferences(common::SettingsValue& value, QString& error) const
    {
        QFile file(path());
        if (!file.open(QIODevice::ReadOnly)) {
            error = QStringLiteral("Unable to open settings file %1: %2").arg(file.fileName(), file.errorString());
            return false;
        }
        UniValue settings;
        if (!settings.read(file.readAll().toStdString())) {
            error = QStringLiteral("Invalid JSON in settings file %1").arg(file.fileName());
            return false;
        }
        value = settings[RECEIVE_ADDRESS_TYPES_SETTING];
        error.clear();
        return true;
    }
};

bool EnsureReceivingAddressAndWait(WalletQmlModel& model, bool next = false, const QString& type = {})
{
    QSignalSpy spy{&model, &WalletQmlModel::receivingAddressFinished};
    if (!model.ensureReceivingAddress(next, type)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool CommitPaymentRequestAndWait(WalletQmlModel& model)
{
    QSignalSpy spy{&model, &WalletQmlModel::paymentRequestCommitted};
    if (!model.commitPaymentRequest()) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool CommitPaymentRequestWithPassphraseAndWait(WalletQmlModel& model, const QString& passphrase)
{
    QSignalSpy spy{&model, &WalletQmlModel::paymentRequestCommitted};
    if (!model.commitPaymentRequestWithPassphrase(passphrase)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool PrepareTransactionAndWait(WalletQmlModel& model)
{
    QSignalSpy spy{model.payment(), &WalletPayment::prepareTransactionFinished};
    if (!model.prepareTransaction()) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool PrepareTransactionWithPassphraseAndWait(WalletQmlModel& model, const QString& passphrase)
{
    QSignalSpy spy{model.payment(), &WalletPayment::prepareTransactionFinished};
    if (!model.prepareTransactionWithPassphrase(passphrase)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool SendTransactionAndWait(WalletQmlModel& model)
{
    QSignalSpy spy{model.payment(), &WalletPayment::sendTransactionFinished};
    if (!model.payment()->sendTransaction()) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool SendTransactionWithPassphraseAndWait(WalletQmlModel& model, const QString& passphrase)
{
    QSignalSpy spy{model.payment(), &WalletPayment::sendTransactionFinished};
    if (!model.payment()->sendTransactionWithPassphrase(passphrase)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool BroadcastCurrentTransactionAndWait(WalletQmlModel& model)
{
    QSignalSpy spy{model.payment(), &WalletPayment::broadcastTransactionFinished};
    if (!model.payment()->broadcastCurrentTransaction()) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

WalletPayment::PsbtImportResult ImportPsbtFromFileAndWait(WalletQmlModel& model, const QString& path)
{
    QSignalSpy spy{model.payment(), &WalletPayment::psbtImportFinished};
    model.payment()->importPsbtFromFile(path);
    if (spy.empty()) [[maybe_unused]] const bool ok = spy.wait(5000);
    if (spy.empty()) return WalletPayment::PsbtImportResult::PsbtUnsupported;
    return spy.last().at(0).value<WalletPayment::PsbtImportResult>();
}

QString SaveCurrentTransactionAsPsbtAndWait(WalletQmlModel& model, const QString& path)
{
    QSignalSpy spy{model.payment(), &WalletPayment::psbtSaveFinished};
    model.payment()->saveCurrentTransactionAsPsbt(path);
    if (spy.empty()) [[maybe_unused]] const bool ok = spy.wait(5000);
    if (spy.empty()) return QStringLiteral("timeout");
    return spy.last().at(0).toString();
}

bool CommitReceivingPaymentRequestAndWait(WalletQmlModel& model)
{
    QSignalSpy spy{&model, &WalletQmlModel::paymentRequestCommitted};
    if (!model.commitReceivingPaymentRequest()) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(0).toBool();
}

bool UpdatePaymentRequestAndWait(WalletQmlModel& model, const QString& id, qint64 amount,
                                 const QString& label, const QString& message, const QString& note)
{
    QSignalSpy spy{&model, &WalletQmlModel::paymentRequestUpdated};
    if (!model.updatePaymentRequest(id, amount, label, message, note)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(1).toBool();
}

bool RemoveReceiveRequestAndWait(WalletQmlModel& model, const QString& id)
{
    QSignalSpy spy{&model, &WalletQmlModel::paymentRequestRemoved};
    if (!model.removeReceiveRequest(id)) return false;
    if (spy.empty() && !spy.wait(5000)) return false;
    return !spy.empty() && spy.last().at(1).toBool();
}

// Include the input and output metadata consumed by the activity models,
// even when a test only asserts payment-request reconciliation.
interfaces::WalletTx MakeIncomingPayment(CMutableTransaction tx, std::vector<bool> owned_outputs)
{
    if (tx.vin.empty()) tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    interfaces::WalletTx payment{};
    payment.tx = MakeTransactionRef(std::move(tx));
    payment.txin_is_mine.resize(payment.tx->vin.size(), false);
    payment.txout_is_mine = std::move(owned_outputs);
    payment.txout_is_change.resize(payment.tx->vout.size(), false);
    payment.txout_address.resize(payment.tx->vout.size());
    payment.txout_address_is_mine.resize(payment.tx->vout.size(), false);
    for (size_t i{0}; i < payment.tx->vout.size(); ++i) {
        const auto& output = payment.tx->vout[i];
        const bool has_address = ExtractDestination(output.scriptPubKey, payment.txout_address[i]);
        if (payment.txout_is_mine.at(i)) {
            payment.credit += output.nValue;
            payment.txout_address_is_mine[i] = has_address;
        }
    }
    return payment;
}

void SetPasswordRecipient(WalletQmlModel& model, qint64 satoshis)
{
    auto* recipient = model.sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);

    recipient->address()->setAddress(VALID_MAINNET_ADDRESS, 0);
    recipient->amount()->setSatoshi(satoshis);

    QVERIFY2(recipient->isValid(), "Recipient must be valid before preparing a transaction");
}

PartiallySignedTransaction MakeReviewPsbt()
{
    CMutableTransaction previous_tx;
    previous_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    previous_tx.vout.emplace_back(2'000, CScript{} << OP_DROP << OP_TRUE);
    const CTransactionRef previous{MakeTransactionRef(previous_tx)};

    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{previous->GetHash(), 0});
    tx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));

    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0].non_witness_utxo = previous;
    return psbt;
}

CMutableTransaction UnsignedTx(const PartiallySignedTransaction& psbt)
{
    return *psbt.GetUnsignedTx();
}

COutPoint FirstInputPrevout(const PartiallySignedTransaction& psbt)
{
    return UnsignedTx(psbt).vin[0].prevout;
}

void CompleteReviewPsbt(PartiallySignedTransaction& psbt)
{
    psbt.inputs[0].final_script_sig = CScript{} << std::vector<unsigned char>{};
}

QString WritePsbt(const PartiallySignedTransaction& psbt, const QTemporaryDir& temp_dir, const QString& name)
{
    QString path{temp_dir.filePath(name)};
    if (!psbt::SavePsbtToFile(psbt, path).isEmpty()) {
        return {};
    }
    return path;
}
} // namespace

class WalletQmlModelTests : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<ECC_Context> m_ecc_context;

private Q_SLOTS: // NOLINT(readability-redundant-access-specifiers)
    void initTestCase();
    void cleanupTestCase();
    void feeTargetIndex_mapsStandardTargets();
    void customFeeRateUpdatesEstimatedTarget();
    void maximumKeepsAmountWhenValidAddressCannotBeEstimated() {
        auto [wallet, model] = MakeWalletModel();
        QVERIFY(model);
        SetValidRecipient(*model);
        const COutPoint selected{Txid{}, 1};
        model->selectCoin(selected);
        // With a valid address, preserve the existing amount if no sendall
        // estimate can be made. Gross prefilling is only for an empty address.
        model->useMaximum();
        QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
        QCOMPARE(model->sendRecipientList()->currentRecipient()->cAmount(), CAmount{50'000});
        QCOMPARE(model->estimatedFeeSatoshi(), -1);
        QVERIFY(model->isSelectedCoin(selected));
    }
    void previewExposesFeeInputCountAndTotalDebit() {
        auto [wallet, model] = MakeWalletModel();
        QVERIFY(model);
        SetValidRecipient(*model);
        wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl&, bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
            CMutableTransaction tx;
            tx.vin.resize(2);
            fee = 300;
            change_pos = -1;
            return MakeTransactionRef(tx);
        };
        model->setCustomFeeEnabled(true);
        model->setCustomFeeRate("2.5");
        model->scheduleFeeEstimates();
        QTRY_COMPARE_WITH_TIMEOUT(model->estimatedFeeSatoshi(), 300, FEE_ESTIMATE_TIMEOUT_MS);
        QCOMPARE(model->estimatedInputCount(), 2);
        QCOMPARE(model->estimatedFeeRate(), QString("2.5"));
        QCOMPARE(model->sendTotalSatoshi(), 50'300);
    }
    void estimatedFeeForTarget_returnsEmptyWhenUnavailable();
    void scheduleFeeEstimates_populatesFormattedEstimates();
    void scheduleFeeEstimates_reportsUnavailableNetworkEstimates();
    void setFeeTargetBlocks_refreshesAnUnavailableTarget();
    void scheduleFeeEstimates_usesStaticRegtestFeeOverride();
    void regtestFeeOverrideRespectsWalletMinimum();
    void customFeeRateValid_data();
    void customFeeRateValid();
    void customFeeRateRespectsRelayMinimum_data();
    void customFeeRateRespectsRelayMinimum();
    void scheduleFeeEstimates_usesCustomFeeRateWhenEnabled_data();
    void scheduleFeeEstimates_usesCustomFeeRateWhenEnabled();
    void scheduleFeeEstimates_neverUsesSubtractFeeFallback();
    void sendAmountExhaustsBalance_requiresFeeBuffer();
    void sendAmountExhaustsBalance_usesCoinControlAvailableBalance();
    void scheduleFeeEstimates_usesDummyPreviewChangeDestination();
    void prepareTransaction_usesStaticRegtestFeeOverride();
    void prepareTransaction_usesCustomFeeRateWithoutRegtestOverride_data();
    void prepareTransaction_usesCustomFeeRateWithoutRegtestOverride();
    void prepareTransaction_neverSubtractsFeeFromRecipient();
    void walletQmlModelTransaction_reassignAmounts_excludesChangeOutput();
    void scheduleFeeEstimates_usesSelectedCoinsInCoinControl();
    void prepareTransaction_disallowsOtherInputsWhenCoinsSelected();
    void losingTheLastSelectedCoinDoesNotAllowOtherInputs_data();
    void losingTheLastSelectedCoinDoesNotAllowOtherInputs();
    void scheduleFeeEstimates_debouncesRapidRestarts();
    void scheduleFeeEstimates_invalidatesStalePreviewState();
    void retryUnavailableFeeEstimatesOnNewBlock_coalescesWhilePending();
    void draftEditsInvalidatePreparedSendTransaction();
    void ambiguousAndSuccessfulCommitDisableResendAndPreserveLabels();
    void postCommitExceptionsDisableResend();
    void draftEditDuringExternalSignerApprovalDiscardsReview();
    void failedSendWithInterveningDraftEditDiscardsReviewAndPreservesDraft();
    void committedSendDisablesRetryBeforePublishingIdle();
    void clearSentDraftClearsSelectedCoinsAndManualMode();
    void createSendAllTransactionRejectsAbandonedConflictedAndImmatureCoins();
    void addressListAndDescriptorsAreLazyUntilAccessed();
    void getAddressLabelOnStrandDoesNotFallbackToGetAddresses();
    void transactionChangedEmitsBalanceChanged();
    void desktopNotificationUsesNetImpactAndDisplayUnit();
    void desktopNotificationSkipsRescansAndStaleEvents();
    void setCurrentPaymentRequestAddressUsesAddressListLabel();
    void commitPaymentRequestUsesSelectedAddressType();
    void updateChangesUnpaidPaymentRequestAmount();
    void emptyPaymentRequestCanRemoveSavedPrivateNote_data();
    void emptyPaymentRequestCanRemoveSavedPrivateNote();
    void paymentArrivalLocksRequestAndPreservesNote();
    void paymentRequestTracksActualReceivedAmount();
    void replacementNotificationRechecksReceiverOriginal();
    void cancelledPaymentWithoutNotificationClearsReceivedAmount();
    void reconciliationBatchesActivityRebuilds();
    void openingRequestRemainsResponsiveDuringLargeHistoryScan();
    void requestDetailEditsPreserveReceiveDraft();
    void setCurrentPaymentRequestAddressEditsExistingRequest();
    void setCurrentPaymentRequestAddressRejectsUsedAddress();
    void paidPickedAddressStaysWithItsDraft();
    void usePaymentRequestAsTemplatePreservesAddressType();
    void usePaymentRequestAsTemplateRejectsMissingOrUnavailable();
    void commitPaymentRequestOnLockedWalletSignalsNeedsUnlock();
    void commitPaymentRequestWithPassphraseUnlocksRetriesAndRelocks();
    void commitPaymentRequestWithPassphraseWrongPasswordSurfacesError();
    void availableReceiveAddressTypesHideUnavailableTaproot();
    void walletPreferencesIgnoreLateReservation();
    void walletPreferencesSerializesReopenBehindQueuedWrite();
    void walletPreferencesRestoresPreferredTypeOnRejectedWrite();
    void receiveWaitsForSavedReservationBeforeGeneratingAddress();
    void walletShutdownDrainsAndSuppressesPreferenceWrites();
    void importedAddressTypeIsUsedForReceiveAndChange_data();
    void importedAddressTypeIsUsedForReceiveAndChange();
    void changeTypeFollowsRecipientWhenWalletHasIt();
    void receiveAddressTypesFollowActiveDescriptors();
    void receiveAddressTypeDefaultPersistsPerWallet();
    void receiveAddressTypeNoSettings_data();
    void receiveAddressTypeNoSettings();
    void receiveAddressTypeWriteFailure();
    void receiveAddressTypeReselectAfterReopen();
    void receiveAddressTypeQueuedWrites_data();
    void receiveAddressTypeQueuedWrites();
    void receivingAddressIsStableUntilRotatedOrPaid();
    void receivingAddressCreationAndRequestPersistenceAreSeparate_data();
    void receivingAddressCreationAndRequestPersistenceAreSeparate();
    void receiveDelayedPreferencesDeduplicatesAndPreservesNextAndType();
    void receiveInFlightDeduplicatesAndSerializesFollowUpWithFreshState();
    void receivePaymentReceivedValidationChecksOriginalAddress();
    void receiveUnlockRetryAndCancelPreserveIntentAndRelock();
    void receivePauseUnloadAndShutdownCancelPendingCleanly();
    void repeatTemplateIgnoresLateAddressAndPreservesDefaultType();
    void removeReceiveRequestRemovesPendingActivityRow();
    void removeReceiveRequestClearsMatchingHeldRequests();
    void editedReceiveRequestNameShownInActivityMetadata();
    void editedRequestSyncsAddressBookLabel();
    void requestSaveLeavesUneditedAddressBookLabelAlone();
    void amountOnlyRequestEditPreservesAddressBookLabel();
    void editedAddressBookLabelSyncsRequestNote();
    void requestEditSurvivesNoteSave_data();
    void requestEditSurvivesNoteSave();
    void openRequestEditFollowsNoteSave_data();
    void openRequestEditFollowsNoteSave();
    void secondRequestEditKeepsTheFirst();
    void deletedRequestStaysDeletedAfterNoteSave();
    void deletedRequestStaysDeletedAfterPayment();
    void requestSaveLeavesSiblingRequestNotesAlone();
    void labelSyncSkipsInMemoryUpdateWhenPersistFails();
    void editedAddressBookLabelUpdatesHeldRequestObjects();
    void prepareTransactionOnLockedWalletRequiresPassword();
    void prepareTransactionWithPrivateKeysDisabledDoesNotRequirePassword();
    void sendRecipientRejectsDustAmount();
    void sendRecipientUsesNodeDustRelayFee();
    void prepareTransactionRejectsDuplicateRecipientsBeforeUnlock();
    void prepareTransactionWithPassphraseForwardsUtf8Bytes();
    void prepareTransactionWithPassphraseRelocksWhenRecipientsInvalid();
    void prepareTransactionWithPassphraseRequiresCompleteMultiRecipient();
    void prepareTransactionWithPassphraseRelocksWhenCustomFeeInvalid();
    void prepareTransactionWithPassphraseReportsCreateErrorAndRelocks();
    void sendTransactionCommitsPreparedTransactionWithoutUnlockingAgain();
    void sendTransactionClearsSelectedCoins();
    void clearingRecipientsClearsSelectedCoins();
    void saveCurrentTransactionAsPsbt_savesUnsignedPreparedTransaction();
    void importPsbtFromFile_opensOwnedUnsignedPsbtWithoutSigning();
    void importPsbtFromFile_opensWatchOnlyUnsignedPsbtForReviewOnly();
    void saveCurrentTransactionAsPsbt_preservesImportedMetadata();
    void saveReviewOnlyPsbt_preservesOriginalWithoutDerivationMetadata();
    void discardCurrentTransaction_clearsReviewState();
    void signTaprootWithMissingFinalizedParent();
    void sendImportedPsbtWithPassphraseSignsOnceAndRelocks_data();
    void sendImportedPsbtWithPassphraseSignsOnceAndRelocks();
    void externalSignerApprovalSignsImportedPsbtOnlyOnce_data();
    void externalSignerApprovalSignsImportedPsbtOnlyOnce();
    void externalSignerApprovalKeepsIncompleteSignedPsbt();
    void externalSignerApprovalLifecycleAndStaleReviewIsolation();
    void importPsbtFromFile_opensForeignUnsignedPsbtForReviewOnly();
    void importPsbtFromFile_broadcastsCompleteForeignMultisigPsbt();
    void saveCompleteBroadcastableImportedPsbt_preservesOriginalPsbt();
    void importPsbtFromFile_skipsZeroValueOpReturnOutputs();
    void importPsbtFromFile_opensUnsignedMultisigPsbtForReviewOnly();
    void importPsbtFromFile_blocksBroadcastWhenFeeIsInvalid();
    void importPsbtFromFile_returnsTransactionAlreadyKnownWhenTxIsInWallet_data();
    void importPsbtFromFile_returnsTransactionAlreadyKnownWhenTxIsInWallet();
    void sendTransactionWithPrivateKeysDisabledDoesNotCommit();
    void persistedReceiveReservationsKeepExactWalletIdentity_data();
    void persistedReceiveReservationsKeepExactWalletIdentity();
    void receiveStartsFromConfiguredAddressType_data();
    void receiveStartsFromConfiguredAddressType();
    void importPsbtFromFile_rejectsStructurallyInvalidOutputAmounts();
    void importPsbtFromFile_finalizedLegacyWithoutParent();
    void importPsbtFromFile_blocksUnauthenticatedLegacyWitnessUtxoFee();
    void importPsbtFromFile_acceptsAllWalletOwnedOutputs();
    void importPsbtFromFile_reviewsMoreThanTwentyFiveRecipients();
    void importPsbtFromFile_reviewsNonStandardAndPositiveOpReturnOutputs();
    void importPsbtFromFile_showsIntentionalOwnAddressWhileHidingChange();
    void importPsbtFromFile_separatesUncertainInactiveWalletOutputs();
    void importPsbtFromFile_editEligibility_data();
    void importPsbtFromFile_editEligibility();
    void editCurrentPsbtReplacesDraftAtomicallyAndAllowsOrdinarySend();
    void editCurrentPsbtBlockedAndInvalidatedByExternalSigning();
    void editCurrentPsbtRevalidatesInputsOnStrandAndPreservesDraftOnFailure();
    void sendDraftFeeOverridesResetToWalletDefault();
    void hasSendDraftTracksAllDraftFields();
    void customFeeRateAcceptsLeadingDotAndRejectsOverflow();
    void rebroadcastTransactionTracksPendingAndDeduplicates();
    void rebroadcastTransactionHandlesErrorsExceptionsAndRetry();
    void rebroadcastTransactionClearsPendingAndSuppressesLateCallbacksOnTeardown();
    void rebroadcastFeedbackQueuePreservesErrorsUntilDismissedAndClearsOnUnload();
    void abandonTransactionSuccessFailureAndInvalidTxid();
    void sendDraftSweepsWalletNotifiesOnEffectiveChange();
    void transactionOperationTracksPrepareSendImportBroadcastAndShutdown();
    void anyEditWhilePreparingIsNotReviewed_data();
    void anyEditWhilePreparingIsNotReviewed();
    void paymentSentOnASecondTryClearsItsForm();
    void prepareTransactionRejectsFormEditWhileInFlight();
    void sendTransactionClearsMatchingDraftInModelWithoutUi();
    void psbtReviewOperationsLeaveSendDraftUntouched_data();
    void psbtReviewOperationsLeaveSendDraftUntouched();
    void savedPsbtClearedWhenSentOrBroadcastUnlessDraftEdited();
    void bumpTransactionOnLockedWalletRequiresPassword();
    void bumpTransactionWithPassphraseUnlocksCommitsAndRelocks();
    void bumpTransactionWithWrongPassphraseDoesNotSign();
    void displayNameDefaultsToWalletName();
    void detailPropertiesReflectWalletCapabilities();
    void encryptWalletUpdatesSecurityState();
    void changeWalletPassphraseForwardsPasswords();
    void backupWalletForwardsPath();
    void backupModelRejectsSavesDuringHistoryRecovery();
    void newAddressesPausedWhileImportRecovers();
    void signVerifyMessageRejectsNonP2PKHAddress();
    void signVerifyMessageSignsWithLegacyP2PKHAddress();
    void signVerifyMessageSignsEmptyMessage();
    void signVerifyMessageWithPassphraseUnlocksSignsAndRelocks();
    void signVerifyMessageWrongPassphraseSurfacesErrorAndDoesNotRelock();
    void signVerifyMessageSurfacesSigningFailure();
    void signVerifyMessageWithoutWalletSurfacesError();
    void signVerifyMessageClearResetsState();
    void signVerifyMessageVerifiesValidSignature();
    void signVerifyMessageVerifyRejectsEmptySignature();
};

void WalletQmlModelTests::initTestCase()
{
    SelectParams(ChainType::MAIN);
    m_ecc_context = std::make_unique<ECC_Context>();
}

void WalletQmlModelTests::cleanupTestCase()
{
    m_ecc_context.reset();
}

void WalletQmlModelTests::displayNameDefaultsToWalletName()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    QCOMPARE(model->displayName(), QString("fake-wallet"));
    model->setDisplayName("Personal");
    QCOMPARE(model->displayName(), QString("Personal"));
}

void WalletQmlModelTests::detailPropertiesReflectWalletCapabilities()
{
    {
        auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
            w.private_keys_disabled = true;
            w.external_signer = true;
        });
        QVERIFY(model);
        QCOMPARE(model->keyScheme(), QString("Watch-only"));
        QCOMPARE(model->privateKeysStatus(), QString("Disabled"));
        QCOMPARE(model->externalSignerStatus(), QString("Enabled"));
        QVERIFY(!model->canManagePassphrase());
    }

    {
        auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
            w.private_keys_disabled = false;
            w.external_signer = true;
        });
        QVERIFY(model);
        QCOMPARE(model->keyScheme(), QString("Single-key"));
        QCOMPARE(model->privateKeysStatus(), QString("Enabled"));
        QVERIFY(model->canManagePassphrase());
    }
}

void WalletQmlModelTests::encryptWalletUpdatesSecurityState()
{
    auto wallet = std::make_unique<FakePasswordWallet>();
    wallet->encrypted = false;
    wallet->locked = false;
    FakePasswordWallet* raw_wallet = wallet.get();
    TestWalletSession ws{std::move(wallet)};
    auto model = std::make_unique<WalletQmlModel>(ws.session);

    QVERIFY(model->encryptWallet("secret"));
    QTRY_COMPARE(raw_wallet->encrypt_calls, 1);
    QTRY_VERIFY(model->isEncrypted());
    QVERIFY(model->isLocked());
    QVERIFY(model->settingsError().isEmpty());
}

void WalletQmlModelTests::changeWalletPassphraseForwardsPasswords()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    QVERIFY(model->changeWalletPassphrase("secret", "new-secret"));
    QTRY_COMPARE(wallet->change_passphrase_calls, 1);
    QTRY_VERIFY(!model->security()->busy());
    QCOMPARE(wallet->changed_passphrases.size(), size_t{1});
    QCOMPARE(wallet->changed_passphrases.front().first, std::string("secret"));
    QCOMPARE(wallet->changed_passphrases.front().second, std::string("new-secret"));

    QVERIFY(model->changeWalletPassphrase("wrong", "new-secret"));
    QTRY_COMPARE(model->settingsError(), QString("The current wallet password was incorrect."));
}

void WalletQmlModelTests::backupWalletForwardsPath()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString target = dir.filePath("fake-wallet.bak");

    QSignalSpy first_finished(model->backup(), &WalletBackupModel::backupFinished);
    QVERIFY(model->backupWallet(target));
    QTRY_COMPARE(first_finished.count(), 1);
    QCOMPARE(wallet->backup_calls, 1);
    QVERIFY(QFileInfo::exists(target));
    QVERIFY(!model->backup()->busy());
    QVERIFY(model->settingsError().isEmpty());

    // A backup would not carry the state that finishes an interrupted import.
    model->setHistoryRecovery(QStringLiteral("running"));
    QVERIFY(!model->backupWallet(dir.filePath("blocked.bak")));
    QCOMPARE(wallet->backup_calls, 1);
    QVERIFY(model->settingsError().contains("hasn't finished"));

    // One that can't finish by itself can still be backed up.
    int expected_calls = 1;
    for (const QString& state : {QStringLiteral("failed"), QStringLiteral("incomplete")}) {
        model->setHistoryRecovery(state);
        QSignalSpy finished(model->backup(), &WalletBackupModel::backupFinished);
        QVERIFY(model->backupWallet(dir.filePath(state + ".bak")));
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(!model->backup()->busy());
        ++expected_calls;
        QCOMPARE(wallet->backup_calls, expected_calls);
    }
}

void WalletQmlModelTests::backupModelRejectsSavesDuringHistoryRecovery()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString existing = dir.filePath("existing.bak");
    {
        QFile file{existing};
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("original"), 8);
    }

    // Direct WalletBackupModel saves reject while history recovery is running.
    model->setHistoryRecovery(QStringLiteral("running"));
    {
        QSignalSpy save_spy(model->backup(), &WalletBackupModel::saveFinished);
        QSignalSpy backup_spy(model->backup(), &WalletBackupModel::backupFinished);
        QVERIFY(!model->backup()->saveWalletFile(dir.filePath("blocked.bak"), /*watch_only=*/false));
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toBool(), false);
        QCOMPARE(save_spy.at(0).at(1).toBool(), false);
        QVERIFY(save_spy.at(0).at(3).toString().contains("hasn't finished"));
        QCOMPARE(backup_spy.count(), 1);
        QCOMPARE(backup_spy.at(0).at(0).toBool(), false);
        QVERIFY(model->backup()->error().contains("hasn't finished"));
        QCOMPARE(wallet->backup_calls, 0);
    }
    {
        QSignalSpy save_spy(model->backup(), &WalletBackupModel::saveFinished);
        QVERIFY(!model->backup()->saveWalletFile(dir.filePath("blocked.dat"), /*watch_only=*/true));
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toBool(), false);
        QCOMPARE(save_spy.at(0).at(1).toBool(), true);
        QVERIFY(model->backup()->error().contains("hasn't finished"));
    }

    // Pending overwrite confirmation started before recovery must reject confirmOverwrite.
    model->setHistoryRecovery(QString{});
    QVERIFY(model->backup()->saveWalletFile(existing, /*watch_only=*/false));
    QTRY_VERIFY(model->backup()->overwriteConfirmationPending());
    model->setHistoryRecovery(QStringLiteral("running"));
    {
        QSignalSpy save_spy(model->backup(), &WalletBackupModel::saveFinished);
        QSignalSpy backup_spy(model->backup(), &WalletBackupModel::backupFinished);
        QVERIFY(!model->backup()->confirmOverwrite());
        QVERIFY(!model->backup()->overwriteConfirmationPending());
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toBool(), false);
        QVERIFY(save_spy.at(0).at(3).toString().contains("hasn't finished"));
        QCOMPARE(backup_spy.count(), 1);
        QCOMPARE(wallet->backup_calls, 0);
    }

    // Pending overwrite confirmation started before recovery must also reject confirmKeepBoth.
    model->setHistoryRecovery(QString{});
    QVERIFY(model->backup()->saveWalletFile(existing, /*watch_only=*/false));
    QTRY_VERIFY(model->backup()->overwriteConfirmationPending());
    model->setHistoryRecovery(QStringLiteral("running"));
    {
        QSignalSpy save_spy(model->backup(), &WalletBackupModel::saveFinished);
        QSignalSpy backup_spy(model->backup(), &WalletBackupModel::backupFinished);
        QVERIFY(!model->backup()->confirmKeepBoth());
        QVERIFY(!model->backup()->overwriteConfirmationPending());
        QCOMPARE(save_spy.count(), 1);
        QCOMPARE(save_spy.at(0).at(0).toBool(), false);
        QVERIFY(save_spy.at(0).at(3).toString().contains("hasn't finished"));
        QCOMPARE(backup_spy.count(), 1);
        QCOMPARE(wallet->backup_calls, 0);
    }

    // Once recovery finishes, saves succeed again.
    model->setHistoryRecovery(QString{});
    QSignalSpy ok_spy(model->backup(), &WalletBackupModel::saveFinished);
    QVERIFY(model->backup()->saveWalletFile(dir.filePath("allowed.bak"), /*watch_only=*/false));
    QTRY_COMPARE(ok_spy.count(), 1);
    QCOMPARE(ok_spy.at(0).at(0).toBool(), true);
    QCOMPARE(wallet->backup_calls, 1);
}

void WalletQmlModelTests::newAddressesPausedWhileImportRecovers()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QSignalSpy paused_spy(model.get(), &WalletQmlModel::historyRecoveryChanged);

    // The rescan may not have reached an address that was already used.
    for (const QString& state : {QStringLiteral("running"), QStringLiteral("failed")}) {
        model->setHistoryRecovery(state);
        QVERIFY(model->newAddressesPaused());
        QVERIFY(!model->ensureReceivingAddress());
        QVERIFY(!model->ensureReceivingAddress(true));
        QVERIFY(!model->commitPaymentRequest());
        QVERIFY(!model->prepareTransaction());
        QVERIFY(model->payment()->transactionError().contains("hasn't finished"));
        QVERIFY(!model->payment()->transactionNeedsUnlock());
    }
    QVERIFY(DrainWalletStrand(*model));
    QCOMPARE(wallet->get_new_destination_calls, 0);
    QCOMPARE(paused_spy.count(), 2);

    // Nothing is left to rescan.
    for (const QString& state : {QStringLiteral("incomplete"), QString{}}) {
        model->setHistoryRecovery(state);
        QVERIFY(!model->newAddressesPaused());
    }
    QSignalSpy addr_spy(model.get(), &WalletQmlModel::receivingAddressFinished);
    QVERIFY(model->ensureReceivingAddress());
    QTRY_COMPARE(addr_spy.count(), 1);
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QVERIFY(!model->prepareTransaction());
    QVERIFY(!model->payment()->transactionError().contains("hasn't finished"));
}

void WalletQmlModelTests::availableReceiveAddressTypesHideUnavailableTaproot()
{
    {
        std::unique_ptr<WalletQmlModel, DrainWalletModel> empty_model{new WalletQmlModel()};
        QVERIFY(empty_model->defaultReceiveAddressType().isEmpty());
    }

    {
        auto [wallet, model] = MakePasswordWalletModel();
        QVERIFY(model);

        QVariantList types = model->availableReceiveAddressTypes();
        QCOMPARE(types.size(), 4);
        QCOMPARE(types.front().toMap().value("id").toString(), QString("bech32m"));
    }

    {
        auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
            w.taproot_enabled = false;
        });
        QVERIFY(model);
        QVariantList types = model->availableReceiveAddressTypes();
        QCOMPARE(types.size(), 3);
        for (const QVariant& type : types) {
            QVERIFY(type.toMap().value("id").toString() != QString("bech32m"));
        }
    }
}

void WalletQmlModelTests::walletPreferencesIgnoreLateReservation()
{
    ReceiveAddressSettings fixture;
    ManualExecutor executor;
    PreferencesStore store{executor};
    const QString name = QStringLiteral("example");
    WalletPreferences initial{name, store, &fixture.args};
    initial.setReservedReceiveAddress(QStringLiteral("unused"));
    initial.setPreferredReceiveAddressType(QStringLiteral("legacy"));
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(initial.reservedReceiveAddress(), QStringLiteral("unused"));

    WalletPreferences existing{name, store};
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(existing.reservedReceiveAddress(), QStringLiteral("unused"));

    WalletPreferences reopened{name, store, &fixture.args};
    QVERIFY(!reopened.isReady());
    executor.drain();
    // The old reservation has been read, but its GUI callback is still queued.
    reopened.setReservedReceiveAddress({});
    QCoreApplication::processEvents();
    QVERIFY(reopened.isReady());
    QCOMPARE(reopened.preferredReceiveAddressType(), QStringLiteral("legacy"));
    QVERIFY(reopened.reservedReceiveAddress().isEmpty());
    executor.drain();
    WalletPreferences restored{name, store};
    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(restored.reservedReceiveAddress().isEmpty());

    // Moved-from instances remain safe to inspect and ignore writes.
    const auto inspect_moved_from = [](WalletPreferences& prefs) {
        QVERIFY(prefs.reservedReceiveAddress().isEmpty());
        QVERIFY(prefs.preferredReceiveAddressType().isEmpty());
        QVERIFY(prefs.isReady());
        prefs.setReservedReceiveAddress(QStringLiteral("ignored"));
        prefs.setPreferredReceiveAddressType(QStringLiteral("bech32"));
        QVERIFY(prefs.reservedReceiveAddress().isEmpty());
        QVERIFY(prefs.preferredReceiveAddressType().isEmpty());
    };
    WalletPreferences moved = std::move(existing);
    QCOMPARE(moved.reservedReceiveAddress(), QStringLiteral("unused"));
    inspect_moved_from(existing); // NOLINT(bugprone-use-after-move)
}

void WalletQmlModelTests::walletPreferencesSerializesReopenBehindQueuedWrite()
{
    ReceiveAddressSettings fixture;
    ManualExecutor executor;
    PreferencesStore store{executor};
    const QString name = QStringLiteral("reopen-wallet");

    WalletPreferences first{name, store, &fixture.args};
    executor.drain();
    QCoreApplication::processEvents();

    // Queue a preference write without draining the preferences strand first.
    first.setPreferredReceiveAddressType(QStringLiteral("bech32"));
    QVERIFY(fixture.preferences().isNull());

    // Opening the wallet before the write finishes serializes the load behind it.
    WalletPreferences reopened{name, store, &fixture.args};
    QVERIFY(!reopened.isReady());
    bool ready_fired{false};
    reopened.whenReady([&] { ready_fired = true; });
    QVERIFY(!ready_fired);

    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(reopened.isReady());
    QVERIFY(ready_fired);
    QCOMPARE(reopened.preferredReceiveAddressType(), QStringLiteral("bech32"));

    // An explicit invalid CLI -addresstype overrides settings.json rather than falling back.
    QmlCoreSettings::SetRwSetting(fixture.args, QStringLiteral("addresstype"), common::SettingsValue{"legacy"});
    const char* argv[]{"receive-settings-test", "-addresstype=invalid"};
    std::string parse_error;
    QVERIFY(fixture.args.ParseParameters(2, argv, parse_error));
    WalletPreferences cli_override{name, store, &fixture.args};
    QVERIFY(cli_override.configuredAddressType().isEmpty());
    executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::walletPreferencesRestoresPreferredTypeOnRejectedWrite()
{
    ReceiveAddressSettings fixture;
    ManualExecutor executor;
    PreferencesStore store{executor};
    const QString name = QString::fromLatin1(TEST_WALLET_NAME);
    WalletPreferences prefs{name, store, &fixture.args};
    executor.drainWithGui();
    QVERIFY(prefs.isReady());

    prefs.setPreferredReceiveAddressType(QStringLiteral("bech32"));
    executor.drainWithGui();
    QCOMPARE(prefs.preferredReceiveAddressType(), QStringLiteral("bech32"));

    store.close();
    prefs.setPreferredReceiveAddressType(QStringLiteral("legacy"));
    QCOMPARE(prefs.preferredReceiveAddressType(), QStringLiteral("bech32"));
}

void WalletQmlModelTests::receiveWaitsForSavedReservationBeforeGeneratingAddress()
{
    ReceiveAddressSettings fixture;
    common::SettingsValue preferences{UniValue::VOBJ};
    preferences.pushKV(TEST_WALLET_NAME, "bech32");
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
    QVERIFY(fixture.args.WriteSettingsFile());

    const QString saved_key = QStringLiteral("receiveAddressReservations/w_%1")
        .arg(QString::fromLatin1(QByteArray(TEST_WALLET_NAME).toHex()));
    const QString saved_address = VALID_MAINNET_ADDRESS;
    {
        QSettings settings;
        settings.setValue(saved_key, saved_address);
        settings.sync();
    }

    // 1) First-open Receive waits for the preferences executor and reuses
    // the saved reservation without generating a fresh destination.
    {
        ManualExecutor wallet_executor;
        ManualExecutor preferences_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{preferences_executor};
        auto new_destination_calls = std::make_shared<std::atomic_int>(0);
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [new_destination_calls](OutputType, const std::string&) -> util::Result<CTxDestination> {
            ++(*new_destination_calls);
            return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletPreferences wallet_prefs{session->walletName(), store, &fixture.args};
        WalletQmlModel model{session, std::move(wallet_prefs)};
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(preferences_executor.pending() > 0);

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress());
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(finished.isEmpty());
        QCOMPARE(new_destination_calls->load(), 0);
        QVERIFY(model.receivingAddress()->address().isEmpty());

        preferences_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(new_destination_calls->load(), 0);
        QCOMPARE(model.receivingAddress()->address(), saved_address);
        QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("bech32"));

        QSignalSpy shutdown_spy{&model, &WalletQmlModel::shutdownFinished};
        model.beginShutdown();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        preferences_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(shutdown_spy.size(), 1);
    }

    // 2) Shutting down while a deferred receive request is waiting cancels it
    // cleanly without generating an address or leaving shutdown blocked.
    {
        ManualExecutor wallet_executor;
        ManualExecutor preferences_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{preferences_executor};
        auto new_destination_calls = std::make_shared<std::atomic_int>(0);
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [new_destination_calls](OutputType, const std::string&) -> util::Result<CTxDestination> {
            ++(*new_destination_calls);
            return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletPreferences wallet_prefs{session->walletName(), store, &fixture.args};
        WalletQmlModel model{session, std::move(wallet_prefs)};
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(preferences_executor.pending() > 0);

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QSignalSpy shutdown_spy{&model, &WalletQmlModel::shutdownFinished};
        QVERIFY(model.ensureReceivingAddress());
        model.beginShutdown();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(session->isClosing());
        QVERIFY(shutdown_spy.isEmpty());

        preferences_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(shutdown_spy.size(), 1);
        QVERIFY(finished.isEmpty());
        QCOMPARE(new_destination_calls->load(), 0);
    }
}

void WalletQmlModelTests::walletShutdownDrainsAndSuppressesPreferenceWrites()
{
    ReceiveAddressSettings fixture;
    ManualExecutor wallet_executor;
    ManualExecutor preferences_executor;
    NodeSession node_session{wallet_executor, fixture.node};
    PreferencesStore store{preferences_executor};
    auto wallet = std::make_unique<FakePasswordWallet>();
    auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
    WalletPreferences wallet_prefs{session->walletName(), store, &fixture.args};
    WalletQmlModel model{session, std::move(wallet_prefs)};
    wallet_executor.drain();
    preferences_executor.drain();
    QCoreApplication::processEvents();

    model.setDefaultReceiveAddressType(QStringLiteral("bech32"));
    QVERIFY(preferences_executor.pending() > 0);
    QVERIFY(fixture.preferences().isNull());

    QSignalSpy shutdown_spy{&model, &WalletQmlModel::shutdownFinished};
    model.beginShutdown();
    // Writes submitted after shutdown starts must be suppressed.
    model.setDefaultReceiveAddressType(QStringLiteral("legacy"));
    QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("bech32"));

    wallet_executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(session->isClosing());
    QVERIFY(shutdown_spy.isEmpty());

    preferences_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(shutdown_spy.size(), 1);

    // By the time shutdownFinished fires, the queued settings write has already landed on disk.
    common::SettingsValue saved;
    QString error;
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("bech32"));
}

void WalletQmlModelTests::importedAddressTypeIsUsedForReceiveAndChange_data()
{
    QTest::addColumn<QString>("script");
    QTest::addColumn<QString>("type");
    QTest::addColumn<bool>("change_type_set");
    QTest::newRow("nested segwit") << QStringLiteral("sh(wpkh(%1))") << QStringLiteral("p2sh-segwit") << true;
    QTest::newRow("legacy") << QStringLiteral("pkh(%1)") << QStringLiteral("legacy") << true;
    QTest::newRow("segwit") << QStringLiteral("wpkh(%1)") << QStringLiteral("bech32") << false;
}

void WalletQmlModelTests::importedAddressTypeIsUsedForReceiveAndChange()
{
    QFETCH(QString, script);
    QFETCH(QString, type);
    QFETCH(bool, change_type_set);
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "imported", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    const QString tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    AddActiveDescriptor(raw_wallet, script.arg(tpub + "/0/*").toStdString(), /*internal=*/false);
    AddActiveDescriptor(raw_wallet, script.arg(tpub + "/1/*").toStdString(), /*internal=*/true);
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);

    const QVariantList types = model->availableReceiveAddressTypes();
    QCOMPARE(types.size(), 1);
    QCOMPARE(types.front().toMap().value("id").toString(), type);
    QCOMPARE(model->defaultReceiveAddressType(), type);

    std::optional<std::optional<OutputType>> change_type;
    QVERIFY(DrainWalletStrand(*model));
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl& coin_control,
                                        bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        change_type = coin_control.m_change_type;
        change_pos = -1;
        fee = 250;
        return MakeTransactionRef(CMutableTransaction{});
    };
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);
    QSignalSpy prepared(model->payment(), &WalletPayment::prepareTransactionFinished);
    QVERIFY(model->prepareTransaction());
    QTRY_COMPARE(prepared.count(), 1);
    QVERIFY(change_type.has_value());
    QCOMPARE(change_type->has_value(), change_type_set);
    if (change_type_set) QCOMPARE(QString::fromStdString(FormatOutputType(**change_type)), type);
}

void WalletQmlModelTests::changeTypeFollowsRecipientWhenWalletHasIt()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "imported", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    const QString tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    AddActiveDescriptor(raw_wallet, QStringLiteral("pkh(%1/1/*)").arg(tpub).toStdString(), /*internal=*/true);
    AddActiveDescriptor(raw_wallet, QStringLiteral("sh(wpkh(%1/3/*))").arg(tpub).toStdString(), /*internal=*/true);
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);

    std::optional<std::optional<OutputType>> change_type;
    QVERIFY(DrainWalletStrand(*model));
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl& coin_control,
                                        bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        change_type = coin_control.m_change_type;
        change_pos = -1;
        fee = 250;
        return MakeTransactionRef(CMutableTransaction{});
    };
    // Core matches a legacy recipient with legacy change.
    CKey key;
    key.MakeNewKey(/*fCompressed=*/true);
    SetValidRecipient(*model, QString::fromStdString(EncodeDestination(PKHash{key.GetPubKey()})));
    QSignalSpy prepared(model->payment(), &WalletPayment::prepareTransactionFinished);
    QVERIFY(model->prepareTransaction());
    QTRY_COMPARE(prepared.count(), 1);
    QVERIFY(change_type.has_value());
    QVERIFY(!change_type->has_value());

    // Core would pick SegWit change, which this wallet does not have.
    change_type.reset();
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);
    QVERIFY(model->prepareTransaction());
    QTRY_COMPARE(prepared.count(), 2);
    QVERIFY(change_type.has_value());
    QCOMPARE(*change_type, std::optional<OutputType>{OutputType::P2SH_SEGWIT});
}

void WalletQmlModelTests::receiveAddressTypesFollowActiveDescriptors()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "imported", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    const QString tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    AddActiveDescriptor(raw_wallet, QStringLiteral("sh(wpkh(%1/0/*))").arg(tpub).toStdString(), /*internal=*/false);
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);
    QVERIFY(DrainWalletStrand(*model));
    QCOMPARE(model->property("availableReceiveAddressTypes").toList().size(), 1);

    QSignalSpy changed{model.get(), &WalletQmlModel::availableReceiveAddressTypesChanged};
    AddActiveDescriptor(raw_wallet, QStringLiteral("pkh(%1/2/*)").arg(tpub).toStdString(), /*internal=*/false);
    QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 5000);
    const QVariantList types = model->property("availableReceiveAddressTypes").toList();
    QCOMPARE(types.size(), 2);
    QCOMPARE(types.back().toMap().value("id").toString(), QString("legacy"));
}

void WalletQmlModelTests::receiveAddressTypeDefaultPersistsPerWallet()
{
    ReceiveAddressSettings fixture;
    common::SettingsValue preferences{UniValue::VOBJ};
    preferences.pushKV(OTHER_WALLET_NAME, "legacy");
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
    auto [wallet, model] = MakePasswordWalletModel(&fixture.node, [](FakePasswordWallet& w) {
        w.default_address_type = OutputType::BECH32;
    }, &fixture.args);
    QVERIFY(model);
    QVERIFY(DrainWalletPreferences(model));
    QCOMPARE(model->defaultReceiveAddressType(), QString("bech32m"));

    model->setDefaultReceiveAddressType("p2sh-segwit");
    QCOMPARE(model->defaultReceiveAddressType(), QString("p2sh-segwit"));
    QVERIFY(DrainWalletPreferences(model));
    common::SettingsValue saved;
    QString error;
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("p2sh-segwit"));
    QCOMPARE(saved[OTHER_WALLET_NAME].get_str(), std::string("legacy"));
    QVERIFY(fixture.args.ReadSettingsFile());
    auto [restored_wallet, restored_model] = MakePasswordWalletModel(&fixture.node, {}, &fixture.args);
    QVERIFY(restored_model);
    QVERIFY(DrainWalletPreferences(restored_model));
    QCOMPARE(restored_model->defaultReceiveAddressType(), QString("p2sh-segwit"));

    model->setDefaultReceiveAddressType("invalid");
    QCOMPARE(model->defaultReceiveAddressType(), QString("p2sh-segwit"));
    model->setDefaultReceiveAddressType("bech32m");
    QCOMPARE(model->defaultReceiveAddressType(), QString("bech32m"));
    QVERIFY(DrainWalletPreferences(model));

    auto [no_taproot_wallet, no_taproot_model] = MakePasswordWalletModel(&fixture.node, [](FakePasswordWallet& w) {
        w.taproot_enabled = false;
    }, &fixture.args);
    QVERIFY(no_taproot_model);
    QVERIFY(DrainWalletPreferences(no_taproot_model));
    QCOMPARE(no_taproot_model->defaultReceiveAddressType(), QString("bech32"));
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), "malformed");
    auto [malformed_wallet, malformed_model] = MakePasswordWalletModel(&fixture.node, [](FakePasswordWallet& w) {
        w.taproot_enabled = false;
    }, &fixture.args);
    QVERIFY(malformed_model);
    QVERIFY(DrainWalletPreferences(malformed_model));
    QCOMPARE(malformed_model->defaultReceiveAddressType(), QString("bech32"));
    malformed_model->setDefaultReceiveAddressType("legacy");
    QCOMPARE(malformed_model->defaultReceiveAddressType(), QString("legacy"));
    QVERIFY(DrainWalletPreferences(malformed_model));
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QVERIFY(saved.isObject());
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("legacy"));
}

void WalletQmlModelTests::receiveAddressTypeNoSettings_data()
{
    QTest::addColumn<bool>("existing_file");
    QTest::newRow("absent") << false;
    QTest::newRow("existing") << true;
}

void WalletQmlModelTests::receiveAddressTypeNoSettings()
{
    QFETCH(bool, existing_file);
    ReceiveAddressSettings fixture;
    UniValue preferences{UniValue::VOBJ};
    preferences.pushKV(TEST_WALLET_NAME, "legacy");
    UniValue original_settings{UniValue::VOBJ};
    original_settings.pushKV(RECEIVE_ADDRESS_TYPES_SETTING, preferences);
    const QByteArray original{QByteArray::fromStdString(original_settings.write())};
    if (existing_file) {
        QFile file(fixture.path());
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
    }
    fixture.args.LockSettings([](common::Settings& settings) { settings.forced_settings.erase("settings"); });
    const char* argv[]{"receive-settings-test", "-nosettings"};
    std::string error;
    QVERIFY(fixture.args.ParseParameters(2, argv, error));
    QVERIFY(!fixture.args.GetSettingsPath());
    auto [wallet, model] = MakePasswordWalletModel(&fixture.node, {}, &fixture.args);
    QVERIFY(model);
    QVERIFY(EnsureReceivingAddressAndWait(*model, false, "bech32"));
    QVERIFY(!model->receivingAddress()->address().isEmpty());
    QVERIFY(DrainWalletPreferences(model));
    QCOMPARE(model->defaultReceiveAddressType(), QString("bech32"));
    QVERIFY(model->settingsError().isEmpty());
    QVERIFY(model->available());
    QVERIFY(fixture.preferences().isNull());
    QVERIFY(EnsureReceivingAddressAndWait(*model, true));
    QCOMPARE(wallet->new_destination_types.back(), OutputType::BECH32);
    QVERIFY(DrainWalletPreferences(model));
    QCOMPARE(QFile::exists(fixture.path()), existing_file);
    if (existing_file) {
        QFile file(fixture.path());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }
    QVERIFY(!QFile::exists(fixture.path() + ".tmp"));
}

void WalletQmlModelTests::receiveAddressTypeWriteFailure()
{
    ReceiveAddressSettings fixture;
    common::SettingsValue preferences{UniValue::VOBJ};
    preferences.pushKV(TEST_WALLET_NAME, "bech32m");
    preferences.pushKV(OTHER_WALLET_NAME, "legacy");
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
    QVERIFY(fixture.args.WriteSettingsFile());
    QVERIFY(QDir().mkdir(fixture.path() + ".tmp"));
    auto [wallet, model] = MakePasswordWalletModel(&fixture.node, {}, &fixture.args);
    QVERIFY(model);
    SetSegwitDestinationGenerator(wallet);
    model->currentPaymentRequest()->setNoteSelf("Keep this draft");
    QVERIFY(EnsureReceivingAddressAndWait(*model, false, "bech32"));
    const auto address = model->receivingAddress()->address();
    QVERIFY(DrainWalletPreferences(model));
    QCOMPARE(model->defaultReceiveAddressType(), QString("bech32"));
    QCOMPARE(fixture.preferences().write(), preferences.write());
    common::SettingsValue saved;
    QString error;
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved.write(), preferences.write());

    QVERIFY(QDir().rmdir(fixture.path() + ".tmp"));
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QVERIFY(DrainWalletPreferences(model));
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved.write(), preferences.write());
    QCOMPARE(model->receivingAddress()->address(), address);
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), QString("Keep this draft"));
    QCOMPARE(wallet->get_new_destination_calls, 1);

    QVERIFY(EnsureReceivingAddressAndWait(*model, false, "bech32"));
    QVERIFY(DrainWalletPreferences(model));
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("bech32"));
    QCOMPARE(saved[OTHER_WALLET_NAME].get_str(), std::string("legacy"));
    QCOMPARE(model->receivingAddress()->address(), address);
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), QString("Keep this draft"));
    QCOMPARE(wallet->get_new_destination_calls, 1);
}

void WalletQmlModelTests::receiveAddressTypeReselectAfterReopen()
{
    ReceiveAddressSettings fixture;
    common::SettingsValue preferences{UniValue::VOBJ};
    preferences.pushKV(TEST_WALLET_NAME, "bech32m");
    preferences.pushKV(OTHER_WALLET_NAME, "legacy");
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
    QVERIFY(fixture.args.WriteSettingsFile());
    // Obstruct the temporary file without relying on platform-specific permissions.
    QVERIFY(QDir().mkdir(fixture.path() + ".tmp"));
    auto [wallet, model] = MakePasswordWalletModel(&fixture.node, {}, &fixture.args);
    QVERIFY(model);
    SetSegwitDestinationGenerator(wallet);
    QVERIFY(EnsureReceivingAddressAndWait(*model, false, "bech32"));
    const auto address = model->receivingAddress()->address();
    QVERIFY(DrainWalletPreferences(model));
    model.reset();
    QVERIFY(QDir().rmdir(fixture.path() + ".tmp"));

    auto [restored_wallet, restored_model] = MakePasswordWalletModel(&fixture.node, [](FakePasswordWallet& w) {
        w.get_address_result = true;
    }, &fixture.args);
    QVERIFY(restored_model);
    SetSegwitDestinationGenerator(restored_wallet);
    QVERIFY(DrainWalletPreferences(restored_model));
    QVERIFY(EnsureReceivingAddressAndWait(*restored_model));
    QVERIFY(DrainWalletPreferences(restored_model));
    QCOMPARE(restored_model->defaultReceiveAddressType(), QString("bech32m"));
    QCOMPARE(restored_model->receivingAddress()->address(), address);
    QCOMPARE(restored_wallet->get_new_destination_calls, 0);
    common::SettingsValue saved;
    QString error;
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved.write(), preferences.write());

    restored_model->currentPaymentRequest()->setNoteSelf("Keep reopened draft");
    QVERIFY(EnsureReceivingAddressAndWait(*restored_model, false, "bech32"));
    QCOMPARE(restored_model->defaultReceiveAddressType(), QString("bech32"));
    QVERIFY(DrainWalletPreferences(restored_model));
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("bech32"));
    QCOMPARE(saved[OTHER_WALLET_NAME].get_str(), std::string("legacy"));
    QCOMPARE(restored_model->receivingAddress()->address(), address);
    QCOMPARE(restored_model->currentPaymentRequest()->noteSelf(), QString("Keep reopened draft"));
    QCOMPARE(restored_wallet->get_new_destination_calls, 0);

    QVERIFY(EnsureReceivingAddressAndWait(*restored_model, true));
    QCOMPARE(restored_wallet->new_destination_types.back(), OutputType::BECH32);
    QCOMPARE(restored_wallet->get_new_destination_calls, 1);
    QVERIFY(DrainWalletPreferences(restored_model));
}

void WalletQmlModelTests::receiveAddressTypeQueuedWrites_data()
{
    QTest::addColumn<QString>("initial_type");
    QTest::newRow("legacy") << QStringLiteral("legacy");
    QTest::newRow("bech32m") << QStringLiteral("bech32m");
}

void WalletQmlModelTests::receiveAddressTypeQueuedWrites()
{
    QFETCH(QString, initial_type);
    ReceiveAddressSettings fixture;
    ManualExecutor executor;
    ManualExecutor other_executor;
    NodeSession node{executor, fixture.node};
    PreferencesStore preferences{executor};
    PreferencesStore other_preferences{other_executor};
    auto session = WalletSession::Create(executor, std::make_unique<FakePasswordWallet>(), &node);
    WalletQmlModel model{session, WalletPreferences{session->walletName(), preferences, &fixture.args}};
    auto other_wallet = std::make_unique<FakePasswordWallet>();
    other_wallet->wallet_name = OTHER_WALLET_NAME;
    auto other_session = WalletSession::Create(other_executor, std::move(other_wallet), &node);
    WalletQmlModel other_model{other_session, WalletPreferences{other_session->walletName(), other_preferences, &fixture.args}};
    other_executor.drainWithGui();
    executor.drainWithGui();
    model.setDefaultReceiveAddressType(initial_type);
    executor.drainWithGui();

    model.setDefaultReceiveAddressType("bech32");
    model.setDefaultReceiveAddressType("bech32m");
    other_model.setDefaultReceiveAddressType("legacy");
    other_executor.drainWithGui();
    QVERIFY(executor.pending() > 0);
    QCOMPARE(model.defaultReceiveAddressType(), QString("bech32m"));
    QCOMPARE(other_model.defaultReceiveAddressType(), QString("legacy"));
    executor.drainWithGui();
    common::SettingsValue saved;
    QString error;
    QVERIFY2(fixture.readSavedPreferences(saved, error), qPrintable(error));
    QCOMPARE(saved[TEST_WALLET_NAME].get_str(), std::string("bech32m"));
    QCOMPARE(saved[OTHER_WALLET_NAME].get_str(), std::string("legacy"));
}

void WalletQmlModelTests::receivingAddressIsStableUntilRotatedOrPaid()
{
    const QString fake_key = QStringLiteral("receiveAddressReservations/w_") + QString::fromLatin1(QByteArray("fake-wallet").toHex());
    QSettings settings;
    settings.remove(fake_key);
    const auto cleanup = qScopeGuard([&] {
        QSettings s;
        s.remove(fake_key);
    });
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QCOMPARE(wallet->new_destination_types.back(), OutputType::BECH32M);
    const auto address = model->receivingAddress()->address();
    QVERIFY(!address.isEmpty());
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QVERIFY(EnsureReceivingAddressAndWait(*model, true));
    QCOMPARE(wallet->get_new_destination_calls, 2);
    QVERIFY(EnsureReceivingAddressAndWait(*model, false, "bech32"));
    QCOMPARE(wallet->new_destination_types.back(), OutputType::BECH32);
    QCOMPARE(model->defaultReceiveAddressType(), QString("bech32"));

    CMutableTransaction incoming;
    incoming.vout.emplace_back(1, GetScriptForDestination(model->receivingAddress()->destination()));
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    wallet->setTransactionDetails(payment);
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    model->currentPaymentRequest()->setLabel("Too late");
    QVERIFY(!CommitReceivingPaymentRequestAndWait(*model));
    QVERIFY(model->receivingAddress()->paymentReceived());
    QCOMPARE(model->receiveRequests()->count(), 0);
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QCOMPARE(wallet->get_new_destination_calls, 4);
    QCOMPARE(wallet->set_address_receive_request_calls, 0);
}

void WalletQmlModelTests::receivingAddressCreationAndRequestPersistenceAreSeparate_data()
{
    QTest::addColumn<QString>("note");
    QTest::newRow("empty") << QString{};
    QTest::newRow("private-note") << QStringLiteral("Only a private note");
}

void WalletQmlModelTests::receivingAddressCreationAndRequestPersistenceAreSeparate()
{
    QFETCH(QString, note);
    const QString fake_key = QStringLiteral("receiveAddressReservations/w_") + QString::fromLatin1(QByteArray("fake-wallet").toHex());
    QSettings settings;
    settings.remove(fake_key);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    const auto address = model->receivingAddress()->address();
    QCOMPARE(model->receiveRequests()->count(), 0);
    QTRY_VERIFY((settings.sync(), settings.contains(fake_key)));
    // Reopening the wallet restores its unused receiving address without
    // consuming another key or saving a payment request.
    auto [restored_wallet, restored_model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.get_address_result = true;
    });
    QVERIFY(restored_model);
    QVERIFY(DrainWalletPreferences(restored_model));
    QVERIFY(EnsureReceivingAddressAndWait(*restored_model));
    QCOMPARE(restored_model->receivingAddress()->address(), address);
    QCOMPARE(restored_wallet->get_new_destination_calls, 0);
    model->currentPaymentRequest()->setNoteSelf(note);
    wallet->set_address_receive_request_result = false;
    QVERIFY(!CommitReceivingPaymentRequestAndWait(*model));
    QCOMPARE(model->receivingAddress()->address(), address);
    QTRY_VERIFY((settings.sync(), settings.contains(fake_key)));
    wallet->set_address_receive_request_result = true;
    QVERIFY(CommitReceivingPaymentRequestAndWait(*model));
    QCOMPARE(model->currentPaymentRequest()->address(), address);
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QCOMPARE(model->receiveRequests()->count(), 1);
    QCOMPARE(model->currentPaymentRequest()->amount()->satoshi(), CAmount{0});
    QCOMPARE(model->currentPaymentRequest()->label(), QString{});
    QCOMPARE(model->currentPaymentRequest()->message(), QString{});
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), note);
    QVERIFY(!CommitReceivingPaymentRequestAndWait(*model));
    QVERIFY(model->receivingAddress()->address().isEmpty());
    QTRY_VERIFY((settings.sync(), !settings.contains(fake_key)));
    model->currentPaymentRequest()->clear();
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QCOMPARE(wallet->get_new_destination_calls, 2);
    settings.remove(fake_key);
}

// Distinct synthetic fee weights keep the balance-edge fixtures independent of preset names.
static unsigned int TestFeeWeight(unsigned int target)
{
    return target == 2 ? 1 : target == 6 ? 2 : target == 10 ? 6 : 0;
}

void WalletQmlModelTests::feeTargetIndex_mapsStandardTargets()
{
    WalletQmlModel model;

    QCOMPARE(model.feeTargetIndex(2), 0);
    QCOMPARE(model.feeTargetIndex(6), 1);
    QCOMPARE(model.feeTargetIndex(10), 2);
    QCOMPARE(model.feeTargetIndex(42), 1);
}

void WalletQmlModelTests::customFeeRateUpdatesEstimatedTarget()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    wallet->get_minimum_fee_fn = [](const wallet::CCoinControl& control) {
        switch (control.m_confirm_target.value_or(0)) {
        case 2: return CAmount{10'000};
        case 3: return CAmount{7'000};
        case 4: return CAmount{5'000};
        case 6: return CAmount{3'000};
        case 10: return CAmount{1'000};
        case 25: return CAmount{500};
        case 50: return CAmount{200};
        default: return CAmount{0};
        }
    };

    model->setCustomFeeRate("5.1");
    QTRY_COMPARE(model->feeTargetBlocks(), 4U);
    model->setCustomFeeRate("3");
    QTRY_COMPARE(model->feeTargetBlocks(), 6U);
    model->setCustomFeeRate("0.5");
    QTRY_COMPARE(model->feeTargetBlocks(), 25U);
    model->setCustomFeeRate("0.1");
    QTRY_COMPARE(model->feeTargetBlocks(), 50U);
    model->setCustomFeeRate("12");
    QTRY_COMPARE(model->feeTargetBlocks(), 2U);

    model->setCustomFeeTarget(3);
    QCOMPARE(model->feeTargetBlocks(), 3U);
    QTRY_COMPARE(model->customFeeRate(), QStringLiteral("7.000"));

    model->setCustomFeeTarget(50);
    QCOMPARE(model->feeTargetBlocks(), 50U);
    QTRY_COMPARE(model->customFeeRate(), QStringLiteral("0.200"));

    wallet->get_minimum_fee_fn = [](const wallet::CCoinControl&) { return CAmount{1'000}; };
    model->setCustomFeeRate("2");
    QVERIFY(DrainWalletStrand(*model));
    QCOMPARE(model->feeTargetBlocks(), 50U);

    wallet->get_minimum_fee_fn = [](const wallet::CCoinControl&) { return CAmount{0}; };
    model->setCustomFeeTarget(6);
    QVERIFY(DrainWalletStrand(*model));
    QCoreApplication::processEvents();
    QCOMPARE(model->feeTargetBlocks(), 6U);
    QCOMPARE(model->customFeeRate(), QStringLiteral("2"));

    // A slider-suggested rate is cleared when a subsequent target has no estimate.
    wallet->get_minimum_fee_fn = [](const wallet::CCoinControl&) { return CAmount{3'500}; };
    model->setCustomFeeTarget(4);
    QTRY_COMPARE(model->customFeeRate(), QStringLiteral("3.500"));
    wallet->get_minimum_fee_fn = [](const wallet::CCoinControl&) { return CAmount{0}; };
    model->setCustomFeeTarget(6);
    QVERIFY(DrainWalletStrand(*model));
    QCoreApplication::processEvents();
    QCOMPARE(model->feeTargetBlocks(), 6U);
    QCOMPARE(model->customFeeRate(), QString{});
    QVERIFY(!model->customFeeRateValid());
}

void WalletQmlModelTests::estimatedFeeForTarget_returnsEmptyWhenUnavailable()
{
    WalletQmlModel model;

    QCOMPARE(model.estimatedFeeForTarget(2), QString());
    QCOMPARE(model.estimatedFeeForTarget(6), QString());
    QCOMPARE(model.estimatedFee(), QString());
}

void WalletQmlModelTests::scheduleFeeEstimates_populatesFormattedEstimates()
{
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    SetValidRecipient(model);

    std::vector<FeeEstimateCall> calls;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        calls.push_back({
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() || !coin_control.ListSelected().empty(),
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size(),
        });
        change_pos = -1;
        fee = TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 100;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model.scheduleFeeEstimates();

    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(model.feeEstimatePending());
    QCOMPARE(model.estimatedFeeForTarget(6), QString());

    executor.drainWithGui();
    CompareFeeEstimateCalls(calls, {
                                       {2, false, false, std::nullopt, 1},
                                       {6, false, false, std::nullopt, 1},
                                       {10, false, false, std::nullopt, 1},
                                   });
    QVERIFY(!model.feeEstimatePending());
    QCOMPARE(model.estimatedFeeForTarget(2), QStringLiteral("0.00000100 BTC"));
    QCOMPARE(model.estimatedFeeForTarget(6), QStringLiteral("0.00000200 BTC"));
    QCOMPARE(model.estimatedFeeForTarget(10), QStringLiteral("0.00000600 BTC"));
    QCOMPARE(model.estimatedFee(), QStringLiteral("0.00000200 BTC"));
}

void WalletQmlModelTests::scheduleFeeEstimates_reportsUnavailableNetworkEstimates()
{
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "fallback-disabled-test", nullptr};
    raw_wallet.m_allow_fallback_fee = false;
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);
    QVERIFY(model);
    SetValidRecipient(*model);

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getRequiredFee);
    wallet->get_fee_reason_fn = [](const wallet::CCoinControl&) { return FeeReason::FALLBACK; };

    model->scheduleFeeEstimates();

    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(model->feeEstimationUnavailable());
    QCOMPARE(model->estimatedFeeForTarget(2), QString());
    QCOMPARE(model->estimatedFeeForTarget(6), QString());
    QCOMPARE(model->estimatedFeeForTarget(10), QString());
    QCOMPARE(model->estimatedFeeSatoshi(), qint64{-1});
    QCOMPARE(wallet->calls.createTransaction.load(), 0);

    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl&, bool,
                                       int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        return MakeTransactionRef(CMutableTransaction{});
    };

    wallet->get_fee_reason_fn = [](const wallet::CCoinControl&) { return FeeReason::FEE_RATE_ESTIMATOR; };
    QSignalSpy estimate_changed{model.get(), &WalletQmlModel::estimatedFeeChanged};
    model->scheduleFeeEstimates();

    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!model->feeEstimationUnavailable());
    QCOMPARE(model->estimatedFeeSatoshi(), qint64{250});
    QVERIFY(estimate_changed.count() > 0);

    wallet->get_fee_reason_fn = [](const wallet::CCoinControl&) { return FeeReason::FALLBACK; };
    model->scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(model->feeEstimationUnavailable());

    raw_wallet.m_allow_fallback_fee = true;
    model->scheduleFeeEstimates();

    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!model->feeEstimationUnavailable());
    QCOMPARE(model->estimatedFeeSatoshi(), qint64{250});
}

void WalletQmlModelTests::setFeeTargetBlocks_refreshesAnUnavailableTarget()
{
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "fallback-disabled-preset-test", nullptr};
    raw_wallet.m_allow_fallback_fee = false;
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);
    QVERIFY(model);
    SetValidRecipient(*model);

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getRequiredFee);
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl&, bool,
                                       int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        return MakeTransactionRef(CMutableTransaction{});
    };
    std::atomic<bool> fast_target_recovered{false};
    wallet->get_fee_reason_fn = [&](const wallet::CCoinControl& coin_control) {
        return coin_control.m_confirm_target == 2u && !fast_target_recovered ? FeeReason::FALLBACK
                                                                            : FeeReason::FEE_RATE_ESTIMATOR;
    };

    model->setFeeTargetBlocks(6);
    model->scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!model->feeEstimationUnavailable());
    QCOMPARE(model->estimatedFeeForTarget(2), QString());

    fast_target_recovered = true;
    model->setFeeTargetBlocks(2);
    QVERIFY(model->feeEstimatePending());
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!model->feeEstimationUnavailable());
    QCOMPARE(model->estimatedFeeSatoshi(), qint64{250});
}

void WalletQmlModelTests::scheduleFeeEstimates_usesStaticRegtestFeeOverride()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);

    ThreadSafeCallLog<FeeEstimateCall> calls;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    wallet->ExpectNoCalls(wallet->calls.getRequiredFee);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        calls.Append({
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() || !coin_control.ListSelected().empty(),
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size(),
        });
        change_pos = -1;

        if (!coin_control.m_feerate.has_value()) return util::Error{Untranslated("missing regtest fee override")};

        fee = coin_control.m_feerate->GetFee(250);
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->scheduleFeeEstimates();

    QTRY_COMPARE_WITH_TIMEOUT(model->estimatedFeeForTarget(6), QStringLiteral("0.00000250 BTC"), FEE_ESTIMATE_TIMEOUT_MS);
    QCOMPARE(model->estimatedFeeForTarget(2), QStringLiteral("0.00000250 BTC"));
    QCOMPARE(model->estimatedFeeForTarget(6), QStringLiteral("0.00000250 BTC"));
    QCOMPARE(model->estimatedFeeForTarget(10), QStringLiteral("0.00000250 BTC"));
    CompareFeeEstimateCalls(calls.Snapshot(), {
                                                  {0, false, false, CAmount{wallet::DEFAULT_TRANSACTION_MINFEE}, 1},
                                                  {0, false, false, CAmount{wallet::DEFAULT_TRANSACTION_MINFEE}, 1},
                                                  {0, false, false, CAmount{wallet::DEFAULT_TRANSACTION_MINFEE}, 1},
                                              });
}

void WalletQmlModelTests::regtestFeeOverrideRespectsWalletMinimum()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "regtest-minimum-test", nullptr};
    raw_wallet.m_min_fee = CFeeRate{2000};
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);
    QVERIFY(model);
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);

    ThreadSafeCallLog<std::optional<CAmount>> rates;
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl& coin_control,
                                        bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        rates.Append(coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt);
        change_pos = -1;
        fee = 500;
        return MakeTransactionRef(CMutableTransaction{});
    };

    model->scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!model->feeEstimationUnavailable());
    QVERIFY(PrepareTransactionAndWait(*model));

    const auto snapshot = rates.Snapshot();
    QCOMPARE(snapshot.size(), size_t{4});
    for (const auto& rate : snapshot) {
        QCOMPARE(rate, std::optional<CAmount>{2000});
    }
}

void WalletQmlModelTests::customFeeRateValid_data()
{
    QTest::addColumn<QString>("rate");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<QString>("locale");
    QTest::newRow("empty") << QString{} << false << QString{};
    QTest::newRow("zero") << QStringLiteral("0.000") << false << QString{};
    QTest::newRow("negative") << QStringLiteral("-0.1") << false << QString{};
    QTest::newRow("below-minimum") << QStringLiteral("0.099") << false << QString{};
    QTest::newRow("minimum") << QStringLiteral("0.1") << true << QString{};
    QTest::newRow("minimum-padded") << QStringLiteral(" 0.100 ") << true << QString{};
    QTest::newRow("fractional") << QStringLiteral("0.123") << true << QString{};
    QTest::newRow("whole") << QStringLiteral("2") << true << QString{};
    QTest::newRow("no-whole-part") << QStringLiteral(".5") << true << QString{};
    QTest::newRow("period-only") << QStringLiteral(".") << false << QString{};
    QTest::newRow("excess-precision") << QStringLiteral("0.1001") << false << QString{};
    QTest::newRow("decimal-comma") << QStringLiteral("1,5") << true << QStringLiteral("de_DE");
    QTest::newRow("decimal-comma-no-whole-part") << QStringLiteral(",5") << true << QStringLiteral("de_DE");
    QTest::newRow("grouping-comma") << QStringLiteral("1,5") << false << QStringLiteral("en_US");
    QTest::newRow("max-money") << QStringLiteral("2100000000000") << true << QString{};
    QTest::newRow("above-max-money") << QStringLiteral("2100000000000.001") << false << QString{};
    QTest::newRow("overflows-fee") << QStringLiteral("9223372036854775.807") << false << QString{};
    QTest::newRow("overflow-whole") << QStringLiteral("9223372036854776") << false << QString{};
    QTest::newRow("overflow-wraps-to-minimum") << QStringLiteral("18446744073709552.616") << false << QString{};
}

void WalletQmlModelTests::customFeeRateValid()
{
    QFETCH(QString, rate);
    QFETCH(bool, valid);
    QFETCH(QString, locale);
    const QLocale previous_locale;
    const auto restore_locale = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    if (!locale.isEmpty()) QLocale::setDefault(QLocale{locale});
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    model->setCustomFeeRate(rate);
    QCOMPARE(model->customFeeRateValid(), valid);
}

void WalletQmlModelTests::customFeeRateRespectsRelayMinimum_data()
{
    QTest::addColumn<qlonglong>("relay_minimum");
    QTest::addColumn<QString>("rate");
    QTest::addColumn<bool>("valid");
    QTest::newRow("below-wallet-minimum") << qlonglong{100} << QStringLiteral("0.1") << true;
    QTest::newRow("below-relay-minimum") << qlonglong{1000} << QStringLiteral("0.1") << false;
    QTest::newRow("just-below-relay-minimum") << qlonglong{1000} << QStringLiteral("0.999") << false;
    QTest::newRow("at-relay-minimum") << qlonglong{1000} << QStringLiteral("1") << true;
    QTest::newRow("above-relay-minimum") << qlonglong{1000} << QStringLiteral("1.001") << true;
}

void WalletQmlModelTests::customFeeRateRespectsRelayMinimum()
{
    QFETCH(qlonglong, relay_minimum);
    QFETCH(QString, rate);
    QFETCH(bool, valid);
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    bilingual_str error;
    CTxMemPool::Options options;
    options.min_relay_feerate = CFeeRate{relay_minimum};
    node_context.mempool = std::make_unique<CTxMemPool>(options, error);
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "relay-fee-test", nullptr};
    auto [wallet, model] = MakeWalletModel(nullptr, &raw_wallet);
    QVERIFY(model);
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);
    ThreadSafeCallLog<FeeEstimateCall> calls;
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control, bool sign,
                                        int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        calls.Append({coin_control.m_confirm_target.value_or(0), sign, false,
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size()});
        change_pos = -1;
        fee = coin_control.m_feerate ? coin_control.m_feerate->GetFee(250) : 250;
        return MakeTransactionRef(CMutableTransaction{});
    };
    model->setCustomFeeEnabled(true);
    model->setCustomFeeRate(rate);
    QCOMPARE(model->minimumCustomFeeRate(), static_cast<double>(relay_minimum) / 1000);
    QCOMPARE(model->customFeeRateValid(), valid);
    model->scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QCOMPARE(!model->estimatedFee().isEmpty(), valid);
    QCOMPARE(calls.Size(), valid ? 4U : 3U);
    QCOMPARE(PrepareTransactionAndWait(*model), valid);
    QCOMPARE(calls.Size(), valid ? 5U : 3U);
    for (const auto& call : calls.Snapshot()) {
        if (call.fee_rate) QVERIFY(*call.fee_rate >= relay_minimum);
    }
}

void WalletQmlModelTests::scheduleFeeEstimates_usesCustomFeeRateWhenEnabled_data()
{
    QTest::addColumn<QString>("rate");
    QTest::addColumn<qlonglong>("per_kvb");
    QTest::addColumn<QString>("formatted_fee");
    QTest::addColumn<QString>("locale");
    QTest::newRow("whole") << QStringLiteral("2") << qlonglong{2000} << QStringLiteral("0.00000500 BTC") << QString{};
    QTest::newRow("minimum") << QStringLiteral("0.1") << qlonglong{100} << QStringLiteral("0.00000025 BTC") << QString{};
    QTest::newRow("fractional") << QStringLiteral("0.123") << qlonglong{123} << QStringLiteral("0.00000031 BTC") << QString{};
    QTest::newRow("no-whole-part") << QStringLiteral(".5") << qlonglong{500} << QStringLiteral("0.00000125 BTC") << QString{};
    QTest::newRow("decimal-comma") << QStringLiteral("1,5") << qlonglong{1500} << QStringLiteral("0.00000375 BTC") << QStringLiteral("de_DE");
}

void WalletQmlModelTests::scheduleFeeEstimates_usesCustomFeeRateWhenEnabled()
{
    QFETCH(QString, rate);
    QFETCH(qlonglong, per_kvb);
    QFETCH(QString, formatted_fee);
    QFETCH(QString, locale);
    const QLocale previous_locale;
    const auto restore_locale = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    if (!locale.isEmpty()) QLocale::setDefault(QLocale{locale});
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    ThreadSafeCallLog<FeeEstimateCall> calls;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        calls.Append({
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() || !coin_control.ListSelected().empty(),
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size(),
        });
        if (coin_control.m_feerate && !coin_control.fOverrideFeeRate) {
            return util::Error{Untranslated("custom fee must override the wallet minimum")};
        }
        change_pos = -1;
        fee = coin_control.m_feerate.has_value()
            ? coin_control.m_feerate->GetFee(250)
            : TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 100;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->setCustomFeeEnabled(true);
    model->setCustomFeeRate(rate);
    model->scheduleFeeEstimates();

    QTRY_COMPARE_WITH_TIMEOUT(model->estimatedFee(), formatted_fee, FEE_ESTIMATE_TIMEOUT_MS);
    const auto recorded_calls{calls.Snapshot()};
    QCOMPARE(recorded_calls.size(), 4U);
    for (const FeeEstimateCall& call : recorded_calls) {
        QVERIFY(!call.sign);
        QVERIFY(!call.selected_inputs);
        QCOMPARE(call.recipient_count, 1U);
        if (call.target == 0) {
            QVERIFY(call.fee_rate.has_value());
            QCOMPARE(*call.fee_rate, CAmount{per_kvb});
        } else {
            QVERIFY(!call.fee_rate.has_value());
        }
    }
    const auto called_target = [&](unsigned int target) {
        return std::ranges::any_of(recorded_calls, [&](const FeeEstimateCall& call) { return call.target == target; });
    };
    QVERIFY(called_target(0));
    QVERIFY(called_target(2));
    QVERIFY(called_target(6));
    QVERIFY(called_target(10));
}

void WalletQmlModelTests::scheduleFeeEstimates_neverUsesSubtractFeeFallback()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);
    std::atomic<bool> saw_sffo{false};
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl&, bool, int&, CAmount&) -> util::Result<CTransactionRef> {
        for (const auto& recipient : recipients) if (recipient.fSubtractFeeFromAmount) saw_sffo = true;
        return util::Error{Untranslated("amount plus fee exceeds balance")};
    };
    model->scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QCOMPARE(model->estimatedFeeSatoshi(), -1);
    QVERIFY(!saw_sffo);
    QCOMPARE(model->sendRecipientList()->currentRecipient()->cAmount(), CAmount{50'000});
}

void WalletQmlModelTests::sendAmountExhaustsBalance_requiresFeeBuffer()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->balance = 50'000;
    SetPasswordRecipient(*model, 50'000);

    QVERIFY(model->sendAmountExhaustsBalance());

    auto* recipient = model->sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);
    QSignalSpy spy{model.get(), &WalletQmlModel::sendAmountExhaustsBalanceChanged};
    recipient->amount()->setSatoshi(49'999);
    QVERIFY(!model->sendAmountExhaustsBalance());
    QVERIFY(spy.count() > 0);

    recipient->amount()->setSatoshi(50'000);
    QVERIFY(model->sendAmountExhaustsBalance());
    recipient->amount()->setSatoshi(49'000);
    QVERIFY(!model->sendAmountExhaustsBalance());
    model->sendRecipientList()->add();
    auto* second_recipient = model->sendRecipientList()->currentRecipient();
    QVERIFY(second_recipient != nullptr);
    second_recipient->address()->setAddress(VALID_MAINNET_P2SH_ADDRESS, 0);
    second_recipient->amount()->setSatoshi(1'000);
    QVERIFY(model->sendAmountExhaustsBalance());
    model->sendRecipientList()->remove();
    QVERIFY(!model->sendAmountExhaustsBalance());
}

void WalletQmlModelTests::sendAmountExhaustsBalance_usesCoinControlAvailableBalance()
{
    const COutPoint selected_outpoint{Txid::FromUint256(uint256::ONE), 1};
    std::atomic<bool> create_transaction_called{false};
    std::atomic<bool> selected_coin_control_valid{true};
    std::atomic<bool> unselected_coin_control_valid{true};

    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getBalance);
    wallet->get_available_balance_fn = [&](const wallet::CCoinControl& coin_control) {
        if (coin_control.HasSelected()) {
            if (!coin_control.IsSelected(selected_outpoint) || coin_control.m_allow_other_inputs) {
                selected_coin_control_valid.store(false);
            }
            return CAmount{20'000};
        }

        if (!coin_control.m_allow_other_inputs) {
            unselected_coin_control_valid.store(false);
        }
        return CAmount{100'000};
    };

    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                        const wallet::CCoinControl&,
                                        bool,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        create_transaction_called.store(true);
        change_pos = -1;
        fee = 200;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    QVERIFY(!model->sendAmountExhaustsBalance());

    QSignalSpy spy{model.get(), &WalletQmlModel::sendAmountExhaustsBalanceChanged};
    model->selectCoin(selected_outpoint);
    QTRY_VERIFY(model->sendAmountExhaustsBalance());
    QVERIFY(spy.count() >= 1);
    QVERIFY(!PrepareTransactionAndWait(*model));
    QVERIFY(!create_transaction_called.load());
    QCOMPARE(model->payment()->transactionError(), QStringLiteral("Selected inputs do not cover the amount plus fee"));

    const int before_unselect = spy.count();
    model->unselectCoin(selected_outpoint);
    QVERIFY(model->sendAmountExhaustsBalance());
    model->setManualInputs(false);
    QTRY_VERIFY(!model->sendAmountExhaustsBalance());
    QVERIFY(spy.count() > before_unselect);
    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(create_transaction_called.load());

    const int before_reselect = spy.count();
    model->selectCoin(selected_outpoint);
    QTRY_VERIFY(model->sendAmountExhaustsBalance());
    QVERIFY(spy.count() > before_reselect);
    const int before_clear = spy.count();
    model->clearSelectedCoins();
    QTRY_VERIFY(!model->sendAmountExhaustsBalance());
    QVERIFY(spy.count() > before_clear);

    const int after_clear = spy.count();
    model->clearSelectedCoins();
    QCOMPARE(spy.count(), after_clear);
    QVERIFY(selected_coin_control_valid.load());
    QVERIFY(unselected_coin_control_valid.load());
}

void WalletQmlModelTests::scheduleFeeEstimates_usesDummyPreviewChangeDestination()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    std::atomic<bool> saw_missing_change{false};
    std::atomic<bool> saw_wrong_change_type{false};

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                        const wallet::CCoinControl& coin_control,
                                        bool,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        if (std::get_if<CNoDestination>(&coin_control.destChange)) {
            saw_missing_change = true;
        }
        if (!std::get_if<WitnessV0KeyHash>(&coin_control.destChange)) {
            saw_wrong_change_type = true;
        }
        change_pos = -1;
        fee = TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 100;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->scheduleFeeEstimates();

    QTRY_COMPARE_WITH_TIMEOUT(wallet->calls.createTransaction.load(), 3, FEE_ESTIMATE_TIMEOUT_MS);
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!saw_missing_change.load());
    QVERIFY(!saw_wrong_change_type.load());
}

void WalletQmlModelTests::prepareTransaction_usesStaticRegtestFeeOverride()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);

    std::optional<FeeEstimateCall> call;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getRequiredFee);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        call = FeeEstimateCall{
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() || !coin_control.ListSelected().empty(),
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size(),
        };
        change_pos = -1;

        if (!coin_control.m_feerate.has_value()) return util::Error{Untranslated("missing regtest fee override")};

        fee = coin_control.m_feerate->GetFee(250);
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->feeAmount()->satoshi(), CAmount{250});
    QVERIFY(call.has_value());
    CompareFeeEstimateCalls({*call}, {
                                         {0, true, false, CAmount{wallet::DEFAULT_TRANSACTION_MINFEE}, 1},
                                     });
}

void WalletQmlModelTests::prepareTransaction_usesCustomFeeRateWithoutRegtestOverride_data()
{
    scheduleFeeEstimates_usesCustomFeeRateWhenEnabled_data();
}

void WalletQmlModelTests::prepareTransaction_usesCustomFeeRateWithoutRegtestOverride()
{
    QFETCH(QString, rate);
    QFETCH(qlonglong, per_kvb);
    QFETCH(QString, locale);
    const QLocale previous_locale;
    const auto restore_locale = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    if (!locale.isEmpty()) QLocale::setDefault(QLocale{locale});
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model, VALID_REGTEST_ADDRESS);

    std::optional<FeeEstimateCall> call;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getRequiredFee);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        call = FeeEstimateCall{
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() || !coin_control.ListSelected().empty(),
            coin_control.m_feerate ? std::optional<CAmount>{coin_control.m_feerate->GetFeePerK()} : std::nullopt,
            recipients.size(),
        };
        change_pos = -1;

        if (!coin_control.m_feerate.has_value() || !coin_control.fOverrideFeeRate) {
            return util::Error{Untranslated("missing custom fee override")};
        }

        fee = coin_control.m_feerate->GetFee(250);
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->setCustomFeeEnabled(true);
    model->setCustomFeeRate(rate);

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->feeAmount()->satoshi(), CFeeRate{per_kvb}.GetFee(250));
    QVERIFY(call.has_value());
    CompareFeeEstimateCalls({*call}, {
                                         {0, true, false, CAmount{per_kvb}, 1},
                                     });
}

void WalletQmlModelTests::prepareTransaction_neverSubtractsFeeFromRecipient()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model, VALID_MAINNET_ADDRESS);

    bool saw_subtract_fee_from_amount{false};
    bool saw_wrong_recipient_count{false};
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl&,
                                        bool,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        if (recipients.size() != 1U) {
            saw_wrong_recipient_count = true;
            return util::Error{Untranslated("unexpected recipient count")};
        }
        saw_subtract_fee_from_amount = recipients.at(0).fSubtractFeeFromAmount;
        change_pos = -1;
        fee = 200;

        CMutableTransaction tx;
        tx.vout.emplace_back(/*nValue=*/50'000, CScript{});
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(!saw_wrong_recipient_count);
    QVERIFY(!saw_subtract_fee_from_amount);
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{50'000});
    QCOMPARE(model->payment()->currentTransaction()->feeAmount()->satoshi(), CAmount{200});
    QCOMPARE(model->payment()->currentTransaction()->totalAmount()->satoshi(), CAmount{50'200});
    QCOMPARE(model->payment()->currentTransaction()->amount(), QStringLiteral("0.00050000 BTC"));
    QCOMPARE(model->payment()->currentTransaction()->fee(), QStringLiteral("0.00000200 BTC"));
    QCOMPARE(model->payment()->currentTransaction()->total(), QStringLiteral("0.00050200 BTC"));
    QCOMPARE(model->payment()->currentTransaction()->getTotalTransactionAmount(), CAmount{50'200});
}

void WalletQmlModelTests::walletQmlModelTransaction_reassignAmounts_excludesChangeOutput()
{
    SendRecipientsListModel recipients;
    auto* recipient = recipients.currentRecipient();
    QVERIFY(recipient != nullptr);

    recipient->address()->setAddress(VALID_MAINNET_ADDRESS, 0);
    recipient->amount()->setSatoshi(50'000);

    WalletQmlModelTransaction transaction{PaymentDraft::Of(recipients), recipient->amount()->unit()};
    QSignalSpy amount_changed_spy{transaction.amountAmount(), &BitcoinAmount::amountChanged};
    QSignalSpy total_changed_spy{transaction.totalAmount(), &BitcoinAmount::amountChanged};
    QSignalSpy fee_changed_spy{transaction.feeAmount(), &BitcoinAmount::amountChanged};

    CMutableTransaction tx;
    tx.vout.emplace_back(/*nValue=*/49'800, CScript{});
    tx.vout.emplace_back(/*nValue=*/1'000, CScript{}); // change
    transaction.setWtx(MakeTransactionRef(std::move(tx)));

    transaction.setTransactionFee(200);
    QCOMPARE(fee_changed_spy.count(), 1);
    QCOMPARE(total_changed_spy.count(), 1);
    QCOMPARE(transaction.totalAmount()->satoshi(), CAmount{50'200});
    QCOMPARE(transaction.total(), QStringLiteral("0.00050200 BTC"));

    transaction.reassignAmounts(/*nChangePosRet=*/1);

    QCOMPARE(amount_changed_spy.count(), 1);
    QCOMPARE(total_changed_spy.count(), 2);
    QCOMPARE(transaction.amountAmount()->satoshi(), CAmount{49'800});
    QCOMPARE(transaction.feeAmount()->satoshi(), CAmount{200});
    QCOMPARE(transaction.totalAmount()->satoshi(), CAmount{50'000});
    QCOMPARE(transaction.amount(), QStringLiteral("0.00049800 BTC"));
    QCOMPARE(transaction.fee(), QStringLiteral("0.00000200 BTC"));
    QCOMPARE(transaction.total(), QStringLiteral("0.00050000 BTC"));
    QCOMPARE(transaction.getTotalTransactionAmount(), CAmount{50'000});
}

void WalletQmlModelTests::scheduleFeeEstimates_usesSelectedCoinsInCoinControl()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    const COutPoint selected_outpoint{Txid{}, 5};
    ThreadSafeCallLog<SelectedCoinEstimateCall> calls;

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        const auto selected = coin_control.ListSelected();
        calls.Append({
            coin_control.m_confirm_target.value_or(0),
            sign,
            coin_control.HasSelected() && coin_control.IsSelected(selected_outpoint) && selected.size() == 1U && selected.front() == selected_outpoint,
            coin_control.m_allow_other_inputs,
            selected.size(),
        });
        change_pos = -1;
        fee = TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 200;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->selectCoin(selected_outpoint);

    QTRY_COMPARE_WITH_TIMEOUT(calls.Size(), size_t{3}, FEE_ESTIMATE_TIMEOUT_MS);
    const auto selected_calls{calls.Snapshot()};
    constexpr std::array expected_targets{2U, 6U, 10U};
    for (size_t index{0}; index < selected_calls.size(); ++index) {
        QCOMPARE(selected_calls[index].target, expected_targets[index]);
        QVERIFY(!selected_calls[index].sign);
        QVERIFY(selected_calls[index].expected_coin_selected);
        QVERIFY(!selected_calls[index].allow_other_inputs);
        QCOMPARE(selected_calls[index].selected_count, 1U);
    }
}

void WalletQmlModelTests::prepareTransaction_disallowsOtherInputsWhenCoinsSelected()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    const COutPoint selected_outpoint{Txid::FromUint256(uint256::ONE), 1};
    std::optional<bool> available_balance_allow_other_inputs;
    bool saw_selected_coin{false};
    bool saw_other_inputs_allowed{true};

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectAtLeast(wallet->calls.getAvailableBalance, 1);
    wallet->ExpectExactly(wallet->calls.createTransaction, 1);
    wallet->get_available_balance_fn = [&](const wallet::CCoinControl& coin_control) {
        available_balance_allow_other_inputs = available_balance_allow_other_inputs.value_or(false) || coin_control.m_allow_other_inputs;
        return 10 * COIN;
    };

    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                        const wallet::CCoinControl& coin_control,
                                        bool,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        saw_selected_coin = coin_control.HasSelected() && coin_control.IsSelected(selected_outpoint);
        saw_other_inputs_allowed = coin_control.m_allow_other_inputs;
        change_pos = -1;
        fee = 200;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->selectCoin(selected_outpoint);

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(saw_selected_coin);
    QVERIFY(available_balance_allow_other_inputs.has_value());
    QVERIFY(!*available_balance_allow_other_inputs);
    QVERIFY(!saw_other_inputs_allowed);
}

void WalletQmlModelTests::losingTheLastSelectedCoinDoesNotAllowOtherInputs_data()
{
    QTest::addColumn<bool>("maximum");
    QTest::newRow("fixed amount") << false;
    QTest::newRow("maximum") << true;
}

void WalletQmlModelTests::losingTheLastSelectedCoinDoesNotAllowOtherInputs()
{
    QFETCH(bool, maximum);
    const COutPoint chosen{Txid::FromUint256(uint256::ONE), 1}, other{Txid::FromUint256(uint256::ONE), 2};
    std::atomic_bool spent{false};
    auto [wallet, model] = MakeWalletModel(nullptr, nullptr, [&](MockWallet& w) {
        w.list_coins_fn = [&] {
            interfaces::Wallet::CoinsList list;
            const CTxDestination dest{PKHash{uint160{std::vector<unsigned char>(20, 7)}}};
            const CTxOut out{2 * COIN, GetScriptForDestination(dest)};
            if (!spent) list[dest].emplace_back(chosen, interfaces::WalletTxOut{out, 1700000000, 6, false});
            list[dest].emplace_back(other, interfaces::WalletTxOut{out, 1700000000, 6, false});
            return list;
        };
    });
    QVERIFY(model);
    SetValidRecipient(*model);
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    std::atomic_int created{0};
    std::atomic_bool allowed_other_inputs{false};
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl& coin_control,
                                        bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        ++created;
        allowed_other_inputs = coin_control.m_allow_other_inputs;
        change_pos = -1;
        fee = 200;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    auto* coins = model->coinsListModel();
    QTRY_COMPARE(coins->coinCount(), 2);
    QSignalSpy manual_changed{model.get(), &WalletQmlModel::manualInputsChanged};
    QVERIFY(!model->manualInputs());
    model->selectCoin(chosen);
    QVERIFY(model->manualInputs());
    QCOMPARE(manual_changed.size(), 1);
    if (maximum) model->useMaximum();
    const auto amount = model->sendRecipientList()->totalAmountSatoshi();
    QTRY_VERIFY(!model->feeEstimatePending());

    // The chosen coin is spent elsewhere.
    spent = true;
    model->coins()->refresh();
    QTRY_COMPARE(coins->coinCount(), 1);
    QCOMPARE(coins->selectedCoinsCount(), 0);
    QVERIFY(model->manualInputs());
    QVERIFY(!model->feeEstimatePending());
    QCOMPARE(model->estimatedFeeSatoshi(), qint64{-1});
    QCOMPARE(model->sendRecipientList()->totalAmountSatoshi(), amount);
    QVERIFY(model->sendAmountExhaustsBalance());

    created = 0;
    QSignalSpy finished{model->payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(!model->prepareTransaction());
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished[0][2].toString(), QString("No inputs are selected. Select coins or choose Automatic."));
    QCOMPARE(created.load(), 0);

    // Cancelling the coin picker doesn't bring back the permission either.
    coins->beginSelection();
    coins->toggleCoinSelection(0);
    QCOMPARE(coins->selectedCoinsCount(), 1);
    coins->cancelSelection();
    QCOMPARE(coins->selectedCoinsCount(), 0);
    QVERIFY(model->manualInputs());
    QVERIFY(!model->prepareTransaction());

    // Another choice continues with that coin only.
    model->selectCoin(other);
    QTRY_VERIFY(!model->feeEstimatePending());
    if (!maximum) {
        QVERIFY(PrepareTransactionAndWait(*model));
        QVERIFY(!allowed_other_inputs);
    }

    // Only going back to automatic selection allows any input.
    model->setManualInputs(false);
    QVERIFY(!model->manualInputs());
    QVERIFY(model->listSelectedCoins().empty());
    QVERIFY(!model->maximumRecipient());
    QCOMPARE(manual_changed.size(), 2);
    if (!maximum) {
        QVERIFY(PrepareTransactionAndWait(*model));
        QVERIFY(allowed_other_inputs);
    }
}

void WalletQmlModelTests::scheduleFeeEstimates_debouncesRapidRestarts()
{
    auto [wallet, model] = MakeWalletModel();
    QVERIFY(model);
    SetValidRecipient(*model);

    [[maybe_unused]] auto verify_wallet = wallet->VerifyOnExit();
    wallet->ExpectNoCalls(wallet->calls.getNewDestination);
    std::atomic<bool> saw_sign_true{false};
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                        const wallet::CCoinControl& coin_control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        if (sign) saw_sign_true = true;
        change_pos = -1;
        fee = TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 250;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model->scheduleFeeEstimates();
    model->scheduleFeeEstimates();
    model->scheduleFeeEstimates();

    QTRY_COMPARE_WITH_TIMEOUT(wallet->calls.createTransaction.load(), 3, FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(!saw_sign_true.load());
    QTRY_VERIFY_WITH_TIMEOUT(!model->feeEstimatePending(), FEE_ESTIMATE_TIMEOUT_MS);
    QCOMPARE(model->estimatedFeeForTarget(2), QStringLiteral("0.00000250 BTC"));
    QCOMPARE(model->estimatedFeeForTarget(6), QStringLiteral("0.00000500 BTC"));
    QCOMPARE(model->estimatedFeeForTarget(10), QStringLiteral("0.00001500 BTC"));
}

void WalletQmlModelTests::scheduleFeeEstimates_invalidatesStalePreviewState()
{
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{50'000}; };
    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    SetValidRecipient(model);

    auto* recipient = model.sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);
    recipient->amount()->setSatoshi(49'000);

    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& coin_control,
                                        bool,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        const CAmount total_amount = std::accumulate(recipients.begin(), recipients.end(), CAmount{0}, [](const CAmount total, const wallet::CRecipient& recipient) {
            return total + recipient.nAmount;
        });

        change_pos = -1;
        fee = total_amount == 49'900
            ? TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 100
            : 50;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    model.scheduleFeeEstimates();
    // Let the debounce timer submit the old request, then hold its GUI reply.
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drain();
    QCOMPARE(wallet->calls.createTransaction.load(), 3);
    QVERIFY(model.feeEstimatePending());
    QCOMPARE(model.estimatedFeeForTarget(6), QString());

    recipient->amount()->setSatoshi(49'900);
    model.scheduleFeeEstimates();
    QCOMPARE(model.estimatedFeeForTarget(6), QString());
    QVERIFY(model.feeEstimatePending());

    QCoreApplication::sendPostedEvents();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    QCOMPARE(model.estimatedFeeForTarget(6), QString());
    QVERIFY(model.feeEstimatePending());
    QVERIFY(!model.sendAmountExhaustsBalance());

    executor.drainWithGui();
    QCOMPARE(model.estimatedFeeForTarget(6), QStringLiteral("0.00000200 BTC"));
    QVERIFY(!model.feeEstimatePending());
    QVERIFY(model.sendAmountExhaustsBalance());
    QVERIFY(wallet->calls.createTransaction.load() >= 6);
}

void WalletQmlModelTests::desktopNotificationUsesNetImpactAndDisplayUnit()
{
    const QLocale previous_locale;
    const auto restore = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    QLocale::setDefault(QLocale::c());
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QTRY_VERIFY(wallet->hasTransactionChanged());
    model->setDisplayName("Personal");
    model->setTransactionNotifications(/*display_unit=*/3, /*include_wallet=*/true);
    QSignalSpy notices{model.get(), &WalletQmlModel::transactionNotification};
    CMutableTransaction incoming;
    incoming.vout.emplace_back(100, CScript{} << OP_TRUE);
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setTransactionDetails(payment);
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    QTRY_COMPARE(notices.size(), 1);
    QCOMPARE(notices.first().at(0).toString(), QStringLiteral("Incoming transaction"));
    QVERIFY(notices.first().at(1).toString().startsWith("+100 sats\nPersonal\n"));

    // Debit 500, change 200, recipient 290, fee 10. Report the net
    // impact once, without adding the fee a second time.
    model->setTransactionNotifications(/*display_unit=*/0, /*include_wallet=*/false);
    CMutableTransaction outgoing;
    outgoing.vout.emplace_back(290, CScript{} << OP_TRUE);
    outgoing.vout.emplace_back(200, CScript{} << OP_TRUE);
    auto sent = MakeIncomingPayment(outgoing, {false, true});
    sent.txin_is_mine[0] = true;
    sent.txout_is_change[1] = true;
    sent.debit = 500;
    wallet->setTransactionDetails(sent);
    wallet->notifyTransactionChanged(sent.tx->GetHash(), CT_NEW);
    QTRY_COMPARE(notices.size(), 2);
    QCOMPARE(notices.last().at(0).toString(), QStringLiteral("Sent transaction"));
    QVERIFY(notices.last().at(1).toString().startsWith("-0.00000300 BTC\n"));
    QVERIFY(!notices.last().at(1).toString().contains("Personal"));
}

void WalletQmlModelTests::desktopNotificationSkipsRescansAndStaleEvents()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QTRY_VERIFY(wallet->hasTransactionChanged());
    interfaces::Wallet::ShowProgressFn progress;
    {
        std::lock_guard lock(wallet->handler_mutex);
        progress = wallet->progress_fn;
    }
    QVERIFY(progress);
    CMutableTransaction tx;
    tx.vout.emplace_back(100, CScript{} << OP_TRUE);
    const auto payment = MakeIncomingPayment(tx, {true});
    wallet->setTransactionDetails(payment);
    const Txid id = payment.tx->GetHash();
    QSignalSpy changed{model.get(), &WalletQmlModel::transactionChanged};
    QSignalSpy notices{model.get(), &WalletQmlModel::transactionNotification};

    // An event queued before opt-in / sync completion must not be replayed.
    wallet->notifyTransactionChanged(id, CT_NEW);
    model->setTransactionNotifications(3, false);
    progress("Rescan", 0);
    wallet->notifyTransactionChanged(id, CT_NEW);
    progress("Rescan", 100);
    wallet->notifyTransactionChanged(id, CT_UPDATED);
    wallet->notifyTransactionChanged(id, CT_DELETED);
    QTRY_COMPARE(changed.size(), 4);
    QCOMPARE(notices.size(), 0);

    // Change privacy settings after the worker has prepared the message,
    // before the same GUI completion can hand it to the desktop.
    const auto connection = connect(model.get(), &WalletQmlModel::transactionChanged, model.get(), [&] {
        model->setTransactionNotifications(std::nullopt, false);
        model->setTransactionNotifications(3, false);
    });
    wallet->notifyTransactionChanged(id, CT_NEW);
    QTRY_COMPARE(changed.size(), 5);
    QCOMPARE(notices.size(), 0);
    disconnect(connection);
    wallet->notifyTransactionChanged(id, CT_NEW);
    QTRY_COMPARE(notices.size(), 1);
}

void WalletQmlModelTests::transactionChangedEmitsBalanceChanged()
{
    const QLocale previous_locale;
    const auto restore_locale = qScopeGuard([previous_locale] { QLocale::setDefault(previous_locale); });
    QLocale::setDefault(QLocale::c());

    auto wallet = std::make_unique<MockWallet>();
    auto* wallet_ptr = wallet.get();

    std::atomic<CAmount> balance{50 * COIN};
    std::mutex tx_cb_mutex;
    std::vector<interfaces::Wallet::TransactionChangedFn> transaction_changed;
    wallet_ptr->get_balance_fn = [&] { return balance.load(); };
    CMutableTransaction tx;
    tx.vout.emplace_back(25 * COIN, GetScriptForDestination(PKHash{}));
    auto payment = MakeIncomingPayment(tx, {true});
    wallet_ptr->get_wallet_tx_fn = [&](const Txid&) { return payment; };
    wallet_ptr->handle_transaction_changed_fn = [&](interfaces::Wallet::TransactionChangedFn fn) {
        std::lock_guard lock(tx_cb_mutex);
        transaction_changed.push_back(std::move(fn));
        return std::unique_ptr<interfaces::Handler>{};
    };

    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel model{ws.session};
    QSignalSpy balance_spy{&model, &WalletQmlModel::balanceChanged};

    QVERIFY(WaitForWalletModelReady(model));
    QTRY_COMPARE(model.balance(), QStringLiteral("50.00000000"));
    balance_spy.clear();

    balance = 75 * COIN;
    {
        std::vector<interfaces::Wallet::TransactionChangedFn> callbacks;
        {
            std::lock_guard lock(tx_cb_mutex);
            callbacks = transaction_changed;
        }
        QVERIFY(!callbacks.empty());
        for (const auto& cb : callbacks) {
            cb(payment.tx->GetHash(), CT_NEW);
        }
    }

    QTRY_COMPARE(balance_spy.count(), 1);
    QCOMPARE(model.balance(), QStringLiteral("75.00000000"));
}

void WalletQmlModelTests::commitPaymentRequestUsesSelectedAddressType()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    model->currentPaymentRequest()->setLabel(QStringLiteral("Public name"));
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("typed receive"));
    model->currentPaymentRequest()->setAddressType(QStringLiteral("bech32m"));

    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QCOMPARE(wallet->new_destination_types.size(), size_t{1});
    QCOMPARE(wallet->new_destination_types.front(), OutputType::BECH32M);
    QCOMPARE(wallet->new_destination_labels.size(), size_t{1});
    QCOMPARE(wallet->new_destination_labels.front(), std::string{"typed receive"});
}

void WalletQmlModelTests::updateChangesUnpaidPaymentRequestAmount()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    model->currentPaymentRequest()->setLabel(QStringLiteral("first"));
    model->currentPaymentRequest()->amount()->setSatoshi(1000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString request_id{model->currentPaymentRequest()->id()};
    QVERIFY(!request_id.isEmpty());

    // Unpaid public fields can change without generating another address.
    model->currentPaymentRequest()->amount()->setSatoshi(999999);
    model->currentPaymentRequest()->setLabel(QStringLiteral("second"));
    QVERIFY(CommitPaymentRequestAndWait(*model));

    const auto entry = model->receiveRequests()->entryById(request_id);
    QVERIFY(entry.has_value());
    QCOMPARE(entry->recipient.amount, CAmount{999999});
    QCOMPARE(QString::fromStdString(entry->recipient.label), QStringLiteral("second"));
    QCOMPARE(model->currentPaymentRequest()->amount()->satoshi(), qint64{999999});
    QVERIFY(UpdatePaymentRequestAndWait(*model, request_id, 0, "", "", ""));
    QCOMPARE(model->receiveRequests()->entryById(request_id)->recipient.amount, CAmount{0});
    QCOMPARE(model->receiveRequests()->entryById(request_id)->recipient.label, std::string{});
    QVERIFY(UpdatePaymentRequestAndWait(*model, request_id, 0, "  ", "\t", "\n"));
    QVERIFY(UpdatePaymentRequestAndWait(*model, request_id, 0, "", "", "Private reminder"));
    QCOMPARE(model->receiveRequests()->entryById(request_id)->recipient.noteSelf, std::string("Private reminder"));
}

void WalletQmlModelTests::emptyPaymentRequestCanRemoveSavedPrivateNote_data()
{
    QTest::addColumn<bool>("paid");
    QTest::newRow("unpaid") << false;
    QTest::newRow("paid") << true;
}

void WalletQmlModelTests::emptyPaymentRequestCanRemoveSavedPrivateNote()
{
    QFETCH(bool, paid);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const auto* request = model->currentPaymentRequest();
    const QString id = request->id();
    const QString address = request->address();
    const auto created = request->created();
    QVERIFY(model->loadPaymentRequestDetail(id));

    if (paid) {
        CMutableTransaction incoming;
        incoming.vout.emplace_back(1, GetScriptForDestination(request->destination()));
        const auto payment = MakeIncomingPayment(incoming, {true});
        wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
        wallet->setTransactionDetails(payment);
        QTRY_VERIFY(wallet->hasTransactionChanged());
        wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_UPDATED);
        QTRY_VERIFY(model->detailPaymentRequest()->paymentReceived());
        QTRY_VERIFY(!model->receiveRequestReconciliationPending());
    }
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 0, "", "", "Private note"));
    QCOMPARE(model->detailPaymentRequest()->noteSelf(), QStringLiteral("Private note"));
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 0, "", "", ""));
    QCOMPARE(model->detailPaymentRequest()->noteSelf(), QString{});
    QCOMPARE(model->detailPaymentRequest()->address(), address);
    QCOMPARE(model->detailPaymentRequest()->created(), created);
    QCOMPARE(model->detailPaymentRequest()->paymentReceived(), paid);
    const auto entry = model->receiveRequests()->entryById(id);
    QVERIFY(entry.has_value());
    QCOMPARE(entry->recipient.amount, CAmount{0});
    QCOMPARE(entry->recipient.label, std::string{});
    QCOMPARE(entry->recipient.message, std::string{});
    QCOMPARE(entry->recipient.noteSelf, std::string{});
    const auto persisted = ReceiveRequestHistoryModel::DeserializeEntries({ReceiveRequestHistoryModel::SerializeEntry(*entry)});
    QCOMPARE(persisted.front().recipient.noteSelf, std::string{});
    QCOMPARE(persisted.front().payment_received, paid);
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->noteSelf(), QString{});
    QCOMPARE(model->detailPaymentRequest()->qrPayload(), paid ? QString{} : "bitcoin:" + address);
    QCOMPARE(wallet->get_new_destination_calls, 1);
}

void WalletQmlModelTests::paymentArrivalLocksRequestAndPreservesNote()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* request = model->currentPaymentRequest();
    request->setLabel("Original");
    request->setMessage("Public message");
    request->amount()->setSatoshi(10000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = request->id();
    const QString address = request->address();
    QVERIFY(model->loadPaymentRequestDetail(id));
    QVERIFY(!model->detailPaymentRequest()->paymentReceived());

    // A queued payment notification blocks an edit until its lock is applied.
    CMutableTransaction incoming;
    incoming.vout.emplace_back(1, GetScriptForDestination(request->destination()));
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    wallet->setTransactionDetails(payment);
    QTRY_VERIFY(wallet->hasTransactionChanged());
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_UPDATED);
    QVERIFY(!model->updatePaymentRequest(id, 20000, "Changed", "Changed", ""));
    QTRY_VERIFY(model->detailPaymentRequest()->paymentReceived());
    QTRY_VERIFY(!model->receiveRequestReconciliationPending());
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{1});
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());
    QVERIFY(model->transactionActivityModel()->paymentRequestUri(id).isEmpty());
    auto entry = model->receiveRequests()->entryById(id);
    QVERIFY(entry->payment_received);
    QCOMPARE(entry->recipient.amount, CAmount{10000});
    QCOMPARE(entry->recipient.label, std::string{"Original"});
    QCOMPARE(entry->recipient.message, std::string{"Public message"});
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 10000, "Original", "Public message", "Private receipt"));
    QCOMPARE(model->detailPaymentRequest()->noteSelf(), QStringLiteral("Private receipt"));
    QCOMPARE(model->detailPaymentRequest()->address(), address);
    wallet->get_address_result = true;
    QVERIFY(model->addressListModel()->setAddressLabel(address, "Updated private receipt"));
    QTRY_COMPARE(model->detailPaymentRequest()->noteSelf(), QStringLiteral("Updated private receipt"));
    QCOMPARE(model->detailPaymentRequest()->label(), QStringLiteral("Original"));
    QCOMPARE(model->detailPaymentRequest()->message(), QStringLiteral("Public message"));
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());

    // Losing a transaction/reorg must never restore sharing after observation.
    wallet->setWalletTxsFn([] { return std::set<interfaces::WalletTx>{}; });
    QVERIFY(model->loadPaymentRequestDetail(id));
    QVERIFY(model->detailPaymentRequest()->paymentReceived());
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());
    QVERIFY(!model->updatePaymentRequest(id, 10000, "Changed", "Public message", ""));
    const auto blobs = std::vector<std::string>{ReceiveRequestHistoryModel::SerializeEntry(*model->receiveRequests()->entryById(id))};
    QVERIFY(ReceiveRequestHistoryModel::DeserializeEntries(blobs).front().payment_received);
}

void WalletQmlModelTests::paymentRequestTracksActualReceivedAmount()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* request = model->currentPaymentRequest();
    request->amount()->setSatoshi(10000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = request->id();
    const auto script = GetScriptForDestination(request->destination());

    CMutableTransaction first;
    first.vout.emplace_back(100, script);
    first.vout.emplace_back(41, script);
    first.vout.emplace_back(5000, CScript{} << OP_RETURN);
    auto first_payment = MakeIncomingPayment(first, {true, true, false});
    CMutableTransaction second;
    second.vout.emplace_back(200, script);
    const auto second_payment = MakeIncomingPayment(second, {true});
    wallet->setWalletTxsFn([first_payment, second_payment] {
        return std::set<interfaces::WalletTx>{first_payment, second_payment};
    });

    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->amount()->satoshi(), qint64{10000});
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{341});
    QCOMPARE(request->receivedAmountSatoshi(), qint64{341});
    // Rebuilding the transaction snapshot must not count a payment twice.
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{341});

    // The receiving wallet has no replacement metadata on the original.
    wallet->setTransactionInMempool(first_payment.tx->GetHash(), false);
    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{200});

    // A sender-side replacement marker also excludes an unconfirmed original.
    wallet->setTransactionInMempool(first_payment.tx->GetHash(), true);
    first_payment.replaced_by_txid.emplace(second_payment.tx->GetHash());
    wallet->setWalletTxsFn([first_payment, second_payment] {
        return std::set<interfaces::WalletTx>{first_payment, second_payment};
    });
    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{200});
    QCOMPARE(request->receivedAmountSatoshi(), qint64{200});
    QVERIFY(model->detailPaymentRequest()->paymentReceived());
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());
    wallet->setTransactionDepth(first_payment.tx->GetHash(), 1);
    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{341});

    wallet->setTransactionAbandoned(second_payment.tx->GetHash(), true);
    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{141});
    wallet->setTransactionDepth(first_payment.tx->GetHash(), -1);
    model->history()->reload();
    QTRY_VERIFY(!model->history()->loading());
    QVERIFY(model->loadPaymentRequestDetail(id));
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{0});
    QVERIFY(model->detailPaymentRequest()->paymentReceived());
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());

    model->detailPaymentRequest()->clear();
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{0});
}

void WalletQmlModelTests::replacementNotificationRechecksReceiverOriginal()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();
    const auto script = GetScriptForDestination(model->currentPaymentRequest()->destination());
    CMutableTransaction original_raw;
    original_raw.vout.emplace_back(100, script);
    const auto original = MakeIncomingPayment(original_raw, {true});
    wallet->setTransactionDetails(original);
    QTRY_VERIFY(wallet->hasTransactionChanged());
    wallet->notifyTransactionChanged(original.tx->GetHash(), CT_NEW);
    QVERIFY(model->loadPaymentRequestDetail(id));
    QTRY_COMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{100});

    // The sender bumps the fee. The receiver sees the replacement but gets no
    // changed notification or replaced_by_txid marker for the original.
    wallet->setTransactionInMempool(original.tx->GetHash(), false);
    CMutableTransaction replacement_raw;
    replacement_raw.nLockTime = 1;
    replacement_raw.vout.emplace_back(100, script);
    const auto replacement = MakeIncomingPayment(replacement_raw, {true});
    wallet->setTransactionDetails(replacement);
    QSignalSpy changed{model.get(), &WalletQmlModel::transactionChanged};
    wallet->notifyTransactionChanged(replacement.tx->GetHash(), CT_NEW);
    QTRY_COMPARE(changed.size(), 1);
    QCOMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{100});
    QVERIFY(model->detailPaymentRequest()->paymentReceived());
}

void WalletQmlModelTests::cancelledPaymentWithoutNotificationClearsReceivedAmount()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();
    CMutableTransaction incoming;
    incoming.vout.emplace_back(100, GetScriptForDestination(model->currentPaymentRequest()->destination()));
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setTransactionDetails(payment);
    QVERIFY(model->loadPaymentRequestDetail(id));
    QTRY_VERIFY(wallet->hasTransactionChanged());
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    QTRY_COMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{100});

    // A conflicting replacement pays elsewhere. The receiver gets no
    // notification for its original transaction leaving the mempool.
    wallet->setTransactionInMempool(payment.tx->GetHash(), false);
    QTRY_COMPARE(model->detailPaymentRequest()->receivedAmountSatoshi(), qint64{0});
    QVERIFY(model->detailPaymentRequest()->paymentReceived());
    QVERIFY(model->detailPaymentRequest()->qrPayload().isEmpty());
}

void WalletQmlModelTests::reconciliationBatchesActivityRebuilds()
{
    constexpr int REQUEST_COUNT{500};
    ManualExecutor executor;
    auto backend = std::make_unique<FakePasswordWallet>();
    auto* wallet = backend.get();
    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    auto* activity = model.transactionActivityModel();
    executor.drainWithGui();
    QVERIFY(!activity->loading());
    for (int i = 1; i <= REQUEST_COUNT; ++i) {
        QmlRecentRequestEntry entry;
        entry.id = i;
        entry.date = QDateTime::currentDateTime();
        entry.recipient.address = VALID_MAINNET_ADDRESS.toStdString();
        wallet->saved_receive_requests[std::to_string(i)] = ReceiveRequestHistoryModel::SerializeEntry(entry);
    }
    CMutableTransaction incoming;
    incoming.vout.emplace_back(100, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setTransactionDetails(payment);
    model.reloadReceiveRequests();
    QVERIFY(model.receiveRequestReconciliationPending());
    executor.drainWithGui();
    QVERIFY(!model.receiveRequestReconciliationPending());
    QCOMPARE(activity->requestCount(), REQUEST_COUNT);
    QVERIFY(!activity->paymentRequestUri(QStringLiteral("1")).isEmpty());
    QSignalSpy rebuilt{activity, &TransactionActivityModel::detailSourceUpdated};
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    executor.drainWithGui();
    QVERIFY(!model.receiveRequestReconciliationPending());
    QVERIFY(model.receiveRequests()->entryById(QStringLiteral("1"))->payment_received);
    // Once for the transaction and once for all requests together.
    QVERIFY(rebuilt.size() <= 2);
    QVERIFY(activity->index(0).data(TransactionActivityModel::PaymentRequestsRole)
        .toList().first().toMap().value("paymentReceived").toBool());
    QVERIFY(activity->paymentRequestUri(QStringLiteral("1")).isEmpty());
}

void WalletQmlModelTests::openingRequestRemainsResponsiveDuringLargeHistoryScan()
{
    constexpr int HISTORY_SIZE{10'000};
    auto wallet = std::make_unique<FakePasswordWallet>();
    const auto destination = DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    const auto script = GetScriptForDestination(destination);
    std::set<interfaces::WalletTx> history;
    for (int i = 0; i < HISTORY_SIZE; ++i) {
        QmlRecentRequestEntry entry;
        entry.id = i + 1;
        entry.date = QDateTime::currentDateTime();
        entry.recipient.address = VALID_MAINNET_ADDRESS.toStdString();
        entry.payment_received = true;
        wallet->saved_receive_requests[std::to_string(entry.id)] = ReceiveRequestHistoryModel::SerializeEntry(entry);

        CMutableTransaction raw;
        raw.nLockTime = i;
        raw.vout.emplace_back(1, script);
        const auto tx = MakeIncomingPayment(raw, {true});
        history.insert(tx);
    }
    QSemaphore scan_gate;
    std::atomic<bool> scan_started{false};
    std::atomic<int> history_reads{0};
    wallet->setWalletTxsFn([&] {
        scan_started = true;
        ++history_reads;
        scan_gate.tryAcquire(1, 10'000);
        return history;
    });
    TestWalletSession ws{std::move(wallet)};
    WalletQmlModel model{ws.session};
    const auto drain_before_fixture_destruction = qScopeGuard([&] {
        scan_gate.release();
        QSignalSpy drained{&model, &WalletQmlModel::shutdownFinished};
        model.beginShutdown();
        if (drained.empty()) QVERIFY(drained.wait(10000));
    });
    QTRY_VERIFY(model.receiveRequests()->count() == HISTORY_SIZE && scan_started.load());
    QVERIFY(model.receiveRequestReconciliationPending());
    QElapsedTimer timer;
    timer.start();
    QVERIFY(model.loadPaymentRequestDetail(QStringLiteral("1")));
    QVERIFY2(timer.elapsed() < 250, "Opening a saved request blocked on the wallet history scan");
    scan_gate.release();
    QTRY_VERIFY_WITH_TIMEOUT(!model.receiveRequestReconciliationPending(), 20'000);
    QCOMPARE(model.detailPaymentRequest()->receivedAmountSatoshi(), qint64{HISTORY_SIZE});

    timer.restart();
    QVERIFY(UpdatePaymentRequestAndWait(model, QStringLiteral("1"), 0, {}, {}, QStringLiteral("Private note")));
    QVERIFY2(timer.elapsed() < 250, "Editing a saved request blocked on wallet history");
    // Requests, Receive, Addresses and Activity all share the one read.
    model.receiveAddress()->setActive(true);
    QTRY_COMPARE(model.transactionActivityModel()->rowCount(), HISTORY_SIZE);
    QTRY_VERIFY(!model.receivingAddress()->address().isEmpty());
    QCOMPARE(history_reads.load(), 1);
}

void WalletQmlModelTests::requestDetailEditsPreserveReceiveDraft()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();
    const QString address = model->currentPaymentRequest()->address();
    const auto created = model->currentPaymentRequest()->created();
    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setLabel("Unrelated draft");
    QVERIFY(model->loadPaymentRequestDetail(id));
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 49000, "Coffee & cake", "Thank you", "Private"));
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Unrelated draft"));
    QVERIFY(model->currentPaymentRequest()->address().isEmpty());
    QCOMPARE(model->detailPaymentRequest()->address(), address);
    QCOMPARE(model->detailPaymentRequest()->created(), created);
    QVERIFY(model->detailPaymentRequest()->qrPayload().contains("amount=0.00049000"));
    QVERIFY(model->detailPaymentRequest()->qrPayload().contains("label=Coffee%20%26%20cake"));
    QVERIFY(!model->detailPaymentRequest()->qrPayload().contains("Private"));
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 0, "", "", ""));
    QCOMPARE(model->detailPaymentRequest()->noteSelf(), QString{});
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Unrelated draft"));
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 0, "", "", "Private"));
    QCOMPARE(model->detailPaymentRequest()->qrPayload(), "bitcoin:" + address);
    QVERIFY(!model->updatePaymentRequest(id, -1, "", "", ""));
    QVERIFY(!model->updatePaymentRequest(id, MAX_MONEY + 1, "", "", ""));
    QCOMPARE(wallet->get_new_destination_calls, 1);
}

void WalletQmlModelTests::setCurrentPaymentRequestAddressEditsExistingRequest()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    model->currentPaymentRequest()->setLabel(QStringLiteral("original"));
    model->currentPaymentRequest()->amount()->setSatoshi(1000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString request_id{model->currentPaymentRequest()->id()};
    const QString address{model->currentPaymentRequest()->address()};
    QVERIFY(!request_id.isEmpty());
    QVERIFY(!address.isEmpty());
    QCOMPARE(model->receiveRequests()->rowCount(), 1);

    // Selecting the same address again must load the saved request for
    // editing instead of starting a fresh draft.
    QVERIFY(model->setCurrentPaymentRequestAddress(address));
    QCOMPARE(model->currentPaymentRequest()->id(), request_id);
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("original"));
    QCOMPARE(model->currentPaymentRequest()->amount()->satoshi(), qint64{1000});
    QVERIFY(model->currentPaymentRequest()->isEditing());

    // Committing from that state updates in place rather than duplicating.
    model->currentPaymentRequest()->setLabel(QStringLiteral("renamed"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(model->receiveRequests()->rowCount(), 1);
    const auto entry = model->receiveRequests()->entryById(request_id);
    QVERIFY(entry.has_value());
    QCOMPARE(QString::fromStdString(entry->recipient.label), QStringLiteral("renamed"));
}

void WalletQmlModelTests::setCurrentPaymentRequestAddressRejectsUsedAddress()
{
    const CTxDestination destination{DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())};
    CMutableTransaction tx;
    tx.vout.emplace_back(200'000, GetScriptForDestination(destination));
    const interfaces::WalletTx payment{MakeIncomingPayment(tx, {true})};
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [&](FakePasswordWallet& w) {
        w.wallet_addresses.emplace_back(destination, true, wallet::AddressPurpose::RECEIVE, "paid while open");
        w.get_address_result = true;
        w.setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    });
    QVERIFY(model);
    model->addressListModel()->refresh();
    QTRY_COMPARE(model->addressListModel()->entryForAddress(VALID_MAINNET_ADDRESS).value(QStringLiteral("isUsed")).toBool(), true);
    const QString receiving_address{model->receivingAddress()->address()};

    // A request for an address that already received a payment would be
    // moved to a fresh address by the Receive page, so it is refused.
    QVERIFY(!model->setCurrentPaymentRequestAddress(VALID_MAINNET_ADDRESS));
    QVERIFY(model->currentPaymentRequest()->address().isEmpty());
    QCOMPARE(model->receivingAddress()->address(), receiving_address);
}

void WalletQmlModelTests::paidPickedAddressStaysWithItsDraft()
{
    QSettings settings;
    settings.remove("receiveAddressTypes/fake-wallet");
    const CTxDestination picked{DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())};
    const CTxDestination fresh{WitnessV0KeyHash{}};
    const QString fresh_address{QString::fromStdString(EncodeDestination(fresh))};
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [&](FakePasswordWallet& w) {
        w.wallet_addresses.emplace_back(picked, true, wallet::AddressPurpose::RECEIVE, "picked");
        w.get_address_result = true;
        w.get_new_destination_fn = [&w, fresh](OutputType, const std::string&) -> util::Result<CTxDestination> {
            ++w.get_new_destination_calls;
            return fresh;
        };
    });
    QVERIFY(model);
    QVERIFY(model->setCurrentPaymentRequestAddress(VALID_MAINNET_ADDRESS));
    auto* draft = model->currentPaymentRequest();
    draft->setMessage(QStringLiteral("Lunch"));

    // The picked address is paid while the request is being filled in.
    CMutableTransaction tx;
    tx.vout.emplace_back(100'000, GetScriptForDestination(picked));
    const interfaces::WalletTx payment{MakeIncomingPayment(tx, {true})};
    wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    wallet->setTransactionDetails(payment);
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    QTRY_VERIFY(model->receivingAddress()->paymentReceived());

    // Refreshing Receive keeps the draft on the picked address, and the
    // paid address still cannot be saved as a new request.
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QVERIFY(model->receivingAddress()->paymentReceived());
    QCOMPARE(model->receivingAddress()->address(), VALID_MAINNET_ADDRESS);
    QCOMPARE(draft->address(), VALID_MAINNET_ADDRESS);
    QCOMPARE(wallet->get_new_destination_calls, 0);
    QVERIFY(!CommitReceivingPaymentRequestAndWait(*model));
    QCOMPARE(model->receiveRequests()->count(), 0);
    QCOMPARE(wallet->set_address_receive_request_calls, 0);

    // Only an explicit request for a new address moves the draft there.
    QVERIFY(EnsureReceivingAddressAndWait(*model, true));
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QCOMPARE(model->receivingAddress()->address(), fresh_address);
    QVERIFY(draft->address().isEmpty());
    QCOMPARE(draft->message(), QStringLiteral("Lunch"));
    QVERIFY(CommitReceivingPaymentRequestAndWait(*model));
    QCOMPARE(draft->address(), fresh_address);
    QCOMPARE(draft->message(), QStringLiteral("Lunch"));
    QCOMPARE(model->receiveRequests()->count(), 1);
    settings.remove("receiveAddressTypes/fake-wallet");
}

void WalletQmlModelTests::setCurrentPaymentRequestAddressUsesAddressListLabel()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.wallet_addresses.emplace_back(
            DecodeDestination(VALID_MAINNET_ADDRESS.toStdString()),
            true,
            wallet::AddressPurpose::RECEIVE,
            "invoice 1024");
        w.get_address_result = true;
        w.get_address_label = "invoice 1024";
    });
    QVERIFY(model);

    QVERIFY(model->setCurrentPaymentRequestAddress(VALID_MAINNET_ADDRESS));
    QCOMPARE(model->currentPaymentRequest()->address(), VALID_MAINNET_ADDRESS);
    QTRY_COMPARE(model->currentPaymentRequest()->noteSelf(), QStringLiteral("invoice 1024"));
    QVERIFY(model->currentPaymentRequest()->label().isEmpty());
}

void WalletQmlModelTests::usePaymentRequestAsTemplatePreservesAddressType()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_new_destination_fn = [wallet](OutputType type, const std::string& label) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        wallet->new_destination_types.push_back(type);
        wallet->new_destination_labels.push_back(label);
        return DecodeDestination(VALID_MAINNET_P2SH_ADDRESS.toStdString());
    };

    model->currentPaymentRequest()->setLabel(QStringLiteral("typed template"));
    model->currentPaymentRequest()->setMessage(QStringLiteral("Invoice 42"));
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Private memo"));
    model->currentPaymentRequest()->amount()->setSatoshi(125'000);
    model->currentPaymentRequest()->setAddressType(QStringLiteral("p2sh-segwit"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QVERIFY(!model->currentPaymentRequest()->isEditing());

    QVERIFY(EnsureReceivingAddressAndWait(*model));
    const int generated = wallet->get_new_destination_calls;
    const QString previous_address = model->receivingAddress()->address();
    QVERIFY(!model->usePaymentRequestAsTemplate(QStringLiteral("999")));
    QCOMPARE(model->receivingAddress()->address(), previous_address);

    QSignalSpy editing_spy{model->currentPaymentRequest(), &PaymentRequest::isEditingChanged};
    QSignalSpy template_spy{model->currentPaymentRequest(), &PaymentRequest::templateApplied};
    QString observed_label;
    QString observed_message;
    QString observed_note;
    QString observed_type;
    QString observed_id;
    qint64 observed_amount{0};
    bool observed_editing{false};
    QObject::connect(model->currentPaymentRequest(), &PaymentRequest::templateApplied, model.get(), [&] {
        observed_label = model->currentPaymentRequest()->label();
        observed_message = model->currentPaymentRequest()->message();
        observed_note = model->currentPaymentRequest()->noteSelf();
        observed_type = model->currentPaymentRequest()->addressType();
        observed_id = model->currentPaymentRequest()->id();
        observed_amount = model->currentPaymentRequest()->amount()->satoshi();
        observed_editing = model->currentPaymentRequest()->isEditing();
    });
    // Observers connected to property-change signals must never see a temporarily empty draft.
    bool saw_empty_draft_during_notify{false};
    auto check_coherent = [&] {
        if (model->currentPaymentRequest()->label() != QStringLiteral("typed template") ||
            model->currentPaymentRequest()->message() != QStringLiteral("Invoice 42") ||
            model->currentPaymentRequest()->noteSelf() != QStringLiteral("Private memo") ||
            model->currentPaymentRequest()->addressType() != QStringLiteral("p2sh-segwit") ||
            !model->currentPaymentRequest()->id().isEmpty() ||
            !model->currentPaymentRequest()->isEditing()) {
            saw_empty_draft_during_notify = true;
        }
    };
    const auto id_conn = QObject::connect(model->currentPaymentRequest(), &PaymentRequest::idChanged, model.get(), check_coherent);
    const auto addr_conn = QObject::connect(model->currentPaymentRequest(), &PaymentRequest::addressChanged, model.get(), check_coherent);
    const auto editing_conn = QObject::connect(model->currentPaymentRequest(), &PaymentRequest::isEditingChanged, model.get(), check_coherent);

    QVERIFY(model->usePaymentRequestAsTemplate(QStringLiteral("1")));
    QObject::disconnect(id_conn);
    QObject::disconnect(addr_conn);
    QObject::disconnect(editing_conn);

    QVERIFY(!saw_empty_draft_during_notify);
    QVERIFY(model->receivingAddress()->address().isEmpty());
    QVERIFY(model->currentPaymentRequest()->id().isEmpty());
    QCOMPARE(wallet->get_new_destination_calls, generated);
    QCOMPARE(model->receiveRequests()->count(), 1);
    QVERIFY(model->currentPaymentRequest()->address().isEmpty());
    QCOMPARE(model->currentPaymentRequest()->addressType(), QStringLiteral("p2sh-segwit"));
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("typed template"));
    QCOMPARE(model->currentPaymentRequest()->message(), QStringLiteral("Invoice 42"));
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), QStringLiteral("Private memo"));
    QCOMPARE(model->currentPaymentRequest()->amount()->satoshi(), qint64{125'000});
    QVERIFY(model->currentPaymentRequest()->isEditing());
    // Single clean transition from false -> true, without a synthetic toggle.
    QCOMPARE(editing_spy.count(), 1);
    QCOMPARE(template_spy.count(), 1);
    QCOMPARE(observed_id, QString{});
    QCOMPARE(observed_label, QStringLiteral("typed template"));
    QCOMPARE(observed_message, QStringLiteral("Invoice 42"));
    QCOMPARE(observed_note, QStringLiteral("Private memo"));
    QCOMPARE(observed_type, QStringLiteral("p2sh-segwit"));
    QCOMPARE(observed_amount, qint64{125'000});
    QVERIFY(observed_editing);

    // Repeating again while already editing must not emit a synthetic isEditingChanged.
    editing_spy.clear();
    template_spy.clear();
    QVERIFY(model->usePaymentRequestAsTemplate(QStringLiteral("1")));
    QCOMPARE(editing_spy.count(), 0);
    QCOMPARE(template_spy.count(), 1);

    // clear() always emits idChanged even when id is already empty so forms drop unsaved input.
    QSignalSpy clear_id_spy{model->currentPaymentRequest(), &PaymentRequest::idChanged};
    QVERIFY(model->currentPaymentRequest()->id().isEmpty());
    model->currentPaymentRequest()->clear();
    QCOMPARE(clear_id_spy.count(), 1);
}

void WalletQmlModelTests::usePaymentRequestAsTemplateRejectsMissingOrUnavailable()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    model->currentPaymentRequest()->setLabel(QStringLiteral("Saved"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    const QString reserved_address{model->receivingAddress()->address()};
    QVERIFY(!reserved_address.isEmpty());

    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setLabel(QStringLiteral("Keep this draft"));
    QSignalSpy template_spy{model->currentPaymentRequest(), &PaymentRequest::templateApplied};

    // Unknown request ID leaves the active draft and receiving address untouched.
    QVERIFY(!model->usePaymentRequestAsTemplate(QStringLiteral("999")));
    QCOMPARE(template_spy.count(), 0);
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Keep this draft"));
    QCOMPARE(model->receivingAddress()->address(), reserved_address);

    // Unloading/unavailable wallet rejects template application without touching the draft.
    wallet->notifyUnload();
    QVERIFY(!model->available());
    QVERIFY(!model->usePaymentRequestAsTemplate(QStringLiteral("1")));
    QCOMPARE(template_spy.count(), 0);
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Keep this draft"));
    QCOMPARE(model->receivingAddress()->address(), reserved_address);
}

void WalletQmlModelTests::commitPaymentRequestOnLockedWalletSignalsNeedsUnlock()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_new_destination_fn = [wallet](OutputType, const std::string& label) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        wallet->new_destination_labels.push_back(label);
        if (wallet->locked) {
            return util::Error{Untranslated("keypool empty")};
        }
        return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    };

    QVERIFY(!CommitPaymentRequestAndWait(*model));
    QVERIFY(model->currentPaymentRequest()->needsUnlock());
    QVERIFY(model->currentPaymentRequest()->unlockError().isEmpty());
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QCOMPARE(wallet->unlock_calls, 0);
    QVERIFY(wallet->locked);
}

void WalletQmlModelTests::commitPaymentRequestWithPassphraseUnlocksRetriesAndRelocks()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_new_destination_fn = [wallet](OutputType, const std::string& label) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        wallet->new_destination_labels.push_back(label);
        if (wallet->locked) {
            return util::Error{Untranslated("keypool empty")};
        }
        return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    };

    QVERIFY(!CommitPaymentRequestAndWait(*model));
    QVERIFY(model->currentPaymentRequest()->needsUnlock());

    const QString passphrase{QString::fromUtf8("secret")};
    QVERIFY(CommitPaymentRequestWithPassphraseAndWait(*model, passphrase));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->unlock_passphrases.size(), size_t{1});
    QCOMPARE(wallet->unlock_passphrases.back(), std::string{"secret"});
    QCOMPARE(wallet->lock_calls, 1);
    QVERIFY(wallet->locked);
    QCOMPARE(wallet->get_new_destination_calls, 2);
    QVERIFY(!model->currentPaymentRequest()->needsUnlock());
    QVERIFY(model->currentPaymentRequest()->unlockError().isEmpty());
    QVERIFY(!model->currentPaymentRequest()->address().isEmpty());
}

void WalletQmlModelTests::commitPaymentRequestWithPassphraseWrongPasswordSurfacesError()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_new_destination_fn = [wallet](OutputType, const std::string& label) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        wallet->new_destination_labels.push_back(label);
        if (wallet->locked) {
            return util::Error{Untranslated("keypool empty")};
        }
        return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
    };
    wallet->unlock_fn = [wallet](const SecureString& passphrase) {
        ++wallet->unlock_calls;
        wallet->unlock_passphrases.emplace_back(passphrase.begin(), passphrase.end());
        return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("")}};
    };

    QVERIFY(!CommitPaymentRequestAndWait(*model));
    QVERIFY(!CommitPaymentRequestWithPassphraseAndWait(*model, QStringLiteral("wrong")));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 0);
    QCOMPARE(wallet->get_new_destination_calls, 1);
    QCOMPARE(model->currentPaymentRequest()->unlockError(),
             QStringLiteral("The wallet password you entered was incorrect."));
    QVERIFY(model->currentPaymentRequest()->address().isEmpty());
}

void WalletQmlModelTests::removeReceiveRequestRemovesPendingActivityRow()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    model->currentPaymentRequest()->setLabel(QStringLiteral("request label"));

    QTRY_COMPARE(model->transactionActivityModel()->rowCount(), 0);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->set_address_receive_request_calls, 1);
    QCOMPARE(wallet->receive_request_ids.back(), std::string{"1"});
    QTRY_COMPARE(model->transactionActivityModel()->rowCount(), 1);

    QVERIFY(RemoveReceiveRequestAndWait(*model, QStringLiteral("1")));
    QCOMPARE(wallet->set_address_receive_request_calls, 2);
    QCOMPARE(wallet->receive_request_ids.back(), std::string{"1"});
    QTRY_COMPARE(model->transactionActivityModel()->rowCount(), 0);
}

void WalletQmlModelTests::removeReceiveRequestClearsMatchingHeldRequests()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    // Deleting a saved request clears currentPaymentRequest when it still references
    // the deleted ID, while leaving detailPaymentRequest populated so an open modal
    // does not blank out during its exit animation.
    model->currentPaymentRequest()->setLabel(QStringLiteral("First request"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString first_id = model->currentPaymentRequest()->id();
    QVERIFY(!first_id.isEmpty());
    QVERIFY(model->loadPaymentRequestDetail(first_id));
    QCOMPARE(model->currentPaymentRequest()->id(), first_id);
    QCOMPARE(model->detailPaymentRequest()->id(), first_id);

    QVERIFY(RemoveReceiveRequestAndWait(*model, first_id));
    QVERIFY(model->currentPaymentRequest()->id().isEmpty());
    QVERIFY(model->currentPaymentRequest()->label().isEmpty());
    QCOMPARE(model->detailPaymentRequest()->id(), first_id);
    QCOMPARE(model->detailPaymentRequest()->label(), QStringLiteral("First request"));

    // Deleting an older request preserves a different saved request ID held in currentPaymentRequest.
    model->currentPaymentRequest()->setLabel(QStringLiteral("Older request"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString older_id = model->currentPaymentRequest()->id();
    QVERIFY(!older_id.isEmpty());
    QVERIFY(model->loadPaymentRequestDetail(older_id));

    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setLabel(QStringLiteral("Newer request"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString newer_id = model->currentPaymentRequest()->id();
    QVERIFY(!newer_id.isEmpty());
    QVERIFY(newer_id != older_id);
    QCOMPARE(model->detailPaymentRequest()->id(), older_id);
    QCOMPARE(model->currentPaymentRequest()->id(), newer_id);

    QVERIFY(RemoveReceiveRequestAndWait(*model, older_id));
    QCOMPARE(model->detailPaymentRequest()->id(), older_id);
    QCOMPARE(model->currentPaymentRequest()->id(), newer_id);
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Newer request"));

    // Deleting a request preserves an unsaved draft held in currentPaymentRequest.
    QVERIFY(model->loadPaymentRequestDetail(newer_id));
    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setLabel(QStringLiteral("Unsaved draft"));
    QVERIFY(model->currentPaymentRequest()->id().isEmpty());

    QVERIFY(RemoveReceiveRequestAndWait(*model, newer_id));
    QCOMPARE(model->detailPaymentRequest()->id(), newer_id);
    QVERIFY(model->currentPaymentRequest()->id().isEmpty());
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Unsaved draft"));

    // Failed deletion leaves both held requests untouched.
    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setLabel(QStringLiteral("Keep on failure"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString failed_id = model->currentPaymentRequest()->id();
    QVERIFY(!failed_id.isEmpty());
    QVERIFY(model->loadPaymentRequestDetail(failed_id));
    wallet->set_address_receive_request_result = false;

    QSignalSpy spy{model.get(), &WalletQmlModel::paymentRequestRemoved};
    QVERIFY(model->removeReceiveRequest(failed_id));
    if (spy.empty()) QVERIFY(spy.wait(5000));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), failed_id);
    QCOMPARE(spy.at(0).at(1).toBool(), false);
    QCOMPARE(model->currentPaymentRequest()->id(), failed_id);
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("Keep on failure"));
    QCOMPARE(model->detailPaymentRequest()->id(), failed_id);
    QCOMPARE(model->detailPaymentRequest()->label(), QStringLiteral("Keep on failure"));
}

void WalletQmlModelTests::editedReceiveRequestNameShownInActivityMetadata()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    // The address book reports a different label for the request address.
    // request metadata must show the request's own name. The activity row
    // label remains reserved for its private note.
    wallet->get_address_result = true;
    wallet->get_address_label = "address book label";

    model->currentPaymentRequest()->setLabel(QStringLiteral("Old label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));

    TransactionActivityModel* activity = model->transactionActivityModel();
    QTRY_COMPARE(activity->rowCount(), 1);
    const QModelIndex row = activity->index(0);
    QVERIFY(activity->data(row, TransactionActivityModel::IsPendingRequestRole).toBool());
    QCOMPARE(activity->data(row, TransactionActivityModel::PaymentRequestsRole).toList().first().toMap().value("label").toString(), QStringLiteral("Old label"));

    // Editing the label commits an update for the same request id.
    model->currentPaymentRequest()->setLabel(QStringLiteral("New label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));

    QTRY_COMPARE(activity->data(activity->index(0), TransactionActivityModel::PaymentRequestsRole).toList().first().toMap().value("label").toString(),
                 QStringLiteral("New label"));
    QCOMPARE(activity->rowCount(), 1);
}

void WalletQmlModelTests::editedRequestSyncsAddressBookLabel()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    // getAddress must succeed for the label sync to reach setAddressBook.
    wallet->get_address_result = true;

    // Creating the request labels its address.
    model->currentPaymentRequest()->setLabel(QStringLiteral("Public name"));
    model->currentPaymentRequest()->setMessage(QStringLiteral("Lunch split"));
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Old label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->last_set_address_book_label, std::string{"Old label"});
    const int public_edit_calls = wallet->set_address_book_calls;
    QVERIFY(UpdatePaymentRequestAndWait(*model, model->currentPaymentRequest()->id(), 0,
                                        "New public name", "Dinner split", "Old label"));
    QCOMPARE(wallet->set_address_book_calls, public_edit_calls);

    // Editing the label writes the new label back to the address book, so the
    // Addresses page reflects it instead of keeping the stale label.
    const int calls_before = wallet->set_address_book_calls;
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("New label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QVERIFY(wallet->set_address_book_calls > calls_before);
    QCOMPARE(wallet->last_set_address_book_label, std::string{"New label"});
    // Clearing the private note clears its matching address label, but leaves
    // the public fields intact and present in the payment URI.
    wallet->get_address_label = "New label";
    QVERIFY(UpdatePaymentRequestAndWait(*model, model->currentPaymentRequest()->id(), 0,
                                        "New public name", "Dinner split", ""));
    QVERIFY(wallet->last_set_address_book_label.empty());
    QCOMPARE(model->currentPaymentRequest()->label(), QStringLiteral("New public name"));
}

void WalletQmlModelTests::requestSaveLeavesUneditedAddressBookLabelAlone()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;
    // The address book already carries a label, e.g. set on the Addresses page.
    wallet->get_address_label = "Book label";

    // Saving a request whose note is empty must not clear the book label.
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->set_address_book_calls, 0);

    // Saving with an unchanged note (e.g. an amount-only edit) must not
    // rewrite the book label either.
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Book label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->set_address_book_calls, 0);
}

void WalletQmlModelTests::amountOnlyRequestEditPreservesAddressBookLabel()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;

    // Creating the request labels its address.
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Request label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->last_set_address_book_label, std::string{"Request label"});

    // The address is then relabeled independently on the Addresses page.
    wallet->get_address_label = "Independent label";
    const int calls_before = wallet->set_address_book_calls;

    // Editing only the amount must not re-assert the request note over the
    // independent one; the save changed no label.
    model->currentPaymentRequest()->amount()->setSatoshi(12'345);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->set_address_book_calls, calls_before);

    // Editing the request note itself still writes it back.
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Renamed request"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QVERIFY(wallet->set_address_book_calls > calls_before);
    QCOMPARE(wallet->last_set_address_book_label, std::string{"Renamed request"});
}

void WalletQmlModelTests::requestEditSurvivesNoteSave_data()
{
    QTest::addColumn<QString>("edited_note");
    QTest::addColumn<QString>("saved_note");
    QTest::newRow("note left alone") << QStringLiteral("Old note") << QStringLiteral("Address note");
    QTest::newRow("note edited too") << QStringLiteral("Request note") << QStringLiteral("Request note");
}

// The request is edited while the note of its address is still being saved.
void WalletQmlModelTests::requestEditSurvivesNoteSave()
{
    QFETCH(QString, edited_note);
    QFETCH(QString, saved_note);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;
    model->currentPaymentRequest()->amount()->setSatoshi(10000);
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Old note"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();

    QVERIFY(model->addressListModel()->setAddressLabel(model->currentPaymentRequest()->address(), QStringLiteral("Address note")));
    QVERIFY(UpdatePaymentRequestAndWait(*model, id, 20000, QStringLiteral("Changed"), {}, edited_note));
    QVERIFY(DrainWalletStrand(*model));

    const auto stored = ReceiveRequestHistoryModel::DeserializeEntries(wallet->getAddressReceiveRequests());
    QCOMPARE(stored.size(), size_t{1});
    const auto listed = model->receiveRequests()->entryById(id);
    QVERIFY(listed);
    for (const auto& entry : {stored.front(), *listed}) {
        QCOMPARE(entry.recipient.amount, CAmount{20000});
        QCOMPARE(QString::fromStdString(entry.recipient.label), QStringLiteral("Changed"));
        QCOMPARE(QString::fromStdString(entry.recipient.noteSelf), saved_note);
    }
}

void WalletQmlModelTests::openRequestEditFollowsNoteSave_data()
{
    requestEditSurvivesNoteSave_data();
}

// The note of the address is saved while the request is open for editing.
void WalletQmlModelTests::openRequestEditFollowsNoteSave()
{
    QFETCH(QString, edited_note);
    QFETCH(QString, saved_note);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;
    PaymentRequest* request = model->currentPaymentRequest();
    request->amount()->setSatoshi(10000);
    request->setNoteSelf(QStringLiteral("Old note"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = request->id();

    request->edit();
    request->setNoteSelf(edited_note);
    QVERIFY(model->addressListModel()->setAddressLabel(request->address(), QStringLiteral("Address note")));
    QTRY_COMPARE(QString::fromStdString(model->receiveRequests()->entryById(id)->recipient.noteSelf), QStringLiteral("Address note"));
    QCOMPARE(request->noteSelf(), saved_note);
    request->amount()->setSatoshi(20000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QVERIFY(DrainWalletStrand(*model));

    const auto stored = ReceiveRequestHistoryModel::DeserializeEntries(wallet->getAddressReceiveRequests());
    QCOMPARE(stored.size(), size_t{1});
    const auto listed = model->receiveRequests()->entryById(id);
    QVERIFY(listed);
    for (const auto& entry : {stored.front(), *listed}) {
        QCOMPARE(entry.recipient.amount, CAmount{20000});
        QCOMPARE(QString::fromStdString(entry.recipient.noteSelf), saved_note);
    }
    QCOMPARE(QString::fromStdString(wallet->last_set_address_book_label), saved_note);
}

// The second edit starts from what was shown before the first one was saved.
void WalletQmlModelTests::secondRequestEditKeepsTheFirst()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;
    model->currentPaymentRequest()->amount()->setSatoshi(10000);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();

    QVERIFY(model->updatePaymentRequest(id, 20000, {}, {}, {}));
    QVERIFY(model->updatePaymentRequest(id, 10000, {}, QStringLiteral("Message"), {}));
    QVERIFY(DrainWalletStrand(*model));

    const auto stored = ReceiveRequestHistoryModel::DeserializeEntries(wallet->getAddressReceiveRequests());
    QCOMPARE(stored.size(), size_t{1});
    const auto listed = model->receiveRequests()->entryById(id);
    QVERIFY(listed);
    for (const auto& entry : {stored.front(), *listed}) {
        QCOMPARE(entry.recipient.amount, CAmount{20000});
        QCOMPARE(QString::fromStdString(entry.recipient.message), QStringLiteral("Message"));
    }
}

void WalletQmlModelTests::deletedRequestStaysDeletedAfterNoteSave()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();

    QVERIFY(model->addressListModel()->setAddressLabel(model->currentPaymentRequest()->address(), QStringLiteral("Address note")));
    QVERIFY(RemoveReceiveRequestAndWait(*model, id));
    QVERIFY(DrainWalletStrand(*model));
    QVERIFY(wallet->getAddressReceiveRequests().empty());
    QVERIFY(!model->receiveRequests()->entryById(id));
}

void WalletQmlModelTests::deletedRequestStaysDeletedAfterPayment()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString id = model->currentPaymentRequest()->id();

    // Delete the request when its payment is known, but not saved yet.
    QSignalSpy removed{model.get(), &WalletQmlModel::paymentRequestRemoved};
    connect(model->receiveRequests(), &ReceiveRequestHistoryModel::entriesChanged, model.get(), [model = model.get(), id] {
        QVERIFY(model->removeReceiveRequest(id));
    }, Qt::SingleShotConnection);
    CMutableTransaction incoming;
    incoming.vout.emplace_back(1, GetScriptForDestination(model->currentPaymentRequest()->destination()));
    const auto payment = MakeIncomingPayment(incoming, {true});
    wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    wallet->setTransactionDetails(payment);
    QTRY_VERIFY(wallet->hasTransactionChanged());
    wallet->notifyTransactionChanged(payment.tx->GetHash(), CT_NEW);
    QTRY_COMPARE(removed.count(), 1);
    QVERIFY(DrainWalletStrand(*model));
    QVERIFY(wallet->getAddressReceiveRequests().empty());
    QVERIFY(!model->receiveRequests()->entryById(id));
}

void WalletQmlModelTests::editedAddressBookLabelSyncsRequestNote()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;

    // Create a request; its address carries the private note.
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Old label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString address = model->currentPaymentRequest()->address();
    QVERIFY(!address.isEmpty());

    TransactionActivityModel* activity = model->transactionActivityModel();
    QTRY_COMPARE(activity->rowCount(), 1);
    QCOMPARE(activity->data(activity->index(0), TransactionActivityModel::PaymentRequestsRole).toList().first().toMap().value("noteSelf").toString(),
             QStringLiteral("Old label"));

    // Editing the label on the Addresses page must propagate to the matching
    // request, so the request record and its Activity row do not diverge from
    // the address book (the reverse of editedRequestSyncsAddressBookLabel).
    QVERIFY(model->addressListModel()->setAddressLabel(address, QStringLiteral("New label")));
    QVERIFY(DrainWalletStrand(*model));

    QTRY_COMPARE(activity->data(activity->index(0), TransactionActivityModel::PaymentRequestsRole).toList().first().toMap().value("noteSelf").toString(),
                 QStringLiteral("New label"));
    const QVariantList matches = model->receiveRequests()->matchingEntriesForAddress(address);
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches.at(0).toMap().value(QStringLiteral("noteSelf")).toString(),
             QStringLiteral("New label"));
}

// Core supports multiple receive requests for one address, each with its own
// note. Saving one request writes its note to the address book but must not
// fan it out to the sibling requests; only an Addresses page edit
// (setAddressLabel) deliberately rewrites every request for the address.
void WalletQmlModelTests::requestSaveLeavesSiblingRequestNotesAlone()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;

    // Two requests on the same address (the fake wallet hands out one
    // destination), with their own labels.
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Request A"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString request_a_id = model->currentPaymentRequest()->id();
    const QString address = model->currentPaymentRequest()->address();

    model->currentPaymentRequest()->clear();
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Request B"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString request_b_id = model->currentPaymentRequest()->id();
    QVERIFY(request_a_id != request_b_id);
    QCOMPARE(model->currentPaymentRequest()->address(), address);

    // Editing request A's note updates the address book but leaves request
    // B's persisted note alone.
    QVERIFY(model->loadPaymentRequest(request_a_id));
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Edited A"));
    const int b_writes_before = static_cast<int>(
        std::count(wallet->receive_request_ids.begin(), wallet->receive_request_ids.end(),
                   request_b_id.toStdString()));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    QCOMPARE(wallet->last_set_address_book_label, std::string{"Edited A"});

    const int b_writes_after = static_cast<int>(
        std::count(wallet->receive_request_ids.begin(), wallet->receive_request_ids.end(),
                   request_b_id.toStdString()));
    QCOMPARE(b_writes_after, b_writes_before);
    const auto sibling = model->receiveRequests()->entryById(request_b_id);
    QVERIFY(sibling.has_value());
    QCOMPARE(QString::fromStdString(sibling->recipient.noteSelf), QStringLiteral("Request B"));
}

// A label sync write that fails to persist must not update the in-memory
// request models: they would show a label the wallet does not hold, and a
// reload would silently revert it.
void WalletQmlModelTests::labelSyncSkipsInMemoryUpdateWhenPersistFails()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;

    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Old label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString request_id = model->currentPaymentRequest()->id();
    const QString address = model->currentPaymentRequest()->address();

    wallet->set_address_receive_request_result = false;
    QVERIFY(model->addressListModel()->setAddressLabel(address, QStringLiteral("New label")));
    QVERIFY(DrainWalletStrand(*model));

    const auto entry = model->receiveRequests()->entryById(request_id);
    QVERIFY(entry.has_value());
    QCOMPARE(QString::fromStdString(entry->recipient.noteSelf), QStringLiteral("Old label"));
    TransactionActivityModel* activity = model->transactionActivityModel();
    QTRY_COMPARE(activity->rowCount(), 1);
    QCOMPARE(activity->data(activity->index(0), TransactionActivityModel::PaymentRequestsRole).toList().first().toMap().value("noteSelf").toString(),
             QStringLiteral("Old label"));
}

void WalletQmlModelTests::editedAddressBookLabelUpdatesHeldRequestObjects()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->get_address_result = true;

    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Old label"));
    QVERIFY(CommitPaymentRequestAndWait(*model));
    const QString address = model->currentPaymentRequest()->address();
    const QString request_id = model->currentPaymentRequest()->id();
    QVERIFY(!address.isEmpty());
    QVERIFY(model->loadPaymentRequestDetail(request_id));
    const QString public_uri = model->detailPaymentRequest()->qrPayload();

    // A held-open detail page or locked editor keeps reading these objects,
    // so an Addresses page label edit must refresh them too, not only the
    // stored request and its Activity row.
    QVERIFY(model->addressListModel()->setAddressLabel(address, QStringLiteral("New label")));
    QTRY_COMPARE(model->detailPaymentRequest()->noteSelf(), QStringLiteral("New label"));
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), QStringLiteral("New label"));
    QCOMPARE(model->detailPaymentRequest()->qrPayload(), public_uri);
    QVERIFY(model->detailPaymentRequest()->label().isEmpty());

    // While the editor is mid-edit its unsaved draft must survive the sync;
    // the detail object still follows.
    model->currentPaymentRequest()->edit();
    model->currentPaymentRequest()->setNoteSelf(QStringLiteral("Unsaved draft"));
    QVERIFY(model->addressListModel()->setAddressLabel(address, QStringLiteral("Renamed again")));
    QTRY_COMPARE(model->detailPaymentRequest()->noteSelf(), QStringLiteral("Renamed again"));
    QCOMPARE(model->currentPaymentRequest()->noteSelf(), QStringLiteral("Unsaved draft"));
}

void WalletQmlModelTests::prepareTransactionOnLockedWalletRequiresPassword()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    QVERIFY(!PrepareTransactionAndWait(*model));
    QVERIFY(model->isEncrypted());
    QVERIFY(model->isLocked());
    QVERIFY(model->payment()->transactionNeedsUnlock());
    QCOMPARE(model->payment()->transactionError(), QString("Enter your wallet password to prepare this transaction."));
    QVERIFY(wallet->create_transaction_sign_args.empty());
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
}

void WalletQmlModelTests::prepareTransactionWithPrivateKeysDisabledDoesNotRequirePassword()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.private_keys_disabled = true;
    });
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(model->isEncrypted());
    QVERIFY(model->isLocked());
    QVERIFY(!model->payment()->transactionNeedsUnlock());
    QVERIFY(wallet->create_transaction_sign_args == std::vector<bool>{false});
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
}

void WalletQmlModelTests::sendRecipientRejectsDustAmount()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* recipient = model->sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);

    recipient->address()->setAddress(VALID_MAINNET_ADDRESS, 0);
    recipient->amount()->setSatoshi(1);

    QVERIFY(!recipient->isValid());
    QCOMPARE(recipient->amountError(), QStringLiteral("Amount is too small to send."));
    QVERIFY(!model->sendRecipientList()->allValid());
}

void WalletQmlModelTests::sendRecipientUsesNodeDustRelayFee()
{
    MockNode node;
    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    node.get_dust_relay_fee_fn = [] { return CFeeRate{10'000}; };
    node.ExpectAtLeast(node.calls.getDustRelayFee, 1);
    auto [wallet, model] = MakePasswordWalletModel(&node);
    QVERIFY(model);
    auto* recipient = model->sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);

    recipient->address()->setAddress(VALID_MAINNET_ADDRESS, 0);
    recipient->amount()->setSatoshi(600);

    QVERIFY(!recipient->isValid());
    QCOMPARE(recipient->amountError(), QStringLiteral("Amount is too small to send."));
    QVERIFY(!model->sendRecipientList()->allValid());
}

void WalletQmlModelTests::prepareTransactionRejectsDuplicateRecipientsBeforeUnlock()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    model->sendRecipientList()->add();
    auto* second = model->sendRecipientList()->currentRecipient();
    QVERIFY(second != nullptr);
    second->address()->setAddress(VALID_MAINNET_ADDRESS, 0);
    second->amount()->setSatoshi(2'000);
    QVERIFY(second->isValid());

    QVERIFY(!model->sendRecipientList()->allValid());
    QCOMPARE(model->sendRecipientList()->validationError(), QString("Recipient addresses must be unique."));

    QVERIFY(!PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QCOMPARE(model->payment()->transactionError(), QString("Recipient addresses must be unique."));
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
    QVERIFY(wallet->create_transaction_sign_args.empty());
}

void WalletQmlModelTests::prepareTransactionWithPassphraseForwardsUtf8Bytes()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    const QString passphrase{QString::fromUtf8("pässwörd-₿")};
    const std::string expected_passphrase{passphrase.toUtf8().toStdString()};

    QVERIFY(PrepareTransactionWithPassphraseAndWait(*model, passphrase));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->unlock_passphrases.size(), size_t{1});
    QCOMPARE(wallet->unlock_passphrases.front(), expected_passphrase);
    QCOMPARE(wallet->lock_calls, 1);
}

void WalletQmlModelTests::prepareTransactionWithPassphraseRelocksWhenRecipientsInvalid()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* recipient = model->sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);
    recipient->amount()->setSatoshi(1'000);
    QVERIFY(!recipient->isValid());

    QVERIFY(!model->sendRecipientList()->allValid());
    QVERIFY(model->sendRecipientList()->validationError().isEmpty());

    QVERIFY(!PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(wallet->locked);
    QVERIFY(model->payment()->transactionError().isEmpty());
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
    QVERIFY(wallet->create_transaction_sign_args.empty());
}

void WalletQmlModelTests::prepareTransactionWithPassphraseRequiresCompleteMultiRecipient()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    model->sendRecipientList()->add();
    auto* second = model->sendRecipientList()->currentRecipient();
    QVERIFY(second != nullptr);
    QVERIFY(!second->isValid());

    QVERIFY(!model->sendRecipientList()->allValid());
    QCOMPARE(model->sendRecipientList()->validationError(), QString("Complete every recipient before continuing."));

    QVERIFY(!PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(wallet->locked);
    QCOMPARE(model->payment()->transactionError(), QString("Complete every recipient before continuing."));
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
    QVERIFY(wallet->create_transaction_sign_args.empty());
}

void WalletQmlModelTests::prepareTransactionWithPassphraseRelocksWhenCustomFeeInvalid()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);
    model->setCustomFeeEnabled(true);
    model->setCustomFeeRate(QStringLiteral("not-a-fee"));

    QVERIFY(!PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(wallet->locked);
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->lock_calls, 0);
    QVERIFY(wallet->create_transaction_sign_args.empty());
}

void WalletQmlModelTests::prepareTransactionWithPassphraseReportsCreateErrorAndRelocks()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int&,
                                       CAmount&) -> util::Result<CTransactionRef> {
        return util::Error{Untranslated("Transaction needs a change address, but we can't generate it. Error: Keypool ran out, please call keypoolrefill first")};
    };

    QVERIFY(!PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(model->isEncrypted());
    QVERIFY(model->isLocked());
    QVERIFY(!model->payment()->transactionNeedsUnlock());
    QCOMPARE(model->payment()->transactionError(), QString("Transaction needs a change address, but we can't generate it. Error: Keypool ran out, please call keypoolrefill first"));
    QVERIFY(wallet->create_transaction_sign_args == std::vector<bool>{true});
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 1);
}

void WalletQmlModelTests::sendTransactionCommitsPreparedTransactionWithoutUnlockingAgain()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    QVERIFY(PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(wallet->locked);
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 1);

    QVERIFY(SendTransactionAndWait(*model));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 1);
    QCOMPARE(wallet->commit_calls, 1);
    QVERIFY(wallet->locked);
    QVERIFY(wallet->fill_psbt_sign_args.empty());
    QVERIFY(model->payment()->transactionError().isEmpty());
    QVERIFY(!model->payment()->transactionNeedsUnlock());
}

void WalletQmlModelTests::sendTransactionClearsSelectedCoins()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);
    const COutPoint selected_outpoint{Txid::FromUint256(uint256::ONE), 1};

    model->selectCoin(selected_outpoint);
    QCOMPARE(model->listSelectedCoins().size(), size_t{1});

    QVERIFY(PrepareTransactionWithPassphraseAndWait(*model, "secret"));
    QVERIFY(SendTransactionAndWait(*model));
    QVERIFY(model->listSelectedCoins().empty());
}

void WalletQmlModelTests::paymentSentOnASecondTryClearsItsForm()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);
    QVERIFY(PrepareTransactionWithPassphraseAndWait(*model, "secret"));

    // Recoverable pre-commit failure retains draft and prepared transaction.
    wallet->private_keys_disabled = true;
    QVERIFY(!SendTransactionAndWait(*model));
    QCOMPARE(wallet->commit_calls, 0);
    QCOMPARE(model->sendRecipientList()->totalAmountSatoshi(), 1'000);

    wallet->private_keys_disabled = false;
    QVERIFY(SendTransactionAndWait(*model));
    QCOMPARE(wallet->commit_calls, 1);
    QCOMPARE(model->sendRecipientList()->totalAmountSatoshi(), 0);
}

void WalletQmlModelTests::clearingRecipientsClearsSelectedCoins()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    const COutPoint selected_outpoint{Txid::FromUint256(uint256::ONE), 1};

    model->selectCoin(selected_outpoint);
    QCOMPARE(model->listSelectedCoins().size(), size_t{1});

    model->sendRecipientList()->clear();
    QVERIFY(model->listSelectedCoins().empty());
}

void WalletQmlModelTests::saveCurrentTransactionAsPsbt_savesUnsignedPreparedTransaction()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    const std::vector<unsigned char> script_sig_bytes{0x51};
    const std::vector<unsigned char> witness_bytes{0x02, 0x03};
    wallet->create_transaction_fn = [script_sig_bytes, witness_bytes](const std::vector<wallet::CRecipient>&,
                                                                      const wallet::CCoinControl&,
                                                                      bool,
                                                                      int& change_pos,
                                                                      CAmount& fee) -> util::Result<CTransactionRef> {
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        mtx.vin[0].scriptSig = CScript{script_sig_bytes.begin(), script_sig_bytes.end()};
        mtx.vin[0].scriptWitness = CScriptWitness{{witness_bytes}};
        mtx.vout.emplace_back(900, CScript{});
        change_pos = -1;
        fee = 100;
        return MakeTransactionRef(std::move(mtx));
    };

    QVERIFY(PrepareTransactionWithPassphraseAndWait(*model, "secret"));

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("prepared.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, path), QString());

    QFile file{path};
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray bytes{file.readAll()};
    std::vector<std::byte> raw;
    raw.reserve(bytes.size());
    for (const char byte : bytes) {
        raw.push_back(static_cast<std::byte>(static_cast<unsigned char>(byte)));
    }

    const auto decoded{DecodeRawPSBT(std::span<const std::byte>{raw.data(), raw.size()})};
    QVERIFY(decoded.has_value());
    QCOMPARE(decoded->GetVersion(), 0U);
    const auto decoded_tx{decoded->GetUnsignedTx()};
    QVERIFY(decoded_tx.has_value());
    QCOMPARE(decoded_tx->vin.size(), size_t{1});
    QVERIFY(decoded_tx->vin[0].scriptSig.empty());
    QVERIFY(decoded_tx->vin[0].scriptWitness.empty());
    QCOMPARE(decoded->inputs.size(), size_t{1});
    QVERIFY(decoded->inputs[0].final_script_sig.empty());
    QVERIFY(decoded->inputs[0].final_script_witness.empty());
}

void WalletQmlModelTests::importPsbtFromFile_opensOwnedUnsignedPsbtWithoutSigning()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    const COutPoint owned_outpoint{Txid::FromUint256(uint256::ONE), 0};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };
    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        complete = sign;
        return std::nullopt;
    };

    CMutableTransaction mtx;
    mtx.vin.emplace_back(owned_outpoint);
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 1)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("unsigned.psbt"))};
    QFile file{path};
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray raw{psbt::SerializePsbtRaw(psbt)};
    QCOMPARE(file.write(raw), raw.size());
    file.close();

    QVERIFY(!BroadcastCurrentTransactionAndWait(*model));
    QVERIFY(!model->payment()->transactionError().isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);
    QVERIFY(model->payment()->transactionError().isEmpty());
    QVERIFY(!wallet->fill_psbt_sign_args.empty());
    QVERIFY(std::none_of(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), [](bool sign) {
        return sign;
    }));
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QVERIFY(model->payment()->currentTransaction()->getWtx() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->getWtx()->vin.size(), size_t{1});
    QVERIFY(model->payment()->currentTransaction()->getWtx()->vin[0].scriptSig.empty());
    QVERIFY(model->payment()->currentTransaction()->getWtx()->vin[0].scriptWitness.empty());
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().size(), 1);
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().at(0).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
    QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model->sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});
    QVERIFY(model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QVERIFY(model->payment()->currentTransactionReviewMessage().isEmpty());
}

void WalletQmlModelTests::importPsbtFromFile_opensForeignUnsignedPsbtForReviewOnly()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        complete = false;
        return std::nullopt;
    };

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 1)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("foreign-unsigned.psbt"))};
    QFile file{path};
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray raw{psbt::SerializePsbtRaw(psbt)};
    QCOMPARE(file.write(raw), raw.size());
    file.close();

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!wallet->fill_psbt_sign_args.empty());
    QVERIFY(std::none_of(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), [](bool sign) {
        return sign;
    }));
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QVERIFY(model->payment()->currentTransaction()->getWtx() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().size(), 1);
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().at(0).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
    QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model->sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(model->payment()->currentTransactionReviewMessage(), QString("This wallet does not have the keys to sign this transaction."));
    QVERIFY(model->payment()->importedPsbtError().isEmpty());

    QVERIFY(!SendTransactionAndWait(*model));
    QCOMPARE(wallet->commit_calls, 0);
    QCOMPARE(model->payment()->transactionError(), QString("This wallet does not have the keys to sign this transaction."));
}

void WalletQmlModelTests::saveReviewOnlyPsbt_preservesOriginalWithoutDerivationMetadata()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    PartiallySignedTransaction psbt{MakeReviewPsbt()};
    psbt.unknown[{0x50}] = {0x01};
    const QByteArray original{psbt::SerializePsbtRaw(psbt)};
    std::vector<bool> bip32_derivation_requests;
    wallet->fill_psbt_fn = [wallet, &bip32_derivation_requests](const common::PSBTFillOptions& options,
                                                               size_t* n_signed,
                                                               PartiallySignedTransaction& psbtx,
                                                               bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        const bool bip32derivs{options.bip32_derivs};
        bip32_derivation_requests.push_back(bip32derivs);
        if (bip32derivs) {
            psbtx.unknown[{0x53}] = {0x04};
        }
        if (n_signed) {
            *n_signed = 1;
        }
        complete = false;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString source_path{WritePsbt(psbt, temp_dir, QStringLiteral("review-only-source.psbt"))};
    QVERIFY(!source_path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, source_path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QCOMPARE(bip32_derivation_requests, std::vector<bool>({false}));

    const QString saved_path{temp_dir.filePath(QStringLiteral("review-only-saved.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});
    QCOMPARE(bip32_derivation_requests, std::vector<bool>({false}));

    QFile saved_file{saved_path};
    QVERIFY(saved_file.open(QIODevice::ReadOnly));
    QCOMPARE(saved_file.readAll(), original);
}

void WalletQmlModelTests::discardCurrentTransaction_clearsReviewState()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    const PartiallySignedTransaction psbt{MakeReviewPsbt()};
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("discard-review.psbt"))};
    QVERIFY(!path.isEmpty());
    model->sendRecipientList()->currentRecipient()->setAddress(VALID_MAINNET_ADDRESS);
    model->sendRecipientList()->currentRecipient()->amount()->setSatoshi(42'000);
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!SendTransactionAndWait(*model));
    QVERIFY(!model->payment()->transactionError().isEmpty());

    QSignalSpy transaction_changed{model->payment(), &WalletPayment::currentTransactionChanged};
    model->payment()->discardCurrentTransaction();

    QCOMPARE(transaction_changed.count(), 1);
    QVERIFY(model->payment()->currentTransaction() == nullptr);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(model->payment()->currentTransactionReviewMessage().isEmpty());
    QVERIFY(model->payment()->transactionError().isEmpty());
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QCOMPARE(model->sendRecipientList()->currentRecipient()->address()->address(), VALID_MAINNET_ADDRESS);
    QCOMPARE(model->sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{42'000});
}

void WalletQmlModelTests::importPsbtFromFile_opensWatchOnlyUnsignedPsbtForReviewOnly()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.private_keys_disabled = true;
    });
    QVERIFY(model);

    const PartiallySignedTransaction psbt{MakeReviewPsbt()};
    const COutPoint owned_outpoint{FirstInputPrevout(psbt)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };
    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("watch-only.psbt"))};
    QVERIFY(!path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QCOMPARE(model->payment()->currentTransactionReviewMessage(), QString("This wallet does not have the keys to sign this transaction."));
}

void WalletQmlModelTests::saveCurrentTransactionAsPsbt_preservesImportedMetadata()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    PartiallySignedTransaction psbt{MakeReviewPsbt()};
    psbt.unknown[{0x50}] = {0x01};
    psbt.inputs[0].unknown[{0x51}] = {0x02};
    psbt.outputs[0].unknown[{0x52}] = {0x03};
    const QByteArray original{psbt::SerializePsbtRaw(psbt)};
    const COutPoint owned_outpoint{FirstInputPrevout(psbt)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };
    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        complete = false;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString source_path{WritePsbt(psbt, temp_dir, QStringLiteral("source.psbt"))};
    QVERIFY(!source_path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, source_path), WalletPayment::PsbtImportResult::WalletCanSign);
    const auto fill_calls_after_import{wallet->fill_psbt_sign_args.size()};

    const QString saved_path{temp_dir.filePath(QStringLiteral("saved.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});
    QCOMPARE(wallet->fill_psbt_sign_args.size(), fill_calls_after_import);

    QFile saved_file{saved_path};
    QVERIFY(saved_file.open(QIODevice::ReadOnly));
    const QByteArray bytes{saved_file.readAll()};
    QCOMPARE(bytes, original);
    std::vector<std::byte> raw;
    raw.reserve(bytes.size());
    for (const char byte : bytes) {
        raw.push_back(static_cast<std::byte>(static_cast<unsigned char>(byte)));
    }

    const auto saved{DecodeRawPSBT(std::span<const std::byte>{raw.data(), raw.size()})};
    QVERIFY(saved.has_value());
    QCOMPARE(saved->unknown, psbt.unknown);
    QCOMPARE(saved->inputs[0].unknown, psbt.inputs[0].unknown);
    QCOMPARE(saved->outputs[0].unknown, psbt.outputs[0].unknown);
}

void WalletQmlModelTests::signTaprootWithMissingFinalizedParent()
{
    CKey key;
    key.MakeNewKey(true);
    FillableSigningProvider provider;
    QVERIFY(provider.AddKey(key));

    // Input 0 is finalized but its parent is only in the wallet. Input 1
    // needs a real Taproot signature committing to both spent outputs.
    const auto base = MakeReviewPsbt();
    const auto parent = base.inputs[0].non_witness_utxo;
    auto tx = UnsignedTx(base);
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
    PartiallySignedTransaction psbt{tx, /*version=*/2};
    CompleteReviewPsbt(psbt);
    const WitnessV1Taproot output{XOnlyPubKey{key.GetPubKey()}};
    psbt.inputs[1].witness_utxo = CTxOut{2'000, GetScriptForDestination(output)};

    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->known_transactions.emplace(parent->GetHash(), parent);
    wallet->txin_is_mine_fn = [](const CTxIn&) { return true; };
    wallet->fill_psbt_fn = [&provider](const common::PSBTFillOptions& options, size_t* n_signed,
                                      PartiallySignedTransaction& doc, bool& complete) {
        complete = false;
        if (options.sign) {
            const auto data = PrecomputePSBTData(doc);
            complete = data && SignPSBTInput(provider, doc, 1, &*data, options).has_value();
        }
        if (n_signed) *n_signed = (!options.sign || complete) ? 1 : 0;
        return std::nullopt;
    };

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = WritePsbt(psbt, dir, QStringLiteral("mixed.psbt"));
    QVERIFY(!path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QVERIFY(SendTransactionWithPassphraseAndWait(*model, QStringLiteral("secret")));
    QCOMPARE(wallet->commit_calls, 1);
    QVERIFY(wallet->locked);
}

void WalletQmlModelTests::sendImportedPsbtWithPassphraseSignsOnceAndRelocks_data()
{
    QTest::addColumn<bool>("omit_parent");
    QTest::newRow("complete document") << false;
    QTest::newRow("finalized without parent") << true;
}

void WalletQmlModelTests::sendImportedPsbtWithPassphraseSignsOnceAndRelocks()
{
    QFETCH(bool, omit_parent);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    const PartiallySignedTransaction psbt{MakeReviewPsbt()};
    const auto parent = psbt.inputs[0].non_witness_utxo;
    if (omit_parent) wallet->known_transactions.emplace(parent->GetHash(), parent);
    const COutPoint owned_outpoint{FirstInputPrevout(psbt)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };
    wallet->fill_psbt_fn = [wallet, omit_parent](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction& psbt,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        if (sign) {
            CompleteReviewPsbt(psbt);
            if (omit_parent) psbt.inputs[0].non_witness_utxo.reset();
        }
        complete = sign && !omit_parent;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("locked.psbt"))};
    QVERIFY(!path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);

    QVERIFY(!SendTransactionAndWait(*model));
    QVERIFY(model->payment()->transactionNeedsUnlock());
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(std::count(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), true), 0);

    QVERIFY(SendTransactionWithPassphraseAndWait(*model, QStringLiteral("secret")));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 1);
    QVERIFY(wallet->locked);
    QCOMPARE(wallet->commit_calls, 1);
    QCOMPARE(std::count(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), true), 1);
}

void WalletQmlModelTests::externalSignerApprovalSignsImportedPsbtOnlyOnce_data()
{
    QTest::addColumn<bool>("omit_parent");
    QTest::newRow("complete document") << false;
    QTest::newRow("finalized without parent") << true;
}

void WalletQmlModelTests::externalSignerApprovalSignsImportedPsbtOnlyOnce()
{
    QFETCH(bool, omit_parent);
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.private_keys_disabled = true;
        w.external_signer = true;
    });
    QVERIFY(model);

    const PartiallySignedTransaction psbt{MakeReviewPsbt()};
    const auto parent = psbt.inputs[0].non_witness_utxo;
    if (omit_parent) wallet->known_transactions.emplace(parent->GetHash(), parent);
    const COutPoint owned_outpoint{FirstInputPrevout(psbt)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };
    wallet->fill_psbt_fn = [wallet, omit_parent](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction& psbt,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        if (sign) {
            CompleteReviewPsbt(psbt);
            if (omit_parent) psbt.inputs[0].non_witness_utxo.reset();
        }
        complete = false;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("external.psbt"))};
    QVERIFY(!path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);

    QSignalSpy succeeded_spy{model->payment(), &WalletPayment::externalSignerApprovalSucceeded};
    model->payment()->approveExternalSignerTransaction();
    QTRY_COMPARE(succeeded_spy.count(), 1);
    QCOMPARE(std::count(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), true), 1);

    QVERIFY(SendTransactionAndWait(*model));
    QCOMPARE(wallet->commit_calls, 1);
    QCOMPARE(std::count(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), true), 1);
}

void WalletQmlModelTests::externalSignerApprovalKeepsIncompleteSignedPsbt()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.private_keys_disabled = true;
        w.external_signer = true;
    });
    QVERIFY(model);

    const PartiallySignedTransaction psbt{MakeReviewPsbt()};
    const COutPoint owned_outpoint{FirstInputPrevout(psbt)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) {
        return txin.prevout == owned_outpoint;
    };

    const std::vector<unsigned char> signer_key{0x53};
    const std::vector<unsigned char> signer_value{0x99};
    wallet->fill_psbt_fn = [wallet, signer_key, signer_value](const common::PSBTFillOptions& options,
                                                              size_t* n_signed,
                                                              PartiallySignedTransaction& psbt,
                                                              bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 1;
        }
        if (sign) {
            psbt.inputs[0].unknown[signer_key] = signer_value;
        }
        complete = false;
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("incomplete-external.psbt"))};
    QVERIFY(!path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);

    QSignalSpy succeeded_spy{model->payment(), &WalletPayment::externalSignerApprovalSucceeded};
    QSignalSpy partially_succeeded_spy{model->payment(), &WalletPayment::externalSignerApprovalPartiallySucceeded};
    QSignalSpy failed_spy{model->payment(), &WalletPayment::externalSignerApprovalFailed};
    model->payment()->approveExternalSignerTransaction();

    QTRY_COMPARE(partially_succeeded_spy.count(), 1);
    QCOMPARE(succeeded_spy.count(), 0);
    QCOMPARE(failed_spy.count(), 0);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(model->payment()->currentTransactionReviewMessage(), QString("Signed on external signer. More signatures are required."));
    QCOMPARE(std::count(wallet->fill_psbt_sign_args.begin(), wallet->fill_psbt_sign_args.end(), true), 1);

    const QString saved_path{temp_dir.filePath(QStringLiteral("saved-incomplete-external.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});

    CMutableTransaction empty_tx;
    PartiallySignedTransaction saved{empty_tx, /*version=*/2};
    QCOMPARE(psbt::LoadPsbtFromFile(saved_path, saved), QString{});
    QVERIFY(saved.inputs[0].unknown.contains(signer_key));
    QCOMPARE(saved.inputs[0].unknown.at(signer_key), signer_value);
}

void WalletQmlModelTests::importPsbtFromFile_broadcastsCompleteForeignMultisigPsbt()
{
    MockNode node;
    auto [wallet, model] = MakePasswordWalletModel(&node);
    QVERIFY(model);

    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    CKey key1;
    CKey key2;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey()})};

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
    psbt.inputs[0].witness_script = witness_script;
    QVERIFY(psbt::IsMultisigPsbtInput(psbt, 0));

    FillableSigningProvider provider;
    QVERIFY(provider.AddCScript(witness_script));
    QVERIFY(provider.AddKey(key1));
    QVERIFY(provider.AddKey(key2));
    const auto txdata{PrecomputePSBTData(psbt)};
    QVERIFY(txdata.has_value());
    QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(psbt));

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("complete-multisig.psbt"))};
    QFile file{path};
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray raw{psbt::SerializePsbtRaw(psbt)};
    QCOMPARE(file.write(raw), raw.size());
    file.close();

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(model->payment()->currentTransactionCanBroadcast());
    QVERIFY(model->payment()->currentTransactionReviewMessage().isEmpty());
    QCOMPARE(wallet->commit_calls, 0);

    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    node.ExpectExactly(node.calls.broadcastTransaction, 1);
    QVERIFY(BroadcastCurrentTransactionAndWait(*model));
    QCOMPARE(wallet->commit_calls, 0);
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QVERIFY(model->payment()->transactionError().isEmpty());
}

void WalletQmlModelTests::saveCompleteBroadcastableImportedPsbt_preservesOriginalPsbt()
{
    MockNode node;
    auto [wallet, model] = MakePasswordWalletModel(&node);
    QVERIFY(model);

    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    CKey key1;
    CKey key2;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey()})};

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));

    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
    psbt.inputs[0].witness_script = witness_script;

    FillableSigningProvider provider;
    QVERIFY(provider.AddCScript(witness_script));
    QVERIFY(provider.AddKey(key1));
    QVERIFY(provider.AddKey(key2));

    const auto txdata{PrecomputePSBTData(psbt)};
    QVERIFY(txdata.has_value());
    QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, {.finalize = false}).has_value());

    QVERIFY(!psbt.inputs[0].partial_sigs.empty());
    QVERIFY(!psbt.inputs[0].witness_script.empty());
    QVERIFY(psbt.inputs[0].final_script_witness.empty());

    PartiallySignedTransaction finalized_copy{psbt};
    QVERIFY(FinalizePSBT(finalized_copy));
    QVERIFY(finalized_copy.inputs[0].partial_sigs.empty());
    QVERIFY(finalized_copy.inputs[0].witness_script.empty());
    QVERIFY(!finalized_copy.inputs[0].final_script_witness.empty());

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString source_path{WritePsbt(psbt, temp_dir, QStringLiteral("complete-unfinalized.psbt"))};
    QVERIFY(!source_path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, source_path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(model->payment()->currentTransactionCanBroadcast());

    const QString saved_path{temp_dir.filePath(QStringLiteral("saved.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});

    CMutableTransaction empty_tx;
    PartiallySignedTransaction saved{empty_tx, /*version=*/2};
    QCOMPARE(psbt::LoadPsbtFromFile(saved_path, saved), QString{});

    QCOMPARE(saved.inputs[0].partial_sigs.size(), psbt.inputs[0].partial_sigs.size());
    QVERIFY(saved.inputs[0].witness_script == psbt.inputs[0].witness_script);
    QVERIFY(saved.inputs[0].final_script_witness.empty());
    QCOMPARE(psbt::SerializePsbtRaw(saved), psbt::SerializePsbtRaw(psbt));
}

void WalletQmlModelTests::importPsbtFromFile_skipsZeroValueOpReturnOutputs()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    const PartiallySignedTransaction base_psbt{MakeReviewPsbt()};
    CMutableTransaction psbt_tx{UnsignedTx(base_psbt)};
    psbt_tx.vout.emplace_back(0, CScript{} << OP_RETURN << std::vector<unsigned char>{0x01, 0x02});
    PartiallySignedTransaction psbt{psbt_tx, /*version=*/2};
    psbt.inputs[0] = base_psbt.inputs[0];
    CompleteReviewPsbt(psbt);
    const QByteArray original{psbt::SerializePsbtRaw(psbt)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString source_path{WritePsbt(psbt, temp_dir, QStringLiteral("op-return.psbt"))};
    QVERIFY(!source_path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, source_path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QVERIFY(model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().size(), 1);
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().at(0).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
    QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model->sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});

    const QString saved_path{temp_dir.filePath(QStringLiteral("op-return-saved.psbt"))};
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});

    QFile saved_file{saved_path};
    QVERIFY(saved_file.open(QIODevice::ReadOnly));
    QCOMPARE(saved_file.readAll(), original);
}

void WalletQmlModelTests::importPsbtFromFile_opensUnsignedMultisigPsbtForReviewOnly()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    wallet->fill_psbt_fn = [wallet](const common::PSBTFillOptions& options,
                                    size_t* n_signed,
                                    PartiallySignedTransaction&,
                                    bool& complete) {
        const bool sign{options.sign};
        wallet->fill_psbt_sign_args.push_back(sign);
        if (n_signed) {
            *n_signed = 0;
        }
        complete = false;
        return std::nullopt;
    };

    CKey key1;
    CKey key2;
    CKey key3;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    key3.MakeNewKey(true);
    const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey(), key3.GetPubKey()})};

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
    psbt.inputs[0].witness_script = witness_script;

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("unsigned-multisig.psbt"))};
    QVERIFY(!path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(model->payment()->currentTransactionReviewMessage(), QString("This transaction requires 2 of 3 signatures."));
}

void WalletQmlModelTests::importPsbtFromFile_blocksBroadcastWhenFeeIsInvalid()
{
    MockNode node;
    auto [wallet, model] = MakePasswordWalletModel(&node);
    QVERIFY(model);

    CKey key1;
    CKey key2;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey()})};

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(2'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
    psbt.inputs[0].witness_script = witness_script;

    FillableSigningProvider provider;
    QVERIFY(provider.AddCScript(witness_script));
    QVERIFY(provider.AddKey(key1));
    QVERIFY(provider.AddKey(key2));
    const auto txdata{PrecomputePSBTData(psbt)};
    QVERIFY(txdata.has_value());
    QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(psbt));

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("complete-with-invalid-fee.psbt"))};
    QVERIFY(!path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QCOMPARE(
        model->payment()->currentTransactionReviewMessage(),
        QString("The transaction fee is missing or invalid. Add valid input information before broadcasting."));

    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    node.ExpectNoCalls(node.calls.broadcastTransaction);
    QVERIFY(!BroadcastCurrentTransactionAndWait(*model));
    QCOMPARE(model->payment()->transactionError(), QString("This transaction is not ready to broadcast."));
}

void WalletQmlModelTests::importPsbtFromFile_returnsTransactionAlreadyKnownWhenTxIsInWallet_data()
{
    QTest::addColumn<bool>("tx_status_available");
    QTest::newRow("status-available") << true;
    QTest::newRow("status-lock-busy") << false;
}

void WalletQmlModelTests::importPsbtFromFile_returnsTransactionAlreadyKnownWhenTxIsInWallet()
{
    QFETCH(bool, tx_status_available);
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{}};

    const Txid psbt_txid{UnsignedTx(psbt).GetHash()};
    wallet->known_transactions.emplace(psbt_txid, MakeTransactionRef(UnsignedTx(psbt)));
    wallet->tx_status_available = tx_status_available;
    wallet->fill_psbt_sign_args.clear();

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("already-known.psbt"))};
    QVERIFY(!path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::TransactionAlreadyKnown);
    QCOMPARE(model->payment()->importedPsbtMatchedTxid(), QString::fromStdString(psbt_txid.GetHex()));

    // The review flow must be skipped entirely.
    QVERIFY(wallet->fill_psbt_sign_args.empty());
    QVERIFY(model->payment()->currentTransaction() == nullptr);
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
}

void WalletQmlModelTests::bumpTransactionOnLockedWalletRequiresPassword()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* bump_model = model->bumpModel();

    bump_model->prepareFeeBump(QString::fromStdString(Txid::FromUint256(uint256::ONE).GetHex()), 1);
    QTRY_COMPARE(bump_model->state(), BumpTransactionModel::NeedsConfirmation);

    QVERIFY(bump_model->confirmFeeBump());
    QTRY_VERIFY(bump_model->needsUnlock());
    QCOMPARE(bump_model->state(), BumpTransactionModel::NeedsConfirmation);
    QCOMPARE(bump_model->errorText(), QString("Enter your wallet password to update this transaction."));
    QCOMPARE(wallet->unlock_calls, 0);
    QCOMPARE(wallet->sign_bump_calls, 0);
    QCOMPARE(wallet->commit_bump_calls, 0);
}

void WalletQmlModelTests::bumpTransactionWithPassphraseUnlocksCommitsAndRelocks()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* bump_model = model->bumpModel();

    bump_model->prepareFeeBump(QString::fromStdString(Txid::FromUint256(uint256::ONE).GetHex()), 1);
    QTRY_COMPARE(bump_model->state(), BumpTransactionModel::NeedsConfirmation);

    QVERIFY(bump_model->confirmFeeBumpWithPassphrase(QStringLiteral("secret")));
    QTRY_COMPARE(bump_model->state(), BumpTransactionModel::Succeeded);
    QVERIFY(!bump_model->newTxid().isEmpty());
    QVERIFY(!bump_model->needsUnlock());
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->unlock_passphrases.size(), size_t{1});
    QCOMPARE(wallet->unlock_passphrases.front(), std::string{"secret"});
    QCOMPARE(wallet->lock_calls, 1);
    QCOMPARE(wallet->sign_bump_calls, 1);
    QCOMPARE(wallet->commit_bump_calls, 1);
    QVERIFY(wallet->locked);
}

void WalletQmlModelTests::bumpTransactionWithWrongPassphraseDoesNotSign()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->unlock_fn = [wallet](const SecureString& passphrase) {
        ++wallet->unlock_calls;
        wallet->unlock_passphrases.emplace_back(passphrase.begin(), passphrase.end());
        return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("")}};
    };
    auto* bump_model = model->bumpModel();

    bump_model->prepareFeeBump(QString::fromStdString(Txid::FromUint256(uint256::ONE).GetHex()), 1);
    QTRY_COMPARE(bump_model->state(), BumpTransactionModel::NeedsConfirmation);

    QVERIFY(bump_model->confirmFeeBumpWithPassphrase(QStringLiteral("wrong")));
    QTRY_VERIFY(bump_model->needsUnlock());
    QCOMPARE(bump_model->state(), BumpTransactionModel::NeedsConfirmation);
    QCOMPARE(bump_model->errorText(), QString("The wallet password you entered was incorrect."));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 0);
    QCOMPARE(wallet->sign_bump_calls, 0);
    QCOMPARE(wallet->commit_bump_calls, 0);
    QVERIFY(wallet->locked);
}

void WalletQmlModelTests::signVerifyMessageRejectsNonP2PKHAddress()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(!sign_verify->isLegacyP2PKHAddress(QString::fromLatin1(NON_P2PKH_ADDRESS)));
    QVERIFY(!sign_verify->signMessage(QString::fromLatin1(NON_P2PKH_ADDRESS), "message"));
    QCOMPARE(sign_verify->signingError(), QString("Enter a legacy P2PKH bitcoin address."));
    QCOMPARE(wallet->sign_message_calls, 0);
}

void WalletQmlModelTests::signVerifyMessageSignsWithLegacyP2PKHAddress()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->encrypted = false;
    wallet->locked = false;
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->isLegacyP2PKHAddress(VALID_MAINNET_ADDRESS));
    QVERIFY(sign_verify->signMessage(VALID_MAINNET_ADDRESS, "hello"));
    QTRY_COMPARE(sign_verify->signature(), QString("fake-signature"));
    QCOMPARE(wallet->sign_message_calls, 1);
    QCOMPARE(wallet->last_signed_message, std::string("hello"));
    QVERIFY(sign_verify->signingError().isEmpty());
    QVERIFY(!sign_verify->signingNeedsUnlock());
}

void WalletQmlModelTests::signVerifyMessageWithPassphraseUnlocksSignsAndRelocks()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->signMessage(VALID_MAINNET_ADDRESS, "hello"));
    QTRY_VERIFY(sign_verify->signingNeedsUnlock());
    QCOMPARE(wallet->unlock_calls, 0);

    QVERIFY(sign_verify->signMessageWithPassphrase(VALID_MAINNET_ADDRESS, "hello", "secret"));
    QTRY_COMPARE(sign_verify->signature(), QString("fake-signature"));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 1);
    QVERIFY(wallet->locked);
}

void WalletQmlModelTests::signVerifyMessageSurfacesSigningFailure()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->encrypted = false;
    wallet->locked = false;
    wallet->sign_message_fn = [](const std::string&, const PKHash&, std::string&) {
        return SigningResult::PRIVATE_KEY_NOT_AVAILABLE;
    };
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->signMessage(VALID_MAINNET_ADDRESS, "hello"));
    QTRY_COMPARE(sign_verify->signingError(), QString("Private key not available"));
    QVERIFY(sign_verify->signature().isEmpty());
}

void WalletQmlModelTests::signVerifyMessageVerifiesValidSignature()
{
    CKey key;
    key.MakeNewKey(true);
    const QString address{QString::fromStdString(EncodeDestination(PKHash(key.GetPubKey())))};
    const QString message{"hello"};
    std::string signature;
    QVERIFY(MessageSign(key, message.toStdString(), signature));

    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->isLegacyP2PKHAddress(address));
    QVERIFY(sign_verify->verifyMessage(address, message, QString::fromStdString(signature)));
    QVERIFY(!sign_verify->verifyMessage(address, message + "!", QString::fromStdString(signature)));
    QVERIFY(!sign_verify->verifyMessage(QString::fromLatin1(NON_P2PKH_ADDRESS), message, QString::fromStdString(signature)));
}

void WalletQmlModelTests::signVerifyMessageSignsEmptyMessage()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->encrypted = false;
    wallet->locked = false;
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->signMessage(VALID_MAINNET_ADDRESS, QString()));
    QTRY_COMPARE(sign_verify->signature(), QString("fake-signature"));
    QCOMPARE(wallet->sign_message_calls, 1);
    QCOMPARE(wallet->last_signed_message, std::string{});
    QVERIFY(sign_verify->signingError().isEmpty());
}

void WalletQmlModelTests::signVerifyMessageWrongPassphraseSurfacesErrorAndDoesNotRelock()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->unlock_fn = [wallet](const SecureString& passphrase) {
        ++wallet->unlock_calls;
        wallet->unlock_passphrases.emplace_back(passphrase.begin(), passphrase.end());
        return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("")}};
    };
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->signMessageWithPassphrase(VALID_MAINNET_ADDRESS, "hello", "wrong"));
    QTRY_COMPARE(sign_verify->signingError(), QString("The wallet password you entered was incorrect."));
    QCOMPARE(wallet->unlock_calls, 1);
    QCOMPARE(wallet->lock_calls, 0);
    QCOMPARE(wallet->sign_message_calls, 0);
    QVERIFY(sign_verify->signature().isEmpty());
}

void WalletQmlModelTests::signVerifyMessageWithoutWalletSurfacesError()
{
    SignVerifyMessageModel sign_verify{nullptr};

    QVERIFY(!sign_verify.signMessage(VALID_MAINNET_ADDRESS, "hello"));
    QCOMPARE(sign_verify.signingError(), QString("No wallet is selected."));
    QVERIFY(sign_verify.signature().isEmpty());
}

void WalletQmlModelTests::signVerifyMessageClearResetsState()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    wallet->encrypted = false;
    wallet->locked = false;
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(sign_verify->signMessage(VALID_MAINNET_ADDRESS, "hello"));
    QTRY_VERIFY(!sign_verify->signature().isEmpty());

    QVERIFY(!sign_verify->signMessage(QString::fromLatin1(NON_P2PKH_ADDRESS), "hello"));
    QVERIFY(!sign_verify->signingError().isEmpty());
    QVERIFY(sign_verify->signature().isEmpty());

    sign_verify->clear();
    QVERIFY(sign_verify->signature().isEmpty());
    QVERIFY(sign_verify->signingError().isEmpty());
    QVERIFY(!sign_verify->signingNeedsUnlock());
}

void WalletQmlModelTests::signVerifyMessageVerifyRejectsEmptySignature()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* sign_verify = model->signVerifyMessageModel();

    QVERIFY(!sign_verify->verifyMessage(VALID_MAINNET_ADDRESS, "hello", QString()));
    QVERIFY(!sign_verify->verifyMessage(VALID_MAINNET_ADDRESS, "hello", QStringLiteral("   ")));
}

void WalletQmlModelTests::sendTransactionWithPrivateKeysDisabledDoesNotCommit()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.private_keys_disabled = true;
    });
    QVERIFY(model);
    SetPasswordRecipient(*model, 1'000);

    QVERIFY(PrepareTransactionAndWait(*model));
    QVERIFY(wallet->locked);

    QVERIFY(!SendTransactionAndWait(*model));
    QCOMPARE(model->payment()->transactionError(), QString("This wallet cannot sign transactions."));
    QCOMPARE(wallet->commit_calls, 0);
    QVERIFY(wallet->fill_psbt_sign_args.empty());
}

void WalletQmlModelTests::persistedReceiveReservationsKeepExactWalletIdentity_data()
{
    QTest::addColumn<QString>("parent_name");
    QTest::addColumn<QString>("child_name");
    QTest::newRow("slash-address") << QStringLiteral("Ledger") << QStringLiteral("Ledger/address");
    QTest::newRow("unnamed-wallet") << QString{} << QStringLiteral("address");
    QTest::newRow("unicode-wallet") << QString::fromUtf8("Caf\xc3\xa9") << QString::fromUtf8("Caf\xc3\xa9/address");
}

void WalletQmlModelTests::persistedReceiveReservationsKeepExactWalletIdentity()
{
    QFETCH(QString, parent_name);
    QFETCH(QString, child_name);

    const auto key_for = [](const QString& name) -> QString {
        return QStringLiteral("receiveAddressReservations/w_") + QString::fromLatin1(name.toUtf8().toHex());
    };
    const QString parent_key = key_for(parent_name);
    const QString child_key = key_for(child_name);
    QVERIFY(parent_key != child_key);

    QSettings settings;
    settings.remove(parent_key);
    settings.remove(child_key);
    const auto cleanup = qScopeGuard([&] {
        QSettings s;
        s.remove(parent_key);
        s.remove(child_key);
    });

    auto [parent_wallet, parent_model] = MakePasswordWalletModel(nullptr, [&](FakePasswordWallet& w) {
        w.wallet_name = parent_name.toStdString();
    });
    QVERIFY(parent_model);
    auto [child_wallet, child_model] = MakePasswordWalletModel(nullptr, [&](FakePasswordWallet& w) {
        w.wallet_name = child_name.toStdString();
    });
    QVERIFY(child_model);

    QVERIFY(EnsureReceivingAddressAndWait(*parent_model));
    QVERIFY(EnsureReceivingAddressAndWait(*child_model));
    const QString child_addr = child_model->receivingAddress()->address();
    QVERIFY(!child_addr.isEmpty());
    QTRY_VERIFY((settings.sync(), settings.contains(parent_key) && settings.contains(child_key)));

    // Saving a payment request in parent_model clears parent_model's reservation
    // without touching child_model's persisted reservation.
    QVERIFY(CommitReceivingPaymentRequestAndWait(*parent_model));
    QTRY_VERIFY((settings.sync(), !settings.contains(parent_key)));
    QCOMPARE((settings.sync(), settings.value(child_key).toString()), child_addr);
}

void WalletQmlModelTests::receiveStartsFromConfiguredAddressType_data()
{
    QTest::addColumn<QString>("configured");
    QTest::addColumn<QString>("expected");
    QTest::newRow("legacy") << QStringLiteral("legacy") << QStringLiteral("legacy");
    QTest::newRow("bech32") << QStringLiteral("bech32") << QStringLiteral("bech32");
    QTest::newRow("p2sh-segwit") << QStringLiteral("p2sh-segwit") << QStringLiteral("p2sh-segwit");
    QTest::newRow("unset") << QString{} << QStringLiteral("bech32m");
}

void WalletQmlModelTests::receiveStartsFromConfiguredAddressType()
{
    QFETCH(QString, configured);
    QFETCH(QString, expected);

    ReceiveAddressSettings fixture;
    if (!configured.isEmpty()) {
        QmlCoreSettings::SetRwSetting(fixture.args, QStringLiteral("addresstype"), common::SettingsValue{configured.toStdString()});
    }
    auto [wallet, model] = MakePasswordWalletModel(&fixture.node, {}, &fixture.args);
    QVERIFY(model);
    QCOMPARE(model->defaultReceiveAddressType(), expected);
    QVERIFY(EnsureReceivingAddressAndWait(*model));
    QVERIFY(DrainWalletPreferences(model));
    QVERIFY(fixture.preferences().isNull());
    QVERIFY(!QFile::exists(fixture.path()));
}

void WalletQmlModelTests::importPsbtFromFile_rejectsStructurallyInvalidOutputAmounts()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(MAX_MONEY + 1, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{tx, /*version=*/0};
    psbt.inputs[0].witness_utxo = CTxOut{MAX_MONEY, CScript{} << OP_0 << std::vector<unsigned char>(20, 1)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("invalid_amount.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(psbt, path), QString{});

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::PsbtUnsupported);
    QVERIFY(!model->payment()->importedPsbtError().isEmpty());
}

void WalletQmlModelTests::importPsbtFromFile_finalizedLegacyWithoutParent()
{
    MockNode node;
    auto [wallet, model] = MakePasswordWalletModel(&node);
    QVERIFY(model);
    auto psbt = MakeReviewPsbt();
    CompleteReviewPsbt(psbt);
    const auto parent = psbt.inputs[0].non_witness_utxo;
    CMutableTransaction expected;
    QVERIFY(FinalizeAndExtractPSBT(psbt, expected));
    psbt.inputs[0].non_witness_utxo.reset();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = WritePsbt(psbt, dir, QStringLiteral("finalized.psbt"));
    QVERIFY(!path.isEmpty());
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());

    wallet->known_transactions.emplace(parent->GetHash(), parent);
    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(model->payment()->currentTransactionCanBroadcast());
    const QString saved_path = dir.filePath(QStringLiteral("saved.psbt"));
    QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});
    auto saved = MakeReviewPsbt();
    QCOMPARE(psbt::LoadPsbtFromFile(saved_path, saved), QString{});
    QCOMPARE(psbt::SerializePsbtRaw(saved), psbt::SerializePsbtRaw(psbt));

    [[maybe_unused]] auto verify_node = node.VerifyOnExit();
    node.broadcast_transaction_fn = [txid = expected.GetHash()](CTransactionRef tx, CAmount, CFeeRate, std::string&) {
        return tx->GetHash() == txid ? node::TransactionError::OK : node::TransactionError::MEMPOOL_REJECTED;
    };
    node.ExpectExactly(node.calls.broadcastTransaction, 1);
    QVERIFY(BroadcastCurrentTransactionAndWait(*model));
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
}

void WalletQmlModelTests::importPsbtFromFile_blocksUnauthenticatedLegacyWitnessUtxoFee()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);

    // Legacy P2PKH witness_utxo without non_witness_utxo cannot authenticate fee (#1063).
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{tx, /*version=*/0};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString()))};
    psbt.inputs[0].final_script_sig = CScript{} << std::vector<unsigned char>{};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("legacy_unauth.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(psbt, path), QString{});

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(!model->payment()->currentTransactionCanBroadcast());
    QVERIFY(!model->payment()->currentTransactionCanSend());
    QVERIFY(model->payment()->currentTransactionReviewMessage().contains(QStringLiteral("fee is missing or invalid")));
}

void WalletQmlModelTests::importPsbtFromFile_acceptsAllWalletOwnedOutputs()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.txin_is_mine_fn = [](const CTxIn&) { return true; };
        w.txout_is_mine_fn = [](const CTxOut&) { return true; };
        w.fill_psbt_fn = [](const common::PSBTFillOptions&, size_t* n_signed, PartiallySignedTransaction&, bool& complete) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        };
    });
    QVERIFY(model);

    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{tx, /*version=*/0};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 1)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("self_send.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(psbt, path), QString{});

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCanSign);
    QVERIFY(model->payment()->currentTransactionCanSend());
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().size(), 1);
    QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
    QCOMPARE(model->sendRecipientList()->rowCount(), 1);
    QCOMPARE(model->sendRecipientList()->currentRecipient()->cAmount(), CAmount{0});
}

void WalletQmlModelTests::importPsbtFromFile_reviewsMoreThanTwentyFiveRecipients()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.fill_psbt_fn = [](const common::PSBTFillOptions&, size_t* n_signed, PartiallySignedTransaction&, bool& complete) {
            if (n_signed) *n_signed = 0;
            complete = false;
            return std::nullopt;
        };
    });
    QVERIFY(model);

    constexpr size_t recipient_count{30};
    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    for (size_t i{0}; i < recipient_count; ++i) {
        CKey key;
        key.MakeNewKey(/*fCompressed=*/true);
        const WitnessV0KeyHash dest{key.GetPubKey().GetID()};
        mtx.vout.emplace_back(1'000 + static_cast<CAmount>(i), GetScriptForDestination(dest));
    }
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{100'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 1)};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("thirty-recipients.psbt"))};
    QVERIFY(!path.isEmpty());

    QCOMPARE(ImportPsbtFromFileAndWait(*model, path), WalletPayment::PsbtImportResult::WalletCannotSign);
    QVERIFY(model->payment()->currentTransaction() != nullptr);
    QCOMPARE(model->payment()->currentTransaction()->reviewedRecipients().size(), static_cast<qsizetype>(recipient_count));
    QCOMPARE(model->sendRecipientList()->count(), 1);
    QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
}

void WalletQmlModelTests::importPsbtFromFile_reviewsNonStandardAndPositiveOpReturnOutputs()
{
    auto [wallet, model] = MakePasswordWalletModel(nullptr, [](FakePasswordWallet& w) {
        w.fill_psbt_fn = [](const common::PSBTFillOptions&, size_t* n_signed, PartiallySignedTransaction&, bool& complete) {
            if (n_signed) *n_signed = 0;
            complete = false;
            return std::nullopt;
        };
    });
    QVERIFY(model);

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    const auto check_round_trip = [&](const PartiallySignedTransaction& psbt, const QString& name) {
        const QByteArray original{psbt::SerializePsbtRaw(psbt)};
        const QString source_path{WritePsbt(psbt, temp_dir, name)};
        QVERIFY(!source_path.isEmpty());
        QCOMPARE(ImportPsbtFromFileAndWait(*model, source_path), WalletPayment::PsbtImportResult::WalletCannotSign);
        QVERIFY(model->payment()->currentTransaction() != nullptr);
        const QString saved_path{temp_dir.filePath(QStringLiteral("saved-") + name)};
        QCOMPARE(SaveCurrentTransactionAsPsbtAndWait(*model, saved_path), QString{});
        QFile saved_file{saved_path};
        QVERIFY(saved_file.open(QIODevice::ReadOnly));
        QCOMPARE(saved_file.readAll(), original);
        QVERIFY(model->sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    };

    // Two distinct 1-of-2 bare multisig outputs sharing the first key + positive-value OP_RETURN
    // + duplicate standard address outputs. Full script hex must stay distinct and untruncated.
    {
        CKey k1;
        CKey k2;
        CKey k3;
        k1.MakeNewKey(/*fCompressed=*/true);
        k2.MakeNewKey(/*fCompressed=*/true);
        k3.MakeNewKey(/*fCompressed=*/true);
        const CScript bare_multisig_a{GetScriptForMultisig(1, {k1.GetPubKey(), k2.GetPubKey()})};
        const CScript bare_multisig_b{GetScriptForMultisig(1, {k1.GetPubKey(), k3.GetPubKey()})};
        const CScript burn_op_return{CScript{} << OP_RETURN << std::vector<unsigned char>(30, 0xab)};
        const CScript std_script{GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString()))};
        const auto script_hex = [](const CScript& s) {
            return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(s.data()), static_cast<qsizetype>(s.size())).toHex());
        };

        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        mtx.vout.emplace_back(1'200, std_script);
        mtx.vout.emplace_back(2'400, std_script);
        mtx.vout.emplace_back(1'500, bare_multisig_a);
        mtx.vout.emplace_back(1'600, bare_multisig_b);
        mtx.vout.emplace_back(500, burn_op_return);
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{10'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 2)};

        check_round_trip(psbt, QStringLiteral("nonstandard.psbt"));
        const QVariantList rows = model->payment()->currentTransaction()->reviewedRecipients();
        QCOMPARE(rows.size(), 5);
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
        QCOMPARE(rows.at(1).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
        QCOMPARE(rows.at(2).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Bare multisig script"));
        QCOMPARE(rows.at(2).toMap().value(QStringLiteral("formattedAddress")).toString(), script_hex(bare_multisig_a));
        QCOMPARE(rows.at(3).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Bare multisig script"));
        QCOMPARE(rows.at(3).toMap().value(QStringLiteral("formattedAddress")).toString(), script_hex(bare_multisig_b));
        QVERIFY(rows.at(2).toMap().value(QStringLiteral("formattedAddress")).toString()
            != rows.at(3).toMap().value(QStringLiteral("formattedAddress")).toString());
        QCOMPARE(rows.at(4).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Unspendable (OP_RETURN)"));
        QCOMPARE(rows.at(4).toMap().value(QStringLiteral("formattedAddress")).toString(), script_hex(burn_op_return));
        QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{7'200});
    }

    // Pure 0-sat OP_RETURN transaction is reviewable instead of rejected.
    {
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
        mtx.vout.emplace_back(0, CScript{} << OP_RETURN << std::vector<unsigned char>{0x01, 0x02});
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{1'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 3)};

        check_round_trip(psbt, QStringLiteral("zero-opreturn.psbt"));
        const QVariantList rows = model->payment()->currentTransaction()->reviewedRecipients();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Unspendable (OP_RETURN)"));
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("scriptHex")).toString(), QStringLiteral("6a020102"));
        QVERIFY(model->payment()->currentTransaction()->dataOutputs().isEmpty());
        QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{0});
        QCOMPARE(model->payment()->currentTransaction()->feeAmount()->satoshi(), CAmount{1'000});
    }

    // Long scripts (>256 hex chars) sharing the same 300-hex prefix keep distinct full scriptHex.
    {
        std::vector<unsigned char> payload_a(160, 0xab);
        std::vector<unsigned char> payload_b(160, 0xab);
        payload_b.back() = 0xcd;
        const CScript long_a{CScript{} << OP_RETURN << payload_a};
        const CScript long_b{CScript{} << OP_RETURN << payload_b};
        const auto script_hex = [](const CScript& s) {
            return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(s.data()), static_cast<qsizetype>(s.size())).toHex());
        };
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 2});
        mtx.vout.emplace_back(500, long_a);
        mtx.vout.emplace_back(600, long_b);
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 4)};

        check_round_trip(psbt, QStringLiteral("long-scripts.psbt"));
        const QVariantList rows = model->payment()->currentTransaction()->reviewedRecipients();
        QCOMPARE(rows.size(), 2);
        const QString sum_a = rows.at(0).toMap().value(QStringLiteral("formattedAddress")).toString();
        const QString sum_b = rows.at(1).toMap().value(QStringLiteral("formattedAddress")).toString();
        QVERIFY(sum_a.endsWith(QStringLiteral("…")));
        QCOMPARE(sum_a, sum_b);
        const QString full_a = rows.at(0).toMap().value(QStringLiteral("scriptHex")).toString();
        const QString full_b = rows.at(1).toMap().value(QStringLiteral("scriptHex")).toString();
        QCOMPARE(full_a, script_hex(long_a));
        QCOMPARE(full_b, script_hex(long_b));
        QVERIFY(full_a != full_b);
    }

    // Mixed payment + 0-sat OP_RETURN keeps the data output inspectable in dataOutputs.
    {
        const CScript std_script{GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString()))};
        const CScript data_script{CScript{} << OP_RETURN << std::vector<unsigned char>{0xde, 0xad, 0xbe, 0xef}};
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 3});
        mtx.vout.emplace_back(1'500, std_script);
        mtx.vout.emplace_back(0, data_script);
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{} << OP_0 << std::vector<unsigned char>(20, 5)};

        check_round_trip(psbt, QStringLiteral("mixed-opreturn.psbt"));
        const QVariantList rows = model->payment()->currentTransaction()->reviewedRecipients();
        const QVariantList data_rows = model->payment()->currentTransaction()->dataOutputs();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("address")).toString(), VALID_MAINNET_ADDRESS);
        QCOMPARE(data_rows.size(), 1);
        QCOMPARE(data_rows.at(0).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Unspendable (OP_RETURN)"));
        QCOMPARE(data_rows.at(0).toMap().value(QStringLiteral("scriptHex")).toString(), QStringLiteral("6a04deadbeef"));
        QCOMPARE(model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
        QCOMPARE(model->payment()->currentTransaction()->feeAmount()->satoshi(), CAmount{500});
    }
}

void WalletQmlModelTests::importPsbtFromFile_showsIntentionalOwnAddressWhileHidingChange()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "active", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);

    const std::string tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    FlatSigningProvider ext_keys;
    FlatSigningProvider int_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + tpub + "/0/*)", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    auto int_parsed{Parse("wpkh(" + tpub + "/1/*)", int_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(int_parsed.size() == 1, parse_error.c_str());

    CTxDestination own_receive_dest;
    CTxDestination own_change_dest;
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor ext_desc{std::move(ext_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto ext_spkm = raw_wallet.AddWalletDescriptor(ext_desc, ext_keys, /*label=*/"", /*internal=*/false);
        QVERIFY(ext_spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(ext_spkm->get().GetID(), OutputType::BECH32, /*internal=*/false);
        const auto d_recv = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d_recv.has_value());
        own_receive_dest = *d_recv;
        raw_wallet.SetAddressBook(own_receive_dest, "Savings", wallet::AddressPurpose::RECEIVE);

        wallet::WalletDescriptor int_desc{std::move(int_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto int_spkm = raw_wallet.AddWalletDescriptor(int_desc, int_keys, /*label=*/"", /*internal=*/true);
        QVERIFY(int_spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(int_spkm->get().GetID(), OutputType::BECH32, /*internal=*/true);
        const auto d_chg = int_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d_chg.has_value());
        own_change_dest = *d_chg;
    }

    const WitnessV0KeyHash ext_dest{uint160{std::vector<unsigned char>(20, 1)}};
    const QString ext_addr{QString::fromStdString(EncodeDestination(ext_dest))};
    const QString own_receive_addr{QString::fromStdString(EncodeDestination(own_receive_dest))};
    const QString own_change_addr{QString::fromStdString(EncodeDestination(own_change_dest))};
    const CScript ext_script{GetScriptForDestination(ext_dest)};
    const CScript own_receive_script{GetScriptForDestination(own_receive_dest)};
    const CScript own_change_script{GetScriptForDestination(own_change_dest)};
    const COutPoint owned_in{Txid::FromUint256(uint256::ONE), 0};

    class ActiveDescMockWallet final : public ReviewMockWallet
    {
    public:
        explicit ActiveDescMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        bool getAddress(const CTxDestination& dest, std::string* label, wallet::AddressPurpose* purpose) override
        {
            LOCK(m_w->cs_wallet);
            const auto* entry = m_w->FindAddressBookEntry(dest);
            if (!entry) return false;
            if (label) *label = entry->GetLabel();
            if (purpose && entry->purpose) *purpose = *entry->purpose;
            return true;
        }
    private:
        wallet::CWallet* m_w;
    };

    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<ActiveDescMockWallet>(&raw_wallet);
    backend->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    backend->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    backend->get_balance_fn = [] { return 10'000; };
    backend->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10'000; };
    backend->get_required_fee_fn = [](unsigned int) { return 500; };
    backend->get_default_address_type_fn = [] { return OutputType::BECH32; };
    backend->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    backend->txin_is_mine_fn = [owned_in](const CTxIn& txin) { return txin.prevout == owned_in; };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    CMutableTransaction mtx;
    mtx.vin.emplace_back(owned_in);
    mtx.vout.emplace_back(2'000, ext_script);
    mtx.vout.emplace_back(3'000, own_receive_script);
    mtx.vout.emplace_back(4'500, own_change_script);
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{10'000, own_change_script};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("own-receive-and-change.psbt"))};
    QVERIFY(!path.isEmpty());

    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    const QVariantList rows = model.payment()->currentTransaction()->reviewedRecipients();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0).toMap().value(QStringLiteral("address")).toString(), ext_addr);
    QCOMPARE(rows.at(1).toMap().value(QStringLiteral("address")).toString(), own_receive_addr);
    QCOMPARE(rows.at(1).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Savings"));
    QVERIFY(model.payment()->currentTransaction()->walletOwnedOutputs().isEmpty());
    QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{5'000});

    const QVariantList flow_outputs = model.payment()->currentTransactionFlow().value(QStringLiteral("outputs")).toList();
    QCOMPARE(flow_outputs.size(), 3);
    QVERIFY(!flow_outputs.at(0).toMap().value(QStringLiteral("isChange")).toBool());
    QVERIFY(!flow_outputs.at(1).toMap().value(QStringLiteral("isChange")).toBool());
    QVERIFY(flow_outputs.at(2).toMap().value(QStringLiteral("isChange")).toBool());

    // Without a raw CWallet pointer, an unlabeled owned output is uncertain (not assumed change).
    auto [no_raw_wallet, no_raw_model] = MakePasswordWalletModel(nullptr, [&](FakePasswordWallet& w) {
        w.txin_is_mine_fn = [owned_in](const CTxIn& txin) { return txin.prevout == owned_in; };
        w.txout_is_mine_fn = [own_receive_script, own_change_script](const CTxOut& txout) {
            return txout.scriptPubKey == own_receive_script || txout.scriptPubKey == own_change_script;
        };
        w.get_address_fn = [own_receive_dest](const CTxDestination& dest, std::string* label, wallet::AddressPurpose* purpose) {
            if (dest == CTxDestination{own_receive_dest}) {
                if (label) *label = "Savings";
                if (purpose) *purpose = wallet::AddressPurpose::RECEIVE;
                return true;
            }
            return false;
        };
        w.fill_psbt_fn = [](const common::PSBTFillOptions&, size_t* n_signed, PartiallySignedTransaction&, bool& complete) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        };
    });
    QCOMPARE(ImportPsbtFromFileAndWait(*no_raw_model, path), WalletPayment::PsbtImportResult::WalletCanSign);
    QCOMPARE(no_raw_model->payment()->currentTransaction()->reviewedRecipients().size(), 2);
    const QVariantList uncertain = no_raw_model->payment()->currentTransaction()->walletOwnedOutputs();
    QCOMPARE(uncertain.size(), 1);
    QCOMPARE(uncertain.at(0).toMap().value(QStringLiteral("address")).toString(), own_change_addr);
    QCOMPARE(no_raw_model->payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{5'000});
    QVERIFY(!no_raw_model->payment()->currentTransactionFlow().value(QStringLiteral("outputs")).toList().at(2).toMap().value(QStringLiteral("isChange")).toBool());
}

void WalletQmlModelTests::importPsbtFromFile_separatesUncertainInactiveWalletOutputs()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "inactive", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);

    const std::string tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    FlatSigningProvider ext_keys;
    FlatSigningProvider int_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + tpub + "/0/*)", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    auto int_parsed{Parse("wpkh(" + tpub + "/1/*)", int_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(int_parsed.size() == 1, parse_error.c_str());

    CTxDestination inactive_ext_unlabeled_dest;
    CTxDestination inactive_ext_labeled_dest;
    CTxDestination inactive_int_change_dest;
    {
        LOCK(raw_wallet.cs_wallet);
        // Intentionally do NOT call AddActiveScriptPubKeyMan so IsInternalScriptPubKeyMan returns nullopt.
        wallet::WalletDescriptor ext_desc{std::move(ext_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto ext_spkm = raw_wallet.AddWalletDescriptor(ext_desc, ext_keys, /*label=*/"", /*internal=*/false);
        QVERIFY(ext_spkm.has_value());
        const auto d0 = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        const auto d1 = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d0.has_value() && d1.has_value());
        inactive_ext_unlabeled_dest = *d0;
        inactive_ext_labeled_dest = *d1;
        raw_wallet.SetAddressBook(inactive_ext_labeled_dest, "Old Receive", wallet::AddressPurpose::RECEIVE);

        wallet::WalletDescriptor int_desc{std::move(int_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto int_spkm = raw_wallet.AddWalletDescriptor(int_desc, int_keys, /*label=*/"", /*internal=*/true);
        QVERIFY(int_spkm.has_value());
        const auto c0 = int_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(c0.has_value());
        inactive_int_change_dest = *c0;
    }

    const WitnessV0KeyHash ext_dest{uint160{std::vector<unsigned char>(20, 0xaa)}};
    const QString ext_addr{QString::fromStdString(EncodeDestination(ext_dest))};
    const QString labeled_addr{QString::fromStdString(EncodeDestination(inactive_ext_labeled_dest))};
    const QString inactive_ext_addr{QString::fromStdString(EncodeDestination(inactive_ext_unlabeled_dest))};
    const QString inactive_int_addr{QString::fromStdString(EncodeDestination(inactive_int_change_dest))};
    const CScript ext_script{GetScriptForDestination(ext_dest)};
    const CScript inactive_ext_unlabeled_script{GetScriptForDestination(inactive_ext_unlabeled_dest)};
    const CScript inactive_ext_labeled_script{GetScriptForDestination(inactive_ext_labeled_dest)};
    const CScript inactive_int_change_script{GetScriptForDestination(inactive_int_change_dest)};
    const COutPoint owned_in{Txid::FromUint256(uint256::ONE), 0};

    class InactiveDescMockWallet final : public ReviewMockWallet
    {
    public:
        explicit InactiveDescMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        bool getAddress(const CTxDestination& dest, std::string* name, wallet::AddressPurpose* purpose) override
        {
            LOCK(m_w->cs_wallet);
            const auto* entry = m_w->FindAddressBookEntry(dest);
            if (!entry) return false;
            if (name) *name = entry->GetLabel();
            if (purpose && entry->purpose) *purpose = *entry->purpose;
            return true;
        }
    private:
        wallet::CWallet* m_w;
    };

    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<InactiveDescMockWallet>(&raw_wallet);
    backend->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    backend->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    backend->get_balance_fn = [] { return 50 * COIN; };
    backend->get_available_balance_fn = [](const wallet::CCoinControl&) { return 50 * COIN; };
    backend->get_required_fee_fn = [](unsigned int) { return 1'000; };
    backend->get_default_address_type_fn = [] { return OutputType::BECH32; };
    backend->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    backend->txin_is_mine_fn = [owned_in](const CTxIn& txin) { return txin.prevout == owned_in; };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    CMutableTransaction mtx;
    mtx.vin.emplace_back(owned_in);
    mtx.vout.emplace_back(25'000'000, ext_script);
    mtx.vout.emplace_back(1'000'000, inactive_ext_labeled_script);
    mtx.vout.emplace_back(5'000'000, inactive_ext_unlabeled_script);
    mtx.vout.emplace_back(4'968'999'000, inactive_int_change_script);
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{50 * COIN, inactive_int_change_script};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("inactive-desc.psbt"))};
    QVERIFY(!path.isEmpty());

    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransaction() != nullptr);

    const QVariantList rows = model.payment()->currentTransaction()->reviewedRecipients();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0).toMap().value(QStringLiteral("address")).toString(), ext_addr);
    QCOMPARE(rows.at(1).toMap().value(QStringLiteral("address")).toString(), labeled_addr);
    QCOMPARE(rows.at(1).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Old Receive"));
    QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{26'000'000});

    const QVariantList owned_rows = model.payment()->currentTransaction()->walletOwnedOutputs();
    QCOMPARE(owned_rows.size(), 2);
    QCOMPARE(owned_rows.at(0).toMap().value(QStringLiteral("address")).toString(), inactive_ext_addr);
    QCOMPARE(owned_rows.at(1).toMap().value(QStringLiteral("address")).toString(), inactive_int_addr);

    const QVariantList flow_outputs = model.payment()->currentTransactionFlow().value(QStringLiteral("outputs")).toList();
    QCOMPARE(flow_outputs.size(), 4);
    QVERIFY(!flow_outputs.at(0).toMap().value(QStringLiteral("isChange")).toBool());
    QVERIFY(!flow_outputs.at(1).toMap().value(QStringLiteral("isChange")).toBool());
    QCOMPARE(flow_outputs.at(2).toMap().value(QStringLiteral("ownership")).toString(), QStringLiteral("wallet"));
    QVERIFY(!flow_outputs.at(2).toMap().value(QStringLiteral("isChange")).toBool());
    QCOMPARE(flow_outputs.at(3).toMap().value(QStringLiteral("ownership")).toString(), QStringLiteral("wallet"));
    QVERIFY(!flow_outputs.at(3).toMap().value(QStringLiteral("isChange")).toBool());
}

void WalletQmlModelTests::importPsbtFromFile_editEligibility_data()
{
    QTest::addColumn<QString>("case_name");
    QTest::addColumn<bool>("expected_can_edit");

    // Eligible cases.
    QTest::newRow("unsigned_single_no_change") << QStringLiteral("unsigned_single_no_change") << true;
    QTest::newRow("unsigned_single_with_change") << QStringLiteral("unsigned_single_with_change") << true;
    QTest::newRow("unsigned_multiple_recipients") << QStringLiteral("unsigned_multiple_recipients") << true;
    QTest::newRow("unsigned_own_receive_with_change") << QStringLiteral("unsigned_own_receive_with_change") << true;

    // Ineligible cases.
    QTest::newRow("multi_recipient_no_change") << QStringLiteral("multi_recipient_no_change") << false;
    QTest::newRow("partially_signed") << QStringLiteral("partially_signed") << false;
    QTest::newRow("finalized_complete") << QStringLiteral("finalized_complete") << false;
    QTest::newRow("multisig_input") << QStringLiteral("multisig_input") << false;
    QTest::newRow("external_input") << QStringLiteral("external_input") << false;
    QTest::newRow("missing_input_coin") << QStringLiteral("missing_input_coin") << false;
    QTest::newRow("spent_input_coin") << QStringLiteral("spent_input_coin") << false;
    QTest::newRow("locked_input_coin") << QStringLiteral("locked_input_coin") << false;
    QTest::newRow("ambiguous_two_change_outputs") << QStringLiteral("ambiguous_two_change_outputs") << false;
    QTest::newRow("ambiguous_inactive_internal_change") << QStringLiteral("ambiguous_inactive_internal_change") << false;
    QTest::newRow("ambiguous_inactive_external_output") << QStringLiteral("ambiguous_inactive_external_output") << false;
    QTest::newRow("ambiguous_no_raw_wallet_owned_output") << QStringLiteral("ambiguous_no_raw_wallet_owned_output") << false;
    QTest::newRow("all_change_consolidation") << QStringLiteral("all_change_consolidation") << false;
    QTest::newRow("op_return_output") << QStringLiteral("op_return_output") << false;
    QTest::newRow("too_many_recipients") << QStringLiteral("too_many_recipients") << false;
    QTest::newRow("duplicate_recipient_addresses") << QStringLiteral("duplicate_recipient_addresses") << false;
    QTest::newRow("non_v2_version") << QStringLiteral("non_v2_version") << false;
    QTest::newRow("block_height_locktime") << QStringLiteral("block_height_locktime") << false;
    QTest::newRow("timestamp_locktime") << QStringLiteral("timestamp_locktime") << false;
    QTest::newRow("relative_locktime_sequence") << QStringLiteral("relative_locktime_sequence") << false;
    QTest::newRow("non_rbf_sequence_nonfinal") << QStringLiteral("non_rbf_sequence_nonfinal") << false;
    QTest::newRow("non_rbf_sequence_final") << QStringLiteral("non_rbf_sequence_final") << false;
    QTest::newRow("explicit_sighash_type") << QStringLiteral("explicit_sighash_type") << false;
    QTest::newRow("tx_modifiable_restricted") << QStringLiteral("tx_modifiable_restricted") << false;
    QTest::newRow("global_xpub_metadata") << QStringLiteral("global_xpub_metadata") << false;
    QTest::newRow("unknown_global_metadata") << QStringLiteral("unknown_global_metadata") << false;
    QTest::newRow("proprietary_output_metadata") << QStringLiteral("proprietary_output_metadata") << false;
    QTest::newRow("missing_estimated_vsize") << QStringLiteral("missing_estimated_vsize") << false;
    QTest::newRow("sub_minimum_fee_rate") << QStringLiteral("sub_minimum_fee_rate") << false;
}

void WalletQmlModelTests::importPsbtFromFile_editEligibility()
{
    QFETCH(QString, case_name);
    QFETCH(bool, expected_can_edit);

    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "elig", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);

    const std::string tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    FlatSigningProvider ext_keys;
    FlatSigningProvider int_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + tpub + "/0/*)", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    auto int_parsed{Parse("wpkh(" + tpub + "/1/*)", int_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(int_parsed.size() == 1, parse_error.c_str());

    const bool inactive_case = (case_name == QStringLiteral("ambiguous_inactive_internal_change")
                                || case_name == QStringLiteral("ambiguous_inactive_external_output"));
    const bool no_raw_wallet_case = (case_name == QStringLiteral("ambiguous_no_raw_wallet_owned_output"));

    CTxDestination input_dest;
    CPubKey input_pubkey;
    CTxDestination own_receive_dest;
    CTxDestination own_change_dest_1;
    CTxDestination own_change_dest_2;
    CTxDestination inactive_ext_dest;
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.SetLastBlockProcessed(/*block_height=*/5, uint256{});
        wallet::WalletDescriptor ext_desc{std::move(ext_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto ext_spkm = raw_wallet.AddWalletDescriptor(ext_desc, ext_keys, /*label=*/"", /*internal=*/false);
        QVERIFY(ext_spkm.has_value());
        if (!inactive_case) {
            raw_wallet.AddActiveScriptPubKeyMan(ext_spkm->get().GetID(), OutputType::BECH32, /*internal=*/false);
        }
        const auto d_in = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        const auto d_recv = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        const auto d_inact_ext = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d_in && d_recv && d_inact_ext);
        input_dest = *d_in;
        own_receive_dest = *d_recv;
        inactive_ext_dest = *d_inact_ext;
        const auto input_sp = ext_spkm->get().GetSolvingProvider(GetScriptForDestination(input_dest));
        QVERIFY(input_sp && input_sp->GetPubKey(ToKeyID(std::get<WitnessV0KeyHash>(input_dest)), input_pubkey));
        raw_wallet.SetAddressBook(own_receive_dest, "Savings", wallet::AddressPurpose::RECEIVE);

        wallet::WalletDescriptor int_desc{std::move(int_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto int_spkm = raw_wallet.AddWalletDescriptor(int_desc, int_keys, /*label=*/"", /*internal=*/true);
        QVERIFY(int_spkm.has_value());
        if (!inactive_case) {
            raw_wallet.AddActiveScriptPubKeyMan(int_spkm->get().GetID(), OutputType::BECH32, /*internal=*/true);
        }
        const auto c1 = int_spkm->get().GetNewDestination(OutputType::BECH32);
        const auto c2 = int_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(c1 && c2);
        own_change_dest_1 = *c1;
        own_change_dest_2 = *c2;
    }

    const CScript input_script{GetScriptForDestination(input_dest)};
    const CScript own_receive_script{GetScriptForDestination(own_receive_dest)};
    const CScript own_change_script_1{GetScriptForDestination(own_change_dest_1)};
    const CScript own_change_script_2{GetScriptForDestination(own_change_dest_2)};
    const CScript inactive_ext_script{GetScriptForDestination(inactive_ext_dest)};

    const WitnessV0KeyHash ext_dest_1{uint160{std::vector<unsigned char>(20, 0x11)}};
    const WitnessV0KeyHash ext_dest_2{uint160{std::vector<unsigned char>(20, 0x12)}};
    const CScript ext_script_1{GetScriptForDestination(ext_dest_1)};
    const CScript ext_script_2{GetScriptForDestination(ext_dest_2)};

    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 42});
    parent_tx.vout.emplace_back(50'000, input_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint owned_in{parent_ref->GetHash(), 0};

    const bool is_external = (case_name == QStringLiteral("external_input"));
    const bool is_missing = (case_name == QStringLiteral("missing_input_coin"));
    const bool is_spent = (case_name == QStringLiteral("spent_input_coin"));
    const bool is_locked = (case_name == QStringLiteral("locked_input_coin"));
    const bool is_complete = (case_name == QStringLiteral("finalized_complete"));

    if (!is_missing) {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.AddToWallet(parent_ref, wallet::TxStateInMempool{});
        if (is_spent) {
            CMutableTransaction spend_tx;
            spend_tx.vin.emplace_back(owned_in);
            spend_tx.vout.emplace_back(49'000, ext_script_1);
            raw_wallet.AddToWallet(MakeTransactionRef(spend_tx), wallet::TxStateInMempool{});
        }
        if (is_locked) {
            raw_wallet.LockCoin(owned_in, /*persist=*/false);
        }
    }

    class EligMockWallet final : public ReviewMockWallet
    {
    public:
        explicit EligMockWallet(wallet::CWallet* w, bool expose_raw) : ReviewMockWallet{expose_raw ? w : nullptr}, m_w{w} {}
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        bool getAddress(const CTxDestination& dest, std::string* label, wallet::AddressPurpose* purpose) override
        {
            LOCK(m_w->cs_wallet);
            const auto* entry = m_w->FindAddressBookEntry(dest);
            if (!entry) return false;
            if (label) *label = entry->GetLabel();
            if (purpose && entry->purpose) *purpose = *entry->purpose;
            return true;
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
    private:
        wallet::CWallet* m_w;
    };

    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<EligMockWallet>(&raw_wallet, !no_raw_wallet_case);
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->txin_is_mine_fn = [owned_in, is_external](const CTxIn& txin) { return !is_external && txin.prevout == owned_in; };
    wallet->get_coins_fn = [owned_in, input_script, is_missing, is_spent](const std::vector<COutPoint>& outpoints) {
        std::vector<interfaces::WalletTxOut> res;
        for (const auto& op : outpoints) {
            interfaces::WalletTxOut out{};
            if (!is_missing && op == owned_in) {
                out.txout = CTxOut{50'000, input_script};
                out.depth_in_main_chain = 6;
                out.is_spent = is_spent;
            }
            res.push_back(out);
        }
        return res;
    };
    wallet->is_locked_coin_fn = [owned_in, is_locked](const COutPoint& op) { return is_locked && op == owned_in; };
    wallet->fill_psbt_fn = [is_complete](const common::PSBTFillOptions&, size_t* n_signed, PartiallySignedTransaction&, bool& complete) {
        if (n_signed) *n_signed = is_complete ? 0 : 1;
        complete = is_complete;
        return std::nullopt;
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    CMutableTransaction mtx;
    mtx.version = (case_name == QStringLiteral("non_v2_version")) ? 1 : 2;
    if (case_name == QStringLiteral("block_height_locktime")) mtx.nLockTime = 10;
    if (case_name == QStringLiteral("timestamp_locktime")) mtx.nLockTime = LOCKTIME_THRESHOLD + 1;

    uint32_t sequence = MAX_BIP125_RBF_SEQUENCE;
    if (case_name == QStringLiteral("relative_locktime_sequence")) sequence = 10;
    if (case_name == QStringLiteral("non_rbf_sequence_nonfinal")) sequence = CTxIn::MAX_SEQUENCE_NONFINAL;
    if (case_name == QStringLiteral("non_rbf_sequence_final")) sequence = CTxIn::SEQUENCE_FINAL;
    mtx.vin.emplace_back(owned_in, CScript{}, sequence);

    if (case_name == QStringLiteral("unsigned_single_with_change")) {
        mtx.vout.emplace_back(20'000, ext_script_1);
        mtx.vout.emplace_back(29'000, own_change_script_1);
    } else if (case_name == QStringLiteral("unsigned_multiple_recipients")) {
        mtx.vout.emplace_back(15'000, ext_script_1);
        mtx.vout.emplace_back(20'000, ext_script_2);
        mtx.vout.emplace_back(14'000, own_change_script_1);
    } else if (case_name == QStringLiteral("unsigned_own_receive_with_change")) {
        mtx.vout.emplace_back(25'000, own_receive_script);
        mtx.vout.emplace_back(24'000, own_change_script_1);
    } else if (case_name == QStringLiteral("multi_recipient_no_change")) {
        mtx.vout.emplace_back(20'000, ext_script_1);
        mtx.vout.emplace_back(29'000, ext_script_2);
    } else if (case_name == QStringLiteral("ambiguous_two_change_outputs")) {
        mtx.vout.emplace_back(15'000, ext_script_1);
        mtx.vout.emplace_back(15'000, own_change_script_1);
        mtx.vout.emplace_back(19'000, own_change_script_2);
    } else if (case_name == QStringLiteral("ambiguous_inactive_internal_change")
               || case_name == QStringLiteral("ambiguous_no_raw_wallet_owned_output")) {
        mtx.vout.emplace_back(20'000, ext_script_1);
        mtx.vout.emplace_back(29'000, own_change_script_1);
    } else if (case_name == QStringLiteral("ambiguous_inactive_external_output")) {
        mtx.vout.emplace_back(20'000, ext_script_1);
        mtx.vout.emplace_back(29'000, inactive_ext_script);
    } else if (case_name == QStringLiteral("all_change_consolidation")) {
        mtx.vout.emplace_back(49'000, own_change_script_1);
    } else if (case_name == QStringLiteral("op_return_output")) {
        mtx.vout.emplace_back(20'000, ext_script_1);
        mtx.vout.emplace_back(0, CScript{} << OP_RETURN << std::vector<unsigned char>{'h', 'i'});
    } else if (case_name == QStringLiteral("too_many_recipients")) {
        for (int i = 0; i < 26; ++i) {
            CKey k;
            k.MakeNewKey(/*fCompressed=*/true);
            mtx.vout.emplace_back(1'000, GetScriptForDestination(WitnessV0KeyHash{k.GetPubKey().GetID()}));
        }
    } else if (case_name == QStringLiteral("duplicate_recipient_addresses")) {
        mtx.vout.emplace_back(15'000, ext_script_1);
        mtx.vout.emplace_back(20'000, ext_script_1);
    } else if (case_name == QStringLiteral("sub_minimum_fee_rate")) {
        mtx.vout.emplace_back(49'999, ext_script_1);
    } else {
        mtx.vout.emplace_back(49'000, ext_script_1);
    }

    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    if (case_name == QStringLiteral("missing_estimated_vsize")) {
        // P2WSH witness_utxo without witness_script authenticates the fee for Review/Export
        // but prevents AnalyzePSBT from producing a reliable signed estimated_vsize.
        psbt.inputs[0].witness_utxo = CTxOut{50'000, CScript{} << OP_0 << std::vector<unsigned char>(32, 0x42)};
    } else {
        psbt.inputs[0].witness_utxo = CTxOut{50'000, input_script};
        psbt.inputs[0].hd_keypaths[input_pubkey] = KeyOriginInfo{};
    }

    if (case_name == QStringLiteral("partially_signed")) {
        psbt.inputs[0].m_tap_key_sig = std::vector<unsigned char>(64, 0x01);
    } else if (case_name == QStringLiteral("finalized_complete")) {
        psbt.inputs[0].final_script_witness = CScriptWitness{std::vector<std::vector<unsigned char>>{{0x01}, {0x02}}};
    } else if (case_name == QStringLiteral("multisig_input")) {
        CKey k1;
        CKey k2;
        k1.MakeNewKey(/*fCompressed=*/true);
        k2.MakeNewKey(/*fCompressed=*/true);
        psbt.inputs[0].witness_script = GetScriptForMultisig(2, {k1.GetPubKey(), k2.GetPubKey()});
    } else if (case_name == QStringLiteral("explicit_sighash_type")) {
        psbt.inputs[0].sighash_type = SIGHASH_ALL;
    } else if (case_name == QStringLiteral("tx_modifiable_restricted")) {
        psbt.m_tx_modifiable = std::bitset<8>{0x01}; // inputs modifiable, outputs locked
    } else if (case_name == QStringLiteral("global_xpub_metadata")) {
        CExtKey ext_key;
        ext_key.SetSeed(std::vector<std::byte>(32, std::byte{0x07}));
        KeyOriginInfo origin{};
        psbt.m_xpubs[origin].insert(ext_key.Neuter());
    } else if (case_name == QStringLiteral("unknown_global_metadata")) {
        psbt.unknown[{0x50}] = {0x01};
    } else if (case_name == QStringLiteral("proprietary_output_metadata")) {
        PSBTProprietary prop;
        prop.identifier = {'t', 'e', 's', 't'};
        prop.subtype = 1;
        prop.key = {PSBT_OUT_PROPRIETARY, 0x04, 't', 'e', 's', 't', 0x01};
        prop.value = {0x02};
        psbt.outputs[0].m_proprietary.insert(std::move(prop));
    }

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("elig.psbt"))};
    QVERIFY(!path.isEmpty());

    wallet->list_coins_calls = 0;
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(model.payment()->currentTransactionCanEdit(), expected_can_edit);
    QCOMPARE(wallet->list_coins_calls, 0);
    if (case_name == QStringLiteral("unsigned_single_no_change")) {
        QVERIFY(model.payment()->editablePsbtDraft().has_value());
        QCOMPARE(model.payment()->editablePsbtDraft()->maximum_index, 0);
    }
}

void WalletQmlModelTests::editCurrentPsbtReplacesDraftAtomicallyAndAllowsOrdinarySend()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};

    const COutPoint draft_coin{Txid::FromUint256(uint256::ONE), 7};

    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "edit-atomic", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    const std::string tpub{"tpubD6NzVbkrYhZ4XgiXtGrdW5XDAPFCL9h7we1vwNCpn8tGbBcgfVYjXyhWo4E1xkh56hjod1RhGjxbaTLV3X4FyWuejifB9jusQ46QzG87VKp"};
    FlatSigningProvider int_keys;
    std::string parse_error;
    auto int_parsed{Parse("wpkh(" + tpub + "/1/*)", int_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(int_parsed.size() == 1, parse_error.c_str());
    CTxDestination change_dest;
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor int_desc{std::move(int_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto int_spkm = raw_wallet.AddWalletDescriptor(int_desc, int_keys, /*label=*/"", /*internal=*/true);
        QVERIFY(int_spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(int_spkm->get().GetID(), OutputType::BECH32, /*internal=*/true);
        const auto c = int_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(c.has_value());
        change_dest = *c;
    }

    const WitnessV0KeyHash rec1_dest{uint160{std::vector<unsigned char>(20, 0x51)}};
    const WitnessV0KeyHash rec2_dest{uint160{std::vector<unsigned char>(20, 0x52)}};
    const QString rec1_addr{QString::fromStdString(EncodeDestination(rec1_dest))};
    const QString rec2_addr{QString::fromStdString(EncodeDestination(rec2_dest))};
    const CScript rec1_script{GetScriptForDestination(rec1_dest)};
    const CScript rec2_script{GetScriptForDestination(rec2_dest)};
    const CScript change_script{GetScriptForDestination(change_dest)};

    class EditablePsbtMockWallet final : public ReviewMockWallet
    {
    public:
        explicit EditablePsbtMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        bool getAddress(const CTxDestination& dest, std::string* name, wallet::AddressPurpose* purpose) override
        {
            if (name && dest == CTxDestination{WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 0x51)}}}) {
                *name = "Alice";
                if (purpose) *purpose = wallet::AddressPurpose::SEND;
                return true;
            }
            return false;
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
    private:
        wallet::CWallet* m_w;
    };

    // Add real spendable UTXO into raw_wallet via imported descriptor + AddToWallet.
    FlatSigningProvider ext_keys;
    auto ext_parsed{Parse("wpkh(" + tpub + "/0/*)", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    CTxDestination wallet_in_dest;
    CPubKey wallet_in_pubkey;
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor ext_desc{std::move(ext_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/10, /*next_index=*/0};
        const auto ext_spkm = raw_wallet.AddWalletDescriptor(ext_desc, ext_keys, /*label=*/"", /*internal=*/false);
        QVERIFY(ext_spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(ext_spkm->get().GetID(), OutputType::BECH32, /*internal=*/false);
        const auto d = ext_spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d.has_value());
        wallet_in_dest = *d;
        const auto in_sp = ext_spkm->get().GetSolvingProvider(GetScriptForDestination(wallet_in_dest));
        QVERIFY(in_sp && in_sp->GetPubKey(ToKeyID(std::get<WitnessV0KeyHash>(wallet_in_dest)), wallet_in_pubkey));
    }
    const CScript wallet_in_script{GetScriptForDestination(wallet_in_dest)};
    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 9});
    parent_tx.vout.emplace_back(100'000, wallet_in_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint real_psbt_coin{parent_ref->GetHash(), 0};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.AddToWallet(parent_ref, wallet::TxStateInMempool{});
    }

    auto backend = std::make_unique<EditablePsbtMockWallet>(&raw_wallet);
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->txin_is_mine_fn = [real_psbt_coin](const CTxIn& txin) { return txin.prevout == real_psbt_coin; };
    wallet->fill_psbt_fn = [](const common::PSBTFillOptions& options, size_t* n_signed, PartiallySignedTransaction&, bool& complete) -> std::optional<common::PSBTError> {
        if (options.sign) return common::PSBTError::EXTERNAL_SIGNER_FAILED;
        if (n_signed) *n_signed = 1;
        complete = false;
        return std::nullopt;
    };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&, const wallet::CCoinControl&, bool, int& change_pos, CAmount& fee) -> util::Result<CTransactionRef> {
        CMutableTransaction mtx;
        change_pos = -1;
        fee = 500;
        return MakeTransactionRef(std::move(mtx));
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    // No transaction loaded -> editCurrentPsbt returns false with zero Send signals.
    auto* list = model.sendRecipientList();
    QSignalSpy spy_reset{list, &QAbstractItemModel::modelReset};
    QSignalSpy spy_inserted{list, &QAbstractItemModel::rowsInserted};
    QSignalSpy spy_removed{list, &QAbstractItemModel::rowsRemoved};
    QSignalSpy edit_finished{model.payment(), &WalletPayment::editPsbtFinished};
    QVERIFY(!model.editCurrentPsbt());
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(!edit_finished.last().at(0).toBool());
    QCOMPARE(spy_reset.count(), 0);
    QCOMPARE(spy_inserted.count(), 0);
    QCOMPARE(spy_removed.count(), 0);

    // Populate an unrelated Send draft with Send Max, coin selection, custom fee OFF before edit?
    // Start with custom fee OFF and target 10 so we verify fee restoration after send!
    auto* orig = list->currentRecipient();
    orig->setAddress(VALID_REGTEST_ADDRESS);
    orig->setLabel(QStringLiteral("Old"));
    model.useMaximum();
    model.selectCoin(draft_coin);
    model.setFeeTargetBlocks(10);
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.hasSendDraft());

    CMutableTransaction mtx;
    mtx.version = 2;
    mtx.vin.emplace_back(real_psbt_coin, CScript{}, MAX_BIP125_RBF_SEQUENCE);
    mtx.vout.emplace_back(30'000, rec1_script);
    mtx.vout.emplace_back(40'000, rec2_script);
    mtx.vout.emplace_back(29'000, change_script);
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{100'000, wallet_in_script};
    psbt.inputs[0].hd_keypaths[wallet_in_pubkey] = KeyOriginInfo{};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("editable.psbt"))};
    QVERIFY(!path.isEmpty());

    wallet->list_coins_calls = 0;
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanEdit());
    QVERIFY(model.editCurrentPsbtReplacesDraft());
    QCOMPARE(wallet->list_coins_calls, 0);

    // Busy payment operation blocks editing without touching the draft.
    QSignalSpy busy_send{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    QVERIFY(model.payment()->transactionOperationBusy());
    edit_finished.clear();
    QVERIFY(!model.editCurrentPsbt());
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(!edit_finished.last().at(0).toBool());
    QCOMPARE(spy_reset.count(), 0);
    executor.drainWithGui();
    QCOMPARE(busy_send.count(), 1);

    // Confirming Edit asynchronously revalidates inputs and replaces the draft atomically.
    edit_finished.clear();
    QVERIFY(model.editCurrentPsbt());
    QCOMPARE(model.payment()->transactionOperation(), WalletPayment::TransactionOperation::EditingPsbt);
    QVERIFY(model.payment()->transactionOperationBusy());
    executor.drainWithGui();
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(edit_finished.last().at(0).toBool());
    QCOMPARE(model.payment()->transactionOperation(), WalletPayment::TransactionOperation::Idle);
    QCOMPARE(wallet->list_coins_calls, 0);
    QCOMPARE(spy_reset.count(), 1);
    QCOMPARE(spy_inserted.count(), 0);
    QCOMPARE(spy_removed.count(), 0);
    QVERIFY(model.maximumRecipient() == nullptr);
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QVERIFY(!model.payment()->currentTransactionCanEdit());
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->recipients().at(0)->address()->address(), rec1_addr);
    QCOMPARE(list->recipients().at(0)->label(), QStringLiteral("Alice"));
    QCOMPARE(list->recipients().at(0)->amount()->satoshi(), CAmount{30'000});
    QCOMPARE(list->recipients().at(1)->address()->address(), rec2_addr);
    QCOMPARE(list->recipients().at(1)->amount()->satoshi(), CAmount{40'000});
    QCOMPARE(model.listSelectedCoins(), std::vector<COutPoint>{real_psbt_coin});
    QVERIFY(model.customFeeEnabled());
    QVERIFY(model.customFeeRateValid());

    // Re-importing the same PSBT when Send matches skips the overwrite prompt.
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    QVERIFY(!model.editCurrentPsbtReplacesDraft());
    list->recipients().at(0)->setMessage(QStringLiteral("note"));
    QVERIFY(model.editCurrentPsbtReplacesDraft());
    list->recipients().at(0)->setMessage(QString{});
    QVERIFY(!model.editCurrentPsbtReplacesDraft());
    model.payment()->discardCurrentTransaction();

    // Clearing the Send form clears draft fee overrides back to Core's default target (6).
    list->clear();
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 6U);
    QVERIFY(!model.hasSendDraft());

    // Custom fee alone on an empty form does not trigger overwrite warning.
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("5"));
    QVERIFY(!model.hasSendDraft());
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    QVERIFY(!model.editCurrentPsbtReplacesDraft());

    // Edit again, manually override fee rate, then clear -> overrides clear to default target (6).
    edit_finished.clear();
    QVERIFY(model.editCurrentPsbt());
    executor.drainWithGui();
    QVERIFY(edit_finished.last().at(0).toBool());
    model.setCustomFeeRate(QStringLiteral("9"));
    list->clear();
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 6U);
}

void WalletQmlModelTests::editCurrentPsbtBlockedAndInvalidatedByExternalSigning()
{
    using Op = WalletPayment::TransactionOperation;
    using Approval = WalletPayment::ExternalSignerApprovalState;

    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "edit-ext-signer", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS | wallet::WALLET_FLAG_EXTERNAL_SIGNER);

    CKey in_key;
    in_key.MakeNewKey(/*fCompressed=*/true);
    const CPubKey in_pubkey{in_key.GetPubKey()};
    const CTxDestination in_dest{WitnessV0KeyHash{in_pubkey.GetID()}};
    FillableSigningProvider in_provider;
    QVERIFY(in_provider.AddKey(in_key));
    FlatSigningProvider ext_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + HexStr(in_pubkey) + ")", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor desc{std::move(ext_parsed.front()), 0, 0, 0, 0};
        const auto spkm = raw_wallet.AddWalletDescriptor(desc, ext_keys, "", false);
        QVERIFY(spkm.has_value());
    }
    const CScript in_script{GetScriptForDestination(in_dest)};
    const CScript out_script{GetScriptForDestination(WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 0x61)}})};
    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
    parent_tx.vout.emplace_back(50'000, in_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint coin{parent_ref->GetHash(), 0};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.AddToWallet(parent_ref, wallet::TxStateInMempool{});
    }

    class ExtEditMockWallet final : public ReviewMockWallet
    {
    public:
        explicit ExtEditMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        bool hasExternalSigner() override { return true; }
        bool privateKeysDisabled() override { return true; }
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
    private:
        wallet::CWallet* m_w;
    };

    enum class SignMode { Fail, Partial, Complete };
    SignMode mode{SignMode::Fail};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<ExtEditMockWallet>(&raw_wallet);
    backend->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    backend->get_balance_fn = [] { return 10 * COIN; };
    backend->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    backend->get_required_fee_fn = [](unsigned int) { return 1'000; };
    backend->get_default_address_type_fn = [] { return OutputType::BECH32; };
    backend->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    backend->txin_is_mine_fn = [coin](const CTxIn& txin) { return txin.prevout == coin; };
    backend->fill_psbt_fn = [&](const common::PSBTFillOptions& options, size_t* n_signed, PartiallySignedTransaction& psbt, bool& complete) -> std::optional<common::PSBTError> {
        if (n_signed) *n_signed = 1;
        complete = false;
        if (!options.sign) return std::nullopt;
        if (mode == SignMode::Fail) return common::PSBTError::EXTERNAL_SIGNER_NOT_FOUND;
        if (mode == SignMode::Partial) {
            psbt.inputs[0].unknown[{0x53}] = {0x99};
            return std::nullopt;
        }
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(in_provider, psbt, 0, &*txdata, /*options=*/{}).has_value()) {
            return common::PSBTError::MISSING_INPUTS;
        }
        complete = true;
        return std::nullopt;
    };

    CMutableTransaction mtx;
    mtx.version = 2;
    mtx.vin.emplace_back(coin, CScript{}, MAX_BIP125_RBF_SEQUENCE);
    mtx.vout.emplace_back(49'000, out_script);
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{50'000, in_script};
    psbt.inputs[0].hd_keypaths[in_pubkey] = KeyOriginInfo{};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("ext-edit.psbt"))};
    QVERIFY(!path.isEmpty());

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto* payment = model.payment();
    QVERIFY(payment->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(payment->currentTransactionCanEdit());

    // 1. Waiting blocks Edit in C++; Failed re-enables Edit.
    mode = SignMode::Fail;
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    QVERIFY(!payment->currentTransactionCanEdit());
    QVERIFY(!model.editCurrentPsbt());
    executor.drainWithGui();
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerFailed);
    QVERIFY(payment->currentTransactionCanEdit());

    // 2. Partial approval invalidates Edit permanently for this review.
    mode = SignMode::Partial;
    QVERIFY(payment->approveExternalSignerTransaction());
    QVERIFY(!payment->currentTransactionCanEdit());
    executor.drainWithGui();
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerPartiallySigned);
    QVERIFY(!payment->currentTransactionCanEdit());
    QVERIFY(!model.editCurrentPsbt());

    // 3. Complete approval invalidates Edit permanently for this review.
    QVERIFY(payment->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(payment->currentTransactionCanEdit());
    mode = SignMode::Complete;
    QVERIFY(payment->approveExternalSignerTransaction());
    QVERIFY(!payment->currentTransactionCanEdit());
    executor.drainWithGui();
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerSigned);
    QVERIFY(!payment->currentTransactionCanEdit());
    QVERIFY(!model.editCurrentPsbt());
}

void WalletQmlModelTests::editCurrentPsbtRevalidatesInputsOnStrandAndPreservesDraftOnFailure()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "edit-revalidate", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);

    CKey in_key;
    in_key.MakeNewKey(/*fCompressed=*/true);
    const CPubKey in_pubkey{in_key.GetPubKey()};
    const CTxDestination in_dest{WitnessV0KeyHash{in_pubkey.GetID()}};
    FlatSigningProvider ext_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + HexStr(in_pubkey) + ")", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor desc{std::move(ext_parsed.front()), 0, 0, 0, 0};
        const auto spkm = raw_wallet.AddWalletDescriptor(desc, ext_keys, "", false);
        QVERIFY(spkm.has_value());
    }
    const CScript in_script{GetScriptForDestination(in_dest)};
    const CScript out_script{GetScriptForDestination(WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 0x71)}})};
    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 2});
    parent_tx.vout.emplace_back(50'000, in_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint coin{parent_ref->GetHash(), 0};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.AddToWallet(parent_ref, wallet::TxStateInMempool{});
    }

    class RevalMockWallet final : public ReviewMockWallet
    {
    public:
        explicit RevalMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        bool txinIsMine(const CTxIn& txin) override { return txin.prevout == target_coin; }
        bool txoutIsMine(const CTxOut& txout) override
        {
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        COutPoint target_coin;
    private:
        wallet::CWallet* m_w;
    };

    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<RevalMockWallet>(&raw_wallet);
    auto* raw_backend = backend.get();
    raw_backend->target_coin = coin;
    raw_backend->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    raw_backend->get_balance_fn = [] { return 10 * COIN; };
    raw_backend->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    raw_backend->get_required_fee_fn = [](unsigned int) { return 1'000; };
    raw_backend->get_default_address_type_fn = [] { return OutputType::BECH32; };
    raw_backend->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };

    CMutableTransaction mtx;
    mtx.version = 2;
    mtx.vin.emplace_back(coin, CScript{}, MAX_BIP125_RBF_SEQUENCE);
    mtx.vout.emplace_back(49'000, out_script);
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{50'000, in_script};
    psbt.inputs[0].hd_keypaths[in_pubkey] = KeyOriginInfo{};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{WritePsbt(psbt, temp_dir, QStringLiteral("reval.psbt"))};
    QVERIFY(!path.isEmpty());

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto* list = model.sendRecipientList();
    list->currentRecipient()->setAddress(VALID_REGTEST_ADDRESS);
    list->currentRecipient()->amount()->setSatoshi(12'345);
    QSignalSpy spy_reset{list, &QAbstractItemModel::modelReset};
    QSignalSpy spy_inserted{list, &QAbstractItemModel::rowsInserted};
    QSignalSpy spy_removed{list, &QAbstractItemModel::rowsRemoved};
    QSignalSpy edit_finished{model.payment(), &WalletPayment::editPsbtFinished};

    // 1. Coin locked between import and Edit confirmation -> preserves Send & Review, disables Edit.
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.LockCoin(coin, /*persist=*/false);
    }
    QVERIFY(model.editCurrentPsbt());
    executor.drainWithGui();
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(!edit_finished.last().at(0).toBool());
    QVERIFY(!model.payment()->currentTransactionCanEdit());
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(list->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(list->currentRecipient()->amount()->satoshi(), CAmount{12'345});
    QCOMPARE(spy_reset.count(), 0);
    QCOMPARE(spy_inserted.count(), 0);
    QCOMPARE(spy_removed.count(), 0);

    // 2. Coin spent between import and Edit confirmation -> preserves Send & Review, disables Edit.
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.UnlockCoin(coin);
    }
    QVERIFY(model.payment()->importPsbtFromFile(path));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    {
        LOCK(raw_wallet.cs_wallet);
        CMutableTransaction spend_tx;
        spend_tx.vin.emplace_back(coin);
        spend_tx.vout.emplace_back(49'000, out_script);
        raw_wallet.AddToWallet(MakeTransactionRef(spend_tx), wallet::TxStateInMempool{});
    }
    edit_finished.clear();
    QVERIFY(model.editCurrentPsbt());
    executor.drainWithGui();
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(!edit_finished.last().at(0).toBool());
    QVERIFY(!model.payment()->currentTransactionCanEdit());
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(list->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(list->currentRecipient()->amount()->satoshi(), CAmount{12'345});
    QCOMPARE(spy_reset.count(), 0);
    QCOMPARE(spy_inserted.count(), 0);
    QCOMPARE(spy_removed.count(), 0);

    // 3. Review discarded while EditingPsbt is in flight -> preserves Send draft.
    CMutableTransaction parent_tx_2;
    parent_tx_2.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 3});
    parent_tx_2.vout.emplace_back(50'000, in_script);
    const CTransactionRef parent_ref_2{MakeTransactionRef(parent_tx_2)};
    const COutPoint coin_2{parent_ref_2->GetHash(), 0};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.AddToWallet(parent_ref_2, wallet::TxStateInMempool{});
    }
    // Re-use path with coin_2 by writing a fresh PSBT.
    CMutableTransaction mtx2{mtx};
    mtx2.vin[0].prevout = coin_2;
    PartiallySignedTransaction psbt2{mtx2, /*version=*/2};
    psbt2.inputs[0].witness_utxo = CTxOut{50'000, in_script};
    psbt2.inputs[0].hd_keypaths[in_pubkey] = KeyOriginInfo{};
    const QString path2{WritePsbt(psbt2, temp_dir, QStringLiteral("reval2.psbt"))};
    QVERIFY(!path2.isEmpty());
    raw_backend->target_coin = coin_2;
    QVERIFY(model.payment()->importPsbtFromFile(path2));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    edit_finished.clear();
    QVERIFY(model.editCurrentPsbt());
    QCOMPARE(model.payment()->transactionOperation(), WalletPayment::TransactionOperation::EditingPsbt);
    model.payment()->discardCurrentTransaction();
    executor.drainWithGui();
    QCOMPARE(model.payment()->transactionOperation(), WalletPayment::TransactionOperation::Idle);
    QCOMPARE(edit_finished.count(), 1);
    QVERIFY(!edit_finished.last().at(0).toBool());
    QCOMPARE(list->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(list->currentRecipient()->amount()->satoshi(), CAmount{12'345});
    QCOMPARE(spy_reset.count(), 0);
    QCOMPARE(spy_inserted.count(), 0);
    QCOMPARE(spy_removed.count(), 0);
}

void WalletQmlModelTests::hasSendDraftTracksAllDraftFields()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    auto* list = model->sendRecipientList();
    auto* rec = list->currentRecipient();

    QVERIFY(!model->hasSendDraft());

    rec->setAddress(VALID_MAINNET_ADDRESS);
    QVERIFY(model->hasSendDraft());
    rec->setAddress(QString{});
    QVERIFY(!model->hasSendDraft());

    rec->setLabel(QStringLiteral("Bob"));
    QVERIFY(model->hasSendDraft());
    rec->setLabel(QString{});
    QVERIFY(!model->hasSendDraft());

    rec->setMessage(QStringLiteral("Invoice"));
    QVERIFY(model->hasSendDraft());
    rec->setMessage(QString{});
    QVERIFY(!model->hasSendDraft());

    rec->amount()->setSatoshi(100);
    QVERIFY(model->hasSendDraft());
    rec->amount()->setSatoshi(0);
    QVERIFY(!model->hasSendDraft());

    rec->applyPaymentRequest(VALID_MAINNET_ADDRESS, QStringLiteral("Merchant"), QString{});
    QVERIFY(rec->hasPaymentRequest());
    QVERIFY(model->hasSendDraft());
    rec->clear();
    QVERIFY(!model->hasSendDraft());

    list->add();
    QVERIFY(model->hasSendDraft());
    list->remove();
    QVERIFY(!model->hasSendDraft());

    model->useMaximum();
    QVERIFY(model->hasSendDraft());
    model->clearMaximum();
    rec->amount()->setSatoshi(0);
    QVERIFY(!model->hasSendDraft());

    model->selectCoin(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    QVERIFY(model->hasSendDraft());
    model->clearSelectedCoins();
    QVERIFY(!model->hasSendDraft());

    // Custom fee alone on an empty form does not count as an unsent draft.
    model->setCustomFeeEnabled(true);
    model->setCustomFeeRate(QStringLiteral("5"));
    QVERIFY(!model->hasSendDraft());
}

void WalletQmlModelTests::customFeeRateAcceptsLeadingDotAndRejectsOverflow()
{
    auto [wallet, model] = MakePasswordWalletModel();
    QVERIFY(model);
    model->setCustomFeeEnabled(true);

    // #1130: leading dot keeps ".5" valid (0.5 sat/vB = 500 sat/kvB >= min relay fee when relay fee <= 500,
    // and ".5" vs "1.5" must both parse without dropping the decimal point).
    model->setCustomFeeRate(QStringLiteral("1.5"));
    QVERIFY(model->customFeeRateValid());
    QCOMPARE(model->customFeeRate(), QStringLiteral("1.5"));

    model->setCustomFeeRate(QStringLiteral(".5"));
    QCOMPARE(model->customFeeRate(), QStringLiteral(".5"));
    // Minimum relay fee is 0.1 sat/vB (100 sat/kvB), so ".5" (0.5 sat/vB) is valid,
    // ".05" (0.05 sat/vB) is below minimum, and overflowing values are rejected without UB (#997, #1130).
    QVERIFY(model->customFeeRateValid());

    model->setCustomFeeRate(QStringLiteral(".05"));
    QVERIFY(!model->customFeeRateValid());

    model->setCustomFeeRate(QStringLiteral("999999999999999999"));
    QVERIFY(!model->customFeeRateValid());
    model->setCustomFeeRate(QStringLiteral("2100000000001"));
    QVERIFY(!model->customFeeRateValid());
}

void WalletQmlModelTests::rebroadcastTransactionTracksPendingAndDeduplicates()
{
    ManualExecutor executor;
    auto wallet_backend = std::make_unique<MockWallet>();
    MockWallet* wallet = wallet_backend.get();
    std::vector<Txid> rebroadcasted;
    wallet->rebroadcast_transaction_fn = [&](const Txid& txid) -> util::Expected<void, wallet::WalletError> {
        rebroadcasted.push_back(txid);
        return {};
    };
    auto session = WalletSession::Create(executor, std::move(wallet_backend));
    WalletQmlModel model{session};
    executor.drain();
    QCoreApplication::processEvents();

    const QString txid1 = QString::fromStdString(uint256{1}.ToString());
    const QString txid1_upper = txid1.toUpper();
    const QString txid2 = QString::fromStdString(uint256{2}.ToString());

    QSignalSpy pending_spy{&model, &WalletQmlModel::pendingRebroadcastTxidsChanged};
    QSignalSpy finished_spy{&model, &WalletQmlModel::transactionRebroadcastFinished};

    bool pending_already_cleared_on_finish{false};
    QObject::connect(&model, &WalletQmlModel::transactionRebroadcastFinished, &model,
                     [&](const QString& id, const QString&) {
                         if (id == txid1) {
                             pending_already_cleared_on_finish = !model.pendingRebroadcastTxids().contains(txid1);
                         }
                     });

    // Submit txid1 with uppercase hex; canonical lowercase is tracked and no work runs until stepped.
    model.rebroadcastTransaction(txid1_upper);
    QCOMPARE(model.pendingRebroadcastTxids(), QStringList{txid1});
    QCOMPARE(pending_spy.count(), 1);
    QCOMPARE(wallet->calls.rebroadcastTransaction.load(), 0);
    QCOMPARE(finished_spy.count(), 0);

    // Duplicate activation (same or mixed case) while pending is ignored with no second completion.
    model.rebroadcastTransaction(txid1);
    model.rebroadcastTransaction(txid1_upper);
    QCOMPARE(model.pendingRebroadcastTxids(), QStringList{txid1});
    QCOMPARE(pending_spy.count(), 1);

    // Different txid can be queued concurrently on the wallet strand.
    model.rebroadcastTransaction(txid2);
    QStringList expected_both{txid1, txid2};
    expected_both.sort();
    QCOMPARE(model.pendingRebroadcastTxids(), expected_both);
    QCOMPARE(pending_spy.count(), 2);
    QCOMPARE(wallet->calls.rebroadcastTransaction.load(), 0);

    // Advance worker tasks and flush GUI completions.
    QVERIFY(executor.drain() >= 2);
    QCoreApplication::processEvents();
    QVERIFY(pending_already_cleared_on_finish);
    QCOMPARE(wallet->calls.rebroadcastTransaction.load(), 2);
    QCOMPARE(rebroadcasted.size(), size_t{2});
    QCOMPARE(QString::fromStdString(rebroadcasted[0].ToString()), txid1);
    QCOMPARE(QString::fromStdString(rebroadcasted[1].ToString()), txid2);
    QVERIFY(model.pendingRebroadcastTxids().isEmpty());
    QCOMPARE(finished_spy.count(), 2);
    QCOMPARE(finished_spy.at(0).at(0).toString(), txid1);
    QCOMPARE(finished_spy.at(0).at(1).toString(), QString{});
    QCOMPARE(finished_spy.at(1).at(0).toString(), txid2);
    QCOMPARE(finished_spy.at(1).at(1).toString(), QString{});

    model.beginShutdown();
    executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::rebroadcastTransactionHandlesErrorsExceptionsAndRetry()
{
    ManualExecutor executor;
    auto wallet_backend = std::make_unique<MockWallet>();
    MockWallet* wallet = wallet_backend.get();
    auto session = WalletSession::Create(executor, std::move(wallet_backend));
    WalletQmlModel model{session};
    executor.drain();
    QCoreApplication::processEvents();

    const QString txid = QString::fromStdString(uint256{3}.ToString());
    QSignalSpy finished_spy{&model, &WalletQmlModel::transactionRebroadcastFinished};

    // Malformed txid fails via the unified completion path without touching worker or pending state.
    model.rebroadcastTransaction(QStringLiteral("not-a-txid"));
    QCOMPARE(finished_spy.count(), 1);
    QCOMPARE(finished_spy.at(0).at(0).toString(), QStringLiteral("not-a-txid"));
    QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());
    QVERIFY(model.pendingRebroadcastTxids().isEmpty());
    QCOMPARE(wallet->calls.rebroadcastTransaction.load(), 0);

    // Core rejection preserves localized error text.
    wallet->rebroadcast_transaction_fn = [](const Txid&) -> util::Expected<void, wallet::WalletError> {
        return util::Unexpected{wallet::WalletError{
            wallet::WalletErrorCode::GenericError,
            bilingual_str{"raw failure", "Localized failure"}}};
    };
    finished_spy.clear();
    model.rebroadcastTransaction(txid);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 1);
    QCOMPARE(finished_spy.at(0).at(0).toString(), txid);
    QCOMPARE(finished_spy.at(0).at(1).toString(), QStringLiteral("Localized failure"));
    QVERIFY(model.pendingRebroadcastTxids().isEmpty());

    // Empty backend failure message gets a non-empty fallback (never treated as success).
    wallet->rebroadcast_transaction_fn = [](const Txid&) -> util::Expected<void, wallet::WalletError> {
        return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::GenericError, bilingual_str{"", ""}}};
    };
    finished_spy.clear();
    model.rebroadcastTransaction(txid);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 1);
    QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());

    // Caught std::exception and unknown exception route through the same signal.
    wallet->rebroadcast_transaction_fn = [] [[noreturn]] (const Txid&) -> util::Expected<void, wallet::WalletError> {
        throw std::runtime_error("backend exploded");
    };
    finished_spy.clear();
    model.rebroadcastTransaction(txid);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 1);
    QCOMPARE(finished_spy.at(0).at(1).toString(), QStringLiteral("backend exploded"));

    wallet->rebroadcast_transaction_fn = [] [[noreturn]] (const Txid&) -> util::Expected<void, wallet::WalletError> {
        throw 42;
    };
    finished_spy.clear();
    model.rebroadcastTransaction(txid);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 1);
    QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());

    // Retry after failure succeeds cleanly.
    wallet->rebroadcast_transaction_fn = [](const Txid&) -> util::Expected<void, wallet::WalletError> {
        return {};
    };
    finished_spy.clear();
    model.rebroadcastTransaction(txid);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 1);
    QCOMPARE(finished_spy.at(0).at(0).toString(), txid);
    QCOMPARE(finished_spy.at(0).at(1).toString(), QString{});
    QVERIFY(model.pendingRebroadcastTxids().isEmpty());

    // Refusal to queue (closed executor) clears pending state before emitting failure.
    executor.close();
    finished_spy.clear();
    bool pending_cleared_on_refusal{false};
    QObject::connect(&model, &WalletQmlModel::transactionRebroadcastFinished, &model,
                     [&](const QString&, const QString&) {
                         pending_cleared_on_refusal = model.pendingRebroadcastTxids().isEmpty();
                     });
    model.rebroadcastTransaction(txid);
    QVERIFY(pending_cleared_on_refusal);
    QCOMPARE(finished_spy.count(), 1);
    QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());

    model.beginShutdown();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::rebroadcastTransactionClearsPendingAndSuppressesLateCallbacksOnTeardown()
{
    const QString txid = QString::fromStdString(uint256{4}.ToString());

    // 1. Unload notification clears pending state and suppresses late worker completions.
    {
        ManualExecutor executor;
        auto wallet_backend = std::make_unique<MockWallet>();
        interfaces::Wallet::UnloadFn unload_cb;
        wallet_backend->handle_unload_fn = [&](interfaces::Wallet::UnloadFn fn) {
            unload_cb = std::move(fn);
            return nullptr;
        };
        wallet_backend->rebroadcast_transaction_fn = [](const Txid&) -> util::Expected<void, wallet::WalletError> {
            return {};
        };
        auto session = WalletSession::Create(executor, std::move(wallet_backend));
        WalletQmlModel model{session};
        executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(static_cast<bool>(unload_cb));

        QSignalSpy finished_spy{&model, &WalletQmlModel::transactionRebroadcastFinished};
        model.rebroadcastTransaction(txid);
        QCOMPARE(model.pendingRebroadcastTxids(), QStringList{txid});

        // Unload arrives before the worker task executes.
        unload_cb();
        QCoreApplication::processEvents();
        QVERIFY(model.pendingRebroadcastTxids().isEmpty());

        executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished_spy.count(), 0);

        // Calling rebroadcast after unload reports unavailable through the unified signal.
        model.rebroadcastTransaction(txid);
        QCOMPARE(finished_spy.count(), 1);
        QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());

        model.beginShutdown();
        executor.drain();
        QCoreApplication::processEvents();
    }

    // 2. Shutdown clears pending state and suppresses late completion; destroying the model is safe.
    {
        ManualExecutor executor;
        auto wallet_backend = std::make_unique<MockWallet>();
        wallet_backend->rebroadcast_transaction_fn = [](const Txid&) -> util::Expected<void, wallet::WalletError> {
            return {};
        };
        auto session = WalletSession::Create(executor, std::move(wallet_backend));
        auto model = std::make_unique<WalletQmlModel>(session);
        executor.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished_spy{model.get(), &WalletQmlModel::transactionRebroadcastFinished};
        model->rebroadcastTransaction(txid);
        QCOMPARE(model->pendingRebroadcastTxids(), QStringList{txid});

        model->beginShutdown();
        QVERIFY(model->pendingRebroadcastTxids().isEmpty());
        model.reset();

        executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished_spy.count(), 0);
    }
}

void WalletQmlModelTests::rebroadcastFeedbackQueuePreservesErrorsUntilDismissedAndClearsOnUnload()
{
    const QString txid_a = QString::fromStdString(uint256{5}.ToString());
    const QString txid_b = QString::fromStdString(uint256{6}.ToString());
    const QString txid_c = QString::fromStdString(uint256{7}.ToString());
    const QString txid_d = QString::fromStdString(uint256{8}.ToString());

    ManualExecutor executor;
    auto wallet_backend = std::make_unique<MockWallet>();
    auto* wallet = wallet_backend.get();
    interfaces::Wallet::UnloadFn unload_cb;
    wallet->handle_unload_fn = [&](interfaces::Wallet::UnloadFn fn) {
        unload_cb = std::move(fn);
        return nullptr;
    };
    auto session = WalletSession::Create(executor, std::move(wallet_backend));
    WalletQmlModel model{session};
    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(!model.hasRebroadcastFeedback());
    QSignalSpy feedback_changed{&model, &WalletQmlModel::rebroadcastFeedbackChanged};
    QSignalSpy feedback_presented{&model, &WalletQmlModel::rebroadcastFeedbackPresented};

    // 1. Error stays active when later results arrive; queued errors take priority over
    // transient successes so repeated successes cannot postpone an error.
    wallet->rebroadcast_transaction_fn = [&](const Txid& id) -> util::Expected<void, wallet::WalletError> {
        const QString hex = QString::fromStdString(id.ToString());
        if (hex == txid_a) {
            return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::GenericError, bilingual_str{"Mempool full", "Mempool full"}}};
        }
        if (hex == txid_c) {
            return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::GenericError, bilingual_str{"Missing inputs", "Missing inputs"}}};
        }
        return {};
    };
    model.rebroadcastTransaction(txid_a); // Error A (active)
    model.rebroadcastTransaction(txid_b); // Success B (queued)
    model.rebroadcastTransaction(txid_c); // Error C (queued ahead of Success B)
    model.rebroadcastTransaction(txid_d); // Success D (replaces queued Success B)
    executor.drain();
    QCoreApplication::processEvents();

    QVERIFY(model.hasRebroadcastFeedback());
    QVERIFY(model.rebroadcastFeedbackIsError());
    QCOMPARE(model.rebroadcastFeedbackTxid(), txid_a);
    QCOMPARE(model.rebroadcastFeedbackError(), QStringLiteral("Mempool full"));
    QCOMPARE(feedback_presented.count(), 1);
    QCOMPARE(feedback_changed.count(), 1);

    model.dismissRebroadcastFeedback();
    QVERIFY(model.hasRebroadcastFeedback());
    QVERIFY(model.rebroadcastFeedbackIsError());
    QCOMPARE(model.rebroadcastFeedbackTxid(), txid_c);
    QCOMPARE(model.rebroadcastFeedbackError(), QStringLiteral("Missing inputs"));
    QCOMPARE(feedback_presented.count(), 2);

    model.dismissRebroadcastFeedback();
    QVERIFY(model.hasRebroadcastFeedback());
    QVERIFY(!model.rebroadcastFeedbackIsError());
    QCOMPARE(model.rebroadcastFeedbackTxid(), txid_d);
    QCOMPARE(model.rebroadcastFeedbackError(), QString{});
    QCOMPARE(feedback_presented.count(), 3);

    // 2. Repeated success replaces the transient success and emits presented; error replaces success immediately.
    model.rebroadcastTransaction(txid_b);
    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(model.hasRebroadcastFeedback());
    QVERIFY(!model.rebroadcastFeedbackIsError());
    QCOMPARE(feedback_presented.count(), 4);

    model.rebroadcastTransaction(txid_a);
    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(model.hasRebroadcastFeedback());
    QVERIFY(model.rebroadcastFeedbackIsError());
    QCOMPARE(model.rebroadcastFeedbackTxid(), txid_a);
    QCOMPARE(model.rebroadcastFeedbackError(), QStringLiteral("Mempool full"));
    QCOMPARE(feedback_presented.count(), 5);

    // 3. Wallet unload clears active and queued feedback without presenting another notice.
    const int changed_before_unload = feedback_changed.count();
    QVERIFY(static_cast<bool>(unload_cb));
    unload_cb();
    QCoreApplication::processEvents();
    QVERIFY(!model.hasRebroadcastFeedback());
    QCOMPARE(feedback_presented.count(), 5);
    QVERIFY(feedback_changed.count() > changed_before_unload);

    model.beginShutdown();
    executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::abandonTransactionSuccessFailureAndInvalidTxid()
{
    const QString txid_ok = QString::fromStdString(uint256{11}.ToString());
    const QString txid_fail = QString::fromStdString(uint256{12}.ToString());

    ManualExecutor executor;
    auto wallet = std::make_unique<MockWallet>();
    auto* wallet_ptr = wallet.get();
    wallet_ptr->abandon_transaction_fn = [&](const Txid& txid) {
        return QString::fromStdString(txid.ToString()) == txid_ok;
    };
    auto session = WalletSession::Create(executor, std::move(wallet));
    WalletQmlModel model(session);
    executor.drain();
    QCoreApplication::processEvents();

    QSignalSpy finished_spy(&model, &WalletQmlModel::transactionAbandonFinished);

    // Invalid hex fails synchronously without touching the wallet.
    model.abandonTransaction(QStringLiteral("not-a-txid"));
    QCOMPARE(finished_spy.count(), 1);
    QVERIFY(!finished_spy.at(0).at(1).toString().isEmpty());
    QCOMPARE(wallet_ptr->calls.abandonTransaction.load(), 0);

    // Duplicate call while pending is deduplicated.
    model.abandonTransaction(txid_ok);
    model.abandonTransaction(txid_ok);
    QCOMPARE(model.pendingAbandonTxids(), QStringList{txid_ok});
    executor.drain();
    QCoreApplication::processEvents();
    QVERIFY(model.pendingAbandonTxids().isEmpty());
    QCOMPARE(wallet_ptr->calls.abandonTransaction.load(), 1);
    QCOMPARE(finished_spy.count(), 2);
    QCOMPARE(finished_spy.at(1).at(0).toString(), txid_ok);
    QCOMPARE(finished_spy.at(1).at(1).toString(), QString{});

    // Rejected abandon emits an error.
    model.abandonTransaction(txid_fail);
    executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished_spy.count(), 3);
    QCOMPARE(finished_spy.at(2).at(0).toString(), txid_fail);
    QVERIFY(!finished_spy.at(2).at(1).toString().isEmpty());

    model.beginShutdown();
    executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::receiveDelayedPreferencesDeduplicatesAndPreservesNextAndType()
{
    ReceiveAddressSettings fixture;
    common::SettingsValue preferences{UniValue::VOBJ};
    preferences.pushKV(TEST_WALLET_NAME, "bech32");
    QmlCoreSettings::SetRwSetting(fixture.args, QString::fromLatin1(RECEIVE_ADDRESS_TYPES_SETTING), preferences);
    QVERIFY(fixture.args.WriteSettingsFile());

    const QString saved_key = QStringLiteral("receiveAddressReservations/w_%1")
        .arg(QString::fromLatin1(QByteArray(TEST_WALLET_NAME).toHex()));
    const QString saved_address = VALID_MAINNET_ADDRESS;
    {
        QSettings settings;
        settings.setValue(saved_key, saved_address);
        settings.sync();
    }
    const auto cleanup_key = qScopeGuard([&] {
        QSettings s;
        s.remove(saved_key);
    });

    auto make_dest = [](OutputType type, int seq) -> CTxDestination {
        CKey key;
        key.MakeNewKey(true);
        const CPubKey pubkey = key.GetPubKey();
        Q_UNUSED(seq);
        if (type == OutputType::LEGACY) return PKHash(pubkey);
        if (type == OutputType::P2SH_SEGWIT) return ScriptHash(GetScriptForDestination(WitnessV0KeyHash(pubkey)));
        if (type == OutputType::BECH32) return WitnessV0KeyHash(pubkey);
        return WitnessV1Taproot(XOnlyPubKey(pubkey));
    };

    // 1) Duplicate ensure calls while preferences are pending coalesce into one work item.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto calls = std::make_shared<std::atomic_int>(0);
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [calls, make_dest](OutputType type, const std::string&) -> util::Result<CTxDestination> {
            return make_dest(type, ++(*calls));
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(prefs_executor.pending() > 0);

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress());
        QVERIFY(model.ensureReceivingAddress());
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Pending);
        QVERIFY(model.receiveAddress()->busy());
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QVERIFY(finished.isEmpty());

        prefs_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(calls->load(), 0);
        QCOMPARE(model.receivingAddress()->address(), saved_address);
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }

    // 2) Explicit next=true and explicit address_type are preserved when a plain ensure follows while waiting.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto types = std::make_shared<std::vector<OutputType>>();
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [types, make_dest](OutputType type, const std::string&) -> util::Result<CTxDestination> {
            types->push_back(type);
            return make_dest(type, static_cast<int>(types->size()));
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress(/*next=*/true, QString{}));
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QString{}));
        prefs_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(types->size(), size_t{1});
        QCOMPARE(types->front(), OutputType::BECH32);
        QVERIFY(model.receivingAddress()->address() != saved_address);

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }

    // 3) Explicit type survives a plain ensure while waiting, and a newer explicit type wins.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto types = std::make_shared<std::vector<OutputType>>();
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [types, make_dest](OutputType type, const std::string&) -> util::Result<CTxDestination> {
            types->push_back(type);
            return make_dest(type, static_cast<int>(types->size()));
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QStringLiteral("p2sh-segwit")));
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QString{}));
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QStringLiteral("legacy")));
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QString{}));
        prefs_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(types->size(), size_t{1});
        QCOMPARE(types->front(), OutputType::LEGACY);
        QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("legacy"));

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }

    // 4) Explicit next + explicit type supersedes waiting-for-preferences immediately with no duplicate on prefs drain.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto types = std::make_shared<std::vector<OutputType>>();
        auto wallet = std::make_unique<FakePasswordWallet>();
        wallet->get_address_result = true;
        wallet->get_new_destination_fn = [types, make_dest](OutputType type, const std::string&) -> util::Result<CTxDestination> {
            types->push_back(type);
            return make_dest(type, static_cast<int>(types->size()));
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress(/*next=*/false, QString{}));
        QVERIFY(model.ensureReceivingAddress(/*next=*/true, QStringLiteral("p2sh-segwit")));
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(types->size(), size_t{1});
        QCOMPARE(types->front(), OutputType::P2SH_SEGWIT);

        prefs_executor.drain();
        QCoreApplication::processEvents();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(types->size(), size_t{1});

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }
}

void WalletQmlModelTests::receiveInFlightDeduplicatesAndSerializesFollowUpWithFreshState()
{
    ReceiveAddressSettings fixture;
    ManualExecutor wallet_executor;
    ManualExecutor prefs_executor;
    NodeSession node_session{wallet_executor, fixture.node};
    PreferencesStore store{prefs_executor};

    auto types = std::make_shared<std::vector<OutputType>>();
    auto wallet = std::make_unique<FakePasswordWallet>();
    wallet->get_new_destination_fn = [types](OutputType type, const std::string&) -> util::Result<CTxDestination> {
        types->push_back(type);
        CKey key;
        key.MakeNewKey(true);
        const CPubKey pubkey = key.GetPubKey();
        if (type == OutputType::BECH32) return CTxDestination{WitnessV0KeyHash(pubkey)};
        if (type == OutputType::LEGACY) return CTxDestination{PKHash(pubkey)};
        return CTxDestination{WitnessV1Taproot(XOnlyPubKey(pubkey))};
    };
    auto session = WalletSession::Create(wallet_executor, std::move(wallet), &node_session);
    WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();

    // Equivalent in-flight ensures deduplicate to a single wallet call.
    QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
    QVERIFY(model.ensureReceivingAddress());
    QVERIFY(model.ensureReceivingAddress());
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Pending);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished.size(), 1);
    QCOMPARE(types->size(), size_t{1});
    const QString first_address = model.receivingAddress()->address();
    QVERIFY(!first_address.isEmpty());

    // While an ensure is in flight, overlapping explicit next + type + plain ensure merge into one follow-up.
    finished.clear();
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QString{}));
    QVERIFY(model.ensureReceivingAddress(/*next=*/false, QStringLiteral("bech32")));
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QString{}));
    QVERIFY(model.ensureReceivingAddress(/*next=*/false, QString{}));

    // Step first worker only; completion must defer signal and immediately queue the merged follow-up.
    QVERIFY(wallet_executor.step());
    QCoreApplication::processEvents();
    QCOMPARE(finished.size(), 0);
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Pending);
    const QString intermediate_address = model.receivingAddress()->address();
    QVERIFY(intermediate_address != first_address);

    // Step merged follow-up; it re-reads updated state and settles once with bech32.
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(finished.size(), 1);
    QVERIFY(finished.first().at(0).toBool());
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);
    QCOMPARE(types->size(), size_t{3});
    QCOMPARE(types->back(), OutputType::BECH32);
    QVERIFY(model.receivingAddress()->address() != intermediate_address);
    QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("bech32"));

    model.beginShutdown();
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::receivePaymentReceivedValidationChecksOriginalAddress()
{
    ReceiveAddressSettings fixture;
    ManualExecutor wallet_executor;
    ManualExecutor prefs_executor;
    NodeSession node_session{wallet_executor, fixture.node};
    PreferencesStore store{prefs_executor};

    auto wallet_ptr = std::make_unique<FakePasswordWallet>();
    auto* wallet = wallet_ptr.get();
    auto generated_count = std::make_shared<std::atomic_int>(0);
    wallet->get_new_destination_fn = [generated_count](OutputType, const std::string&) -> util::Result<CTxDestination> {
        ++(*generated_count);
        CKey key;
        key.MakeNewKey(true);
        return CTxDestination{WitnessV0KeyHash(key.GetPubKey())};
    };

    auto session = WalletSession::Create(wallet_executor, std::move(wallet_ptr), &node_session);
    WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();

    QVERIFY(model.ensureReceivingAddress());
    wallet_executor.drain();
    QCoreApplication::processEvents();
    const QString addr_a = model.receivingAddress()->address();
    const CTxDestination dest_a = model.receivingAddress()->destination();
    QVERIFY(!addr_a.isEmpty());

    // A transaction notification paying addr_a arrives, but before it delivers we rotate to addr_b.
    CMutableTransaction tx_paying_a;
    tx_paying_a.vout.emplace_back(10'000, GetScriptForDestination(dest_a));
    const auto payment_a = MakeIncomingPayment(tx_paying_a, {true});
    wallet->setWalletTxsFn([payment_a] { return std::set<interfaces::WalletTx>{payment_a}; });
    wallet->setTransactionDetails(payment_a);

    QVERIFY(wallet->hasTransactionChanged());
    wallet->notifyTransactionChanged(payment_a.tx->GetHash(), CT_NEW);
    QCoreApplication::processEvents();
    // Queue rotation to addr_b before the queued tx check delivers back to GUI.
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QString{}));
    wallet_executor.drain();
    QCoreApplication::processEvents();

    const QString addr_b = model.receivingAddress()->address();
    QVERIFY(addr_b != addr_a);
    // Stale payment for addr_a must never mark addr_b as paid.
    QVERIFY(!model.receivingAddress()->paymentReceived());

    // Stale markAddressPaid(addr_a) must be ignored when current address is addr_b.
    model.receiveAddress()->setActive(true);
    const int count_before = generated_count->load();
    model.receiveAddress()->markAddressPaid(addr_a);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(generated_count->load(), count_before);
    QVERIFY(!model.receivingAddress()->paymentReceived());

    // Picked draft holds addr_b even when addr_b receives a payment.
    model.currentPaymentRequest()->setDestination(model.receivingAddress()->destination());
    model.receiveAddress()->markAddressPaid(addr_b);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receivingAddress()->address(), addr_b);
    QVERIFY(model.receivingAddress()->paymentReceived());
    QCOMPARE(generated_count->load(), count_before);

    // Clearing the picked draft allows automatic rotation once while active.
    model.currentPaymentRequest()->clear();
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(generated_count->load(), count_before + 1);
    const QString addr_c = model.receivingAddress()->address();
    QVERIFY(addr_c != addr_b);
    QVERIFY(!model.receivingAddress()->paymentReceived());

    // Payment arriving while a next-address request is in flight does not cause double generation.
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QString{}));
    model.receiveAddress()->markAddressPaid(addr_c);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(generated_count->load(), count_before + 2);
    const QString addr_d = model.receivingAddress()->address();
    QVERIFY(addr_d != addr_c);
    QVERIFY(!model.receivingAddress()->paymentReceived());

    // A same-type in-flight ensure started before payment arrives must recheck on completion
    // and rotate addr_d cleanly once.
    wallet->setWalletTxsFn([] { return std::set<interfaces::WalletTx>{}; });
    const QString current_type = model.receivingAddress()->addressType().toLower();
    QCOMPARE(current_type, QStringLiteral("bech32"));
    QSignalSpy same_type_finished{&model, &WalletQmlModel::receivingAddressFinished};
    QVERIFY(model.ensureReceivingAddress(/*next=*/false, current_type));
    // Step the first worker while addr_d is still unpaid so it returns reuse of addr_d.
    QVERIFY(wallet_executor.step());
    // Payment arrives before GUI delivery of the same-type reuse.
    model.receiveAddress()->markAddressPaid(addr_d);
    QCoreApplication::processEvents();
    // First worker finished with reuse of addr_d, so completion recheck queued rotation on wallet_executor.
    QCOMPARE(same_type_finished.size(), 0);
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Pending);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(same_type_finished.size(), 1);
    QVERIFY(same_type_finished.first().at(0).toBool());
    QCOMPARE(generated_count->load(), count_before + 3);
    QVERIFY(model.receivingAddress()->address() != addr_d);
    QVERIFY(!model.receivingAddress()->paymentReceived());
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);

    model.beginShutdown();
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::receiveUnlockRetryAndCancelPreserveIntentAndRelock()
{
    ReceiveAddressSettings fixture;
    ManualExecutor wallet_executor;
    ManualExecutor prefs_executor;
    NodeSession node_session{wallet_executor, fixture.node};
    PreferencesStore store{prefs_executor};

    auto wallet_ptr = std::make_unique<FakePasswordWallet>();
    auto* wallet = wallet_ptr.get();
    wallet->encrypted = true;
    wallet->locked = true;
    auto fail_when_unlocked = std::make_shared<std::atomic_bool>(false);
    auto types = std::make_shared<std::vector<OutputType>>();
    wallet->unlock_fn = [wallet](const SecureString& passphrase) -> util::Expected<void, wallet::WalletError> {
        ++wallet->unlock_calls;
        if (std::string(passphrase.begin(), passphrase.end()) != "correct-pass") {
            return util::Unexpected{wallet::WalletError{wallet::WalletErrorCode::PassphraseIncorrect, Untranslated("Incorrect passphrase")}};
        }
        wallet->locked = false;
        return {};
    };
    wallet->get_new_destination_fn = [wallet, fail_when_unlocked, types](OutputType type, const std::string&) -> util::Result<CTxDestination> {
        ++wallet->get_new_destination_calls;
        if (wallet->locked || fail_when_unlocked->load()) {
            return util::Error{Untranslated("keypool empty")};
        }
        types->push_back(type);
        CKey key;
        key.MakeNewKey(true);
        const CPubKey pubkey = key.GetPubKey();
        if (type == OutputType::BECH32) return CTxDestination{WitnessV0KeyHash(pubkey)};
        if (type == OutputType::LEGACY) return CTxDestination{PKHash(pubkey)};
        return CTxDestination{WitnessV1Taproot(XOnlyPubKey(pubkey))};
    };

    auto session = WalletSession::Create(wallet_executor, std::move(wallet_ptr), &node_session);
    WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();

    // 1) Explicit next + bech32 hits exhausted keypool -> NeedsUnlock.
    QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QStringLiteral("bech32")));
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::NeedsUnlock);
    QVERIFY(model.receiveAddress()->needsUnlock());
    QVERIFY(model.receiveAddress()->unlockError().isEmpty());
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(finished.first().at(1).toBool());

    // 2) Wrong passphrase transitions Unlocking -> NeedsUnlock with unlock error.
    QVERIFY(model.receiveAddress()->unlock(QStringLiteral("wrong-pass")));
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Unlocking);
    QVERIFY(model.receiveAddress()->unlocking());
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::NeedsUnlock);
    QVERIFY(model.receiveAddress()->unlockError().contains(QStringLiteral("incorrect")));
    QVERIFY(wallet->locked);

    // 3) Correct passphrase unlocks, preserves explicit bech32 type, and relocks.
    QVERIFY(model.receiveAddress()->unlock(QStringLiteral("correct-pass")));
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Unlocking);
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);
    QVERIFY(!model.receiveAddress()->needsUnlock());
    QVERIFY(model.receiveAddress()->unlockError().isEmpty());
    QVERIFY(wallet->locked);
    QCOMPARE(types->size(), size_t{1});
    QCOMPARE(types->back(), OutputType::BECH32);
    const QString first_addr = model.receivingAddress()->address();
    QVERIFY(!first_addr.isEmpty());

    // 4) Cancelling unlock on a next-address request restores Ready and keeps the existing address.
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QStringLiteral("legacy")));
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::NeedsUnlock);
    model.receiveAddress()->cancelUnlock();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);
    QVERIFY(!model.receiveAddress()->needsUnlock());
    QCOMPARE(model.receivingAddress()->address(), first_addr);

    // 5) Non-unlock error remembers explicit next + legacy for retry().
    wallet->locked = false;
    wallet->encrypted = false;
    fail_when_unlocked->store(true);
    QVERIFY(model.ensureReceivingAddress(/*next=*/true, QStringLiteral("legacy")));
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Error);
    QVERIFY(!model.receiveAddress()->error().isEmpty());
    QVERIFY(!model.receiveAddress()->needsUnlock());

    fail_when_unlocked->store(false);
    QVERIFY(model.receiveAddress()->retry());
    wallet_executor.drain();
    QCoreApplication::processEvents();
    QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);
    QVERIFY(model.receiveAddress()->error().isEmpty());
    QCOMPARE(types->back(), OutputType::LEGACY);
    QVERIFY(model.receivingAddress()->address() != first_addr);

    model.beginShutdown();
    wallet_executor.drain();
    prefs_executor.drain();
    QCoreApplication::processEvents();
}

void WalletQmlModelTests::receivePauseUnloadAndShutdownCancelPendingCleanly()
{
    ReceiveAddressSettings fixture;

    // 1) External unload while waiting for preferences suppresses work and signals.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto calls = std::make_shared<std::atomic_int>(0);
        auto wallet_ptr = std::make_unique<FakePasswordWallet>();
        auto* wallet = wallet_ptr.get();
        wallet->get_new_destination_fn = [calls](OutputType, const std::string&) -> util::Result<CTxDestination> {
            ++(*calls);
            return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet_ptr), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        QCoreApplication::processEvents();

        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress());
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Pending);

        wallet->notifyUnload();
        QCoreApplication::processEvents();
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(!model.available());

        prefs_executor.drain();
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(calls->load(), 0);
        QCOMPARE(finished.size(), 0);

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }

    // 2) External unload while in flight suppresses GUI publication; pause clears NeedsUnlock/Error.
    {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto wallet_ptr = std::make_unique<FakePasswordWallet>();
        auto* wallet = wallet_ptr.get();
        wallet->encrypted = true;
        wallet->locked = true;
        wallet->get_new_destination_fn = [wallet](OutputType, const std::string&) -> util::Result<CTxDestination> {
            if (wallet->locked) return util::Error{Untranslated("keypool empty")};
            return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet_ptr), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();

        // Hit NeedsUnlock, then pause -> clears NeedsUnlock cleanly.
        QVERIFY(model.ensureReceivingAddress());
        wallet_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::NeedsUnlock);

        model.setHistoryRecovery(QStringLiteral("running"), 25);
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(!model.receiveAddress()->needsUnlock());
        QVERIFY(model.receiveAddress()->error().isEmpty());

        // Unpause, start in-flight ensure, unload before GUI delivery -> ignored cleanly.
        model.setHistoryRecovery(QString{}, -1);
        wallet->locked = false;
        QSignalSpy finished{&model, &WalletQmlModel::receivingAddressFinished};
        QVERIFY(model.ensureReceivingAddress());
        QVERIFY(wallet_executor.step());
        wallet->notifyUnload();
        QCoreApplication::processEvents();
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Idle);
        QVERIFY(model.receivingAddress()->address().isEmpty());
        QCOMPARE(finished.size(), 0);

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    }
}

void WalletQmlModelTests::repeatTemplateIgnoresLateAddressAndPreservesDefaultType()
{
    ReceiveAddressSettings fixture;
    auto run_case = [&](bool active_during_repeat) {
        ManualExecutor wallet_executor;
        ManualExecutor prefs_executor;
        NodeSession node_session{wallet_executor, fixture.node};
        PreferencesStore store{prefs_executor};
        auto wallet_ptr = std::make_unique<FakePasswordWallet>();
        auto* wallet = wallet_ptr.get();
        wallet->get_new_destination_fn = [wallet](OutputType type, const std::string& label) -> util::Result<CTxDestination> {
            ++wallet->get_new_destination_calls;
            wallet->new_destination_types.push_back(type);
            wallet->new_destination_labels.push_back(label);
            if (type == OutputType::P2SH_SEGWIT) return DecodeDestination(VALID_MAINNET_P2SH_ADDRESS.toStdString());
            return DecodeDestination(VALID_MAINNET_ADDRESS.toStdString());
        };
        auto session = WalletSession::Create(wallet_executor, std::move(wallet_ptr), &node_session);
        WalletQmlModel model{session, WalletPreferences{session->walletName(), store, &fixture.args}};
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();

        // Save a p2sh-segwit payment request while the wallet default type is legacy.
        model.setDefaultReceiveAddressType(QStringLiteral("legacy"));
        prefs_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("legacy"));

        model.currentPaymentRequest()->setLabel(QStringLiteral("Repeat template"));
        model.currentPaymentRequest()->setAddressType(QStringLiteral("p2sh-segwit"));
        QVERIFY(model.commitPaymentRequest());
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
        QCOMPARE(model.receiveRequests()->count(), 1);
        model.currentPaymentRequest()->clear();

        // Start an in-flight explicit address reservation and hold it before draining.
        const int calls_before_inflight = wallet->get_new_destination_calls;
        QVERIFY(model.receiveAddress()->ensureAddress(/*next=*/true, QString{}));
        QVERIFY(wallet_executor.step()); // Execute old worker before GUI delivery.
        QCOMPARE(wallet->get_new_destination_calls, calls_before_inflight + 1);

        // Repeat the saved p2sh-segwit request while the old reservation is still in flight.
        model.receiveAddress()->setActive(active_during_repeat);
        const int calls_before_repeat = wallet->get_new_destination_calls;
        QVERIFY(model.usePaymentRequestAsTemplate(QStringLiteral("1")));
        QCOMPARE(model.currentPaymentRequest()->addressType(), QStringLiteral("p2sh-segwit"));

        // Drain the stale worker's GUI delivery first; it must not overwrite address or default type.
        QCoreApplication::processEvents();
        if (!active_during_repeat) {
            QCOMPARE(model.receivingAddress()->address(), QString{});
            QCOMPARE(wallet->get_new_destination_calls, calls_before_repeat);
            QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("legacy"));
            model.receiveAddress()->setActive(true);
        }

        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();

        QCOMPARE(wallet->get_new_destination_calls, calls_before_repeat + 1);
        QCOMPARE(wallet->new_destination_types.back(), OutputType::P2SH_SEGWIT);
        QCOMPARE(model.receiveAddress()->status(), ReceiveAddressModel::Status::Ready);
        QCOMPARE(model.receivingAddress()->address(), VALID_MAINNET_P2SH_ADDRESS);
        QCOMPARE(model.receivingAddress()->addressType().toLower(), QStringLiteral("p2sh-segwit"));
        QCOMPARE(model.defaultReceiveAddressType(), QStringLiteral("legacy"));

        model.beginShutdown();
        wallet_executor.drain();
        prefs_executor.drain();
        QCoreApplication::processEvents();
    };

    run_case(/*active_during_repeat=*/true);
    run_case(/*active_during_repeat=*/false);
}

void WalletQmlModelTests::sendDraftSweepsWalletNotifiesOnEffectiveChange()
{
    const QMetaObject* meta = &WalletQmlModel::staticMetaObject;
    QCOMPARE(meta->indexOfProperty("feeEstimateRevision"), -1);
    QCOMPARE(meta->indexOfSignal("feeEstimateRevisionChanged()"), -1);
    const int sweeps_index = meta->indexOfProperty("sendDraftSweepsWallet");
    QVERIFY(sweeps_index >= 0);
    QCOMPARE(meta->property(sweeps_index).notifySignal().name(), QByteArray{"sendDraftSweepsWalletChanged"});

    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{50'000}; };
    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    SetValidRecipient(model);

    auto* recipient = model.sendRecipientList()->currentRecipient();
    QVERIFY(recipient != nullptr);
    recipient->amount()->setSatoshi(49'000);

    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = 0;
        fee = 250;
        CMutableTransaction tx;
        tx.vout.emplace_back(49'000, CScript{});
        tx.vout.emplace_back(750, CScript{});
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    QSignalSpy sweeps_spy{&model, &WalletQmlModel::sendDraftSweepsWalletChanged};
    QSignalSpy fee_spy{&model, &WalletQmlModel::estimatedFeeChanged};
    QVERIFY(!model.sendDraftSweepsWallet());

    // Fee estimate updates that do not change sendDraftSweepsWallet must not emit sendDraftSweepsWalletChanged.
    model.scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QVERIFY(fee_spy.count() > 0);
    QVERIFY(!model.sendDraftSweepsWallet());
    QCOMPARE(sweeps_spy.count(), 0);

    model.setFeeTargetBlocks(2);
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("2.5"));
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QVERIFY(!model.sendDraftSweepsWallet());
    QCOMPARE(sweeps_spy.count(), 0);

    model.beginShutdown();
    executor.drainWithGui();
}

void WalletQmlModelTests::anyEditWhilePreparingIsNotReviewed_data()
{
    QTest::addColumn<QString>("edit");
    for (const char* edit : {"nothing", "address", "note", "added", "custom"}) QTest::newRow(edit) << edit;
}

void WalletQmlModelTests::anyEditWhilePreparingIsNotReviewed()
{
    QFETCH(QString, edit);
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    backend->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    backend->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients, const wallet::CCoinControl&, bool, int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        CMutableTransaction tx;
        for (const auto& recipient : recipients) tx.vout.emplace_back(recipient.nAmount, GetScriptForDestination(recipient.dest));
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };
    const auto address = [](unsigned char seed) {
        return QString::fromStdString(EncodeDestination(WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, seed)}}));
    };
    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    auto* form = model.sendRecipientList();
    SetValidRecipient(model, address(1));
    form->currentRecipient()->amount()->setSatoshi(10'000);
    form->currentRecipient()->setLabel(QStringLiteral("rent"));
    form->add();
    SetValidRecipient(model, address(2));
    form->currentRecipient()->amount()->setSatoshi(20'000);

    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    auto* second = form->currentRecipient();
    if (edit == "address") second->setAddress(address(3));
    if (edit == "note") second->setLabel(QStringLiteral("food"));
    if (edit == "added") form->add();
    if (edit == "custom") model.setCustomFeeEnabled(true);
    executor.drainWithGui();

    QCOMPARE(prepared.count(), 1);
    QCOMPARE(prepared.at(0).at(0).toBool(), edit == "nothing");
    QCOMPARE(model.payment()->currentTransaction() != nullptr, edit == "nothing");
    QCOMPARE(model.payment()->transactionError().isEmpty(), edit == "nothing");
    if (edit == "nothing") {
        const auto reviewed = model.payment()->currentTransaction()->reviewedRecipients();
        QCOMPARE(reviewed.size(), 2);
        QCOMPARE(reviewed.at(0).toMap().value("label").toString(), QStringLiteral("rent"));
        QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{30'000});
    }
    model.beginShutdown();
    executor.drainWithGui();
}

void WalletQmlModelTests::transactionOperationTracksPrepareSendImportBroadcastAndShutdown()
{
    using Op = WalletPayment::TransactionOperation;
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        CMutableTransaction tx;
        tx.vout.emplace_back(10'000, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    executor.drainWithGui();
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);

    QList<Op> observed;
    QObject::connect(model.payment(), &WalletPayment::transactionOperationChanged, &model, [&] {
        observed.append(model.payment()->transactionOperation());
    });
    Op op_during_prepare_finished{Op::Preparing};
    QObject::connect(model.payment(), &WalletPayment::prepareTransactionFinished, &model, [&] {
        op_during_prepare_finished = model.payment()->transactionOperation();
    });
    Op op_during_send_finished{Op::Sending};
    QObject::connect(model.payment(), &WalletPayment::sendTransactionFinished, &model, [&] {
        op_during_send_finished = model.payment()->transactionOperation();
    });
    Op op_during_broadcast_finished{Op::Broadcasting};
    QObject::connect(model.payment(), &WalletPayment::broadcastTransactionFinished, &model, [&] {
        op_during_broadcast_finished = model.payment()->transactionOperation();
    });

    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);
    QVERIFY(!model.payment()->transactionOperationBusy());

    // Prepare transitions Idle -> Preparing -> Idle (Idle before finished signal).
    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    QVERIFY(model.payment()->transactionOperationBusy());

    // Overlapping calls while Preparing are rejected without clobbering state.
    QVERIFY(!model.payment()->importPsbtFromFile(QStringLiteral("/nonexistent.psbt")));
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    QVERIFY(!model.payment()->sendTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    QVERIFY(!model.payment()->broadcastCurrentTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    QCOMPARE(prepared.count(), 0);

    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());
    QCOMPARE(op_during_prepare_finished, Op::Idle);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);
    QVERIFY(!model.payment()->transactionOperationBusy());

    // PreparingWithPassphrase transitions accurately.
    prepared.clear();
    QVERIFY(model.prepareTransactionWithPassphrase(QStringLiteral("pw")));
    QCOMPARE(model.payment()->transactionOperation(), Op::PreparingWithPassphrase);
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Sending transitions Idle -> Sending -> Idle (Idle before finished signal).
    QSignalSpy sent{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Sending);
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(op_during_send_finished, Op::Idle);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // SendingWithPassphrase transitions accurately (re-prepare after the prior send).
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(50'000);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    sent.clear();
    QVERIFY(model.payment()->sendTransactionWithPassphrase(QStringLiteral("pw")));
    QCOMPARE(model.payment()->transactionOperation(), Op::SendingWithPassphrase);
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // ImportingPsbt transitions Idle -> ImportingPsbt -> Idle.
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(QStringLiteral("/nonexistent.psbt")));
    QCOMPARE(model.payment()->transactionOperation(), Op::ImportingPsbt);
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Broadcasting transitions Idle -> Broadcasting -> Idle (Idle before finished signal).
    CKey key1;
    CKey key2;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey()})};
    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
    PartiallySignedTransaction psbt{mtx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
    psbt.inputs[0].witness_script = witness_script;
    FillableSigningProvider provider;
    QVERIFY(provider.AddCScript(witness_script));
    QVERIFY(provider.AddKey(key1));
    QVERIFY(provider.AddKey(key2));
    const auto txdata{PrecomputePSBTData(psbt)};
    QVERIFY(txdata.has_value());
    QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(psbt));
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString psbt_path{temp_dir.filePath(QStringLiteral("complete.psbt"))};
    QFile psbt_file{psbt_path};
    QVERIFY(psbt_file.open(QIODevice::WriteOnly));
    const QByteArray raw_psbt{psbt::SerializePsbtRaw(psbt)};
    QCOMPARE(psbt_file.write(raw_psbt), raw_psbt.size());
    psbt_file.close();

    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(psbt_path));
    QCOMPARE(model.payment()->transactionOperation(), Op::ImportingPsbt);
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    QSignalSpy broadcast{model.payment(), &WalletPayment::broadcastTransactionFinished};
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Broadcasting);
    QVERIFY(!model.payment()->broadcastCurrentTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Broadcasting);
    QVERIFY(!model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Broadcasting);
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 2);
    QVERIFY(!broadcast.at(0).at(0).toBool());
    QVERIFY(broadcast.at(1).at(0).toBool());
    QCOMPARE(op_during_broadcast_finished, Op::Idle);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Shutdown resets an in-flight operation back to Idle.
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.beginShutdown();
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);
    QVERIFY(!model.payment()->transactionOperationBusy());
    executor.drainWithGui();

    QCOMPARE(observed.front(), Op::Preparing);
    QVERIFY(observed.contains(Op::PreparingWithPassphrase));
    QVERIFY(observed.contains(Op::Sending));
    QVERIFY(observed.contains(Op::SendingWithPassphrase));
    QVERIFY(observed.contains(Op::ImportingPsbt));
    QVERIFY(observed.contains(Op::Broadcasting));
}

void WalletQmlModelTests::prepareTransactionRejectsFormEditWhileInFlight()
{
    using Op = WalletPayment::TransactionOperation;
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        CMutableTransaction tx;
        for (const auto& rec : recipients) {
            tx.vout.emplace_back(rec.nAmount, GetScriptForDestination(rec.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    executor.drainWithGui();
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);

    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);

    // Edit recipient amount while prepare is in flight.
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(20'000);
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(!prepared.last().at(0).toBool());
    QCOMPARE(prepared.last().at(2).toString(), QStringLiteral("The payment was changed while it was being prepared. Review it again."));
    QCOMPARE(model.payment()->currentTransaction(), nullptr);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Add a second recipient, start prepare, then remove it while in flight.
    prepared.clear();
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    model.sendRecipientList()->add();
    CKey second_key;
    second_key.MakeNewKey(/*fCompressed=*/true);
    const QString second_address = QString::fromStdString(EncodeDestination(PKHash{second_key.GetPubKey()}));
    model.sendRecipientList()->currentRecipient()->setAddress(second_address);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(15'000);
    QVERIFY(model.sendRecipientList()->allValid());

    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.sendRecipientList()->removeAt(1);
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(!prepared.last().at(0).toBool());
    QCOMPARE(prepared.last().at(2).toString(), QStringLiteral("The payment was changed while it was being prepared. Review it again."));
    QCOMPARE(model.payment()->currentTransaction(), nullptr);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Changing fee target while prepare is in flight rejects the stale review.
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.setFeeTargetBlocks(2);
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(!prepared.last().at(0).toBool());
    QCOMPARE(prepared.last().at(2).toString(), QStringLiteral("The payment was changed while it was being prepared. Review it again."));
    QCOMPARE(model.payment()->currentTransaction(), nullptr);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // Changing selected coins while prepare is in flight rejects the stale review.
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.selectCoin(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(!prepared.last().at(0).toBool());
    QCOMPARE(prepared.last().at(2).toString(), QStringLiteral("The payment was changed while it was being prepared. Review it again."));
    QCOMPARE(model.payment()->currentTransaction(), nullptr);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // With custom fee enabled, changing feeTargetBlocks alone does not reject the review
    // (so background target inference from setCustomFeeRate() cannot invalidate it).
    model.clearSelectedCoins();
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("2.5"));
    executor.drainWithGui();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.setFeeTargetBlocks(10);
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    // With custom fee enabled, changing customFeeRate mid-prepare rejects the stale review.
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Preparing);
    model.setCustomFeeRate(QStringLiteral("5.0"));
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(!prepared.last().at(0).toBool());
    QCOMPARE(prepared.last().at(2).toString(), QStringLiteral("The payment was changed while it was being prepared. Review it again."));
    QCOMPARE(model.payment()->transactionOperation(), Op::Idle);

    model.beginShutdown();
    executor.drainWithGui();
}

void WalletQmlModelTests::sendTransactionClearsMatchingDraftInModelWithoutUi()
{
    using Op = WalletPayment::TransactionOperation;
    class DraftTestWallet final : public ReviewMockWallet
    {
    public:
        std::atomic_bool private_keys_disabled{false};
        std::function<interfaces::WalletTx(const Txid&, interfaces::WalletTxStatus&, bool&)> get_wallet_tx_details_fn;
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;

        bool privateKeysDisabled() override { return private_keys_disabled.load(); }

        interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&, std::vector<std::string>&, bool& in_mempool, int&) override
        {
            if (get_wallet_tx_details_fn) return get_wallet_tx_details_fn(txid, status, in_mempool);
            return {};
        }
        bool txinIsMine(const CTxIn& txin) override
        {
            return txin_is_mine_fn ? txin_is_mine_fn(txin) : ReviewMockWallet::txinIsMine(txin);
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
    };
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<DraftTestWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] {
        interfaces::Wallet::CoinsList coins;
        coins[PKHash{}].emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0},
                                     interfaces::WalletTxOut{CTxOut{20 * COIN, GetScriptForDestination(PKHash{})}, 0, 1, false});
        return coins;
    };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->get_new_destination_fn = [](OutputType, const std::string&) {
        return DecodeDestination(VALID_REGTEST_ADDRESS.toStdString());
    };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 250;
        CMutableTransaction tx;
        for (const auto& rec : recipients) {
            tx.vout.emplace_back(rec.nAmount, GetScriptForDestination(rec.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    executor.drainWithGui();

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const auto make_psbt_file = [&](QString& out_path, const QString& name, const CAmount amount, const uint32_t vout,
                                    const bool sign_complete) {
        CKey key1;
        CKey key2;
        key1.MakeNewKey(true);
        key2.MakeNewKey(true);
        const CScript witness_script{GetScriptForMultisig(2, {key1.GetPubKey(), key2.GetPubKey()})};
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), vout});
        mtx.vout.emplace_back(amount, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{amount + 500, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
        psbt.inputs[0].witness_script = witness_script;
        FillableSigningProvider provider;
        QVERIFY(provider.AddCScript(witness_script));
        QVERIFY(provider.AddKey(key1));
        QVERIFY(provider.AddKey(key2));
        if (sign_complete) {
            const auto txdata{PrecomputePSBTData(psbt)};
            QVERIFY(txdata.has_value());
            QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{}).has_value());
            QVERIFY(FinalizePSBT(psbt));
        }
        out_path = temp_dir.filePath(name);
        QFile psbt_file{out_path};
        QVERIFY(psbt_file.open(QIODevice::WriteOnly));
        const QByteArray raw_psbt{psbt::SerializePsbtRaw(psbt)};
        QCOMPARE(psbt_file.write(raw_psbt), raw_psbt.size());
        psbt_file.close();
    };

    // 1. Completing a send without any UI clears matching recipients and selected coins.
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    const COutPoint selected_coin{Txid::FromUint256(uint256::ONE), 0};
    model.selectCoin(selected_coin);
    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    QSignalSpy sent{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Sending);
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->count(), 1);
    QVERIFY(model.sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});
    QVERIFY(model.listSelectedCoins().empty());

    // 2. Editing the form while the send is in flight preserves the newer draft and selected coin.
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    model.selectCoin(selected_coin);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    QCOMPARE(model.payment()->transactionOperation(), Op::Sending);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(20'000);
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    // 3. Importing, broadcasting, and discarding a broadcastable PSBT leave an existing Send draft
    //    (including maximumRecipient, recipient fields, and selected coins) completely untouched.
    model.useMaximum();
    QVERIFY(model.maximumRecipient() != nullptr);
    QString psbt_path;
    make_psbt_file(psbt_path, QStringLiteral("complete.psbt"), 1'500, 1, /*sign_complete=*/true);
    QVERIFY(!psbt_path.isEmpty());
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.maximumRecipient() != nullptr);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'500});
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    QSignalSpy broadcast{model.payment(), &WalletPayment::broadcastTransactionFinished};
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    QVERIFY(model.maximumRecipient() != nullptr);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    model.payment()->discardCurrentTransaction();
    QVERIFY(model.maximumRecipient() != nullptr);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});
    model.clearMaximum();

    // 4. Sending an imported WalletCanSign PSBT leaves an unrelated Send draft and selected coins untouched.
    FillableSigningProvider psbt_provider;
    QString unsigned_psbt_path;
    {
        CKey single_key;
        single_key.MakeNewKey(true);
        const WitnessV0KeyHash p2wpkh{single_key.GetPubKey().GetID()};
        const COutPoint owned_outpoint{Txid::FromUint256(uint256::ONE), 2};
        CMutableTransaction mtx;
        mtx.vin.emplace_back(owned_outpoint);
        mtx.vout.emplace_back(1'800, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{2'300, GetScriptForDestination(p2wpkh)};
        QVERIFY(psbt_provider.AddKey(single_key));
        unsigned_psbt_path = temp_dir.filePath(QStringLiteral("unsigned.psbt"));
        QFile psbt_file{unsigned_psbt_path};
        QVERIFY(psbt_file.open(QIODevice::WriteOnly));
        const QByteArray raw_psbt{psbt::SerializePsbtRaw(psbt)};
        QCOMPARE(psbt_file.write(raw_psbt), raw_psbt.size());
        psbt_file.close();
    }
    const COutPoint owned_outpoint{Txid::FromUint256(uint256::ONE), 2};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) { return txin.prevout == owned_outpoint; };
    wallet->fill_psbt_fn = [&psbt_provider](const common::PSBTFillOptions& options,
                                            size_t* n_signed,
                                            PartiallySignedTransaction& psbt,
                                            bool& complete) -> std::optional<common::PSBTError> {
        if (!options.sign) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        }
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(psbt_provider, psbt, 0, &*txdata, /*options=*/{})) {
            return common::PSBTError::MISSING_INPUTS;
        }
        if (n_signed) *n_signed = 1;
        complete = true;
        return std::nullopt;
    };
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(unsigned_psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);
    QVERIFY(model.payment()->currentTransactionCanSend());
    QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), CAmount{1'800});
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    model.payment()->discardCurrentTransaction();
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    // 5. Recoverable pre-commit failure on an ordinary Send retains draft identity so
    //    retrying without re-preparing clears the matching draft and selected coin.
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    wallet->private_keys_disabled.store(true);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(!sent.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{10'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    wallet->private_keys_disabled.store(false);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QVERIFY(model.sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});
    QVERIFY(model.listSelectedCoins().empty());

    // 6. Editing while a Send is in flight preserves the newer draft on completion.
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(12'000);
    model.selectCoin(selected_coin);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(25'000);
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{25'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    // 7. Importing and broadcasting a finalized, externally funded PSBT above the wallet's balance
    //    (including after a prepared ordinary Send) operates independently and leaves Send untouched.
    wallet->get_wallet_tx_details_fn = {};
    QString external_large_psbt_path;
    make_psbt_file(external_large_psbt_path, QStringLiteral("external_large.psbt"), 25 * COIN, 3, /*sign_complete=*/true);
    QVERIFY(!external_large_psbt_path.isEmpty());
    QCOMPARE(model.balanceSatoshi(), 10 * COIN);
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(external_large_psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    QCOMPARE(model.payment()->currentTransaction()->amountAmount()->satoshi(), 25 * COIN);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{25'000});

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string& err) {
        err = "temporary mempool error";
        return node::TransactionError::MEMPOOL_REJECTED;
    };
    broadcast.clear();
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(!broadcast.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{25'000});

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    broadcast.clear();
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{25'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    model.payment()->discardCurrentTransaction();
    QCOMPARE(model.sendRecipientList()->currentRecipient()->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{25'000});
    QCOMPARE(model.listSelectedCoins().size(), size_t{1});

    // 8. A balance drop between capture and send completion still clears the unchanged sent draft.
    wallet->get_wallet_tx_details_fn = [](const Txid&, interfaces::WalletTxStatus& status, bool& in_mempool) {
        status.depth_in_main_chain = 0;
        in_mempool = true;
        interfaces::WalletTx wtx{};
        wtx.tx = MakeTransactionRef(CMutableTransaction{});
        return wtx;
    };
    SetValidRecipient(model, VALID_REGTEST_ADDRESS);
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
    QVERIFY(model.sendRecipientList()->currentRecipient()->isValid());
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    wallet->get_balance_fn = [] { return CAmount{5'000}; };
    Q_EMIT model.walletSession()->statusChanged();
    executor.drainWithGui();
    QCOMPARE(model.balanceSatoshi(), CAmount{5'000});
    QVERIFY(!model.sendRecipientList()->currentRecipient()->isValid());

    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QVERIFY(model.sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{0});
    QVERIFY(model.listSelectedCoins().empty());

    model.beginShutdown();
    executor.drainWithGui();
}

void WalletQmlModelTests::psbtReviewOperationsLeaveSendDraftUntouched_data()
{
    QTest::addColumn<QString>("draft_kind");
    QTest::newRow("empty") << QStringLiteral("empty");
    QTest::newRow("valid-payment") << QStringLiteral("valid");
    QTest::newRow("invalid-or-incomplete") << QStringLiteral("invalid");
    QTest::newRow("multiple-recipients") << QStringLiteral("multiple");
    QTest::newRow("send-max") << QStringLiteral("send_max");
    QTest::newRow("custom-fee") << QStringLiteral("custom_fee");
    QTest::newRow("explicit-coin-selection") << QStringLiteral("coin_selection");
    QTest::newRow("exceeds-balance") << QStringLiteral("exceeds_balance");
}

void WalletQmlModelTests::psbtReviewOperationsLeaveSendDraftUntouched()
{
    QFETCH(QString, draft_kind);

    class PsbtIndependenceWallet final : public ReviewMockWallet
    {
    public:
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        std::function<interfaces::WalletTx(const Txid&, interfaces::WalletTxStatus&, bool&)> get_wallet_tx_details_fn;

        bool txinIsMine(const CTxIn& txin) override
        {
            return txin_is_mine_fn ? txin_is_mine_fn(txin) : ReviewMockWallet::txinIsMine(txin);
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&, std::vector<std::string>&, bool& in_mempool, int&) override
        {
            if (get_wallet_tx_details_fn) return get_wallet_tx_details_fn(txid, status, in_mempool);
            return {};
        }
    };

    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<PsbtIndependenceWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    executor.drainWithGui();

    // Prepare the Send draft state for this data row.
    const COutPoint coin_a{Txid::FromUint256(uint256::ONE), 10};
    CKey second_key;
    second_key.MakeNewKey(/*fCompressed=*/true);
    const QString second_address = QString::fromStdString(EncodeDestination(PKHash{second_key.GetPubKey()}));

    if (draft_kind == QStringLiteral("valid")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(VALID_REGTEST_ADDRESS);
        rec->setLabel(QStringLiteral("Rent"));
        rec->setMessage(QStringLiteral("January"));
        rec->amount()->setSatoshi(50'000);
    } else if (draft_kind == QStringLiteral("invalid")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(QStringLiteral("not-an-address"));
        rec->setLabel(QStringLiteral("Half typed"));
        rec->amount()->setSatoshi(0);
    } else if (draft_kind == QStringLiteral("multiple")) {
        auto* first = model.sendRecipientList()->currentRecipient();
        first->setAddress(VALID_REGTEST_ADDRESS);
        first->setLabel(QStringLiteral("Alice"));
        first->amount()->setSatoshi(25'000);
        model.sendRecipientList()->add();
        auto* second = model.sendRecipientList()->currentRecipient();
        second->setAddress(second_address);
        second->setLabel(QStringLiteral("Bob"));
        second->amount()->setSatoshi(75'000);
    } else if (draft_kind == QStringLiteral("send_max")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(VALID_REGTEST_ADDRESS);
        rec->setLabel(QStringLiteral("Sweep"));
        model.useMaximum();
        QVERIFY(model.maximumRecipient() == rec);
    } else if (draft_kind == QStringLiteral("custom_fee")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(VALID_REGTEST_ADDRESS);
        rec->amount()->setSatoshi(30'000);
        model.setCustomFeeEnabled(true);
        model.setCustomFeeRate(QStringLiteral("4.5"));
    } else if (draft_kind == QStringLiteral("coin_selection")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(VALID_REGTEST_ADDRESS);
        rec->amount()->setSatoshi(40'000);
        model.selectCoin(coin_a);
    } else if (draft_kind == QStringLiteral("exceeds_balance")) {
        auto* rec = model.sendRecipientList()->currentRecipient();
        rec->setAddress(VALID_REGTEST_ADDRESS);
        rec->amount()->setSatoshi(25 * COIN);
    }
    executor.drainWithGui();

    // Record exact Send state before any PSBT operation.
    struct RecordedRecipient {
        QString address;
        QString label;
        QString message;
        CAmount amount{0};
        bool operator==(const RecordedRecipient&) const = default;
    };
    const auto read_recipients = [&model]() {
        std::vector<RecordedRecipient> entries;
        for (const auto* rec : model.sendRecipientList()->recipients()) {
            entries.push_back({rec->address()->address(), rec->label(), rec->message(), rec->amount()->satoshi()});
        }
        return entries;
    };
    const auto expected_recipients = read_recipients();
    const int expected_current_index = model.sendRecipientList()->currentIndex();
    const SendRecipient* expected_max_recipient = model.maximumRecipient();
    const auto expected_selected_coins = model.listSelectedCoins();
    const bool expected_custom_fee_enabled = model.customFeeEnabled();
    const QString expected_custom_fee_rate = model.customFeeRate();
    const unsigned int expected_target_blocks = model.feeTargetBlocks();

    // Watch all Send draft signals: none may fire (catches clear-and-restore implementations).
    auto* list = model.sendRecipientList();
    QSignalSpy spy_rows_inserted{list, &QAbstractItemModel::rowsInserted};
    QSignalSpy spy_rows_removed{list, &QAbstractItemModel::rowsRemoved};
    QSignalSpy spy_model_reset{list, &QAbstractItemModel::modelReset};
    QSignalSpy spy_data_changed{list, &QAbstractItemModel::dataChanged};
    QSignalSpy spy_list_cleared{list, &SendRecipientsListModel::listCleared};
    QSignalSpy spy_total_changed{list, &SendRecipientsListModel::totalAmountChanged};
    QSignalSpy spy_index_changed{list, &SendRecipientsListModel::currentIndexChanged};
    QSignalSpy spy_max_changed{&model, &WalletQmlModel::maximumRecipientChanged};
    QSignalSpy spy_custom_fee_enabled{&model, &WalletQmlModel::customFeeEnabledChanged};
    QSignalSpy spy_custom_fee_rate{&model, &WalletQmlModel::customFeeRateChanged};
    QSignalSpy spy_target_blocks{&model, &WalletQmlModel::feeTargetBlocksChanged};

    const auto verify_send_untouched = [&] {
        QCOMPARE(read_recipients(), expected_recipients);
        QCOMPARE(model.sendRecipientList()->currentIndex(), expected_current_index);
        QCOMPARE(model.maximumRecipient(), expected_max_recipient);
        QCOMPARE(model.listSelectedCoins(), expected_selected_coins);
        QCOMPARE(model.customFeeEnabled(), expected_custom_fee_enabled);
        QCOMPARE(model.customFeeRate(), expected_custom_fee_rate);
        QCOMPARE(model.feeTargetBlocks(), expected_target_blocks);
        QCOMPARE(spy_rows_inserted.count(), 0);
        QCOMPARE(spy_rows_removed.count(), 0);
        QCOMPARE(spy_model_reset.count(), 0);
        QCOMPARE(spy_data_changed.count(), 0);
        QCOMPARE(spy_list_cleared.count(), 0);
        QCOMPARE(spy_total_changed.count(), 0);
        QCOMPARE(spy_index_changed.count(), 0);
        QCOMPARE(spy_max_changed.count(), 0);
        QCOMPARE(spy_custom_fee_enabled.count(), 0);
        QCOMPARE(spy_custom_fee_rate.count(), 0);
        QCOMPARE(spy_target_blocks.count(), 0);
    };

    // Build test PSBT files: malformed, broadcastable finalized, and WalletCanSign unsigned.
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    const QString malformed_path = temp_dir.filePath(QStringLiteral("malformed.psbt"));
    {
        QFile f{malformed_path};
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a psbt");
    }

    const QString broadcast_psbt_path = temp_dir.filePath(QStringLiteral("broadcast.psbt"));
    {
        CKey k1;
        CKey k2;
        k1.MakeNewKey(true);
        k2.MakeNewKey(true);
        const CScript witness_script{GetScriptForMultisig(2, {k1.GetPubKey(), k2.GetPubKey()})};
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
        mtx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{2'000, GetScriptForDestination(WitnessV0ScriptHash(witness_script))};
        psbt.inputs[0].witness_script = witness_script;
        FillableSigningProvider provider;
        QVERIFY(provider.AddCScript(witness_script));
        QVERIFY(provider.AddKey(k1));
        QVERIFY(provider.AddKey(k2));
        const auto txdata{PrecomputePSBTData(psbt)};
        QVERIFY(txdata.has_value());
        QVERIFY(SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{}).has_value());
        QVERIFY(FinalizePSBT(psbt));
        QCOMPARE(psbt::SavePsbtToFile(psbt, broadcast_psbt_path), QString{});
    }

    FillableSigningProvider sign_provider;
    const COutPoint owned_outpoint{Txid::FromUint256(uint256::ONE), 2};
    const QString signable_psbt_path = temp_dir.filePath(QStringLiteral("signable.psbt"));
    {
        CKey single_key;
        single_key.MakeNewKey(true);
        const WitnessV0KeyHash p2wpkh{single_key.GetPubKey().GetID()};
        CMutableTransaction mtx;
        mtx.vin.emplace_back(owned_outpoint);
        mtx.vout.emplace_back(1'800, GetScriptForDestination(DecodeDestination(VALID_REGTEST_ADDRESS.toStdString())));
        PartiallySignedTransaction psbt{mtx, /*version=*/2};
        psbt.inputs[0].witness_utxo = CTxOut{2'300, GetScriptForDestination(p2wpkh)};
        QVERIFY(sign_provider.AddKey(single_key));
        QCOMPARE(psbt::SavePsbtToFile(psbt, signable_psbt_path), QString{});
    }

    // 1. Failed import.
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(malformed_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::PsbtUnsupported);
    verify_send_untouched();

    // 2. Successful import + successful export + failed export + cancel review.
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(broadcast_psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    verify_send_untouched();

    QSignalSpy saved{model.payment(), &WalletPayment::psbtSaveFinished};
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(temp_dir.filePath(QStringLiteral("exported.psbt"))));
    executor.drainWithGui();
    QCOMPARE(saved.count(), 1);
    QVERIFY(saved.last().at(0).toString().isEmpty());
    verify_send_untouched();

    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(temp_dir.filePath(QStringLiteral("missing_dir/exported.psbt"))));
    executor.drainWithGui();
    QCOMPARE(saved.count(), 1);
    QVERIFY(!saved.last().at(0).toString().isEmpty());
    verify_send_untouched();

    model.payment()->discardCurrentTransaction();
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    verify_send_untouched();

    // 3. Re-import broadcastable PSBT -> failed broadcast -> retry successful broadcast -> discard.
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(broadcast_psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    verify_send_untouched();

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string& err) {
        err = "temporary mempool error";
        return node::TransactionError::MEMPOOL_REJECTED;
    };
    QSignalSpy broadcast{model.payment(), &WalletPayment::broadcastTransactionFinished};
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(!broadcast.last().at(0).toBool());
    verify_send_untouched();

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    broadcast.clear();
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    verify_send_untouched();

    model.payment()->discardCurrentTransaction();
    verify_send_untouched();

    // 4. Import WalletCanSign PSBT -> failed signing -> retry successful signing -> discard.
    std::atomic_bool allow_sign{false};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) { return txin.prevout == owned_outpoint; };
    wallet->fill_psbt_fn = [&sign_provider, &allow_sign](const common::PSBTFillOptions& options,
                                                         size_t* n_signed,
                                                         PartiallySignedTransaction& psbt,
                                                         bool& complete) -> std::optional<common::PSBTError> {
        if (!options.sign) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        }
        if (!allow_sign.load()) return common::PSBTError::EXTERNAL_SIGNER_FAILED;
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(sign_provider, psbt, 0, &*txdata, /*options=*/{})) {
            return common::PSBTError::MISSING_INPUTS;
        }
        if (n_signed) *n_signed = 1;
        complete = true;
        return std::nullopt;
    };
    wallet->get_wallet_tx_details_fn = [](const Txid&, interfaces::WalletTxStatus& status, bool& in_mempool) {
        status.depth_in_main_chain = 0;
        in_mempool = true;
        interfaces::WalletTx wtx{};
        wtx.tx = MakeTransactionRef(CMutableTransaction{});
        return wtx;
    };

    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(signable_psbt_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);
    verify_send_untouched();

    QSignalSpy sent{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(!sent.last().at(0).toBool());
    verify_send_untouched();

    allow_sign.store(true);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    verify_send_untouched();

    model.payment()->discardCurrentTransaction();
    verify_send_untouched();

    model.beginShutdown();
    executor.drainWithGui();
}

void WalletQmlModelTests::savedPsbtClearedWhenSentOrBroadcastUnlessDraftEdited()
{
    class SavedPsbtMockWallet final : public ReviewMockWallet
    {
    public:
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        std::function<interfaces::WalletTx(const Txid&, interfaces::WalletTxStatus&, bool&)> get_wallet_tx_details_fn;

        bool txinIsMine(const CTxIn& txin) override
        {
            return txin_is_mine_fn ? txin_is_mine_fn(txin) : ReviewMockWallet::txinIsMine(txin);
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&, std::vector<std::string>&, bool& in_mempool, int&) override
        {
            if (get_wallet_tx_details_fn) return get_wallet_tx_details_fn(txid, status, in_mempool);
            return {};
        }
    };

    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<SavedPsbtMockWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->get_wallet_tx_details_fn = [](const Txid&, interfaces::WalletTxStatus& status, bool& in_mempool) {
        status.depth_in_main_chain = 0;
        in_mempool = true;
        interfaces::WalletTx wtx{};
        wtx.tx = MakeTransactionRef(CMutableTransaction{});
        return wtx;
    };

    CKey p2pkh_key;
    p2pkh_key.MakeNewKey(/*fCompressed=*/true);
    const PKHash p2pkh_dest{p2pkh_key.GetPubKey()};
    const CScript p2pkh_script{GetScriptForDestination(p2pkh_dest)};
    const COutPoint input_outpoint{Txid::FromUint256(uint256::ONE), 0};
    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 99});
    parent_tx.vout.emplace_back(100'000, p2pkh_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint legacy_outpoint{parent_ref->GetHash(), 0};

    FillableSigningProvider provider;
    QVERIFY(provider.AddKey(p2pkh_key));

    wallet->txin_is_mine_fn = [input_outpoint, legacy_outpoint](const CTxIn& txin) {
        return txin.prevout == input_outpoint || txin.prevout == legacy_outpoint;
    };

    COutPoint active_outpoint{input_outpoint};
    wallet->create_transaction_fn = [&active_outpoint](const std::vector<wallet::CRecipient>&,
                                                       const wallet::CCoinControl&,
                                                       bool,
                                                       int& change_pos,
                                                       CAmount& fee) -> util::Result<CTransactionRef> {
        CMutableTransaction mtx;
        mtx.version = 2;
        mtx.vin.emplace_back(active_outpoint);
        change_pos = -1;
        fee = 1'000;
        return MakeTransactionRef(std::move(mtx));
    };
    wallet->fill_psbt_fn = [&provider, &parent_ref](const common::PSBTFillOptions& options,
                                                    size_t* n_signed,
                                                    PartiallySignedTransaction& psbt,
                                                    bool& complete) -> std::optional<common::PSBTError> {
        if (!psbt.inputs.empty()) {
            const auto utx{psbt.GetUnsignedTx()};
            if (utx && utx->vin[0].prevout.hash == parent_ref->GetHash()) {
                psbt.inputs[0].non_witness_utxo = parent_ref;
            }
        }
        if (!options.sign) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        }
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{})) {
            return common::PSBTError::MISSING_INPUTS;
        }
        if (n_signed) *n_signed = 1;
        complete = true;
        return std::nullopt;
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    // 1. Prepare Send draft -> save PSBT -> close review -> import -> sendTransaction() clears matching draft.
    active_outpoint = legacy_outpoint;
    auto* rec = model.sendRecipientList()->currentRecipient();
    rec->setAddress(VALID_REGTEST_ADDRESS);
    rec->amount()->setSatoshi(50'000);
    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    const QString psbt_path_1{temp_dir.filePath(QStringLiteral("saved-1.psbt"))};
    QSignalSpy saved{model.payment(), &WalletPayment::psbtSaveFinished};
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(psbt_path_1));
    executor.drainWithGui();
    QCOMPARE(saved.count(), 1);
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(psbt_path_1));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);

    QSignalSpy sent{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    rec = model.sendRecipientList()->currentRecipient();
    QVERIFY(rec->address()->address().isEmpty());
    QCOMPARE(rec->amount()->satoshi(), CAmount{0});

    // 2. Legacy P2PKH tx (signed txid != unsigned txid): failed broadcast preserves entry; retry clears matching draft.
    rec->setAddress(VALID_REGTEST_ADDRESS);
    rec->amount()->setSatoshi(60'000);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());
    const Txid unsigned_txid = model.payment()->currentTransaction()->getWtx()->GetHash();

    const QString unsigned_path_2{temp_dir.filePath(QStringLiteral("saved-2-unsigned.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(unsigned_path_2));
    executor.drainWithGui();
    QCOMPARE(saved.count(), 1);
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    // Sign and finalize externally so the broadcast tx has a non-empty scriptSig and a different txid.
    QFile f2{unsigned_path_2};
    QVERIFY(f2.open(QIODevice::ReadOnly));
    const QByteArray raw_2{f2.readAll()};
    f2.close();
    auto decoded_2{DecodeRawPSBT(std::span<const std::byte>{reinterpret_cast<const std::byte*>(raw_2.constData()), static_cast<size_t>(raw_2.size())})};
    QVERIFY2(decoded_2.has_value(), util::ErrorString(decoded_2).original.c_str());
    PartiallySignedTransaction signed_psbt{std::move(*decoded_2)};
    const auto txdata{PrecomputePSBTData(signed_psbt)};
    QVERIFY(txdata.has_value());
    QVERIFY(SignPSBTInput(provider, signed_psbt, 0, &*txdata, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(signed_psbt));
    CMutableTransaction finalized_tx;
    QVERIFY(FinalizeAndExtractPSBT(signed_psbt, finalized_tx));
    QVERIFY(!finalized_tx.vin[0].scriptSig.empty());
    QVERIFY(CTransaction{finalized_tx}.GetHash() != unsigned_txid);
    const QString signed_path_2{WritePsbt(signed_psbt, temp_dir, QStringLiteral("saved-2-signed.psbt"))};
    QVERIFY(!signed_path_2.isEmpty());

    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(signed_path_2));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string& err) {
        err = "temporary failure";
        return node::TransactionError::MEMPOOL_REJECTED;
    };
    QSignalSpy broadcast{model.payment(), &WalletPayment::broadcastTransactionFinished};
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(!broadcast.last().at(0).toBool());
    QCOMPARE(rec->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(rec->amount()->satoshi(), CAmount{60'000});

    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) {
        return node::TransactionError::OK;
    };
    broadcast.clear();
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    rec = model.sendRecipientList()->currentRecipient();
    QVERIFY(rec->address()->address().isEmpty());
    QCOMPARE(rec->amount()->satoshi(), CAmount{0});

    // 3. Edited Send draft survives broadcast of the previously saved PSBT.
    rec->setAddress(VALID_REGTEST_ADDRESS);
    rec->amount()->setSatoshi(70'000);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());

    const QString unsigned_path_3{temp_dir.filePath(QStringLiteral("saved-3-unsigned.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(unsigned_path_3));
    executor.drainWithGui();
    QCOMPARE(saved.count(), 1);
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    rec->amount()->setSatoshi(80'000);
    QFile f3{unsigned_path_3};
    QVERIFY(f3.open(QIODevice::ReadOnly));
    const QByteArray raw_3{f3.readAll()};
    f3.close();
    auto decoded_3{DecodeRawPSBT(std::span<const std::byte>{reinterpret_cast<const std::byte*>(raw_3.constData()), static_cast<size_t>(raw_3.size())})};
    QVERIFY2(decoded_3.has_value(), util::ErrorString(decoded_3).original.c_str());
    PartiallySignedTransaction signed_psbt_3{std::move(*decoded_3)};
    const auto txdata_3{PrecomputePSBTData(signed_psbt_3)};
    QVERIFY(txdata_3.has_value());
    QVERIFY(SignPSBTInput(provider, signed_psbt_3, 0, &*txdata_3, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(signed_psbt_3));
    const QString signed_path_3{WritePsbt(signed_psbt_3, temp_dir, QStringLiteral("saved-3-signed.psbt"))};
    QVERIFY(!signed_path_3.isEmpty());

    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(signed_path_3));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    broadcast.clear();
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    QCOMPARE(rec->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(rec->amount()->satoshi(), CAmount{80'000});

    // 4. Multiple exports of the same originating draft (producing different unsigned txids)
    //    are both tracked under one entry; broadcasting either clears the matching draft.
    rec->setAddress(VALID_REGTEST_ADDRESS);
    rec->amount()->setSatoshi(90'000);
    active_outpoint = legacy_outpoint;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    const QString multi_path_a{temp_dir.filePath(QStringLiteral("multi-a.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(multi_path_a));
    executor.drainWithGui();
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    CMutableTransaction parent_tx_b;
    parent_tx_b.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 100});
    parent_tx_b.vout.emplace_back(120'000, p2pkh_script);
    const CTransactionRef parent_ref_b{MakeTransactionRef(parent_tx_b)};
    const COutPoint legacy_outpoint_b{parent_ref_b->GetHash(), 0};
    wallet->txin_is_mine_fn = [input_outpoint, legacy_outpoint, legacy_outpoint_b](const CTxIn& txin) {
        return txin.prevout == input_outpoint || txin.prevout == legacy_outpoint || txin.prevout == legacy_outpoint_b;
    };
    wallet->fill_psbt_fn = [&provider, &parent_ref, &parent_ref_b](const common::PSBTFillOptions& options,
                                                                   size_t* n_signed,
                                                                   PartiallySignedTransaction& psbt,
                                                                   bool& complete) -> std::optional<common::PSBTError> {
        if (!psbt.inputs.empty()) {
            const auto utx{psbt.GetUnsignedTx()};
            if (utx && utx->vin[0].prevout.hash == parent_ref->GetHash()) {
                psbt.inputs[0].non_witness_utxo = parent_ref;
            } else if (utx && utx->vin[0].prevout.hash == parent_ref_b->GetHash()) {
                psbt.inputs[0].non_witness_utxo = parent_ref_b;
            }
        }
        if (!options.sign) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        }
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(provider, psbt, 0, &*txdata, /*options=*/{})) {
            return common::PSBTError::MISSING_INPUTS;
        }
        if (n_signed) *n_signed = 1;
        complete = true;
        return std::nullopt;
    };

    active_outpoint = legacy_outpoint_b;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    const QString multi_path_b{temp_dir.filePath(QStringLiteral("multi-b.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(multi_path_b));
    executor.drainWithGui();
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    // Import and send the FIRST export (multi_path_a) -> clears the matching draft.
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(multi_path_a));
    executor.drainWithGui();
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QVERIFY(sent.last().at(0).toBool());
    rec = model.sendRecipientList()->currentRecipient();
    QVERIFY(rec->address()->address().isEmpty());
    QCOMPARE(rec->amount()->satoshi(), CAmount{0});

    // 5. Preparing a newer distinct draft releases the older tracked saved PSBT draft.
    rec->setAddress(VALID_REGTEST_ADDRESS);
    rec->amount()->setSatoshi(55'000);
    active_outpoint = legacy_outpoint;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    const QString old_draft_path{temp_dir.filePath(QStringLiteral("old-draft.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(old_draft_path));
    executor.drainWithGui();
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();

    rec->amount()->setSatoshi(65'000);
    active_outpoint = legacy_outpoint_b;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    model.payment()->discardCurrentTransaction();

    QSignalSpy draft_sent_spy{model.payment(), &WalletPayment::draftSent};
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(old_draft_path));
    executor.drainWithGui();
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(draft_sent_spy.count(), 0);
    rec = model.sendRecipientList()->currentRecipient();
    QCOMPARE(rec->address()->address(), VALID_REGTEST_ADDRESS);
    QCOMPARE(rec->amount()->satoshi(), CAmount{65'000});

    // 6. Clearing the Send form releases the tracked saved PSBT draft.
    active_outpoint = legacy_outpoint;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    const QString cleared_draft_path{temp_dir.filePath(QStringLiteral("cleared-draft.psbt"))};
    saved.clear();
    QVERIFY(model.payment()->saveCurrentTransactionAsPsbt(cleared_draft_path));
    executor.drainWithGui();
    QVERIFY(saved.last().at(0).toString().isEmpty());
    model.payment()->discardCurrentTransaction();
    model.sendRecipientList()->clear();

    draft_sent_spy.clear();
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(cleared_draft_path));
    executor.drainWithGui();
    QCOMPARE(imported.last().at(0).value<WalletPayment::PsbtImportResult>(), WalletPayment::PsbtImportResult::WalletCanSign);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(draft_sent_spy.count(), 0);
}

void WalletQmlModelTests::externalSignerApprovalLifecycleAndStaleReviewIsolation()
{
    using Op = WalletPayment::TransactionOperation;
    using Approval = WalletPayment::ExternalSignerApprovalState;

    class SignerMockWallet final : public ReviewMockWallet
    {
    public:
        bool external_signer{true};
        bool private_keys_disabled{true};
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;

        bool hasExternalSigner() override { return external_signer; }
        bool privateKeysDisabled() override { return private_keys_disabled; }
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
    };

    ChainSelectionGuard chain_guard{ChainType::MAIN};
    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<SignerMockWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };

    const PartiallySignedTransaction psbt_a{MakeReviewPsbt()};
    CMutableTransaction tx_b_mut{UnsignedTx(psbt_a)};
    tx_b_mut.vout[0].nValue = 1'200;
    PartiallySignedTransaction psbt_b{tx_b_mut, /*version=*/2};
    psbt_b.inputs[0] = psbt_a.inputs[0];
    const COutPoint owned_outpoint{FirstInputPrevout(psbt_a)};
    wallet->txin_is_mine_fn = [owned_outpoint](const CTxIn& txin) { return txin.prevout == owned_outpoint; };

    enum class SignMode { Complete, Partial, NotFound, ThrowLogic };
    SignMode sign_mode{SignMode::NotFound};
    const std::vector<unsigned char> marker_key{0x53};
    const std::vector<unsigned char> marker_val_a{0xaa};
    wallet->fill_psbt_fn = [&](const common::PSBTFillOptions& options,
                               size_t* n_signed,
                               PartiallySignedTransaction& psbt,
                               bool& complete) -> std::optional<common::PSBTError> {
        if (n_signed) *n_signed = 1;
        complete = false;
        if (!options.sign) return std::nullopt;
        switch (sign_mode) {
        case SignMode::Complete:
            CompleteReviewPsbt(psbt);
            return std::nullopt;
        case SignMode::Partial:
            psbt.inputs[0].unknown[marker_key] = marker_val_a;
            return std::nullopt;
        case SignMode::NotFound:
            return common::PSBTError::EXTERNAL_SIGNER_NOT_FOUND;
        case SignMode::ThrowLogic:
            throw std::logic_error("unexpected signer failure");
        }
        return std::nullopt;
    };

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path_a{WritePsbt(psbt_a, temp_dir, QStringLiteral("review-a.psbt"))};
    const QString path_b{WritePsbt(psbt_b, temp_dir, QStringLiteral("review-b.psbt"))};
    QVERIFY(!path_a.isEmpty() && !path_b.isEmpty());

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto* payment = model.payment();
    QSignalSpy succeeded_spy{payment, &WalletPayment::externalSignerApprovalSucceeded};
    QSignalSpy partial_spy{payment, &WalletPayment::externalSignerApprovalPartiallySucceeded};
    QSignalSpy failed_spy{payment, &WalletPayment::externalSignerApprovalFailed};

    QVERIFY(payment->importPsbtFromFile(path_a));
    executor.drainWithGui();
    QVERIFY(payment->currentTransaction() != nullptr);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerInitial);

    // 1. Synchronous Waiting state blocks all conflicting operations without clobbering state.
    sign_mode = SignMode::NotFound;
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    QVERIFY(payment->transactionOperationBusy());
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerWaiting);
    QVERIFY(payment->externalSignerApprovalError().isEmpty());

    QVERIFY(!payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerWaiting);
    QVERIFY(payment->externalSignerApprovalError().isEmpty());
    QVERIFY(!model.prepareTransaction());
    QVERIFY(!payment->importPsbtFromFile(path_b));
    QVERIFY(!payment->sendTransaction());
    QVERIFY(!payment->broadcastCurrentTransaction());
    QVERIFY(!payment->saveCurrentTransactionAsPsbt(temp_dir.filePath(QStringLiteral("blocked.psbt"))));
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);

    // Drain failure (EXTERNAL_SIGNER_NOT_FOUND) -> Failed, Idle.
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QVERIFY(!payment->transactionOperationBusy());
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerFailed);
    QVERIFY(!payment->externalSignerApprovalError().isEmpty());
    QCOMPARE(failed_spy.count(), 2); // 1 rejected overlapping + 1 signer not found
    QVERIFY(failed_spy.last().at(1).toBool());

    // 2. Non-runtime_error exception resets operation to Idle and sets Failed.
    sign_mode = SignMode::ThrowLogic;
    failed_spy.clear();
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerFailed);
    QCOMPARE(failed_spy.count(), 1);
    QVERIFY(!failed_spy.last().at(1).toBool());

    // 3. Retry succeeds with Partial approval.
    sign_mode = SignMode::Partial;
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerWaiting);
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerPartiallySigned);
    QCOMPARE(partial_spy.count(), 1);
    QVERIFY(!payment->currentTransactionCanSend());

    // 4. Retry on a fresh import succeeds with Complete approval.
    QVERIFY(payment->importPsbtFromFile(path_a));
    executor.drainWithGui();
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerInitial);
    sign_mode = SignMode::Complete;
    QVERIFY(payment->approveExternalSignerTransaction());
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerSigned);
    QCOMPARE(succeeded_spy.count(), 1);
    QVERIFY(payment->currentTransactionCanSend());

    // 5. Closing review A before approval completes keeps ApprovingExternalSigner
    //    until the worker finishes, then transitions to Idle with null tx and 0 signals.
    QVERIFY(payment->importPsbtFromFile(path_a));
    executor.drainWithGui();
    succeeded_spy.clear();
    partial_spy.clear();
    failed_spy.clear();
    sign_mode = SignMode::Complete;
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    payment->discardCurrentTransaction();
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerInitial);
    QVERIFY(payment->currentTransaction() == nullptr);
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerInitial);
    QVERIFY(payment->currentTransaction() == nullptr);
    QCOMPARE(succeeded_spy.count(), 0);
    QCOMPARE(partial_spy.count(), 0);
    QCOMPARE(failed_spy.count(), 0);

    // 6. Discarding review A while pending rejects conflicting import B until A finishes;
    //    once A drains, importing and approving B succeeds cleanly.
    QVERIFY(payment->importPsbtFromFile(path_a));
    executor.drainWithGui();
    succeeded_spy.clear();
    partial_spy.clear();
    failed_spy.clear();
    sign_mode = SignMode::Complete;
    QVERIFY(payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    payment->discardCurrentTransaction();
    QVERIFY(!payment->importPsbtFromFile(path_b));
    QCOMPARE(payment->transactionOperation(), Op::ApprovingExternalSigner);
    executor.drainWithGui();
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QVERIFY(payment->currentTransaction() == nullptr);
    QCOMPARE(succeeded_spy.count(), 0);
    QCOMPARE(partial_spy.count(), 0);
    QCOMPARE(failed_spy.count(), 0);
    QVERIFY(payment->importPsbtFromFile(path_b));
    executor.drainWithGui();
    QVERIFY(payment->currentTransaction() != nullptr);
    QCOMPARE(payment->currentTransaction()->amountAmount()->satoshi(), CAmount{1'200});
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerInitial);
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    // Approving B succeeds cleanly on its own transaction.
    QVERIFY(payment->approveExternalSignerTransaction());
    executor.drainWithGui();
    QCOMPARE(payment->externalSignerApprovalState(), Approval::ExternalSignerSigned);
    QCOMPARE(payment->currentTransaction()->amountAmount()->satoshi(), CAmount{1'200});
    QCOMPARE(succeeded_spy.count(), 1);

    // 7. Submission after beginShutdown() returns false and never leaves model busy.
    model.beginShutdown();
    executor.drainWithGui();
    QVERIFY(!payment->approveExternalSignerTransaction());
    QCOMPARE(payment->transactionOperation(), Op::Idle);
    QVERIFY(!payment->transactionOperationBusy());
}

void WalletQmlModelTests::sendDraftFeeOverridesResetToWalletDefault()
{
    class FeeDefaultMockWallet final : public ReviewMockWallet
    {
    public:
        explicit FeeDefaultMockWallet(wallet::CWallet* w) : ReviewMockWallet{w}, m_w{w} {}
        bool private_keys_disabled{false};
        std::function<bool(const CTxIn&)> txin_is_mine_fn;
        std::function<std::optional<common::PSBTError>(const common::PSBTFillOptions&, size_t*, PartiallySignedTransaction&, bool&)> fill_psbt_fn;
        std::function<interfaces::WalletTx(const Txid&, interfaces::WalletTxStatus&, bool&)> get_wallet_tx_details_fn;

        bool privateKeysDisabled() override { return private_keys_disabled; }
        bool txinIsMine(const CTxIn& txin) override { return txin_is_mine_fn && txin_is_mine_fn(txin); }
        bool txoutIsMine(const CTxOut& txout) override
        {
            if (!m_w) return false;
            LOCK(m_w->cs_wallet);
            return m_w->IsMine(txout);
        }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                                  size_t* n_signed,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            if (fill_psbt_fn) return fill_psbt_fn(options, n_signed, psbtx, complete);
            return ReviewMockWallet::fillPSBT(options, n_signed, psbtx, complete);
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid, interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&, std::vector<std::string>&, bool& in_mempool, int&) override
        {
            if (get_wallet_tx_details_fn) return get_wallet_tx_details_fn(txid, status, in_mempool);
            return {};
        }

    private:
        wallet::CWallet* m_w;
    };

    ChainSelectionGuard chain_guard{ChainType::MAIN};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "fee-default-12", wallet::MakeInMemoryWalletDatabase()};
    raw_wallet.SetWalletFlag(wallet::WALLET_FLAG_DESCRIPTORS | wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS);
    raw_wallet.m_confirm_target = 12;
    raw_wallet.m_fallback_fee = CFeeRate{2'000};

    CKey in_key;
    in_key.MakeNewKey(/*fCompressed=*/true);
    const CPubKey in_pubkey{in_key.GetPubKey()};
    const CTxDestination in_dest{WitnessV0KeyHash{in_pubkey.GetID()}};
    const CScript in_script{GetScriptForDestination(in_dest)};
    CKey change_key;
    change_key.MakeNewKey(/*fCompressed=*/true);
    const CPubKey change_pubkey{change_key.GetPubKey()};
    const CScript active_change_script{GetScriptForDestination(WitnessV0KeyHash{change_pubkey.GetID()})};
    FillableSigningProvider in_provider;
    QVERIFY(in_provider.AddKey(in_key));
    FlatSigningProvider ext_keys;
    FlatSigningProvider int_keys;
    std::string parse_error;
    auto ext_parsed{Parse("wpkh(" + HexStr(in_pubkey) + ")", ext_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(ext_parsed.size() == 1, parse_error.c_str());
    auto int_parsed{Parse("wpkh(" + HexStr(change_pubkey) + ")", int_keys, parse_error, /*require_checksum=*/false)};
    QVERIFY2(int_parsed.size() == 1, parse_error.c_str());

    CMutableTransaction parent_tx;
    parent_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 11});
    parent_tx.vout.emplace_back(100'000, in_script);
    const CTransactionRef parent_ref{MakeTransactionRef(parent_tx)};
    const COutPoint owned_coin{parent_ref->GetHash(), 0};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.SetLastBlockProcessed(/*block_height=*/5, uint256{});
        wallet::WalletDescriptor desc{std::move(ext_parsed.front()), 0, 0, 0, 0};
        const auto spkm = raw_wallet.AddWalletDescriptor(desc, ext_keys, "", false);
        QVERIFY(spkm.has_value());
        wallet::WalletDescriptor int_desc{std::move(int_parsed.front()), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/0, /*next_index=*/0};
        const auto int_spkm = raw_wallet.AddWalletDescriptor(int_desc, int_keys, /*label=*/"", /*internal=*/true);
        QVERIFY(int_spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(int_spkm->get().GetID(), OutputType::BECH32, /*internal=*/true);
        raw_wallet.AddToWallet(parent_ref, wallet::TxStateInMempool{});
    }

    MockNode node;
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = std::make_unique<FeeDefaultMockWallet>(&raw_wallet);
    auto* wallet = backend.get();
    wallet->get_confirm_target_fn = [] { return 12U; };
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->get_balance_fn = [] { return CAmount{100'000}; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    wallet->get_required_fee_fn = [](unsigned int) { return CAmount{1'000}; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    wallet->txin_is_mine_fn = [owned_coin](const CTxIn& txin) { return txin.prevout == owned_coin; };

    bool send_in_mempool{true};
    wallet->get_wallet_tx_details_fn = [&send_in_mempool](const Txid&, interfaces::WalletTxStatus& status, bool& in_mempool) {
        status.depth_in_main_chain = 0;
        in_mempool = send_in_mempool;
        interfaces::WalletTx wtx{};
        wtx.tx = MakeTransactionRef(CMutableTransaction{});
        return wtx;
    };

    CAmount rate_multiplier{1};
    std::vector<unsigned int> preview_targets;
    std::vector<std::pair<std::optional<unsigned int>, std::optional<CAmount>>> prepare_calls;
    auto target_rate_per_kvb = [&rate_multiplier](unsigned int target) -> CAmount {
        switch (target) {
        case 2: return 10'000 * rate_multiplier;
        case 3: return 7'000 * rate_multiplier;
        case 4: return 5'000 * rate_multiplier;
        case 6: return 3'000 * rate_multiplier;
        case 10: return 1'500 * rate_multiplier;
        case 12: return 1'200 * rate_multiplier;
        case 25: return 500 * rate_multiplier;
        case 50: return 200 * rate_multiplier;
        default: return 1'200 * rate_multiplier;
        }
    };
    wallet->get_minimum_fee_fn = [&target_rate_per_kvb](const wallet::CCoinControl& control) {
        return target_rate_per_kvb(control.m_confirm_target.value_or(12U));
    };
    wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>& recipients,
                                        const wallet::CCoinControl& control,
                                        bool sign,
                                        int& change_pos,
                                        CAmount& fee) -> util::Result<CTransactionRef> {
        const unsigned int effective_target = control.m_confirm_target.value_or(12U);
        const CAmount rate = control.m_feerate ? control.m_feerate->GetFeePerK() : target_rate_per_kvb(effective_target);
        if (sign) {
            prepare_calls.emplace_back(
                control.m_confirm_target,
                control.m_feerate ? std::optional<CAmount>{control.m_feerate->GetFeePerK()} : std::nullopt);
        } else {
            preview_targets.push_back(control.m_confirm_target.value_or(0U));
        }
        change_pos = -1;
        fee = CFeeRate{rate}.GetFee(200);
        CMutableTransaction mtx;
        mtx.version = 2;
        mtx.vin.emplace_back(owned_coin);
        for (const auto& r : recipients) {
            mtx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return MakeTransactionRef(std::move(mtx));
    };
    wallet->fill_psbt_fn = [&in_provider](const common::PSBTFillOptions& options,
                                          size_t* n_signed,
                                          PartiallySignedTransaction& psbt,
                                          bool& complete) -> std::optional<common::PSBTError> {
        if (!options.sign) {
            if (n_signed) *n_signed = 1;
            complete = false;
            return std::nullopt;
        }
        const auto txdata{PrecomputePSBTData(psbt)};
        if (!txdata) return common::PSBTError::MISSING_INPUTS;
        if (!SignPSBTInput(in_provider, psbt, 0, &*txdata, /*options=*/{}).has_value()) {
            return common::PSBTError::MISSING_INPUTS;
        }
        if (n_signed) *n_signed = 1;
        complete = true;
        return std::nullopt;
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    // 1. Draft 1 preview reads Core's 12-block wallet default and preparation leaves target/rate unset for Core.
    auto* list = model.sendRecipientList();
    auto* rec = list->currentRecipient();
    rec->setAddress(VALID_MAINNET_ADDRESS);
    rec->amount()->setSatoshi(50'000);
    preview_targets.clear();
    model.scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QVERIFY(wallet->calls.getConfirmTarget.load() >= 1);
    QCOMPARE(model.feeTargetBlocks(), 12U);
    QVERIFY(std::find(preview_targets.begin(), preview_targets.end(), 12U) != preview_targets.end());
    QCOMPARE(model.estimatedFeeForTarget(12), QStringLiteral("0.00000240 BTC"));
    QCOMPARE(model.estimatedFee(), QStringLiteral("0.00000240 BTC"));

    prepare_calls.clear();
    QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(prepared.count(), 1);
    QVERIFY(prepared.last().at(0).toBool());
    QCOMPARE(prepare_calls.size(), size_t{1});
    QVERIFY(!prepare_calls.back().first.has_value());
    QVERIFY(!prepare_calls.back().second.has_value());
    QCOMPARE(model.payment()->currentTransaction()->reviewTargetBlocks(), 12);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 12);
    QCOMPARE(model.payment()->currentTransaction()->reviewFeeRate(), QStringLiteral("1.2"));
    model.payment()->discardCurrentTransaction();

    // 2. Explicit target override is passed to Core and displayed on Review.
    model.setFeeTargetBlocks(2);
    prepare_calls.clear();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QCOMPARE(prepare_calls.back().first, std::optional<unsigned int>{2U});
    QVERIFY(!prepare_calls.back().second.has_value());
    QCOMPARE(model.payment()->currentTransaction()->reviewTargetBlocks(), 2);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 2);
    model.payment()->discardCurrentTransaction();

    // 3. Manual custom fee survives Review cancel, pre-commit failed send, and unrelated PSBT broadcast; clears on explicit discard.
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("4.5"));
    executor.drainWithGui();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(model.payment()->currentTransaction()->reviewTargetBlocks() > 0);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    model.payment()->discardCurrentTransaction();
    QVERIFY(model.customFeeEnabled());
    QCOMPARE(model.customFeeRate(), QStringLiteral("4.5"));

    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    wallet->private_keys_disabled = true;
    QSignalSpy sent{model.payment(), &WalletPayment::sendTransactionFinished};
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    wallet->private_keys_disabled = false;
    QCOMPARE(sent.count(), 1);
    QVERIFY(!sent.last().at(0).toBool());
    QVERIFY(model.customFeeEnabled());
    QCOMPARE(model.customFeeRate(), QStringLiteral("4.5"));
    model.payment()->discardCurrentTransaction();

    // Unrelated signed PSBT broadcast leaves the Send draft and its custom fee intact.
    const CScript ext_out_script{GetScriptForDestination(WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 0x33)}})};
    CMutableTransaction unrelated_mtx;
    unrelated_mtx.version = 2;
    unrelated_mtx.vin.emplace_back(owned_coin, CScript{}, MAX_BIP125_RBF_SEQUENCE);
    unrelated_mtx.vout.emplace_back(49'000, ext_out_script);
    PartiallySignedTransaction unrelated_signed_psbt{unrelated_mtx, /*version=*/2};
    unrelated_signed_psbt.inputs[0].witness_utxo = CTxOut{100'000, in_script};
    unrelated_signed_psbt.inputs[0].hd_keypaths[in_pubkey] = KeyOriginInfo{};
    const auto unrelated_txdata{PrecomputePSBTData(unrelated_signed_psbt)};
    QVERIFY(unrelated_txdata.has_value());
    QVERIFY(SignPSBTInput(in_provider, unrelated_signed_psbt, 0, &*unrelated_txdata, /*options=*/{}).has_value());
    QVERIFY(FinalizePSBT(unrelated_signed_psbt));
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString unrelated_path{WritePsbt(unrelated_signed_psbt, temp_dir, QStringLiteral("unrelated-signed.psbt"))};
    QVERIFY(!unrelated_path.isEmpty());
    QSignalSpy imported{model.payment(), &WalletPayment::psbtImportFinished};
    QVERIFY(model.payment()->importPsbtFromFile(unrelated_path));
    executor.drainWithGui();
    QCOMPARE(imported.count(), 1);
    QVERIFY(model.payment()->currentTransactionCanBroadcast());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    node.broadcast_transaction_fn = [](CTransactionRef, CAmount, CFeeRate, std::string&) { return node::TransactionError::OK; };
    QSignalSpy broadcast{model.payment(), &WalletPayment::broadcastTransactionFinished};
    QVERIFY(model.payment()->broadcastCurrentTransaction());
    executor.drainWithGui();
    QCOMPARE(broadcast.count(), 1);
    QVERIFY(broadcast.last().at(0).toBool());
    QVERIFY(model.customFeeEnabled());
    QCOMPARE(model.customFeeRate(), QStringLiteral("4.5"));

    list->clear();
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 12U);

    // 4. Draft 2 gets fresh fee estimates with updated rates, no fee carry-over, and still only 1 target lookup.
    rate_multiplier = 2;
    rec = list->currentRecipient();
    rec->setAddress(VALID_MAINNET_ADDRESS);
    rec->amount()->setSatoshi(50'000);
    preview_targets.clear();
    model.scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QVERIFY(std::find(preview_targets.begin(), preview_targets.end(), 12U) != preview_targets.end());
    QCOMPARE(model.estimatedFeeForTarget(12), QStringLiteral("0.00000480 BTC"));
    QCOMPARE(model.estimatedFee(), QStringLiteral("0.00000480 BTC"));
    prepare_calls.clear();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(!prepare_calls.back().first.has_value());
    QVERIFY(!prepare_calls.back().second.has_value());
    QCOMPARE(model.payment()->currentTransaction()->reviewTargetBlocks(), 12);
    model.payment()->discardCurrentTransaction();
    list->clear();

    // 5. Imported PSBT Edit custom fee clears to wallet default (12) after successful matching send.
    CMutableTransaction editable_mtx;
    editable_mtx.version = 2;
    editable_mtx.vin.emplace_back(owned_coin, CScript{}, MAX_BIP125_RBF_SEQUENCE);
    editable_mtx.vout.emplace_back(60'000, ext_out_script);
    editable_mtx.vout.emplace_back(38'000, active_change_script);
    PartiallySignedTransaction editable_psbt{editable_mtx, /*version=*/2};
    editable_psbt.inputs[0].witness_utxo = CTxOut{100'000, in_script};
    editable_psbt.inputs[0].hd_keypaths[in_pubkey] = KeyOriginInfo{};
    const QString editable_path{WritePsbt(editable_psbt, temp_dir, QStringLiteral("editable-fee-reset.psbt"))};
    QVERIFY(!editable_path.isEmpty());
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(editable_path));
    executor.drainWithGui();
    QVERIFY(model.payment()->currentTransactionCanEdit());
    QSignalSpy edited{model.payment(), &WalletPayment::editPsbtFinished};
    QVERIFY(model.editCurrentPsbt());
    executor.drainWithGui();
    QCOMPARE(edited.count(), 1);
    QVERIFY(edited.last().at(0).toBool());
    QVERIFY(model.customFeeEnabled());

    send_in_mempool = true;
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(model.payment()->currentTransaction()->reviewTargetBlocks() > 0);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 12U);
    // Even after draftSent resets customFeeEnabled, the sent transaction keeps completionTargetBlocks == 0.
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);

    // Manual custom-fee Send also keeps completionTargetBlocks == 0 after draft reset.
    rec = list->currentRecipient();
    rec->setAddress(VALID_MAINNET_ADDRESS);
    rec->amount()->setSatoshi(40'000);
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("1"));
    executor.drainWithGui();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(sent.count(), 1);
    QVERIFY(sent.last().at(0).toBool());
    QVERIFY(!model.customFeeEnabled());
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);

    // Next draft after imported-PSBT send uses the 12-block wallet default.
    rec = list->currentRecipient();
    rec->setAddress(VALID_MAINNET_ADDRESS);
    rec->amount()->setSatoshi(50'000);
    model.scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QCOMPARE(model.estimatedFee(), QStringLiteral("0.00000480 BTC"));
    prepare_calls.clear();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(!prepare_calls.back().first.has_value());
    QVERIFY(!prepare_calls.back().second.has_value());
    QCOMPARE(model.payment()->currentTransaction()->reviewTargetBlocks(), 12);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 12);
    model.payment()->discardCurrentTransaction();

    // 6. A newer draft surviving completion keeps its own fee override, and the
    //    sent transaction keeps its own completionTargetBlocks regardless of the newer draft's fee mode.
    // 6a. Custom-fee payment sent while newer draft switches to preset 10 -> completionTargetBlocks == 0.
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("3.5"));
    executor.drainWithGui();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    rec->amount()->setSatoshi(60'000);
    model.setCustomFeeEnabled(false);
    model.setFeeTargetBlocks(10);
    executor.drainWithGui();
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(rec->amount()->satoshi(), CAmount{60'000});
    QVERIFY(!model.customFeeEnabled());
    QCOMPARE(model.feeTargetBlocks(), 10U);
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 0);
    model.payment()->discardCurrentTransaction();

    // 6b. Preset payment (target 2) sent while newer draft switches to custom fee "8" -> completionTargetBlocks == 2.
    model.setFeeTargetBlocks(2);
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    sent.clear();
    QVERIFY(model.payment()->sendTransaction());
    rec->amount()->setSatoshi(65'000);
    model.setCustomFeeEnabled(true);
    model.setCustomFeeRate(QStringLiteral("8"));
    executor.drainWithGui();
    QVERIFY(sent.last().at(0).toBool());
    QCOMPARE(rec->amount()->satoshi(), CAmount{65'000});
    QVERIFY(model.customFeeEnabled());
    QCOMPARE(model.customFeeRate(), QStringLiteral("8"));
    QCOMPARE(model.payment()->currentTransaction()->completionTargetBlocks(), 2);

    // 7. Delayed fee-target lookup completing after draft reset cannot overwrite the wallet default (12).
    rate_multiplier = 1;
    model.setCustomFeeRate(QStringLiteral("5.1"));
    list->clear();
    executor.drainWithGui();
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 12U);

    // Same delayed lookup guard after editing an imported PSBT and discarding before drain.
    imported.clear();
    QVERIFY(model.payment()->importPsbtFromFile(editable_path));
    executor.drainWithGui();
    edited.clear();
    QVERIFY(model.editCurrentPsbt());
    executor.drainWithGui();
    QVERIFY(edited.last().at(0).toBool());
    model.setCustomFeeRate(QStringLiteral("5.1"));
    list->clear();
    executor.drainWithGui();
    QVERIFY(!model.customFeeEnabled());
    QVERIFY(model.customFeeRate().isEmpty());
    QCOMPARE(model.feeTargetBlocks(), 12U);

    // Fresh draft after stale lookup still leaves target/rate unset for Core.
    rec = list->currentRecipient();
    rec->setAddress(VALID_MAINNET_ADDRESS);
    rec->amount()->setSatoshi(50'000);
    prepare_calls.clear();
    prepared.clear();
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(prepared.last().at(0).toBool());
    QVERIFY(!prepare_calls.back().first.has_value());
    QVERIFY(!prepare_calls.back().second.has_value());
    QCOMPARE(model.payment()->currentTransaction()->reviewTargetBlocks(), 12);
    model.payment()->discardCurrentTransaction();

    // 8. Preparing directly on a fresh wallet (before any fee estimate) uses Core's effective default target (20).
    auto reloaded_backend = std::make_unique<FeeDefaultMockWallet>(nullptr);
    auto* reloaded_wallet = reloaded_backend.get();
    reloaded_wallet->get_confirm_target_fn = [] { return 20U; };
    reloaded_wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    reloaded_wallet->get_balance_fn = [] { return CAmount{100'000}; };
    reloaded_wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{100'000}; };
    reloaded_wallet->get_required_fee_fn = [](unsigned int) { return CAmount{1'000}; };
    reloaded_wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    reloaded_wallet->handle_transaction_changed_fn = [](interfaces::Wallet::TransactionChangedFn) {
        return std::unique_ptr<interfaces::Handler>{};
    };
    std::vector<std::pair<std::optional<unsigned int>, std::optional<CAmount>>> reloaded_prepare_calls;
    reloaded_wallet->create_transaction_fn = [&](const std::vector<wallet::CRecipient>&,
                                                 const wallet::CCoinControl& control,
                                                 bool sign,
                                                 int& change_pos,
                                                 CAmount& fee) -> util::Result<CTransactionRef> {
        if (sign) {
            reloaded_prepare_calls.emplace_back(
                control.m_confirm_target,
                control.m_feerate ? std::optional<CAmount>{control.m_feerate->GetFeePerK()} : std::nullopt);
        }
        change_pos = -1;
        fee = 500;
        CMutableTransaction mtx;
        mtx.version = 2;
        mtx.vin.emplace_back(owned_coin);
        mtx.vout.emplace_back(50'000, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));
        return MakeTransactionRef(std::move(mtx));
    };
    WalletQmlModel reloaded_model{WalletSession::Create(executor, std::move(reloaded_backend))};
    reloaded_model.setNodeSession(&node_session);
    const auto shutdown_reloaded = qScopeGuard([&] {
        reloaded_model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();
    auto* reloaded_rec = reloaded_model.sendRecipientList()->currentRecipient();
    reloaded_rec->setAddress(VALID_MAINNET_ADDRESS);
    reloaded_rec->amount()->setSatoshi(50'000);
    QSignalSpy reloaded_prepared{reloaded_model.payment(), &WalletPayment::prepareTransactionFinished};
    QVERIFY(reloaded_model.prepareTransaction());
    executor.drainWithGui();
    QCOMPARE(reloaded_prepared.count(), 1);
    QVERIFY(reloaded_prepared.last().at(0).toBool());
    QCOMPARE(reloaded_prepare_calls.size(), size_t{1});
    QVERIFY(!reloaded_prepare_calls.back().first.has_value());
    QVERIFY(!reloaded_prepare_calls.back().second.has_value());
    QCOMPARE(reloaded_model.payment()->currentTransaction()->reviewTargetBlocks(), 20);
    QCOMPARE(reloaded_model.payment()->currentTransaction()->completionTargetBlocks(), 20);
}

void WalletQmlModelTests::retryUnavailableFeeEstimatesOnNewBlock_coalescesWhilePending()
{
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "retry-fee-test", nullptr};
    raw_wallet.m_allow_fallback_fee = false;

    MockNode node;
    interfaces::Node::NotifyBlockTipFn block_tip_fn;
    node.handle_notify_block_tip_fn = [&](interfaces::Node::NotifyBlockTipFn fn) {
        block_tip_fn = std::move(fn);
        return interfaces::MakeCleanupHandler([] {});
    };
    ManualExecutor executor;
    NodeSession node_session{executor, node};
    auto backend = MakeReviewWallet(&raw_wallet);
    auto* wallet = backend.get();
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return CAmount{50'000}; };
    std::atomic_bool unavailable{true};
    std::atomic_int fee_reason_calls{0};
    wallet->get_fee_reason_fn = [&](const wallet::CCoinControl&) {
        fee_reason_calls.fetch_add(1);
        return unavailable.load() ? FeeReason::FALLBACK : FeeReason::FEE_RATE_ESTIMATOR;
    };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>&,
                                       const wallet::CCoinControl& coin_control,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = TestFeeWeight(coin_control.m_confirm_target.value_or(0)) * 10;
        return util::Result<CTransactionRef>{MakeTransactionRef(CMutableTransaction{})};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    model.setNodeSession(&node_session);
    node_session.startNodeNotifications();
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        node_session.close();
        executor.drainWithGui();
    });
    executor.drainWithGui();
    QVERIFY(block_tip_fn);
    SetValidRecipient(model);

    const auto emit_block = [&](int height) {
        block_tip_fn(SynchronizationState::POST_INIT, interfaces::BlockTip{height, 0, uint256{}}, 1.0);
    };

    model.scheduleFeeEstimates();
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    QVERIFY(model.feeEstimatePending());

    // Multiple block tips delivered through NodeSession::notificationsReceived
    // while pending coalesce into a single follow-up request.
    emit_block(101);
    QCoreApplication::processEvents();
    emit_block(102);
    QCoreApplication::processEvents();
    QCOMPARE(fee_reason_calls.load(), 0);

    // Finish the first attempt as unavailable; the coalesced retry runs once and recovers.
    executor.drain();
    const int calls_during_first = fee_reason_calls.load();
    QVERIFY(calls_during_first > 0);
    QCoreApplication::processEvents();
    QVERIFY(model.feeEstimatePending());
    unavailable.store(false);
    QTRY_VERIFY_WITH_TIMEOUT(executor.pending() > 0, FEE_ESTIMATE_TIMEOUT_MS);
    executor.drainWithGui();
    QVERIFY(!model.feeEstimatePending());
    QVERIFY(!model.feeEstimationUnavailable());
    QCOMPARE(fee_reason_calls.load(), calls_during_first * 2);

    // Once estimates are available, new block tips do not trigger another request.
    const int calls_after_recovery = fee_reason_calls.load();
    emit_block(103);
    QCoreApplication::processEvents();
    QVERIFY(!model.feeEstimatePending());
    QCOMPARE(fee_reason_calls.load(), calls_after_recovery);
}

void WalletQmlModelTests::draftEditsInvalidatePreparedSendTransaction()
{
    ChainSelectionGuard chain_guard{ChainType::MAIN};
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 1'000;
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        for (const auto& r : recipients) {
            tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto prepare_ok = [&] {
        QSignalSpy prepared{model.payment(), &WalletPayment::prepareTransactionFinished};
        QVERIFY(model.prepareTransaction());
        executor.drainWithGui();
        QCOMPARE(prepared.count(), 1);
        QVERIFY(prepared.last().at(0).toBool());
        QVERIFY(model.payment()->currentTransaction() != nullptr);
    };

    SetValidRecipient(model);
    QSignalSpy invalidated{model.payment(), &WalletPayment::reviewedDraftInvalidated};
    prepare_ok();

    // Editing amount discards reviewed SendDraft and emits invalidation notice.
    invalidated.clear();
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(60'000);
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);
    QVERIFY(!invalidated.last().at(0).toString().isEmpty());

    // Editing address discards reviewed SendDraft.
    const auto other_address = QStringLiteral("1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa");
    prepare_ok();
    invalidated.clear();
    model.sendRecipientList()->currentRecipient()->address()->setAddress(other_address, 0);
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);

    // Changing fee target discards reviewed SendDraft.
    prepare_ok();
    invalidated.clear();
    model.setFeeTargetBlocks(20);
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);

    // Enabling custom fee discards reviewed SendDraft.
    prepare_ok();
    invalidated.clear();
    model.setCustomFeeEnabled(true);
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);

    // Changing custom fee rate discards reviewed SendDraft.
    model.setCustomFeeRate(QStringLiteral("5"));
    prepare_ok();
    invalidated.clear();
    model.setCustomFeeRate(QStringLiteral("10"));
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);
    model.setCustomFeeEnabled(false);

    // Selecting a coin discards reviewed SendDraft.
    prepare_ok();
    invalidated.clear();
    model.selectCoin(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    QVERIFY(model.payment()->currentTransaction() == nullptr);
    QCOMPARE(invalidated.count(), 1);

    // Changing Send Max (clearing it) discards reviewed SendDraft;
    // updating maximum_amount inside applyPreparedPayment does not.
    WalletPayment::PreparedPayment max_prepared;
    max_prepared.draft = PaymentDraft::Of(*model.sendRecipientList(), model.sendRecipientList()->currentRecipient());
    model.useMaximum();
    max_prepared.draft.selected_coins = model.listSelectedCoins();
    max_prepared.draft.target_blocks = 20;
    max_prepared.maximum_amount = 42'000;
    max_prepared.fee = 1'000;
    max_prepared.can_send = true;
    CMutableTransaction max_tx;
    max_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    max_tx.vout.emplace_back(42'000, GetScriptForDestination(DecodeDestination(other_address.toStdString())));
    max_prepared.tx = MakeTransactionRef(std::move(max_tx));
    Q_EMIT model.payment()->draftPrepared(max_prepared);
    QVERIFY(model.payment()->currentTransaction() != nullptr);
    QCOMPARE(model.sendRecipientList()->currentRecipient()->cAmount(), CAmount{42'000});
    model.clearMaximum();
    QVERIFY(model.payment()->currentTransaction() == nullptr);
}

void WalletQmlModelTests::ambiguousAndSuccessfulCommitDisableResendAndPreserveLabels()
{
    class CommitTrackingWallet final : public ReviewMockWallet
    {
    public:
        std::atomic<bool> in_mempool_after_commit{false};
        CTransactionRef last_committed_tx;
        int commit_calls{0};
        std::map<std::string, std::string> labels;

        void commitTransaction(CTransactionRef tx, const std::vector<std::string>&) override
        {
            ++commit_calls;
            last_committed_tx = std::move(tx);
        }
        bool setAddressBook(const CTxDestination& dest, const std::string& label, const std::optional<wallet::AddressPurpose>&) override
        {
            labels[EncodeDestination(dest)] = label;
            return true;
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid,
                                                interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&,
                                                std::vector<std::string>&,
                                                bool& in_mempool,
                                                int&) override
        {
            interfaces::WalletTx details{};
            if (last_committed_tx && last_committed_tx->GetHash() == txid) {
                details.tx = last_committed_tx;
                status.depth_in_main_chain = 0;
                in_mempool = in_mempool_after_commit.load();
            }
            return details;
        }
        bool txinIsMine(const CTxIn&) override { return true; }
    };

    ChainSelectionGuard chain_guard{ChainType::MAIN};
    ManualExecutor executor;
    auto backend = std::make_unique<CommitTrackingWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 1'000;
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        for (const auto& r : recipients) {
            tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto* payment = model.payment();
    QSignalSpy tx_changed{payment, &WalletPayment::currentTransactionChanged};
    QSignalSpy send_finished{payment, &WalletPayment::sendTransactionFinished};

    // 1. Ambiguous SendDraft commit: label saved, canSend becomes false, resend rejected.
    SetValidRecipient(model);
    model.sendRecipientList()->currentRecipient()->setLabel(QStringLiteral("Alice"));
    wallet->in_mempool_after_commit.store(false);
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(payment->currentTransactionCanSend());
    tx_changed.clear();
    send_finished.clear();

    QVERIFY(payment->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(wallet->commit_calls, 1);
    QCOMPARE(send_finished.count(), 1);
    QVERIFY(!send_finished.last().at(0).toBool());
    QCOMPARE(wallet->labels[VALID_MAINNET_ADDRESS.toStdString()], std::string("Alice"));
    QVERIFY(!payment->currentTransactionCanSend());
    QCOMPARE(model.sendRecipientList()->totalAmountSatoshi(), CAmount{0});
    QVERIFY(!model.hasSendDraft());
    QVERIFY(tx_changed.count() >= 1);

    // Repeat send must be rejected without calling commitTransaction again.
    QVERIFY(!payment->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(wallet->commit_calls, 1);

    // 2. Successful SendDraft commit: canSend becomes false and currentTransactionChanged emits.
    wallet->in_mempool_after_commit.store(true);
    model.sendRecipientList()->currentRecipient()->setAddress(QStringLiteral("1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa"));
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(40'000);
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(payment->currentTransactionCanSend());
    tx_changed.clear();
    send_finished.clear();

    QVERIFY(payment->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(wallet->commit_calls, 2);
    QCOMPARE(send_finished.count(), 1);
    QVERIFY(send_finished.last().at(0).toBool());
    QVERIFY(!payment->currentTransactionCanSend());
    QVERIFY(tx_changed.count() >= 1);

    // 3. Successful ImportedPsbt commit: canSend becomes false and currentTransactionChanged emits.
    PartiallySignedTransaction psbt{MakeReviewPsbt()};
    CompleteReviewPsbt(psbt);
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString psbt_path{WritePsbt(psbt, temp_dir, QStringLiteral("complete.psbt"))};
    QVERIFY(!psbt_path.isEmpty());
    QVERIFY(payment->importPsbtFromFile(psbt_path));
    executor.drainWithGui();
    QVERIFY(payment->currentTransactionCanSend());
    tx_changed.clear();
    send_finished.clear();

    QVERIFY(payment->sendTransaction());
    executor.drainWithGui();
    QCOMPARE(wallet->commit_calls, 3);
    QCOMPARE(send_finished.count(), 1);
    QVERIFY(send_finished.last().at(0).toBool());
    QVERIFY(!payment->currentTransactionCanSend());
    QVERIFY(tx_changed.count() >= 1);
}

void WalletQmlModelTests::postCommitExceptionsDisableResend()
{
    class ThrowingPostCommitWallet final : public ReviewMockWallet
    {
    public:
        bool throw_on_label{false};
        bool throw_on_acceptance{false};
        bool has_external_signer{false};
        int label_attempts{0};
        int acceptance_attempts{0};
        int commit_calls{0};
        CTransactionRef last_committed_tx;

        bool hasExternalSigner() override { return has_external_signer; }
        bool txinIsMine(const CTxIn&) override { return true; }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions&,
                                                  size_t*,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            psbtx = MakeReviewPsbt();
            CompleteReviewPsbt(psbtx);
            complete = true;
            return std::nullopt;
        }
        void commitTransaction(CTransactionRef tx, const std::vector<std::string>&) override
        {
            ++commit_calls;
            last_committed_tx = std::move(tx);
        }
        bool setAddressBook(const CTxDestination&, const std::string&, const std::optional<wallet::AddressPurpose>&) override
        {
            ++label_attempts;
            if (throw_on_label) throw std::runtime_error("label db failed");
            return true;
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid,
                                                interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&,
                                                std::vector<std::string>&,
                                                bool& in_mempool,
                                                int&) override
        {
            ++acceptance_attempts;
            if (throw_on_acceptance) throw std::runtime_error("tx details failed");
            interfaces::WalletTx details{};
            if (last_committed_tx && last_committed_tx->GetHash() == txid) {
                details.tx = last_committed_tx;
                status.depth_in_main_chain = 0;
                in_mempool = true;
            }
            return details;
        }
    };

    auto make_wallet_tx = [](const std::vector<wallet::CRecipient>& recipients,
                             const wallet::CCoinControl&,
                             bool,
                             int& change_pos,
                             CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 1'000;
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        for (const auto& r : recipients) {
            tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    struct Case {
        const char* name;
        bool use_psbt;
        bool throw_label;
        bool throw_acceptance;
    };
    const std::array<Case, 4> cases{{
        {"ordinary-label-throw", false, true, false},
        {"ordinary-acceptance-throw", false, false, true},
        {"psbt-label-throw", true, true, false},
        {"psbt-acceptance-throw", true, false, true},
    }};

    for (const auto& tc : cases) {
        ChainSelectionGuard chain_guard{ChainType::MAIN};
        ManualExecutor executor;
        auto backend = std::make_unique<ThrowingPostCommitWallet>();
        auto* wallet = backend.get();
        wallet->throw_on_label = tc.throw_label;
        wallet->throw_on_acceptance = tc.throw_acceptance;
        wallet->has_external_signer = tc.use_psbt;
        wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
        wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
        wallet->get_balance_fn = [] { return 10 * COIN; };
        wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
        wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
        wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
        wallet->create_transaction_fn = make_wallet_tx;

        WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
        const auto shutdown_model = qScopeGuard([&] {
            model.beginShutdown();
            executor.drainWithGui();
        });
        executor.drainWithGui();

        auto* payment = model.payment();
        SetValidRecipient(model);
        model.sendRecipientList()->currentRecipient()->setLabel(QStringLiteral("PostCommit"));
        QVERIFY2(model.prepareTransaction(), tc.name);
        executor.drainWithGui();
        if (tc.use_psbt) {
            QVERIFY2(payment->approveExternalSignerTransaction(), tc.name);
            executor.drainWithGui();
        }
        QVERIFY2(payment->currentTransactionCanSend(), tc.name);

        QSignalSpy send_finished{payment, &WalletPayment::sendTransactionFinished};
        QSignalSpy tx_changed{payment, &WalletPayment::currentTransactionChanged};
        QVERIFY2(payment->sendTransaction(), tc.name);
        executor.drainWithGui();

        QCOMPARE(wallet->commit_calls, 1);
        QCOMPARE(send_finished.count(), 1);
        QCOMPARE(wallet->label_attempts, 1);
        QCOMPARE(wallet->acceptance_attempts, 1);
        QCOMPARE(send_finished.last().at(0).toBool(), !tc.throw_acceptance);
        if (tc.throw_acceptance) {
            QVERIFY2(send_finished.last().at(3).toString().contains(QStringLiteral("could not be confirmed")), tc.name);
        }
        QVERIFY2(!payment->currentTransactionCanSend(), tc.name);
        QCOMPARE(model.sendRecipientList()->totalAmountSatoshi(), CAmount{0});
        QVERIFY2(!model.hasSendDraft(), tc.name);
        QVERIFY2(!model.customFeeEnabled(), tc.name);
        QVERIFY2(tx_changed.count() >= 1, tc.name);

        // Retry must be rejected without calling commitTransaction again.
        QVERIFY2(!payment->sendTransaction(), tc.name);
        executor.drainWithGui();
        QCOMPARE(wallet->commit_calls, 1);
    }
}

void WalletQmlModelTests::draftEditDuringExternalSignerApprovalDiscardsReview()
{
    class ExternalSignerDraftWallet final : public ReviewMockWallet
    {
    public:
        int commit_calls{0};
        bool hasExternalSigner() override { return true; }
        bool txinIsMine(const CTxIn&) override { return true; }
        std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions&,
                                                  size_t*,
                                                  PartiallySignedTransaction& psbtx,
                                                  bool& complete) override
        {
            psbtx = MakeReviewPsbt();
            CompleteReviewPsbt(psbtx);
            complete = true;
            return std::nullopt;
        }
        void commitTransaction(CTransactionRef, const std::vector<std::string>&) override
        {
            ++commit_calls;
        }
    };

    ChainSelectionGuard chain_guard{ChainType::MAIN};
    ManualExecutor executor;
    auto backend = std::make_unique<ExternalSignerDraftWallet>();
    auto* wallet = backend.get();
    wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
    wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
    wallet->get_balance_fn = [] { return 10 * COIN; };
    wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
    wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
    wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 1'000;
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        for (const auto& r : recipients) {
            tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    auto* payment = model.payment();
    SetValidRecipient(model);
    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(payment->currentTransaction() != nullptr);

    QSignalSpy approval_succeeded{payment, &WalletPayment::externalSignerApprovalSucceeded};
    QVERIFY(payment->approveExternalSignerTransaction());
    QVERIFY(executor.pending() > 0);

    // Edit recipient while external signing is queued/in flight.
    model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(60'000);
    QVERIFY(payment->currentTransaction() == nullptr);

    // Drain the queued signer approval; stale result must not become sendable.
    executor.drainWithGui();
    QVERIFY(payment->currentTransaction() == nullptr);
    QVERIFY(!payment->currentTransactionCanSend());
    QCOMPARE(approval_succeeded.count(), 0);
    QVERIFY(!payment->sendTransaction());
    QCOMPARE(wallet->commit_calls, 0);
    QCOMPARE(payment->transactionOperation(), WalletPayment::TransactionOperation::Idle);
}

void WalletQmlModelTests::failedSendWithInterveningDraftEditDiscardsReviewAndPreservesDraft()
{
    class FailingSendWallet final : public ReviewMockWallet
    {
    public:
        bool private_keys_disabled{false};
        bool throw_on_check{false};
        int commit_calls{0};
        bool privateKeysDisabled() override
        {
            if (throw_on_check) throw std::runtime_error("send precheck failed");
            return private_keys_disabled;
        }
        void commitTransaction(CTransactionRef, const std::vector<std::string>&) override
        {
            ++commit_calls;
        }
    };

    for (const bool throw_failure : {false, true}) {
        ChainSelectionGuard chain_guard{ChainType::MAIN};
        ManualExecutor executor;
        auto backend = std::make_unique<FailingSendWallet>();
        auto* wallet = backend.get();
        wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
        wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
        wallet->get_balance_fn = [] { return 10 * COIN; };
        wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
        wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
        wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
        wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                           const wallet::CCoinControl&,
                                           bool,
                                           int& change_pos,
                                           CAmount& fee) -> util::Result<CTransactionRef> {
            change_pos = -1;
            fee = 1'000;
            CMutableTransaction tx;
            tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
            for (const auto& r : recipients) {
                tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
            }
            return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
        };

        WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
        const auto shutdown_model = qScopeGuard([&] {
            model.beginShutdown();
            executor.drainWithGui();
        });
        executor.drainWithGui();

        auto* payment = model.payment();
        SetValidRecipient(model);
        model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
        QVERIFY(model.prepareTransaction());
        executor.drainWithGui();
        QVERIFY(payment->currentTransactionCanSend());

        wallet->private_keys_disabled = !throw_failure;
        wallet->throw_on_check = throw_failure;
        QSignalSpy send_finished{payment, &WalletPayment::sendTransactionFinished};
        QSignalSpy invalidated{payment, &WalletPayment::reviewedDraftInvalidated};

        QVERIFY(payment->sendTransaction());
        QVERIFY(executor.pending() > 0);

        // Edit the draft while Sending is queued/in flight.
        model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(20'000);
        executor.drainWithGui();

        QCOMPARE(send_finished.count(), 1);
        QVERIFY(!send_finished.last().at(0).toBool());
        QCOMPARE(invalidated.count(), 1);
        QVERIFY(payment->currentTransaction() == nullptr);
        QVERIFY(!payment->currentTransactionCanSend());
        QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
        QCOMPARE(wallet->commit_calls, 0);

        // Retry must be rejected without committing the stale 10,000 sat transaction.
        QVERIFY(!payment->sendTransaction());
        executor.drainWithGui();
        QCOMPARE(wallet->commit_calls, 0);
    }
}

void WalletQmlModelTests::committedSendDisablesRetryBeforePublishingIdle()
{
    class CommitTrackingWallet final : public ReviewMockWallet
    {
    public:
        bool in_mempool_after_commit{false};
        int commit_calls{0};
        CTransactionRef last_committed_tx;
        void commitTransaction(CTransactionRef tx, const std::vector<std::string>&) override
        {
            ++commit_calls;
            last_committed_tx = std::move(tx);
        }
        interfaces::WalletTx getWalletTxDetails(const Txid& txid,
                                                interfaces::WalletTxStatus& status,
                                                std::vector<std::string>&,
                                                std::vector<std::string>&,
                                                bool& in_mempool,
                                                int&) override
        {
            interfaces::WalletTx details{};
            if (last_committed_tx && last_committed_tx->GetHash() == txid) {
                details.tx = last_committed_tx;
                status.depth_in_main_chain = 0;
                in_mempool = in_mempool_after_commit;
            }
            return details;
        }
    };

    for (const bool accepted_in_mempool : {true, false}) {
        ChainSelectionGuard chain_guard{ChainType::MAIN};
        ManualExecutor executor;
        auto backend = std::make_unique<CommitTrackingWallet>();
        auto* wallet = backend.get();
        wallet->in_mempool_after_commit = accepted_in_mempool;
        wallet->get_wallet_txs_fn = [] { return std::set<interfaces::WalletTx>{}; };
        wallet->list_coins_fn = [] { return interfaces::Wallet::CoinsList{}; };
        wallet->get_balance_fn = [] { return 10 * COIN; };
        wallet->get_available_balance_fn = [](const wallet::CCoinControl&) { return 10 * COIN; };
        wallet->get_required_fee_fn = [](unsigned int) { return 1'000; };
        wallet->get_default_address_type_fn = [] { return OutputType::BECH32; };
        wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                           const wallet::CCoinControl&,
                                           bool,
                                           int& change_pos,
                                           CAmount& fee) -> util::Result<CTransactionRef> {
            change_pos = -1;
            fee = 1'000;
            CMutableTransaction tx;
            tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
            for (const auto& r : recipients) {
                tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
            }
            return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
        };

        WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
        const auto shutdown_model = qScopeGuard([&] {
            model.beginShutdown();
            executor.drainWithGui();
        });
        executor.drainWithGui();

        auto* payment = model.payment();
        SetValidRecipient(model);
        QVERIFY(model.prepareTransaction());
        executor.drainWithGui();
        QVERIFY(payment->currentTransactionCanSend());

        bool direct_fired{false};
        bool can_send_on_idle{true};
        bool retry_accepted{true};
        QMetaObject::Connection conn;
        conn = connect(payment, &WalletPayment::transactionOperationChanged, payment, [&] {
            if (payment->transactionOperation() == WalletPayment::TransactionOperation::Idle) {
                QObject::disconnect(conn);
                direct_fired = true;
                can_send_on_idle = payment->currentTransactionCanSend();
                retry_accepted = payment->sendTransaction();
            }
        }, Qt::DirectConnection);

        QVERIFY(payment->sendTransaction());
        executor.drainWithGui();

        QVERIFY(direct_fired);
        QVERIFY(!can_send_on_idle);
        QVERIFY(!retry_accepted);
        QCOMPARE(wallet->commit_calls, 1);

        // An intervening edit during a successful send must neither discard
        // currentTransaction() nor emit reviewedDraftInvalidated(), while
        // preserving the newer draft.
        if (accepted_in_mempool) {
            SetValidRecipient(model);
            model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(10'000);
            QVERIFY(model.prepareTransaction());
            executor.drainWithGui();
            QSignalSpy invalidated{payment, &WalletPayment::reviewedDraftInvalidated};
            QSignalSpy send_finished{payment, &WalletPayment::sendTransactionFinished};
            QVERIFY(payment->sendTransaction());
            QVERIFY(executor.pending() > 0);
            model.sendRecipientList()->currentRecipient()->amount()->setSatoshi(20'000);
            QVERIFY(payment->currentTransaction() != nullptr);
            executor.drainWithGui();
            QCOMPARE(send_finished.count(), 1);
            QVERIFY(send_finished.last().at(0).toBool());
            QCOMPARE(invalidated.count(), 0);
            QVERIFY(payment->currentTransaction() != nullptr);
            QVERIFY(!payment->currentTransactionCanSend());
            QCOMPARE(model.sendRecipientList()->currentRecipient()->amount()->satoshi(), CAmount{20'000});
            QCOMPARE(wallet->commit_calls, 2);
        }
    }
}

void WalletQmlModelTests::clearSentDraftClearsSelectedCoinsAndManualMode()
{
    ChainSelectionGuard chain_guard{ChainType::MAIN};
    ManualExecutor executor;
    auto backend = MakeReviewWallet();
    auto* wallet = backend.get();
    wallet->create_transaction_fn = [](const std::vector<wallet::CRecipient>& recipients,
                                       const wallet::CCoinControl&,
                                       bool,
                                       int& change_pos,
                                       CAmount& fee) -> util::Result<CTransactionRef> {
        change_pos = -1;
        fee = 1'000;
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        for (const auto& r : recipients) {
            tx.vout.emplace_back(r.nAmount, GetScriptForDestination(r.dest));
        }
        return util::Result<CTransactionRef>{MakeTransactionRef(std::move(tx))};
    };

    WalletQmlModel model{WalletSession::Create(executor, std::move(backend))};
    const auto shutdown_model = qScopeGuard([&] {
        model.beginShutdown();
        executor.drainWithGui();
    });
    executor.drainWithGui();

    SetValidRecipient(model);
    const COutPoint coin{Txid::FromUint256(uint256::ONE), 0};
    model.selectCoin(coin);
    QVERIFY(model.manualInputs());
    QVERIFY(model.isSelectedCoin(coin));

    QVERIFY(model.prepareTransaction());
    executor.drainWithGui();
    QVERIFY(model.payment()->sendTransaction());
    executor.drainWithGui();

    QVERIFY(model.sendRecipientList()->currentRecipient()->address()->address().isEmpty());
    QVERIFY(model.listSelectedCoins().empty());
    QVERIFY(!model.manualInputs());
}

void WalletQmlModelTests::createSendAllTransactionRejectsAbandonedConflictedAndImmatureCoins()
{
    ChainSelectionGuard chain_guard{ChainType::REGTEST};
    node::NodeContext node_context;
    auto chain = interfaces::MakeChain(node_context);
    wallet::CWallet raw_wallet{chain.get(), "sendall-validity-test", wallet::MakeInMemoryWalletDatabase()};
    QVERIFY(raw_wallet.LoadWalletFlags(wallet::WALLET_FLAG_DESCRIPTORS));
    raw_wallet.m_allow_fallback_fee = true;

    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    const std::string tpub{EncodeExtPubKey(master.Neuter())};
    FlatSigningProvider keys;
    std::string error;
    auto parsed = Parse("wpkh(" + tpub + "/0/*)", keys, error, /*require_checksum=*/false);
    QVERIFY2(parsed.size() == 1, error.c_str());
    CTxDestination wallet_dest;
    {
        LOCK(raw_wallet.cs_wallet);
        wallet::WalletDescriptor desc{std::move(parsed.front()), 0, 0, 10, 0};
        const auto spkm = raw_wallet.AddWalletDescriptor(desc, keys, "", /*internal=*/false);
        QVERIFY(spkm.has_value());
        raw_wallet.AddActiveScriptPubKeyMan(spkm->get().GetID(), OutputType::BECH32, /*internal=*/false);
        const auto d = spkm->get().GetNewDestination(OutputType::BECH32);
        QVERIFY(d.has_value());
        wallet_dest = *d;
    }

    const CScript script{GetScriptForDestination(wallet_dest)};
    const auto make_funding = [&](const Txid& prev_hash, const auto& state) -> COutPoint {
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{prev_hash, 0});
        tx.vout.emplace_back(100'000, script);
        const CTransactionRef ref{MakeTransactionRef(std::move(tx))};
        LOCK(raw_wallet.cs_wallet);
        auto* wtx = raw_wallet.AddToWallet(ref, wallet::TxStateInMempool{});
        Q_ASSERT(wtx != nullptr);
        wtx->m_state = state;
        return COutPoint{ref->GetHash(), 0};
    };

    const COutPoint abandoned_out = make_funding(Txid::FromUint256(uint256::FromHex("1111111111111111111111111111111111111111111111111111111111111111").value()), wallet::TxStateInactive{/*abandoned=*/true});
    const COutPoint conflicted_out = make_funding(Txid::FromUint256(uint256::FromHex("2222222222222222222222222222222222222222222222222222222222222222").value()), wallet::TxStateBlockConflicted{uint256::ONE, 1});

    CMutableTransaction coinbase_tx;
    coinbase_tx.vin.emplace_back(COutPoint{}, CScript{} << OP_0);
    coinbase_tx.vout.emplace_back(50 * COIN, script);
    const CTransactionRef coinbase_ref{MakeTransactionRef(std::move(coinbase_tx))};
    {
        LOCK(raw_wallet.cs_wallet);
        raw_wallet.SetLastBlockProcessed(/*block_height=*/5, uint256{});
        auto* wtx = raw_wallet.AddToWallet(coinbase_ref, wallet::TxStateInMempool{});
        QVERIFY(wtx != nullptr);
        wtx->m_state = wallet::TxStateConfirmed{uint256::ONE, 1, 0};
    }
    const COutPoint immature_out{coinbase_ref->GetHash(), 0};

    auto backend = std::make_unique<ReviewMockWallet>(&raw_wallet);
    const std::vector<wallet::CRecipient> recipients{{DecodeDestination(VALID_REGTEST_ADDRESS.toStdString()), 0, false}};
    for (const COutPoint& bad_out : {abandoned_out, conflicted_out, immature_out}) {
        wallet::CCoinControl control;
        control.m_allow_other_inputs = false;
        control.m_feerate = CFeeRate{1'000};
        control.fOverrideFeeRate = true;
        control.Select(bad_out);
        const auto res = CreateSendAllTransaction(*backend, recipients, control, /*remainder_index=*/0, /*sign=*/false);
        QVERIFY(!res.has_value());
        QCOMPARE(util::ErrorString(res).original, std::string("A selected input is no longer available."));
    }
}

void WalletQmlModelTests::addressListAndDescriptorsAreLazyUntilAccessed()
{
    class CountingAddressWallet final : public FakePasswordWallet
    {
    public:
        std::atomic_int get_addresses_calls{0};
        std::atomic_int raw_wallet_calls{0};
        std::vector<interfaces::WalletAddress> getAddresses() override
        {
            get_addresses_calls.fetch_add(1, std::memory_order_relaxed);
            return FakePasswordWallet::getAddresses();
        }
        wallet::CWallet* wallet() override
        {
            raw_wallet_calls.fetch_add(1, std::memory_order_relaxed);
            return FakePasswordWallet::wallet();
        }
    };

    const CTxDestination destination{DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())};
    CMutableTransaction tx;
    tx.vout.emplace_back(200'000, GetScriptForDestination(destination));
    const interfaces::WalletTx payment{MakeIncomingPayment(tx, {true})};

    auto backend = std::make_unique<CountingAddressWallet>();
    auto* wallet = backend.get();
    wallet->wallet_addresses.emplace_back(destination, true, wallet::AddressPurpose::RECEIVE, "paid");
    wallet->get_address_result = true;
    wallet->setWalletTxsFn([payment] { return std::set<interfaces::WalletTx>{payment}; });
    auto test_session = std::make_unique<TestWalletSession>(std::move(backend));
    WalletPreferences preferences{test_session->session->walletName(), test_session->preferences, nullptr};
    std::unique_ptr<WalletQmlModel, DrainWalletModel> wmodel{
        new WalletQmlModel(test_session->session, std::move(preferences))};
    QVERIFY(WaitForWalletModelReady(*wmodel));

    // Neither AddressListModel nor WalletDescriptorsModel should be created or scan on open.
    // WalletHistory itself reads labels once via wallet.getAddresses() during initial load.
    QCOMPARE(wmodel->findChild<AddressListModel*>(), nullptr);
    QCOMPARE(wmodel->findChild<WalletDescriptorsModel*>(), nullptr);
    const int baseline_get_addresses = wallet->get_addresses_calls.load();
    const int baseline_raw_wallet = wallet->raw_wallet_calls.load();
    QCOMPARE(baseline_get_addresses, 1);

    // Paid-address refusal still works via WalletHistory before AddressListModel is created.
    QVERIFY(!wmodel->setCurrentPaymentRequestAddress(VALID_MAINNET_ADDRESS));
    QCOMPARE(wmodel->findChild<AddressListModel*>(), nullptr);
    QCOMPARE(wallet->get_addresses_calls.load(), baseline_get_addresses);

    // Accessing addressListModel() lazily constructs and refreshes it.
    QVERIFY(wmodel->addressListModel() != nullptr);
    QTRY_VERIFY(wallet->get_addresses_calls.load() > baseline_get_addresses);
    QTRY_COMPARE(wmodel->addressListModel()->entryForAddress(VALID_MAINNET_ADDRESS).value(QStringLiteral("isUsed")).toBool(), true);

    // Accessing descriptors() lazily constructs and refreshes it.
    QVERIFY(wmodel->descriptors() != nullptr);
    QTRY_VERIFY(wallet->raw_wallet_calls.load() > baseline_raw_wallet);
}

void WalletQmlModelTests::getAddressLabelOnStrandDoesNotFallbackToGetAddresses()
{
    class LabelLookupWallet final : public FakePasswordWallet
    {
    public:
        int get_addresses_calls{0};
        std::vector<interfaces::WalletAddress> getAddresses() override
        {
            ++get_addresses_calls;
            return wallet_addresses;
        }
    };

    LabelLookupWallet wallet;
    const CTxDestination dest{DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())};
    wallet.wallet_addresses.emplace_back(dest, true, wallet::AddressPurpose::RECEIVE, "fallback-only");
    wallet.get_address_result = true;
    wallet.get_address_label.clear();

    QCOMPARE(GetAddressLabelOnStrand(wallet, VALID_MAINNET_ADDRESS), QString{});
    QCOMPARE(wallet.get_addresses_calls, 0);

    wallet.get_address_result = false;
    QCOMPARE(GetAddressLabelOnStrand(wallet, VALID_MAINNET_ADDRESS), QString{});
    QCOMPARE(wallet.get_addresses_calls, 0);

    wallet.get_address_result = true;
    wallet.get_address_label = "direct";
    QCOMPARE(GetAddressLabelOnStrand(wallet, VALID_MAINNET_ADDRESS), QStringLiteral("direct"));
    QCOMPARE(wallet.get_addresses_calls, 0);
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(WalletQmlModelTests)
#else
QTEST_MAIN(WalletQmlModelTests)
#endif
#include "test_walletqmlmodel.moc"
