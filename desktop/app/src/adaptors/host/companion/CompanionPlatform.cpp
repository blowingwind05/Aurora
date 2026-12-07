// SPDX-License-Identifier: GPL-3.0-only
#include "HostCompanionServer.h"
#include <QScopeGuard>
#ifdef Q_OS_WIN
#include <windows.h>
#include <powrprof.h>
#include <wtsapi32.h>
#include <algorithm>
#elif !defined(Q_OS_MACOS)
#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QThread>
#endif

namespace Aurora::Host {
QString readClipboardText(QString &text, const std::function<bool(const QString &)> &hasFormat,
                          const std::function<QString(QString &)> &readText)
{
    text.clear();
    for (auto name : {"ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory",
                      "Clipboard Viewer Ignore", "org.nspasteboard.ConcealedType", "org.nspasteboard.TransientType"}) {
        if (hasFormat(QString::fromLatin1(name))) return {};
    }
    return readText(text);
}

#ifdef Q_OS_WIN
namespace {
QString readUnicodeText(QString &text)
{
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return {};
    const auto handle = GetClipboardData(CF_UNICODETEXT);
    const auto count = std::min<SIZE_T>(GlobalSize(handle) / sizeof(wchar_t), CompanionChunkLimit + 1);
    const auto *data = static_cast<const wchar_t *>(GlobalLock(handle));
    if (!data) return "cannot read clipboard";
    auto unlock = qScopeGuard([&]{ GlobalUnlock(handle); });
    const auto end = std::find(data, data + count, L'\0');
    if (end == data + count) return "invalid or oversized clipboard";
    text = QString::fromWCharArray(data, int(end - data));
    return {};
}

QString getClipboard(QString &text)
{
    if (!OpenClipboard(nullptr)) return "clipboard busy";
    auto close = qScopeGuard([]{ CloseClipboard(); });
    return readClipboardText(text, [](const QString &name) {
        const auto id = RegisterClipboardFormatW(reinterpret_cast<LPCWSTR>(name.utf16()));
        return !id || IsClipboardFormatAvailable(id);
    }, readUnicodeText);
}

QString setClipboard(const QString &text)
{
    const auto owner = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!owner) return "cannot create clipboard owner";
    auto destroy = qScopeGuard([&]{ DestroyWindow(owner); });
    if (!OpenClipboard(owner)) return "clipboard busy";
    auto close = qScopeGuard([]{ CloseClipboard(); });
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    auto handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!handle) return "clipboard allocation failed";
    auto free = qScopeGuard([&]{ if (handle) GlobalFree(handle); });
    auto *data = GlobalLock(handle);
    if (!data) return "clipboard allocation failed";
    memcpy(data, text.utf16(), bytes);
    GlobalUnlock(handle);
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, handle)) return "clipboard write failed";
    handle = nullptr;
    return {};
}

QString lockState(bool &locked, bool &supported)
{
    supported = true;
    LPWSTR buffer = nullptr;
    DWORD size = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &buffer, &size))
        return "cannot query Windows session state";
    auto release = qScopeGuard([&]{ WTSFreeMemory(buffer); });
    const auto *info = reinterpret_cast<const WTSINFOEXW *>(buffer);
    if (!info || size < sizeof(*info) || info->Level != 1)
        return "invalid Windows session information";
    const auto flags = info->Data.WTSInfoExLevel1.SessionFlags;
    if (flags == WTS_SESSIONSTATE_LOCK || flags == WTS_SESSIONSTATE_UNLOCK) {
        locked = flags == WTS_SESSIONSTATE_LOCK;
        return {};
    }
    if (DWORD(flags) != WTS_SESSIONSTATE_UNKNOWN)
        return "unrecognized Windows session state";
    const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) {
        if (GetLastError() != ERROR_ACCESS_DENIED) return "cannot open Windows input desktop";
        locked = true;
        return {};
    }
    auto close = qScopeGuard([&]{ CloseDesktop(desktop); });
    wchar_t name[256]{};
    if (!GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &size))
        return "cannot identify Windows input desktop";
    locked = _wcsicmp(name, L"Winlogon") == 0;
    return {};
}

QString power(const QString &action)
{
    if (action == "lock") return LockWorkStation() ? QString{} : QStringLiteral("lock failed");
    if (action != "sleep" && action != "restart" && action != "shutdown") return "invalid power action";
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return "shutdown privilege unavailable";
    auto close = qScopeGuard([&]{ CloseHandle(token); });
    TOKEN_PRIVILEGES privileges{}, previous{};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    DWORD size;
    if (!LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &privileges.Privileges[0].Luid) ||
        !AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(previous), &previous, &size) ||
        GetLastError() == ERROR_NOT_ALL_ASSIGNED) return "shutdown privilege unavailable";
    auto restore = qScopeGuard([&]{ AdjustTokenPrivileges(token, FALSE, &previous, 0, nullptr, nullptr); });
    if (action == "sleep") return SetSuspendState(FALSE, FALSE, FALSE) ? QString{} : QStringLiteral("sleep failed");
    return ExitWindowsEx(action == "restart" ? EWX_REBOOT : EWX_POWEROFF,
                         SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED) ? QString{} : QStringLiteral("power operation failed");
}
}
CompanionPlatform nativeCompanionPlatform() { return {getClipboard, setClipboard, power, lockState}; }
#elif !defined(Q_OS_MACOS)
CompanionPlatform nativeCompanionPlatform()
{
    return {[](QString &text) -> QString {
        if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()) || QThread::currentThread() != qGuiApp->thread()) return "GUI clipboard unavailable";
        auto *mime = QGuiApplication::clipboard()->mimeData();
        return readClipboardText(text, [mime](const QString &type){ return mime && mime->hasFormat(type); },
                                 [mime](QString &out){ if (mime) out = mime->text(); return QString{}; });
    }, [](const QString &text) -> QString {
        if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()) || QThread::currentThread() != qGuiApp->thread()) return "GUI clipboard unavailable";
        QGuiApplication::clipboard()->setText(text);
        return {};
    }, {}};
}
#endif
}
