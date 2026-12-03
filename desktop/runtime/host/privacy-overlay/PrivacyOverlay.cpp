// SPDX-License-Identifier: GPL-3.0-only
#include "PrivacyArtwork.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <cwchar>
#include <type_traits>

#if !defined(_M_X64) || defined(_M_ARM64EC)
#error AuroraPrivacyOverlay requires native Windows x64.
#endif

namespace aurora::privacy {
namespace {

constexpr int badArguments = 2;
constexpr int unavailable = 3;
constexpr int wrongDesktop = 4;
constexpr int topologyChanged = 5;
constexpr int coverPaintFailed = 6;
constexpr int coverGeometryFailed = 7;
constexpr int coverVisibilityFailed = 8;
constexpr int coverAffinityFailed = 9;
constexpr int coverShowFailed = 10;
constexpr int compositionFailed = 11;
constexpr int readySignalFailed = 12;
constexpr wchar_t windowClass[] = L"AuroraPrivacyCurtain";
constexpr int emergencyHotkey = 1;
constexpr DWORD coverageIntervalMs = 100;
constexpr DWORD coverageLossGraceMs = 1500;

bool supportsCaptureExclusion() noexcept
{
    // Earlier versions implement WDA_EXCLUDEFROMCAPTURE as WDA_MONITOR.
    OSVERSIONINFOEXW version{};
    version.dwOSVersionInfoSize = sizeof version;
    version.dwMajorVersion = 10;
    version.dwBuildNumber = 19041;
    constexpr DWORD fields[] = {VER_MAJORVERSION, VER_MINORVERSION, VER_SERVICEPACKMAJOR,
                                VER_SERVICEPACKMINOR, VER_BUILDNUMBER};
    DWORD fieldsToCheck = 0;
    ULONGLONG conditions = 0;
    for (const auto field : fields) {
        fieldsToCheck |= field;
        conditions = VerSetConditionMask(conditions, field, VER_GREATER_EQUAL);
    }
    return VerifyVersionInfoW(&version, fieldsToCheck, conditions) != FALSE;
}

bool onInputDesktop() noexcept
{
    USEROBJECTFLAGS flags{};
    const HWINSTA station = GetProcessWindowStation();
    if (!station || !GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof flags, nullptr) ||
        !(flags.dwFlags & WSF_VISIBLE)) {
        return false;
    }

    const HDESK current = GetThreadDesktop(GetCurrentThreadId());
    BOOL receivesInput = FALSE;
    return current && GetUserObjectInformationW(current, UOI_IO, &receivesInput, sizeof receivesInput, nullptr) &&
        receivesInput;
}

struct Monitor {
    HMONITOR handle{};
    MONITORINFOEXW info{};

    bool operator==(const Monitor &other) const noexcept
    {
        return handle == other.handle && EqualRect(&info.rcMonitor, &other.info.rcMonitor) &&
            std::wcscmp(info.szDevice, other.info.szDevice) == 0;
    }
};

BOOL CALLBACK collectMonitor(HMONITOR handle, HDC, LPRECT, LPARAM context) noexcept
{
    Monitor monitor{handle};
    monitor.info.cbSize = sizeof monitor.info;
    if (!GetMonitorInfoW(handle, reinterpret_cast<MONITORINFO *>(&monitor.info))) return FALSE;
    if (IsRectEmpty(&monitor.info.rcMonitor)) return TRUE;
    try {
        reinterpret_cast<std::vector<Monitor> *>(context)->push_back(monitor);
        return TRUE;
    } catch (const std::bad_alloc &) {
        return FALSE;
    }
}

std::vector<Monitor> desktopMonitors()
{
    std::vector<Monitor> monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, collectMonitor, reinterpret_cast<LPARAM>(&monitors))) return {};
    const auto visibleCount = GetSystemMetrics(SM_CMONITORS);
    if (visibleCount <= 0) return {};
    if (monitors.size() != static_cast<std::size_t>(visibleCount)) {
        // EnumDisplayMonitors can also report legacy mirror-driver pseudo-monitors.
        for (DWORD index = 0; ; ++index) {
            DISPLAY_DEVICEW display{};
            display.cb = sizeof display;
            if (!EnumDisplayDevicesW(nullptr, index, &display, 0)) break;
            if (display.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) {
                monitors.erase(std::remove_if(monitors.begin(), monitors.end(), [&](const Monitor &monitor) {
                    return std::wcscmp(monitor.info.szDevice, display.DeviceName) == 0;
                }), monitors.end());
            }
        }
    }
    if (monitors.size() != static_cast<std::size_t>(visibleCount)) return {};
    return monitors;
}

