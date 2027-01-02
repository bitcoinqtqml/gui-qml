// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/walletsession.h>

#include <qml/nodesession.h>

#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <interfaces/wallet.h>
#include <wallet/coincontrol.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/wallet.h>

#include <QScopeGuard>

#include <algorithm>
#include <array>
#include <cassert>
#include <string>
#include <utility>

namespace {
bool WalletUsesMultiKeyDescriptor(const wallet::CWallet& wallet)
{
    for (const auto* spk_man : wallet.GetActiveScriptPubKeyMans()) {
        const auto* descriptor_spk_man = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(spk_man);
        if (!descriptor_spk_man) continue;
        std::string descriptor;
        if (descriptor_spk_man->GetDescriptorString(descriptor, /*priv=*/false) &&
            descriptor.find("multi(") != std::string::npos) {
            return true;
        }
    }
    return false;
}
} // namespace

std::vector<OutputType> WalletSession::SupportedReceiveAddressTypes(interfaces::Wallet& wallet)
{
    std::vector<OutputType> types;
    const std::array ordered_types{
        OutputType::BECH32M,
        OutputType::BECH32,
        OutputType::P2SH_SEGWIT,
        OutputType::LEGACY,
    };
    if (const wallet::CWallet* raw_wallet = wallet.wallet()) {
        LOCK(raw_wallet->cs_wallet);
        if (!wallet.canGetAddresses()) return types;
        for (const OutputType type : ordered_types) {
            if (const auto* spk_man = raw_wallet->GetScriptPubKeyMan(type, /*internal=*/false);
                spk_man && spk_man->CanGetAddresses()) {
                types.push_back(type);
            }
        }
        return types;
    }
    if (!wallet.canGetAddresses()) return types;
    const bool taproot_enabled = wallet.taprootEnabled();
    for (const OutputType type : ordered_types) {
        if (type == OutputType::BECH32M && !taproot_enabled) continue;
        types.push_back(type);
    }
    return types;
}

WalletSession::State::State(execution::Executor& pool_in,
                            std::unique_ptr<interfaces::Wallet> wallet_in,
                            NodeSession* node_session_in)
    : pool(pool_in),
      node_session(node_session_in),
      strand(pool_in),
      m_wallet(std::move(wallet_in))
{
    if (node_session_in) {
        auto node_state = node_session_in->state();
        query_dust_relay_fee = [node_state = std::move(node_state)] {
            return node_state->m_node.getDustRelayFee();
        };
    }
}

void WalletSession::State::attachUnloadHandler()
{
    if (!m_wallet) return;
    unload_state->state = weak_from_this();
    // Capture only shared UnloadState so the callback remains memory-safe even
    // if a mock fires a copied callback after State destruction.
    m_unload_handler = m_wallet->handleUnload([u_state = unload_state] {
        u_state->unloaded_flag.store(true, std::memory_order_release);
        std::shared_ptr<State> target;
        bool adopted{false};
        {
            std::lock_guard lock{u_state->mutex};
            u_state->unloaded = true;
            adopted = u_state->adopted;
            target = u_state->state.lock();
        }
        if (!target) return;
        if (adopted) {
            target->postUnloaded();
        } else {
            target->closeInternal(/*remove_wallet=*/false, {}, {});
        }
    });
}

void WalletSession::State::populateMetadataOnStrand()
{
    if (!m_wallet) return;
    const std::string raw_name = m_wallet->getWalletName();
    wallet_name = QString::fromStdString(raw_name);
    has_external_signer = m_wallet->hasExternalSigner();
    private_keys_disabled = m_wallet->privateKeysDisabled();
    initial_is_crypted = m_wallet->isCrypted();
    initial_is_locked = m_wallet->isLocked();
    default_address_type = m_wallet->getDefaultAddressType();
    initial_balance = m_wallet->getBalance();
    initial_available_balance = m_wallet->getAvailableBalance(wallet::CCoinControl{});
    supported_receive_address_types = SupportedReceiveAddressTypes(*m_wallet);
    if (const wallet::CWallet* raw_wallet = m_wallet->wallet()) {
        LOCK(raw_wallet->cs_wallet);
        is_external_signer_key_scheme = raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_EXTERNAL_SIGNER);
        avoid_reuse = raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_AVOID_REUSE);
        if (!is_external_signer_key_scheme && !raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
            is_multi_key = WalletUsesMultiKeyDescriptor(*raw_wallet);
        }
        minimum_relay_fee_per_kvb = std::max<CAmount>(
            DEFAULT_MIN_RELAY_TX_FEE, raw_wallet->chain().relayMinFee().GetFeePerK());
    }
    if (query_dust_relay_fee) {
        dust_relay_fee = query_dust_relay_fee();
    }
}

