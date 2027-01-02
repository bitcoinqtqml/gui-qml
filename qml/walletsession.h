// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WALLETSESSION_H
#define BITCOIN_QML_WALLETSESSION_H

#include <qml/asynctask.h>
#include <qml/executor.h>
#include <qml/guithread.h>
#include <qml/strand.h>

#include <consensus/amount.h>
#include <interfaces/wallet.h>
#include <outputtype.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <primitives/transaction.h>

#include <QObject>
#include <QString>

#include <atomic>
#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace interfaces {
class Handler;
class Wallet;
} // namespace interfaces

class NodeSession;

// GUI-thread QObject owner and single-writer gateway for one open
// interfaces::Wallet. Worker tasks capture only a private std::shared_ptr<State>
// so releasing the last worker reference never destroys this QObject.
//
// Ordinary wallet calls are serialized FIFO on the session strand. Long-running
// background work (such as interrupted-import recovery rescans) runs directly
// on the shared elastic ThreadPool via runBackground(); close() aborts active
// background work and waits for it to return before removing or destroying the
// wallet handle on the wallet strand.
class WalletSession final : public QObject
{
    Q_OBJECT

public:
    class Pending;

    // Construct a pending non-QObject handle holding the wallet and a lock-safe
    // unload listener only. Safe to call while Core holds context.wallets_mutex.
    static Pending CreatePending(
        execution::Executor& pool,
        std::unique_ptr<interfaces::Wallet> wallet,
        NodeSession* node_session = nullptr);

    // Adopt a prepared Pending handle into a GUI-thread WalletSession QObject
    // and subscribe Core wallet notifications on the wallet strand.
    static std::shared_ptr<WalletSession> Adopt(Pending pending);

    // GUI-thread convenience helper for unit tests: populates metadata and
    // adopts immediately.
    static std::shared_ptr<WalletSession> Create(
        execution::Executor& pool,
        std::unique_ptr<interfaces::Wallet> wallet,
        NodeSession* node_session = nullptr);

    ~WalletSession() override;

    WalletSession(const WalletSession&) = delete;
    WalletSession& operator=(const WalletSession&) = delete;

    // Schedule read or mutation work on the single-writer wallet strand.
    [[nodiscard]] bool post(std::function<void(interfaces::Wallet&)> work);

    // Run a single-flight AsyncTask bound to this session's wallet strand with
    // guaranteed-valid interfaces::Wallet& access. Rejects unowned executors
    // and skips execution/on_done if closing.
    template <typename Work, typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    [[nodiscard]] bool run(execution::AsyncTask& task, Work work, Done on_done, Failed on_failed = {})
    {
        if (!ownsExecutor(task.executor()) || isClosing()) return false;

        constexpr bool takes_cancel = std::invocable<Work&, interfaces::Wallet&, const std::atomic_bool&>;
        using Result = std::conditional_t<
            takes_cancel,
            std::invoke_result<Work&, interfaces::Wallet&, const std::atomic_bool&>,
            std::invoke_result<Work&, interfaces::Wallet&>>::type;

        auto state = m_state;
        if constexpr (std::is_void_v<Result>) {
            return task.run(
                [state = std::move(state), work = std::move(work)](const std::atomic_bool& cancelled) mutable -> bool {
                    if (!state->m_wallet) return false;
                    if constexpr (takes_cancel) work(*state->m_wallet, cancelled);
                    else work(*state->m_wallet);
                    return true;
                },
                [on_done = std::move(on_done)](bool ran) mutable {
                    if (ran) on_done();
                },
                std::move(on_failed));
        } else {
            return task.run(
                [state = std::move(state), work = std::move(work)](const std::atomic_bool& cancelled) mutable -> std::optional<Result> {
                    if (!state->m_wallet) return std::nullopt;
                    if constexpr (takes_cancel) return work(*state->m_wallet, cancelled);
                    else return work(*state->m_wallet);
                },
                [on_done = std::move(on_done)](std::optional<Result> result) mutable {
                    if (result.has_value()) on_done(std::move(*result));
                },
                std::move(on_failed));
        }
    }

    // Run a single-flight long-running operation (e.g. recovery rescan) on the
    // elastic pool, off the serialized wallet strand. `on_cancel` is invoked
    // when close() begins so the operation unwinds before wallet removal and
    // destruction. `on_finished` runs on the pool worker after the background
    // slot is cleared (and after release scheduling if closing).
    [[nodiscard]] bool runBackground(
        std::function<void(interfaces::Wallet&)> work,
        std::function<void()> on_cancel = {},
        std::function<void()> on_finished = {});

    // Begin async close: reject new submissions, abort any active background
    // work, wait for it to finish, disconnect handlers and optionally call
    // wallet->remove() on the wallet strand, destroy interfaces::Wallet on the
    // wallet strand, emit closed() and invoke on_closed on the GUI thread.
    void close(bool remove_wallet = false, std::function<void()> on_closed = {});

    //! Request cancellation of any active wallet rescan (thread-safe).
    void abortRescan();

    bool ownsExecutor(const execution::Executor& executor) const noexcept;
    bool isClosing() const noexcept;
    bool isUnloaded() const noexcept;
    bool backgroundActive() const noexcept;
    quint64 latestTransactionEventSeq() const noexcept;
    int pendingTransactionEventCount() const noexcept;