void drawLabel(HDC dc, RECT bounds, const wchar_t *text, int size, int weight, UINT align) noexcept
{
    const HFONT font = CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    const HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, text, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | align);
    if (previous) SelectObject(dc, previous);
    if (font) DeleteObject(font);
}

bool paintCover(HWND window, HDC dc, const Artwork &artwork) noexcept
{
    RECT bounds{};
    if (!GetClientRect(window, &bounds) || IsRectEmpty(&bounds)) return false;
    const int dpi = static_cast<int>(GetDpiForWindow(window));
    if (!artwork.paint(dc, bounds)) {
        SetDCBrushColor(dc, RGB(9, 23, 46));
        if (!FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)))) return false;
        TRIVERTEX gradient[]{{bounds.left, bounds.top, 9 << 8, 23 << 8, 46 << 8, 0},
                             {bounds.right, bounds.bottom, 32 << 8, 94 << 8, 117 << 8, 0}};
        GRADIENT_RECT ends{0, 1};
        GradientFill(dc, gradient, 2, &ends, 1, GRADIENT_FILL_RECT_H);
        drawLabel(dc, bounds, L"Aurora", MulDiv(54, dpi, 96), FW_BOLD, DT_CENTER);
    }

    const int margin = MulDiv(24, dpi, 96);
    const int hintWidth = MulDiv(168, dpi, 96);
    const int hintHeight = MulDiv(32, dpi, 96);
    if (bounds.right >= hintWidth + margin * 2 && bounds.bottom >= hintHeight + margin * 2) {
        RECT hint{margin, bounds.bottom - margin - hintHeight, margin + hintWidth, bounds.bottom - margin};
        SetDCBrushColor(dc, RGB(14, 21, 31));
        FillRect(dc, &hint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        drawLabel(dc, hint, L"Ctrl+Alt+Shift+F11", MulDiv(16, dpi, 96), FW_NORMAL, DT_CENTER);
    }
    return true;
}