void WalletSession::State::subscribeHandlersOnStrand()
{
    if (closing_flag.load(std::memory_order_acquire)) return;
    if (notifications_subscribed.exchange(true, std::memory_order_acq_rel)) return;
    auto self = shared_from_this();
    strand.post([self] {
        if (!self->m_wallet || self->closing_flag.load(std::memory_order_acquire)) return;
        interfaces::Wallet& wallet = *self->m_wallet;
        const std::weak_ptr<State> weak = self;
        if (auto h = wallet.handleStatusChanged([weak] {
                auto state = weak.lock();
                if (!state) return;
                guithread::PostToGui([state] {
                    WalletSession* target{nullptr};
                    {
                        std::lock_guard lock{state->receiver_mutex};
                        target = state->receiver;
                    }
                    if (target && !state->closing_flag.load(std::memory_order_acquire)) {
                        Q_EMIT target->statusChanged();
                    }
                });
            })) {
            self->m_handlers.push_back(std::move(h));
        }
        if (auto h = wallet.handleAddressBookChanged(
                [weak](const CTxDestination&, const std::string&, bool, wallet::AddressPurpose, ChangeType) {
                    auto state = weak.lock();
                    if (!state) return;
                    guithread::PostToGui([state] {
                        WalletSession* target{nullptr};
                        {
                            std::lock_guard lock{state->receiver_mutex};
                            target = state->receiver;
                        }
                        if (target && !state->closing_flag.load(std::memory_order_acquire)) {
                            Q_EMIT target->addressBookChanged();
                        }
                    });
                })) {
            self->m_handlers.push_back(std::move(h));
        }
        if (auto h = wallet.handleCanGetAddressesChanged([weak] {
                auto state = weak.lock();
                if (!state) return;
                guithread::PostToGui([state] {
                    WalletSession* target{nullptr};
                    {
                        std::lock_guard lock{state->receiver_mutex};
                        target = state->receiver;
                    }
                    if (target && !state->closing_flag.load(std::memory_order_acquire)) {
                        Q_EMIT target->canGetAddressesChanged();
                    }
                });
            })) {
            self->m_handlers.push_back(std::move(h));
        }
        // Sample rescan state at the callback before queued GUI delivery can
        // observe the end of the scan.
        if (auto h = wallet.handleShowProgress([weak](const std::string& title, int progress) {
                auto state = weak.lock();
                if (!state) return;
                const int clamped = std::clamp(progress, 0, 100);
                const bool active = clamped < 100;
                state->scanning.store(active, std::memory_order_release);
                const int next_token = active ? clamped : -1;
                if (state->last_reported_progress.exchange(next_token, std::memory_order_acq_rel) == next_token) {
                    return;
                }
                const QString qtitle = QString::fromStdString(title);
                guithread::PostToGui([state, qtitle, clamped, active] {
                    WalletSession* target{nullptr};
                    {
                        std::lock_guard lock{state->receiver_mutex};
                        target = state->receiver;
                    }
                    if (target && !state->closing_flag.load(std::memory_order_acquire)) {
                        Q_EMIT target->rescanProgressChanged(qtitle, clamped, active);
                    }
                });
            })) {
            self->m_handlers.push_back(std::move(h));
        }
        if (auto h = wallet.handleTransactionChanged([weak](const Txid& id, ChangeType change) {
                auto state = weak.lock();
                if (!state) return;
                state->pending_tx_events.fetch_add(1, std::memory_order_acq_rel);
                const bool during_scan = state->scanning.load(std::memory_order_acquire);
                const quint64 event_seq = state->next_tx_event_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
                guithread::PostToGui([state, id, change, during_scan, event_seq] {
                    const auto done = qScopeGuard([state] {
                        state->pending_tx_events.fetch_sub(1, std::memory_order_acq_rel);
                    });
                    WalletSession* target{nullptr};
                    {
                        std::lock_guard lock{state->receiver_mutex};
                        target = state->receiver;
                    }
                    if (target && !state->closing_flag.load(std::memory_order_acquire)) {
                        Q_EMIT target->transactionChanged(id, change, during_scan, event_seq);
                    }
                });
            })) {
            self->m_handlers.push_back(std::move(h));
        }
    });
}

