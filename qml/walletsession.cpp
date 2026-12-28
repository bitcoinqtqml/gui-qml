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

std::shared_ptr<WalletSession> WalletSession::Create(
    execution::Executor& pool,
    std::unique_ptr<interfaces::Wallet> wallet,
    NodeSession* node_session)
{
    if (!wallet) return {};
    return std::shared_ptr<WalletSession>(new WalletSession(pool, std::move(wallet), node_session));
}

WalletSession::WalletSession(execution::Executor& pool,
                             std::unique_ptr<interfaces::Wallet> wallet,
                             NodeSession* node_session)
    : m_pool(pool),
      m_node_session(node_session),
      m_strand(pool),
      m_wallet(std::move(wallet))
{
    if (m_wallet) {
        const std::string raw_name = m_wallet->getWalletName();
        m_wallet_name = QString::fromStdString(raw_name);
        m_has_external_signer = m_wallet->hasExternalSigner();
        m_private_keys_disabled = m_wallet->privateKeysDisabled();
        m_initial_is_crypted = m_wallet->isCrypted();
        m_initial_is_locked = m_wallet->isLocked();
        m_default_address_type = m_wallet->getDefaultAddressType();
        m_initial_balance = m_wallet->getBalance();
        m_initial_available_balance = m_wallet->getAvailableBalance(wallet::CCoinControl{});
        m_supported_receive_address_types = SupportedReceiveAddressTypes(*m_wallet);
        if (const wallet::CWallet* raw_wallet = m_wallet->wallet()) {
            LOCK(raw_wallet->cs_wallet);
            m_is_external_signer_key_scheme = raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_EXTERNAL_SIGNER);
            m_avoid_reuse = raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_AVOID_REUSE);
            if (!m_is_external_signer_key_scheme && !raw_wallet->IsWalletFlagSet(wallet::WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
                m_is_multi_key = WalletUsesMultiKeyDescriptor(*raw_wallet);
            }
            m_minimum_relay_fee_per_kvb = std::max<CAmount>(
                DEFAULT_MIN_RELAY_TX_FEE, raw_wallet->chain().relayMinFee().GetFeePerK());
        }
        if (m_node_session) m_dust_relay_fee = m_node_session->m_node.getDustRelayFee();
    }
}

WalletSession::~WalletSession()
{
    // If close() was already called and drained, m_wallet and m_handlers are
    // already null/empty. Otherwise clean up safely.
    if (!m_handlers.empty()) {
        for (const auto& h : m_handlers) {
            if (h) h->disconnect();
        }
        m_handlers.clear();
    }
    m_wallet.reset();
}

bool WalletSession::post(std::function<void(interfaces::Wallet&)> work)
{
    if (!work || m_closing.load(std::memory_order_acquire)) return false;
    return m_strand.post([self = shared_from_this(), work = std::move(work)] {
        if (!self->m_wallet) return;
        work(*self->m_wallet);
    });
}

void WalletSession::registerHandler(std::function<std::unique_ptr<interfaces::Handler>(interfaces::Wallet&)> factory)
{
    if (!factory || m_closing.load(std::memory_order_acquire)) return;
    m_strand.post([self = shared_from_this(), factory = std::move(factory)] {
        if (!self->m_wallet) return;
        if (auto handler = factory(*self->m_wallet)) {
            self->m_handlers.push_back(std::move(handler));
        }
    });
}

void WalletSession::close(bool remove_wallet, std::function<void()> on_closed)
{
    if (!m_closing.exchange(true, std::memory_order_acq_rel)) {
        m_strand.post([self = shared_from_this(), remove_wallet] {
            for (const auto& h : self->m_handlers) {
                if (h) h->disconnect();
            }
            self->m_handlers.clear();
            if (self->m_wallet) {
                if (remove_wallet) self->m_wallet->remove();
                self->m_wallet.reset();
            }
        });
        m_strand.close();
    }

    if (!on_closed) return;

    auto done = std::make_shared<std::function<void()>>(std::move(on_closed));
    m_strand.whenDrained([done] {
        guithread::PostToGui([done] {
            if (*done) (*done)();
        });
    });
}
