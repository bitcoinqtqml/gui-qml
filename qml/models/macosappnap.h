// Copyright (c) 2011-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_MACOSAPPNAP_H
#define BITCOIN_QML_MODELS_MACOSAPPNAP_H

#include <QtGlobal>

#include <functional>
#include <memory>

#if defined(Q_OS_MACOS)
class QmlAppNapInhibitor final
{
public:
    QmlAppNapInhibitor();
    ~QmlAppNapInhibitor();

    QmlAppNapInhibitor(const QmlAppNapInhibitor&) = delete;
    QmlAppNapInhibitor& operator=(const QmlAppNapInhibitor&) = delete;

    void disableAppNap();
    void enableAppNap();

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
#endif

/** Tracks whether App Nap should be inhibited while the node is actively syncing. */
class QmlAppNapController final
{
public:
    explicit QmlAppNapController(std::function<void(bool)> toggle_fn = {});
    ~QmlAppNapController();

    QmlAppNapController(const QmlAppNapController&) = delete;
    QmlAppNapController& operator=(const QmlAppNapController&) = delete;

    void setInhibited(bool inhibit);
    void beginShutdown();
    void updateSyncState(bool initial_sync_complete, bool block_sync_active, bool header_sync_active,
                         bool paused, bool shutting_down = false);
    bool inhibited() const noexcept { return m_inhibited; }

private:
    std::function<void(bool)> m_toggle_fn;
#if defined(Q_OS_MACOS)
    std::unique_ptr<QmlAppNapInhibitor> m_inhibitor;
#endif
    bool m_inhibited{false};
    bool m_shutting_down{false};
};

#endif // BITCOIN_QML_MODELS_MACOSAPPNAP_H
