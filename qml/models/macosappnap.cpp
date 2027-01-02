// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/macosappnap.h>

#include <utility>

QmlAppNapController::QmlAppNapController(std::function<void(bool)> toggle_fn)
    : m_toggle_fn(std::move(toggle_fn))
#if defined(Q_OS_MACOS)
    , m_inhibitor(m_toggle_fn ? nullptr : std::make_unique<QmlAppNapInhibitor>())
#endif
{
}

QmlAppNapController::~QmlAppNapController()
{
    setInhibited(false);
}

void QmlAppNapController::setInhibited(bool inhibit)
{
    if (m_inhibited == inhibit) return;
    m_inhibited = inhibit;
    if (m_toggle_fn) {
        m_toggle_fn(m_inhibited);
        return;
    }
#if defined(Q_OS_MACOS)
    if (m_inhibitor) {
        if (m_inhibited) m_inhibitor->disableAppNap();
        else m_inhibitor->enableAppNap();
    }
#endif
}

void QmlAppNapController::beginShutdown()
{
    m_shutting_down = true;
    setInhibited(false);
}

void QmlAppNapController::updateSyncState(bool initial_sync_complete, bool block_sync_active, bool header_sync_active,
                                          bool paused, bool shutting_down)
{
    if (shutting_down) m_shutting_down = true;
    const bool should_inhibit = !m_shutting_down && !paused
        && (!initial_sync_complete || block_sync_active || header_sync_active);
    setInhibited(should_inhibit);
}