bool composeCover(HWND window, const Artwork &artwork) noexcept
{
    RECT bounds{};
    if (!GetClientRect(window, &bounds) || IsRectEmpty(&bounds)) return false;
    SIZE size{bounds.right - bounds.left, bounds.bottom - bounds.top};
    const HDC memory = CreateCompatibleDC(nullptr);
    if (!memory) return false;

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof bitmapInfo.bmiHeader;
    bitmapInfo.bmiHeader.biWidth = size.cx;
    bitmapInfo.bmiHeader.biHeight = -size.cy;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(memory, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HGDIOBJ previous = bitmap ? SelectObject(memory, bitmap) : nullptr;
    POINT origin{};
    // A layered UIAccess window may not receive a usable WM_PAINT on startup.
    // Give DWM the completed opaque image before making the curtain visible.
    const bool composed = previous && previous != HGDI_ERROR && paintCover(window, memory, artwork) &&
        UpdateLayeredWindow(window, nullptr, nullptr, &size, memory, &origin, 0, nullptr, ULW_OPAQUE);
    if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(memory);
    return composed;
}

struct DestroyWindowOnExit {
    void operator()(HWND window) const noexcept { DestroyWindow(window); }
};
struct Cover {
    const Artwork *artwork = nullptr;
    bool painted = false;
    std::unique_ptr<std::remove_pointer_t<HWND>, DestroyWindowOnExit> window;
};

LRESULT CALLBACK curtainProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    if (message == WM_NCCREATE) {
        const auto *create = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    switch (message) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_DPICHANGED: {
        // The window follows the monitor's physical rectangle. Only text units
        // change with DPI, so the usual suggested window resize does not apply.
        auto *cover = reinterpret_cast<Cover *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (cover && cover->painted) cover->painted = composeCover(window, *cover->artwork);
        return 0;
    }
    case WM_CLOSE:
        PostQuitMessage(unavailable);
        return 0;
    case WM_ENDSESSION:
        if (wParam) PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

class EmergencyKey {
public:
    bool registerKey() noexcept
    {
        registered_ = RegisterHotKey(nullptr, emergencyHotkey,
            MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F11) != FALSE;
        return registered_;
    }
    ~EmergencyKey()
    {
        if (registered_) UnregisterHotKey(nullptr, emergencyHotkey);
    }

private:
    bool registered_ = false;
};

bool captureExcluded(HWND window) noexcept
{
    DWORD affinity = 0;
    return GetWindowDisplayAffinity(window, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE;
}

int coverageFailure(const std::vector<Monitor> &monitors, const std::vector<Cover> &covers)
{
    if (!onInputDesktop()) return wrongDesktop;
    const auto current = desktopMonitors();
    if (!std::is_permutation(monitors.begin(), monitors.end(), current.begin(), current.end())) return topologyChanged;
    for (std::size_t i = 0; i < covers.size(); ++i) {
        const auto &cover = covers[i];
        const HWND window = cover.window.get();
        RECT rect{};
        DWORD cloaked = 0;
        if (!cover.painted) return coverPaintFailed;
        if (!GetWindowRect(window, &rect) || !EqualRect(&rect, &monitors[i].info.rcMonitor)) return coverGeometryFailed;
        if (!IsWindowVisible(window) || !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
            FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) || cloaked) {
            return coverVisibilityFailed;
        }
        if (!captureExcluded(window)) return coverAffinityFailed;
    }
    return 0;
}

int runLoop(Lease &lease, const std::vector<Monitor> &monitors, const std::vector<Cover> &covers)
{
    const auto stop = lease.stopHandles();
    auto nextCheck = GetTickCount64() + coverageIntervalMs;
    bool coverageLost = false;
    for (;;) {
        const auto now = GetTickCount64();
        const DWORD delay = now < nextCheck ? static_cast<DWORD>(nextCheck - now) : 0;
        const auto result = MsgWaitForMultipleObjectsEx(static_cast<DWORD>(stop.size()), stop.data(),
            delay, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1) return coverageLost ? unavailable : 0;
        if (result == WAIT_FAILED) return unavailable;

        if (GetTickCount64() >= nextCheck) {
            if (coverageLost) return unavailable;
            coverageLost = coverageFailure(monitors, covers) != 0;
            if (coverageLost && !lease.reportLost()) return unavailable;
            // Leave any surviving covers in place while the host stops capture.
            nextCheck = GetTickCount64() + (coverageLost ? coverageLossGraceMs : coverageIntervalMs);
        }

        MSG message{};
        if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) continue;
        if (message.message == WM_HOTKEY && !message.hwnd && message.wParam == emergencyHotkey) return 0;
        if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

int runCurtain(HINSTANCE instance, Lease &lease, const std::wstring &prefix)
{
    if (!supportsCaptureExclusion() ||
        !AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) ||
        !onInputDesktop()) {
        return wrongDesktop;
    }
    const auto monitors = desktopMonitors();
    if (monitors.empty()) return topologyChanged;
    const auto artwork = Artwork::read(prefix);
    if (!lease.running()) return unavailable;

    WNDCLASSW type{};
    type.lpfnWndProc = curtainProc;
    type.hInstance = instance;
    type.lpszClassName = windowClass;
    if (!RegisterClassW(&type)) return unavailable;
    EmergencyKey key;
    if (!key.registerKey()) return unavailable;

    std::vector<Cover> covers(monitors.size());
    constexpr DWORD styles = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
        WS_EX_LAYERED | WS_EX_TRANSPARENT;
    for (std::size_t i = 0; i < covers.size(); ++i) {
        const auto &bounds = monitors[i].info.rcMonitor;
        auto &cover = covers[i];
        cover.artwork = &artwork;
        cover.window.reset(CreateWindowExW(styles, windowClass, L"Aurora Privacy", WS_POPUP,
            bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
            nullptr, nullptr, instance, &cover));
        const HWND window = cover.window.get();
        if (!lease.running() || !window) return unavailable;
        cover.painted = composeCover(window, artwork);
        if (!cover.painted) return coverPaintFailed;
        if (!SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) || !captureExcluded(window)) {
            return coverAffinityFailed;
        }
    }
    for (const auto &cover : covers) {
        const HWND window = cover.window.get();
        if (!lease.running() ||
            !SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE)) {
            return coverShowFailed;
        }
    }
    if (FAILED(DwmFlush())) return compositionFailed;
    if (const int failure = coverageFailure(monitors, covers)) return failure;
    if (!lease.reportReady()) return readySignalFailed;
    const int result = runLoop(lease, monitors, covers);
    lease.reportLost();
    return result;
}

struct LocalFreeOnExit {
    void operator()(wchar_t **data) const noexcept { LocalFree(data); }
};

} // namespace
} // namespace aurora::privacy

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    using namespace aurora::privacy;
    try {
        int argc = 0;
        const std::unique_ptr<wchar_t *, LocalFreeOnExit> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
        const auto args = argv ? Arguments::parse(argc, argv.get()) : std::nullopt;
        if (!args) return badArguments;
        const auto ownToken = queryToken(GetCurrentProcess());
        if (!isUnelevatedUiAccess(ownToken.get()) || !SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            return unavailable;
        }

        Lease lease;
        if (!lease.open(*args, ownToken.get())) return unavailable;
        return runCurtain(instance, lease, args->prefix);
    } catch (const std::exception &) {
        return unavailable;
    }
}
