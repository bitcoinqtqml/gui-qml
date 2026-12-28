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
#include <outputtype.h>
#include <policy/feerate.h>
#include <policy/policy.h>

#include <QString>

#include <atomic>
#include <cassert>
#include <concepts>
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

// Sole owner and single-writer gateway for one open interfaces::Wallet.
// All Core wallet access is serialized FIFO on m_strand. Registered
// handlers are disconnected and m_wallet is destroyed directly on m_strand
// during close() (optionally calling wallet->remove() when unloading from Core).
class WalletSession final : public std::enable_shared_from_this<WalletSession>
{
public:
    static std::shared_ptr<WalletSession> Create(
        execution::Executor& pool,
        std::unique_ptr<interfaces::Wallet> wallet,
        NodeSession* node_session = nullptr);

    // Construct a session holding the wallet handle and a lock-safe unload
    // listener only. Safe to call while Core holds context.wallets_mutex.
    // Call prepareAsync() to read metadata on m_strand.
    static std::shared_ptr<WalletSession> CreatePending(
        execution::Executor& pool,
        std::unique_ptr<interfaces::Wallet> wallet,
        NodeSession* node_session = nullptr);

    ~WalletSession();

    WalletSession(const WalletSession&) = delete;
    WalletSession& operator=(const WalletSession&) = delete;

    // Schedule read or mutation work on the single-writer wallet strand.
    bool post(std::function<void(interfaces::Wallet&)> work);

    // Run a single-flight AsyncTask bound to m_strand with guaranteed-valid
    // interfaces::Wallet& access. Skips on_done if the wallet closed before execution.
    template <typename Work, typename Done, typename Failed = std::function<void(std::exception_ptr)>>
    bool run(execution::AsyncTask& task, Work work, Done on_done, Failed on_failed = {})
    {
        assert(&task.executor() == &m_strand);
        if (m_closing.load(std::memory_order_acquire)) return false;

        constexpr bool takes_cancel = std::invocable<Work&, interfaces::Wallet&, const std::atomic_bool&>;
        using Result = std::conditional_t<
            takes_cancel,
            std::invoke_result<Work&, interfaces::Wallet&, const std::atomic_bool&>,
            std::invoke_result<Work&, interfaces::Wallet&>>::type;

        auto self = shared_from_this();
        if constexpr (std::is_void_v<Result>) {
            return task.run(
                [self = std::move(self), work = std::move(work)](const std::atomic_bool& cancelled) mutable -> bool {
                    if (!self->m_wallet) return false;
                    if constexpr (takes_cancel) work(*self->m_wallet, cancelled);
                    else work(*self->m_wallet);
                    return true;
                },
                [on_done = std::move(on_done)](bool ran) mutable {
                    if (ran) on_done();
                },
                std::move(on_failed));
        } else {
            return task.run(
                [self = std::move(self), work = std::move(work)](const std::atomic_bool& cancelled) mutable -> std::optional<Result> {
                    if (!self->m_wallet) return std::nullopt;
                    if constexpr (takes_cancel) return work(*self->m_wallet, cancelled);
                    else return work(*self->m_wallet);
                },
                [on_done = std::move(on_done)](std::optional<Result> result) mutable {
                    if (result.has_value()) on_done(std::move(*result));
                },
                std::move(on_failed));
        }
    }

    // Register a Core wallet notification handler on the wallet strand.
    // Automatically disconnected on the wallet strand before wallet teardown.
    void registerHandler(std::function<std::unique_ptr<interfaces::Handler>(interfaces::Wallet&)> factory);

    // Read wallet metadata on m_strand and invoke on_prepared on m_strand.
    // If closed or unloaded before completion, releases m_wallet on m_strand
    // and passes ready = false (after any queued release drains if already closed).
    void prepareAsync(std::function<void(std::shared_ptr<WalletSession>, bool ready)> on_prepared);

    // Adopt the single wallet handleUnload registration owned by this session.
    // If unload already fired, invokes on_unload immediately outside the lock.
    void adoptUnloadHandler(std::function<void()> on_unload);