void WalletSession::State::postUnloaded()
{
    auto self = shared_from_this();
    guithread::PostToGui([self] {
        WalletSession* target{nullptr};
        {
            std::lock_guard lock{self->receiver_mutex};
            target = self->receiver;
        }
        if (target && !self->closing_flag.load(std::memory_order_acquire)) {
            Q_EMIT target->unloaded();
        }
    });
}

void WalletSession::State::prepareAsync(std::function<void(Pending, bool ready)> on_prepared)
{
    auto self = shared_from_this();
    auto cb = std::make_shared<std::function<void(Pending, bool)>>(std::move(on_prepared));
    if (!strand.post([self, cb]() mutable {
            bool ready = !self->closing_flag.load(std::memory_order_acquire) &&
                         !self->unload_state->unloaded_flag.load(std::memory_order_acquire) &&
                         self->m_wallet != nullptr;
            if (ready) {
                self->populateMetadataOnStrand();
                ready = !self->closing_flag.load(std::memory_order_acquire) &&
                        !self->unload_state->unloaded_flag.load(std::memory_order_acquire) &&
                        self->m_wallet != nullptr;
            }
            if (!ready) {
                {
                    std::lock_guard lock{self->lifecycle_mutex};
                    self->closing = true;
                    self->closing_flag.store(true, std::memory_order_release);
                    self->release_scheduled = true;
                }
                self->releaseWalletOnStrand(/*remove_wallet=*/false);
                self->strand.close();
            }
            if (*cb) {
                auto fn = std::exchange(*cb, {});
                fn(Pending{std::move(self)}, ready);
            }
        })) {
        closeInternal(/*remove_wallet=*/false, {}, {});
        strand.whenDrained([self, cb]() mutable {
            if (*cb) {
                auto fn = std::exchange(*cb, {});
                fn(Pending{std::move(self)}, false);
            }
        });
    }
}

void WalletSession::State::scheduleReleaseAndCloseStrand(bool remove_wallet)
{
    auto self = shared_from_this();
    if (!strand.post([self, remove_wallet] {
            self->releaseWalletOnStrand(remove_wallet);
        })) {
        releaseWalletOnStrand(remove_wallet);
    }
    strand.close();
}

void WalletSession::State::releaseWalletOnStrand(bool remove_wallet)
{
    if (m_unload_handler) {
        m_unload_handler->disconnect();
        m_unload_handler.reset();
    }
    if (!m_handlers.empty()) {
        for (const auto& h : m_handlers) {
            if (h) h->disconnect();
        }
        m_handlers.clear();
    }
    if (m_wallet) {
        if (remove_wallet) m_wallet->remove();
        m_wallet.reset();
    }
}

bool WalletSession::State::runBackground(std::function<void(interfaces::Wallet&)> work,
                                         std::function<void()> on_cancel,
                                         std::function<void()> on_finished)
{
    if (!work) return false;
    {
        std::lock_guard lock{lifecycle_mutex};
        if (closing || background_active || !m_wallet) return false;
        background_active = true;
        background_cancel = std::move(on_cancel);
    }

    auto self = shared_from_this();
    auto finish_slot = [self] {
        bool schedule_release{false};
        bool remove_wallet{false};
        {
            std::lock_guard lock{self->lifecycle_mutex};
            self->background_active = false;
            self->background_cancel = {};
            if (self->closing && !self->release_scheduled && !self->background_cancel_active && self->active_aborts == 0) {
                self->release_scheduled = true;
                schedule_release = true;
                remove_wallet = self->remove_wallet_on_close;
            }
        }
        if (schedule_release) {
            self->scheduleReleaseAndCloseStrand(remove_wallet);
        }
    };

    const bool posted = pool.post([self, work = std::move(work), on_finished = std::move(on_finished), finish_slot]() mutable {
        if (self->m_wallet) {
            try {
                work(*self->m_wallet);
            } catch (...) {
            }
        }
        // Clear the background slot (and schedule release if closing) before
        // notifying the caller so an immediate retry never sees background_active.
        finish_slot();
        if (on_finished) {
            on_finished();
        }
    });
    if (!posted) {
        finish_slot();
        return false;
    }
    return true;
}

