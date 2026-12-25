// SPDX-License-Identifier: GPL-3.0-only
#include "DirectNetwork.h"
#include <QTimer>

#if defined(Q_OS_WIN)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#elif defined(Q_OS_MACOS)
#include <SystemConfiguration/SystemConfiguration.h>
#endif

namespace Aurora::DirectNetwork {
namespace {

class NetworkChange final : public QTimer {
public:
    explicit NetworkChange(QObject *parent) : QTimer(parent)
    {
        setSingleShot(true);
        setInterval(350);
#if defined(Q_OS_WIN)
        NotifyRouteChange2(AF_UNSPEC, onRoute, this, FALSE, &routes);
        NotifyUnicastIpAddressChange(AF_UNSPEC, onAddress, this, FALSE, &addresses);
#elif defined(Q_OS_MACOS)
        SCDynamicStoreContext context{0, this, nullptr, nullptr, nullptr};
        store = SCDynamicStoreCreate(nullptr, CFSTR("Aurora routes"), onChange, &context);
        if (!store) return;
        const void *patterns[] = {
            CFSTR("State:/Network/Global/IPv[46]"),
            CFSTR("State:/Network/Interface/[^/]+/(IPv[46]|Link)")
        };
        auto keys = CFArrayCreate(nullptr, patterns, 2, &kCFTypeArrayCallBacks);
        const bool subscribed = SCDynamicStoreSetNotificationKeys(store, nullptr, keys);
        CFRelease(keys);
        if (subscribed) source = SCDynamicStoreCreateRunLoopSource(nullptr, store, 0);
        if (source) CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
#endif
    }

    ~NetworkChange() override
    {
#if defined(Q_OS_WIN)
        if (routes) CancelMibChangeNotify2(routes);
        if (addresses) CancelMibChangeNotify2(addresses);
#elif defined(Q_OS_MACOS)
        if (source) {
            CFRunLoopRemoveSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
            CFRunLoopSourceInvalidate(source);
            CFRelease(source);
        }
        if (store) CFRelease(store);
#endif
    }

private:
#if defined(Q_OS_WIN)
    HANDLE routes = nullptr, addresses = nullptr;
    static void CALLBACK onRoute(void *ctx, PMIB_IPFORWARD_ROW2, MIB_NOTIFICATION_TYPE)
    {
        QMetaObject::invokeMethod(static_cast<QTimer *>(ctx), "start", Qt::QueuedConnection);
    }
    static void CALLBACK onAddress(void *ctx, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE)
    {
        QMetaObject::invokeMethod(static_cast<QTimer *>(ctx), "start", Qt::QueuedConnection);
    }
#elif defined(Q_OS_MACOS)
    SCDynamicStoreRef store = nullptr;
    CFRunLoopSourceRef source = nullptr;
    static void onChange(SCDynamicStoreRef, CFArrayRef, void *ctx)
    {
        static_cast<NetworkChange *>(ctx)->start();
    }
#endif
};
} // namespace

QTimer *watchRouteChanges(QObject *owner)
{
    return new NetworkChange(owner);
}

} // namespace Aurora::DirectNetwork