    // Begin async close: disconnect all handlers on the wallet strand, optionally call
    // wallet->remove() if remove_wallet is true, destroy interfaces::Wallet on
    // the wallet strand, close the strand, and invoke on_closed on the GUI thread.
    void close(bool remove_wallet = false, std::function<void()> on_closed = {});

    bool isClosing() const noexcept { return m_closing.load(std::memory_order_acquire); }
    bool isUnloaded() const noexcept { return m_unload_state->unloaded_flag.load(std::memory_order_acquire); }
    const QString& walletName() const noexcept { return m_wallet_name; }
    bool hasExternalSigner() const noexcept { return m_has_external_signer; }
    bool privateKeysDisabled() const noexcept { return m_private_keys_disabled; }
    bool isMultiKey() const noexcept { return m_is_multi_key; }
    bool isExternalSignerKeyScheme() const noexcept { return m_is_external_signer_key_scheme; }
    bool avoidReuse() const noexcept { return m_avoid_reuse; }
    bool initialIsCrypted() const noexcept { return m_initial_is_crypted; }
    bool initialIsLocked() const noexcept { return m_initial_is_locked; }
    OutputType defaultAddressType() const noexcept { return m_default_address_type; }
    const std::vector<OutputType>& supportedReceiveAddressTypes() const noexcept { return m_supported_receive_address_types; }
    static std::vector<OutputType> SupportedReceiveAddressTypes(interfaces::Wallet& wallet);
    CAmount initialBalance() const noexcept { return m_initial_balance; }
    CAmount initialAvailableBalance() const noexcept { return m_initial_available_balance; }
    CAmount minimumRelayFeePerKvB() const noexcept { return m_minimum_relay_fee_per_kvb; }
    CFeeRate dustRelayFee() const noexcept { return m_dust_relay_fee; }

    execution::Strand& strand() noexcept { return m_strand; }
    execution::Executor& pool() noexcept { return m_pool; }
    NodeSession* nodeSession() noexcept { return m_node_session; }

    // Debug/TSan assertion helper: true iff running on this session's strand.
    bool onStrand() const noexcept { return m_strand.onCurrentThread(); }

private:
    struct UnloadState {
        std::mutex mutex;
        std::atomic_bool unloaded_flag{false};
        bool adopted{false};
        bool unloaded{false};
        std::function<void()> adopted_callback;
        std::weak_ptr<WalletSession> session;
    };

    WalletSession(execution::Executor& pool,
                  std::unique_ptr<interfaces::Wallet> wallet,
                  NodeSession* node_session);
    void attachUnloadHandler();
    void populateMetadataOnStrand();
    void releaseWalletOnStrand(bool remove_wallet);

    execution::Executor& m_pool;
    NodeSession* m_node_session{nullptr};
    execution::Strand m_strand;
    std::unique_ptr<interfaces::Wallet> m_wallet;
    std::shared_ptr<UnloadState> m_unload_state{std::make_shared<UnloadState>()};
    std::unique_ptr<interfaces::Handler> m_unload_handler;
    std::vector<std::unique_ptr<interfaces::Handler>> m_handlers;
    QString m_wallet_name;
    bool m_has_external_signer{false};
    bool m_private_keys_disabled{false};
    bool m_is_multi_key{false};
    bool m_is_external_signer_key_scheme{false};
    bool m_avoid_reuse{false};
    bool m_initial_is_crypted{false};
    bool m_initial_is_locked{false};
    OutputType m_default_address_type{OutputType::BECH32};
    std::vector<OutputType> m_supported_receive_address_types;
    CAmount m_initial_balance{0};
    CAmount m_initial_available_balance{0};
    CAmount m_minimum_relay_fee_per_kvb{DEFAULT_MIN_RELAY_TX_FEE};
    CFeeRate m_dust_relay_fee{DUST_RELAY_TX_FEE};
    std::atomic_bool m_closing{false};
};

#endif // BITCOIN_QML_WALLETSESSION_H
