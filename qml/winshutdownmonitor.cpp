// Copyright (c) 2014-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/winshutdownmonitor.h>

#if defined(Q_OS_WIN)

#include <windows.h>

#include <QDebug>

#include <utility>

QmlWinShutdownMonitor::QmlWinShutdownMonitor(std::function<void()> shutdown_fn)
    : m_shutdown_fn(std::move(shutdown_fn))
{
}

void QmlWinShutdownMonitor::setShutdownCallback(std::function<void()> shutdown_fn)
{
    m_shutdown_fn = std::move(shutdown_fn);
}

bool QmlWinShutdownMonitor::nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result)
{
    Q_UNUSED(event_type);
    if (!message || !result) return false;

    const auto* msg = static_cast<const MSG*>(message);
    switch (msg->message) {
    case WM_QUERYENDSESSION:
        // Initiate clean Core shutdown and block Windows session termination until exit completes.
        if (m_shutdown_fn) m_shutdown_fn();
        *result = FALSE;
        return true;
    case WM_ENDSESSION:
        *result = FALSE;
        return true;
    default:
        return false;
    }
}

void QmlWinShutdownMonitor::registerShutdownBlockReason(const QString& reason, WId main_win_id)
{
    using PShutdownBlockReasonCreate = BOOL(WINAPI*)(HWND, LPCWSTR);
    const auto create_reason = reinterpret_cast<PShutdownBlockReasonCreate>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("User32.dll"), "ShutdownBlockReasonCreate")));
    if (create_reason == nullptr) {
        qWarning() << "QmlWinShutdownMonitor: GetProcAddress for ShutdownBlockReasonCreate failed";
        return;
    }

    const HWND hwnd = reinterpret_cast<HWND>(main_win_id);
    if (create_reason(hwnd, reason.toStdWString().c_str())) {
        qInfo() << "QmlWinShutdownMonitor: registered shutdown block reason:" << reason;
    } else {
        qWarning() << "QmlWinShutdownMonitor: failed to register shutdown block reason:" << reason;
    }
}

#endif // defined(Q_OS_WIN)
