// Copyright (c) 2014-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_WINSHUTDOWNMONITOR_H
#define BITCOIN_QML_WINSHUTDOWNMONITOR_H

#include <QtGlobal>

#if defined(Q_OS_WIN)

#include <QAbstractNativeEventFilter>
#include <QByteArray>
#include <QString>
#include <qwindowdefs.h>

#include <functional>

class QmlWinShutdownMonitor final : public QAbstractNativeEventFilter
{
public:
    explicit QmlWinShutdownMonitor(std::function<void()> shutdown_fn);

    void setShutdownCallback(std::function<void()> shutdown_fn);

    /** Implements QAbstractNativeEventFilter for Windows session-end messages. */
    bool nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) override;

    /** Register the reason for blocking Windows shutdown until Core exits cleanly. */
    static void registerShutdownBlockReason(const QString& reason, WId main_win_id);

private:
    std::function<void()> m_shutdown_fn;
};

#endif // defined(Q_OS_WIN)

#endif // BITCOIN_QML_WINSHUTDOWNMONITOR_H
