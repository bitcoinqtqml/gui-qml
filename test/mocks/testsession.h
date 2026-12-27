// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_TEST_MOCKS_TESTSESSION_H
#define BITCOIN_TEST_MOCKS_TESTSESSION_H

#include <qml/models/preferencesstore.h>
#include <qml/nodesession.h>
#include <qml/threadpool.h>
#include <qml/walletsession.h>

#include <common/args.h>
#include <interfaces/wallet.h>
#include <univalue.h>

#include <memory>

// Convenience RAII bundle for unit tests that need a real ThreadPool,
// NodeSession, and PreferencesStore. Declare AFTER MockNode so reverse-order
// destruction always drains and joins pool threads before MockNode dies.
struct TestNodeSession {
    execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
    NodeSession session;
    PreferencesStore preferences;

    explicit TestNodeSession(interfaces::Node& node)
        : session(pool, node), preferences(pool)
    {
    }
};

// Convenience RAII bundle for unit tests that construct WalletQmlModel from a
// mock interfaces::Wallet (and optional interfaces::Node*). Declare BEFORE
// WalletQmlModel so reverse-order destruction tears down the model first, then
// closes the session and joins pool threads cleanly.
struct TestWalletSession {
    ArgsManager default_args;
    execution::ThreadPool pool{execution::ThreadPool::Config{.min_threads = 2}};
    PreferencesStore preferences;
    std::unique_ptr<NodeSession> node_session;
    std::shared_ptr<WalletSession> session;

    explicit TestWalletSession(std::unique_ptr<interfaces::Wallet> wallet,
                               interfaces::Node* node = nullptr,
                               ArgsManager* args = nullptr)
        : preferences(pool),
          node_session(node ? std::make_unique<NodeSession>(pool, *node) : nullptr)
    {
        if (!args) {
            default_args.LockSettings([](common::Settings& settings) {
                settings.forced_settings["settings"] = false;
            });
        }
        session = WalletSession::Create(pool, std::move(wallet), node_session.get(), &preferences,
                                        args ? *args : default_args);
    }
};

#endif // BITCOIN_TEST_MOCKS_TESTSESSION_H