    const QString& walletName() const noexcept;
    bool hasExternalSigner() const noexcept;
    bool privateKeysDisabled() const noexcept;
    bool isMultiKey() const noexcept;
    bool isExternalSignerKeyScheme() const noexcept;
    bool avoidReuse() const noexcept;
    bool initialIsCrypted() const noexcept;
    bool initialIsLocked() const noexcept;
    OutputType defaultAddressType() const noexcept;
    const std::vector<OutputType>& supportedReceiveAddressTypes() const noexcept;
    static std::vector<OutputType> SupportedReceiveAddressTypes(interfaces::Wallet& wallet);
    CAmount initialBalance() const noexcept;
    CAmount initialAvailableBalance() const noexcept;
    CAmount minimumRelayFeePerKvB() const noexcept;
    CFeeRate dustRelayFee() const noexcept;

    execution::Executor& strand() noexcept;
    execution::Executor& pool() noexcept;
    NodeSession* nodeSession() noexcept { return m_node_session; }

    // Debug/TSan assertion helper: true iff running on this session's strand.
    bool onStrand() const noexcept;

Q_SIGNALS:
    void statusChanged();
    void addressBookChanged();
    void canGetAddressesChanged();
    void rescanProgressChanged(const QString& title, int progress, bool active);
    void transactionChanged(const Txid& txid, ChangeType change, bool during_scan, quint64 event_seq);
    void unloaded();
    void closed();

private:
    struct State;
    struct UnloadState {
        std::mutex mutex;
        std::atomic_bool unloaded_flag{false};
        bool adopted{false};
        bool unloaded{false};
        std::weak_ptr<State> state;
    };

    struct State : std::enable_shared_from_this<State> {
        State(execution::Executor& pool_in,
              std::unique_ptr<interfaces::Wallet> wallet_in,
              NodeSession* node_session_in);

        void attachUnloadHandler();
        void populateMetadataOnStrand();
        void subscribeHandlersOnStrand();
        void prepareAsync(std::function<void(Pending, bool ready)> on_prepared);
        void postUnloaded();
        void scheduleReleaseAndCloseStrand(bool remove_wallet);
        void releaseWalletOnStrand(bool remove_wallet);
        void closeInternal(bool remove_wallet, std::function<void()> on_drained_worker, std::function<void()> on_closed_gui);
        bool runBackground(std::function<void(interfaces::Wallet&)> work,
                           std::function<void()> on_cancel,
                           std::function<void()> on_finished);
        void detachReceiver();

        execution::Executor& pool;
        NodeSession* node_session{nullptr};
        std::function<CFeeRate()> query_dust_relay_fee;
        execution::Strand strand;
        std::unique_ptr<interfaces::Wallet> m_wallet;
        std::shared_ptr<UnloadState> unload_state{std::make_shared<UnloadState>()};
        std::unique_ptr<interfaces::Handler> m_unload_handler;
        std::vector<std::unique_ptr<interfaces::Handler>> m_handlers;

        QString wallet_name;
        bool has_external_signer{false};
        bool private_keys_disabled{false};
        bool is_multi_key{false};
        bool is_external_signer_key_scheme{false};
        bool avoid_reuse{false};
        bool initial_is_crypted{false};
        bool initial_is_locked{false};
        OutputType default_address_type{OutputType::BECH32};
        std::vector<OutputType> supported_receive_address_types;
        CAmount initial_balance{0};
        CAmount initial_available_balance{0};
        CAmount minimum_relay_fee_per_kvb{DEFAULT_MIN_RELAY_TX_FEE};
        CFeeRate dust_relay_fee{DUST_RELAY_TX_FEE};

        std::atomic_bool scanning{false};
        std::atomic<int> last_reported_progress{-1};
        std::atomic<uint64_t> next_tx_event_seq{0};
        std::atomic<int> pending_tx_events{0};
        std::atomic_bool notifications_subscribed{false};

        mutable std::mutex lifecycle_mutex;
        std::atomic_bool closing_flag{false};
        bool closing{false};
        int active_aborts{0};
        bool remove_wallet_on_close{false};
        bool release_scheduled{false};
        bool background_active{false};
        bool background_cancel_active{false};
        std::function<void()> background_cancel;

        std::mutex receiver_mutex;
        WalletSession* receiver{nullptr};
        bool closed_emitted{false};
    };

    explicit WalletSession(std::shared_ptr<State> state);

    std::shared_ptr<State> m_state;
    NodeSession* m_node_session{nullptr};
};

// Non-QObject handle used off the GUI thread during wallet loading/preparation.
// If rejected or unloaded before adoption, closes and releases the wallet on its
// strand without ever constructing a WalletSession QObject.
class WalletSession::Pending final
{
public:
    Pending() = default;

    explicit operator bool() const noexcept { return static_cast<bool>(m_state); }
    const void* identity() const noexcept { return m_state.get(); }
    bool isClosing() const noexcept;
    bool isUnloaded() const noexcept;
    const QString& walletName() const noexcept;
    bool isExternalSignerKeyScheme() const noexcept;
    bool privateKeysDisabled() const noexcept;
    bool isMultiKey() const noexcept;

    void prepareAsync(std::function<void(Pending, bool ready)> on_prepared);
    void close(bool remove_wallet = false, std::function<void()> on_closed_gui = {});
    void closeAndDrainOnWorker(bool remove_wallet, std::function<void()> on_drained_worker);

private:
    friend class WalletSession;
    explicit Pending(std::shared_ptr<State> state) : m_state(std::move(state)) {}
    std::shared_ptr<State> m_state;
};

Q_DECLARE_METATYPE(Txid)
Q_DECLARE_METATYPE(ChangeType)

#endif // BITCOIN_QML_WALLETSESSION_H