void WalletSession::State::closeInternal(bool remove_wallet,
                                         std::function<void()> on_drained_worker,
                                         std::function<void()> on_closed_gui)
{
    std::function<void()> cancel_bg;
    bool first_close{false};
    bool schedule_release{false};
    bool effective_remove{remove_wallet};
    {
        std::lock_guard lock{lifecycle_mutex};
        if (!release_scheduled) {
            remove_wallet_on_close = remove_wallet_on_close || remove_wallet;
        }
        effective_remove = remove_wallet_on_close;
        first_close = !std::exchange(closing, true);
        closing_flag.store(true, std::memory_order_release);
        cancel_bg = std::exchange(background_cancel, {});
        if (cancel_bg) {
            background_cancel_active = true;
        }
        if (!background_active && !background_cancel_active && active_aborts == 0 && !release_scheduled) {
            release_scheduled = true;
            schedule_release = true;
        }
    }

    if (cancel_bg) {
        auto self = shared_from_this();
        // Relies on pinned Core src/wallet/interfaces.cpp:160 where
        // abortRescan() only sets an atomic flag, so inline fallback is
        // non-blocking if the pool rejects the task during shutdown.
        auto run_cancel = [self, cancel_bg = std::move(cancel_bg)] {
            const auto finish_cancel = qScopeGuard([&self] {
                bool release_after_cancel{false};
                bool remove_after_cancel{false};
                {
                    std::lock_guard lock{self->lifecycle_mutex};
                    self->background_cancel_active = false;
                    if (self->closing && !self->release_scheduled && !self->background_active && self->active_aborts == 0) {
                        self->release_scheduled = true;
                        release_after_cancel = true;
                        remove_after_cancel = self->remove_wallet_on_close;
                    }
                }
                if (release_after_cancel) {
                    self->scheduleReleaseAndCloseStrand(remove_after_cancel);
                }
            });
            cancel_bg();
        };
        if (!pool.post(run_cancel)) {
            run_cancel();
        }
    }
    if (schedule_release) {
        scheduleReleaseAndCloseStrand(effective_remove);
    }

    bool has_receiver{false};
    {
        std::lock_guard lock{receiver_mutex};
        has_receiver = receiver != nullptr;
    }

    if ((first_close && has_receiver) || on_drained_worker || on_closed_gui) {
        auto self = shared_from_this();
        auto worker_cb = std::make_shared<std::function<void()>>(std::move(on_drained_worker));
        auto gui_cb = std::make_shared<std::function<void()>>(std::move(on_closed_gui));
        strand.whenDrained([self, first_close, worker_cb, gui_cb] {
            if (*worker_cb) {
                auto fn = std::exchange(*worker_cb, {});
                fn();
            }
            if (first_close || *gui_cb) {
                guithread::PostToGui([self, gui_cb] {
                    WalletSession* target{nullptr};
                    bool emit_closed{false};
                    {
                        std::lock_guard lock{self->receiver_mutex};
                        target = self->receiver;
                        if (target && !self->closed_emitted) {
                            self->closed_emitted = true;
                            emit_closed = true;
                        }
                    }
                    if (emit_closed) {
                        Q_EMIT target->closed();
                    }
                    if (*gui_cb) {
                        auto fn = std::exchange(*gui_cb, {});
                        fn();
                    }
                });
            }
        });
    }
}

void WalletSession::State::detachReceiver()
{
    std::lock_guard lock{receiver_mutex};
    receiver = nullptr;
}

// ---------------------------------------------------------------------------
// WalletSession::Pending
// ---------------------------------------------------------------------------

