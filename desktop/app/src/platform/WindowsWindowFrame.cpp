// SPDX-License-Identifier: GPL-3.0-only
#include "WindowsWindowFrame.h"

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QWindow>

#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>

namespace {

HRESULT extendFrame(HWND window)
{
    const MARGINS margins{1, 1, 1, 1};
    return DwmExtendFrameIntoClientArea(window, &margins);
}

void fitMaximizedClient(HWND window, RECT &client)
{
    if (!IsZoomed(window) || (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION)
        return;

    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof monitorInfo;
    const HMONITOR monitor = MonitorFromRect(&client, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(monitor, &monitorInfo)) {
        RECT workArea{};
        if (IntersectRect(&workArea, &client, &monitorInfo.rcWork))
            client = workArea;
    }
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using NativeEventResult = qintptr;
#else
using NativeEventResult = long;
#endif

class WindowsFrameFilter final : public QObject, public QAbstractNativeEventFilter
{
public:
    WindowsFrameFilter(QWindow &window, HWND handle, QColor background, bool nativeResizeBorder)
        : QObject(&window), handle_(handle), nativeResizeBorder_(nativeResizeBorder),
          brush_(CreateSolidBrush(RGB(background.red(), background.green(), background.blue())))
    {
        QCoreApplication::instance()->installNativeEventFilter(this);
        connect(&window, &QWindow::windowStateChanged, this, [this, &window] {
            markFullscreen(window.isVisible() && window.windowState() == Qt::WindowFullScreen);
        });
        connect(&window, &QWindow::visibleChanged, this, [this, &window](bool visible) {
            markFullscreen(visible && window.windowState() == Qt::WindowFullScreen);
        });
    }

    ~WindowsFrameFilter() override
    {
        if (brush_) DeleteObject(brush_);
        if (IsWindow(handle_))
            markFullscreen(false);
    }

    bool nativeEventFilter(const QByteArray &eventType, void *message, NativeEventResult *result) override
    {
        if (eventType != "windows_generic_MSG")
            return false;
        const auto &event = *static_cast<const MSG *>(message);
        if (event.hwnd != handle_)
            return false;

        // Keep the resize border outside the stream client area so the embedded
        // video HWND cannot intercept edge drags.
        const auto style = GetWindowLongPtrW(handle_, GWL_STYLE);
        const bool resizeBorder = nativeResizeBorder_ && !IsZoomed(handle_) &&
            (style & (WS_CAPTION | WS_THICKFRAME)) == (WS_CAPTION | WS_THICKFRAME);
        if (resizeBorder && event.message == WM_NCHITTEST) {
            auto hit = DefWindowProcW(handle_, event.message, event.wParam, event.lParam);
            RECT bounds{};
            RECT content{};
            POINT origin{};
            if (GetWindowRect(handle_, &bounds) && GetClientRect(handle_, &content) &&
                ClientToScreen(handle_, &origin)) {
                const LONG grip = bounds.bottom - origin.y - content.bottom;
                const LONG y = static_cast<short>(HIWORD(event.lParam)) - bounds.top;
                if (y >= 0 && y < grip) {
                    const LONG x = static_cast<short>(LOWORD(event.lParam));
                    hit = x < bounds.left + grip ? HTTOPLEFT :
                          x >= bounds.right - grip ? HTTOPRIGHT : HTTOP;
                }
            }
            if (hit >= HTLEFT && hit <= HTBOTTOMRIGHT) {
                *result = hit;
                return true;
            }
        }
        if (event.message == WM_ERASEBKGND && brush_) {
            RECT client{};
            if (GetClientRect(handle_, &client) && FillRect(reinterpret_cast<HDC>(event.wParam), &client, brush_)) {
                *result = 1;
                return true;
            }
        }
        if (event.message == WM_NCCALCSIZE) {
            // Let Qt observe the adjusted rectangle so its stored margins match the Win32 client.
            auto &client = event.wParam ? reinterpret_cast<NCCALCSIZE_PARAMS *>(event.lParam)->rgrc[0]
                                        : *reinterpret_cast<RECT *>(event.lParam);
            if (resizeBorder) {
                const RECT outer = client;
                DefWindowProcW(handle_, event.message, event.wParam, event.lParam);
                // The title bar is Qt content. A non-client strip here paints
                // the active Windows caption color above it. Keep the native
                // sides and bottom around the embedded video child only.
                client.top = outer.top;
            }
            fitMaximizedClient(handle_, client);
            *result = 0;
            return true;
        }
        if (event.message == WM_DWMCOMPOSITIONCHANGED)
            extendFrame(handle_);
        return false;
    }

private:
    void markFullscreen(bool enabled)
    {
        if (fullscreenMarked_ == enabled)
            return;
        ITaskbarList2 *taskbar = nullptr;
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))))
            return;
        if (SUCCEEDED(taskbar->HrInit()) && SUCCEEDED(taskbar->MarkFullscreenWindow(handle_, enabled)))
            fullscreenMarked_ = enabled;
        taskbar->Release();
    }

    const HWND handle_;
    const bool nativeResizeBorder_;
    const HBRUSH brush_;
    bool fullscreenMarked_ = false;
};

} // namespace

bool installWindowsWindowFrame(QWindow &window, QColor resizeBackground, bool nativeResizeBorder)
{
    const auto handle = reinterpret_cast<HWND>(window.winId());
    constexpr LONG_PTR requiredStyles = WS_CAPTION | WS_THICKFRAME;
    RECT client{};
    if (!handle || (GetWindowLongPtrW(handle, GWL_STYLE) & requiredStyles) != requiredStyles
        || !GetClientRect(handle, &client)) {
        return false;
    }

    auto *filter = new WindowsFrameFilter(window, handle, resizeBackground, nativeResizeBorder);
    // Keep the requested client size when removing the original title bar.
    constexpr UINT flags = SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE;
    if (SUCCEEDED(extendFrame(handle)) && SetWindowPos(handle, nullptr, 0, 0, client.right, client.bottom, flags))
        return true;

    delete filter;
    const MARGINS original{};
    DwmExtendFrameIntoClientArea(handle, &original);
    SetWindowPos(handle, nullptr, 0, 0, 0, 0, flags | SWP_NOSIZE);
    return false;
}
