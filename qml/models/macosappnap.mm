// Copyright (c) 2011-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/macosappnap.h>

#if defined(Q_OS_MACOS)

#include <Foundation/Foundation.h>
#include <Foundation/NSProcessInfo.h>

class QmlAppNapInhibitor::Impl
{
public:
    ~Impl()
    {
        if (activity_id) {
            enableAppNap();
        }
    }

    void disableAppNap()
    {
        if (activity_id) return;
        @autoreleasepool {
            const NSActivityOptions options =
                NSActivityUserInitiatedAllowingIdleSystemSleep &
                ~(NSActivitySuddenTerminationDisabled | NSActivityAutomaticTerminationDisabled);
            id process_info = [NSProcessInfo processInfo];
            if ([process_info respondsToSelector:@selector(beginActivityWithOptions:reason:)]) {
                activity_id = [process_info beginActivityWithOptions:options
                                                              reason:@"Temporarily disable App Nap while synchronizing Bitcoin Core."];
                [activity_id retain];
            }
        }
    }

    void enableAppNap()
    {
        if (!activity_id) return;
        @autoreleasepool {
            id process_info = [NSProcessInfo processInfo];
            if ([process_info respondsToSelector:@selector(endActivity:)]) {
                [process_info endActivity:activity_id];
            }
            [activity_id release];
            activity_id = nil;
        }
    }

private:
    NSObject* activity_id{nil};
};

QmlAppNapInhibitor::QmlAppNapInhibitor() : m_impl(std::make_unique<Impl>()) {}
QmlAppNapInhibitor::~QmlAppNapInhibitor() = default;

void QmlAppNapInhibitor::disableAppNap()
{
    m_impl->disableAppNap();
}

void QmlAppNapInhibitor::enableAppNap()
{
    m_impl->enableAppNap();
}

#endif // defined(Q_OS_MACOS)
