// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_TEST_MOCKS_TESTDRAIN_H
#define BITCOIN_TEST_MOCKS_TESTDRAIN_H

#include <qml/nodesession.h>

#include <QCoreApplication>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>

namespace testutil {

// Wait for all tasks currently queued on `session.nodeStrand()` to finish, then
// flush queued GUI events. Uses shared completion state so a timeout never
// leaves a queued callback writing to destroyed stack memory.
[[nodiscard]] inline bool DrainNodeStrand(NodeSession& session, int timeout_ms = 5'000)
{
    auto done = std::make_shared<std::atomic_bool>(false);
    if (!session.nodeStrand().post([done] { done->store(true, std::memory_order_release); })) {
        return false;
    }
    const bool drained = QTest::qWaitFor([done] { return done->load(std::memory_order_acquire); }, timeout_ms);
    QCoreApplication::processEvents();
    return drained;
}

} // namespace testutil

#endif // BITCOIN_TEST_MOCKS_TESTDRAIN_H