bool WalletSession::Pending::isClosing() const noexcept
{
    return !m_state || m_state->closing_flag.load(std::memory_order_acquire);
}

bool WalletSession::Pending::isUnloaded() const noexcept
{
    return !m_state || m_state->unload_state->unloaded_flag.load(std::memory_order_acquire);
}

const QString& WalletSession::Pending::walletName() const noexcept
{
    static const QString empty;
    return m_state ? m_state->wallet_name : empty;
}

bool WalletSession::Pending::isExternalSignerKeyScheme() const noexcept
{
    return m_state && m_state->is_external_signer_key_scheme;
}

bool WalletSession::Pending::privateKeysDisabled() const noexcept
{
    return m_state && m_state->private_keys_disabled;
}

bool WalletSession::Pending::isMultiKey() const noexcept
{
    return m_state && m_state->is_multi_key;
}

void WalletSession::Pending::prepareAsync(std::function<void(Pending, bool ready)> on_prepared)
{
    if (!m_state) {
        if (on_prepared) on_prepared(Pending{}, false);
        return;
    }
    m_state->prepareAsync(std::move(on_prepared));
}

void WalletSession::Pending::close(bool remove_wallet, std::function<void()> on_closed_gui)
{
    if (!m_state) {
        if (on_closed_gui) {
            guithread::PostToGui(std::move(on_closed_gui));
        }
        return;
    }
    m_state->closeInternal(remove_wallet, {}, std::move(on_closed_gui));
}

void WalletSession::Pending::closeAndDrainOnWorker(bool remove_wallet, std::function<void()> on_drained_worker)
{
    if (!m_state) {
        if (on_drained_worker) on_drained_worker();
        return;
    }
    m_state->closeInternal(remove_wallet, std::move(on_drained_worker), {});
}

// ---------------------------------------------------------------------------
// WalletSession
// ---------------------------------------------------------------------------

WalletSession::Pending WalletSession::CreatePending(
    execution::Executor& pool,
    std::unique_ptr<interfaces::Wallet> wallet,
    NodeSession* node_session)
{
    if (!wallet) return {};
    auto state = std::make_shared<State>(pool, std::move(wallet), node_session);
    state->attachUnloadHandler();
    return Pending{std::move(state)};
}

std::shared_ptr<WalletSession> WalletSession::Adopt(Pending pending)
{
    assert(guithread::IsOnGuiThread());
    if (!pending.m_state) return {};
    auto state = std::move(pending.m_state);
    auto session = std::shared_ptr<WalletSession>(new WalletSession(state));
    {
        std::lock_guard lock{state->receiver_mutex};
        state->receiver = session.get();
    }
    bool already_unloaded{false};
    {
        std::lock_guard lock{state->unload_state->mutex};
        state->unload_state->adopted = true;
        already_unloaded = state->unload_state->unloaded;
    }
    if (already_unloaded) {
        state->postUnloaded();
    } else {
        state->subscribeHandlersOnStrand();
    }
    return session;
}

std::shared_ptr<WalletSession> WalletSession::Create(
    execution::Executor& pool,
    std::unique_ptr<interfaces::Wallet> wallet,
    NodeSession* node_session)
{
    if (!wallet) return {};
    auto state = std::make_shared<State>(pool, std::move(wallet), node_session);
    state->attachUnloadHandler();
    state->populateMetadataOnStrand();
    return Adopt(Pending{std::move(state)});
}

WalletSession::WalletSession(std::shared_ptr<State> state)
    : QObject(),
      m_state(std::move(state)),
      m_node_session(m_state ? m_state->node_session : nullptr)
{
}

WalletSession::~WalletSession()
{
    if (!m_state) return;
    m_state->detachReceiver();
    m_state->closeInternal(/*remove_wallet=*/false, {}, {});
}

bool WalletSession::post(std::function<void(interfaces::Wallet&)> work)
{
    if (!work || isClosing()) return false;
    auto state = m_state;
    return state->strand.post([state, work = std::move(work)] {
        if (!state->m_wallet) return;
        work(*state->m_wallet);
    });
}

bool WalletSession::runBackground(
    std::function<void(interfaces::Wallet&)> work,
    std::function<void()> on_cancel,
    std::function<void()> on_finished)
{
    return m_state->runBackground(std::move(work), std::move(on_cancel), std::move(on_finished));
}

void WalletSession::close(bool remove_wallet, std::function<void()> on_closed)
{
    m_state->closeInternal(remove_wallet, {}, std::move(on_closed));
}

void WalletSession::abortRescan()
{
    if (!m_state) return;
    {
        std::lock_guard lock{m_state->lifecycle_mutex};
        if (m_state->closing || m_state->release_scheduled || !m_state->m_wallet) return;
        ++m_state->active_aborts;
    }
    auto self = m_state;
    auto run_abort = [self] {
        const auto finish_abort = qScopeGuard([&self] {
            bool release_after_abort{false};
            bool remove_after_abort{false};
            {
                std::lock_guard lock{self->lifecycle_mutex};
                --self->active_aborts;
                if (self->closing && !self->release_scheduled && !self->background_active
                    && !self->background_cancel_active && self->active_aborts == 0) {
                    self->release_scheduled = true;
                    release_after_abort = true;
                    remove_after_abort = self->remove_wallet_on_close;
                }
            }
            if (release_after_abort) {
                self->scheduleReleaseAndCloseStrand(remove_after_abort);
            }
        });
        if (self->m_wallet) {
            self->m_wallet->abortRescan();
        }
    };
    // Dispatch off the GUI thread and off the serialized wallet strand so
    // IPC abort calls never block the UI or wait behind the active scan.
    if (!m_state->pool.post(run_abort)) {
        run_abort();
    }
}

bool WalletSession::ownsExecutor(const execution::Executor& executor) const noexcept
{
    return m_state && &executor == &m_state->strand;
}

bool WalletSession::isClosing() const noexcept
{
    return !m_state || m_state->closing_flag.load(std::memory_order_acquire);
}

bool WalletSession::isUnloaded() const noexcept
{
    return !m_state || m_state->unload_state->unloaded_flag.load(std::memory_order_acquire);
}

bool WalletSession::backgroundActive() const noexcept
{
    if (!m_state) return false;
    std::lock_guard lock{m_state->lifecycle_mutex};
    return m_state->background_active;
}

quint64 WalletSession::latestTransactionEventSeq() const noexcept
{
    return m_state ? m_state->next_tx_event_seq.load(std::memory_order_acquire) : 0;
}

int WalletSession::pendingTransactionEventCount() const noexcept
{
    return m_state ? m_state->pending_tx_events.load(std::memory_order_acquire) : 0;
}

const QString& WalletSession::walletName() const noexcept { return m_state->wallet_name; }
bool WalletSession::hasExternalSigner() const noexcept { return m_state->has_external_signer; }
bool WalletSession::privateKeysDisabled() const noexcept { return m_state->private_keys_disabled; }
bool WalletSession::isMultiKey() const noexcept { return m_state->is_multi_key; }
bool WalletSession::isExternalSignerKeyScheme() const noexcept { return m_state->is_external_signer_key_scheme; }
bool WalletSession::avoidReuse() const noexcept { return m_state->avoid_reuse; }
bool WalletSession::initialIsCrypted() const noexcept { return m_state->initial_is_crypted; }
bool WalletSession::initialIsLocked() const noexcept { return m_state->initial_is_locked; }
OutputType WalletSession::defaultAddressType() const noexcept { return m_state->default_address_type; }
const std::vector<OutputType>& WalletSession::supportedReceiveAddressTypes() const noexcept { return m_state->supported_receive_address_types; }
CAmount WalletSession::initialBalance() const noexcept { return m_state->initial_balance; }
CAmount WalletSession::initialAvailableBalance() const noexcept { return m_state->initial_available_balance; }
CAmount WalletSession::minimumRelayFeePerKvB() const noexcept { return m_state->minimum_relay_fee_per_kvb; }
CFeeRate WalletSession::dustRelayFee() const noexcept { return m_state->dust_relay_fee; }

execution::Executor& WalletSession::strand() noexcept { return m_state->strand; }
execution::Executor& WalletSession::pool() noexcept { return m_state->pool; }
bool WalletSession::onStrand() const noexcept { return m_state->strand.onCurrentThread(); }
