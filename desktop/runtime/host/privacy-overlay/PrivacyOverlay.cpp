// SPDX-License-Identifier: GPL-3.0-only
#include "PrivacyArtwork.h"
#include "CoverageGrace.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <cwchar>
#include <list>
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
constexpr auto coveragePollInterval = std::chrono::milliseconds(400);
constexpr auto displayChangeDebounce = std::chrono::milliseconds(150);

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

bool paintCover(HWND window, HDC dc, const Artwork &artwork, const wchar_t *hotkey) noexcept
{
    RECT bounds{};
    if (!GetClientRect(window, &bounds) || IsRectEmpty(&bounds)) return false;
    if (!artwork) {
        return FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH))) != 0;
    }

    if (!artwork.paint(dc, bounds)) return false;
    const int dpi = static_cast<int>(GetDpiForWindow(window));
    const int margin = MulDiv(24, dpi, 96);
    const int hintWidth = MulDiv(168, dpi, 96);
    const int hintHeight = MulDiv(32, dpi, 96);
    if (hotkey && bounds.right >= hintWidth + margin * 2 && bounds.bottom >= hintHeight + margin * 2) {
        RECT hint{margin, bounds.bottom - margin - hintHeight, margin + hintWidth, bounds.bottom - margin};
        SetDCBrushColor(dc, RGB(14, 21, 31));
        FillRect(dc, &hint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        drawLabel(dc, hint, hotkey, MulDiv(16, dpi, 96), FW_NORMAL, DT_CENTER);
    }
    return true;
}

// Prepare all opaque surfaces before touching any visible layered window.
struct CoverFrame {
    HDC memory = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    SIZE size{};

    CoverFrame() = default;
    CoverFrame(const CoverFrame &) = delete;
    CoverFrame &operator=(const CoverFrame &) = delete;
    ~CoverFrame()
    {
        if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
    }

    bool prepare(HWND window, const Artwork &artwork, const wchar_t *hotkey) noexcept
    {
        RECT bounds{};
        if (!memory || !GetClientRect(window, &bounds) || IsRectEmpty(&bounds)) return false;
        size = {bounds.right - bounds.left, bounds.bottom - bounds.top};
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        previous = bitmap ? SelectObject(memory, bitmap) : nullptr;
        return previous && previous != HGDI_ERROR && paintCover(window, memory, artwork, hotkey);
    }

    bool present(HWND window) noexcept
    {
        POINT origin{};
        return UpdateLayeredWindow(window, nullptr, nullptr, &size, memory, &origin, 0, nullptr, ULW_OPAQUE);
    }
};

bool composeCover(HWND window, const Artwork &artwork, const wchar_t *hotkey) noexcept
{
    CoverFrame frame;
    return frame.prepare(window, artwork, hotkey) && frame.present(window);
}

struct DestroyWindowOnExit {
    void operator()(HWND window) const noexcept { DestroyWindow(window); }
};
struct Cover {
    Monitor monitor;
    CoverageGrace::Clock::time_point &displayChangeDue;
    bool painted = false;
    bool repaint = false;
    std::unique_ptr<std::remove_pointer_t<HWND>, DestroyWindowOnExit> window;

    Cover(const Monitor &monitor, CoverageGrace::Clock::time_point &displayChangeDue)
        : monitor(monitor), displayChangeDue(displayChangeDue) {}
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
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED: {
        auto *cover = reinterpret_cast<Cover *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (cover) {
            cover->displayChangeDue = CoverageGrace::Clock::now() + displayChangeDebounce;
            // Cover the monitor's physical rectangle and redraw text at the new DPI.
            if (message == WM_DPICHANGED) cover->repaint = true;
        }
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
    const wchar_t *registerKey() noexcept
    {
        constexpr UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
        if ((registered_ = RegisterHotKey(nullptr, emergencyHotkey, modifiers, VK_F11) != FALSE))
            return L"Ctrl+Alt+Shift+F11";
        if ((registered_ = RegisterHotKey(nullptr, emergencyHotkey, modifiers, VK_F10) != FALSE))
            return L"Ctrl+Alt+Shift+F10";
        return nullptr;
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

bool excludeCapture(HWND window) noexcept
{
    return SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) && captureExcluded(window);
}

bool matchesBounds(HWND window, const RECT &bounds) noexcept
{
    RECT actual{};
    return GetWindowRect(window, &actual) && EqualRect(&actual, &bounds);
}

bool visibleTopmost(HWND window) noexcept
{
    DWORD cloaked = 0;
    return IsWindowVisible(window) && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
        SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && !cloaked;
}

bool sameDisplay(const Monitor &left, const Monitor &right) noexcept
{
    return std::wcscmp(left.info.szDevice, right.info.szDevice) == 0;
}

int coverageFailure(const std::vector<Monitor> &current, const std::list<Cover> &covers)
{
    // A visible curtain with lost capture exclusion takes priority over every other failure.
    for (const auto &cover : covers) {
        const HWND window = cover.window.get();
        if (IsWindow(window) && !captureExcluded(window)) return coverAffinityFailed;
    }
    if (!onInputDesktop()) return wrongDesktop;
    if (current.empty() || current.size() != covers.size()) return topologyChanged;
    for (const auto &cover : covers) {
        if (std::find(current.begin(), current.end(), cover.monitor) == current.end()) return topologyChanged;
        const HWND window = cover.window.get();
        if (!cover.painted || cover.repaint) return coverPaintFailed;
        if (!matchesBounds(window, cover.monitor.info.rcMonitor)) return coverGeometryFailed;
        if (!visibleTopmost(window)) return coverVisibilityFailed;
    }
    return 0;
}

int createCover(HINSTANCE instance, const Artwork &artwork, Cover &cover, const wchar_t *hotkey)
{
    constexpr DWORD styles = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
        WS_EX_LAYERED | WS_EX_TRANSPARENT;
    const auto &bounds = cover.monitor.info.rcMonitor;
    cover.window.reset(CreateWindowExW(styles, windowClass, L"Aurora Privacy", WS_POPUP,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, instance, &cover));
    const HWND window = cover.window.get();
    if (!window) return unavailable;
    cover.repaint = false;
    cover.painted = composeCover(window, artwork, hotkey);
    if (!cover.painted) return coverPaintFailed;
    return excludeCapture(window) ? 0 : coverAffinityFailed;
}

bool showCover(HWND window) noexcept
{
    return SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                        SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE) != FALSE;
}

bool restoreCaptureExclusion(const std::list<Cover> &covers) noexcept
{
    for (const auto &cover : covers) {
        const HWND window = cover.window.get();
        if (IsWindow(window) && !captureExcluded(window) && !excludeCapture(window)) return false;
    }
    return true;
}

int repairCovers(HINSTANCE instance, const Artwork &artwork, const std::vector<Monitor> &current,
                 std::list<Cover> &covers, CoverageGrace::Clock::time_point &displayChangeDue, const wchar_t *hotkey)
{
    if (!restoreCaptureExclusion(covers)) return coverAffinityFailed;
    if (current.empty() || !onInputDesktop()) return 0;

    covers.remove_if([&](const Cover &cover) {
        return !IsWindow(cover.window.get()) || std::none_of(current.begin(), current.end(),
            [&](const Monitor &monitor) { return sameDisplay(cover.monitor, monitor); });
    });
    for (const auto &monitor : current) {
        const auto found = std::find_if(covers.begin(), covers.end(),
            [&](const Cover &cover) { return sameDisplay(cover.monitor, monitor); });
        if (found == covers.end()) {
            auto &cover = covers.emplace_back(monitor, displayChangeDue);
            const int failure = createCover(instance, artwork, cover, hotkey);
            if (failure) {
                covers.pop_back();
                if (failure == coverAffinityFailed) return failure;
            } else {
                showCover(cover.window.get());
            }
            continue;
        }

        auto &cover = *found;
        const HWND window = cover.window.get();
        const auto &bounds = monitor.info.rcMonitor;
        if (!matchesBounds(window, bounds)) {
            if (!SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left,
                              bounds.bottom - bounds.top, SWP_NOACTIVATE)) continue;
            cover.repaint = true;
        }
        cover.monitor = monitor;
        if (cover.repaint || !cover.painted) {
            cover.repaint = false;
            cover.painted = composeCover(window, artwork, hotkey);
        }
        if (!captureExcluded(window) && !excludeCapture(window)) return coverAffinityFailed;
        if (cover.painted && !visibleTopmost(window)) showCover(window);
    }
    return 0;
}

bool refreshCovers(std::list<Cover> &covers, Artwork &current, Artwork candidate, const wchar_t *hotkey)
{
    if (!candidate || covers.empty()) return false;
    try {
        std::vector<CoverFrame> frames(covers.size());
        auto frame = frames.begin();
        for (const auto &cover : covers) {
            if (!cover.painted || cover.repaint || !captureExcluded(cover.window.get()) ||
                !frame->prepare(cover.window.get(), candidate, hotkey)) return false;
            ++frame;
        }
        frame = frames.begin();
        for (auto it = covers.begin(); it != covers.end(); ++it, ++frame) {
            if (!frame->present(it->window.get())) {
                // Free staging surfaces before restoring monitors already updated in place.
                frames.clear();
                for (auto rollback = covers.begin(); rollback != it; ++rollback) {
                    if (!composeCover(rollback->window.get(), current, hotkey)) rollback->repaint = true;
                }
                return false;
            }
        }
        current = std::move(candidate);
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

/** @brief Keep the curtain open until the host, lease, or local emergency shortcut stops it. */
int runLoop(HINSTANCE instance, Lease &lease, Artwork &artwork, ArtworkUpdates &updates,
            std::list<Cover> &covers,
            CoverageGrace::Clock::time_point &displayChangeDue, const wchar_t *hotkey)
{
    using Clock = CoverageGrace::Clock;
    using Coverage = CoverageGrace::Coverage;
    CoverageGrace grace;
    auto nextPoll = Clock::now() + coveragePollInterval;
    const auto stop = lease.stopHandles();
    const HANDLE handles[]{stop[0], stop[1], updates.signal()};
    const DWORD count = updates.signal() ? 3 : 2;
    for (;;) {
        const auto now = Clock::now();
        const auto due = std::min({nextPoll, displayChangeDue, grace.deadline().value_or(Clock::time_point::max())});
        const auto wait = now < due ? std::chrono::ceil<std::chrono::milliseconds>(due - now).count() : 0;
        const auto result = MsgWaitForMultipleObjectsEx(count, handles,
            static_cast<DWORD>(wait), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1) return 0;
        if (result == WAIT_FAILED) return unavailable;

        if (updates.signal() && result == WAIT_OBJECT_0 + 2) {
            refreshCovers(covers, artwork, updates.receive(), hotkey);
        }

        MSG message{};
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (hotkey && message.message == WM_HOTKEY && !message.hwnd && message.wParam == emergencyHotkey) return 0;
            if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        const auto checkedAt = Clock::now();
        if (checkedAt < nextPoll && checkedAt < displayChangeDue &&
            checkedAt < grace.deadline().value_or(Clock::time_point::max())) continue;
        if (checkedAt >= displayChangeDue) displayChangeDue = Clock::time_point::max();
        nextPoll = checkedAt + coveragePollInterval;
        const auto current = desktopMonitors();
        int failure = coverageFailure(current, covers);
        if (failure) {
            failure = repairCovers(instance, artwork, current, covers, displayChangeDue, hotkey);
            if (!failure) {
                const auto repairedMonitors = desktopMonitors();
                failure = coverageFailure(repairedMonitors, covers);
                // The affinity can change during repair. Retry it once before falling back.
                if (failure == coverAffinityFailed && restoreCaptureExclusion(covers))
                    failure = coverageFailure(repairedMonitors, covers);
            }
        }
        const auto coverage = failure == coverAffinityFailed ? Coverage::CaptureExclusionLost :
            (failure ? Coverage::RepairFailed : Coverage::Healthy);
        if (grace.shouldExit(checkedAt, coverage)) return failure;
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
    auto artwork = Artwork::read(prefix);
    ArtworkUpdates updates(prefix);
    if (!lease.running()) return unavailable;

    WNDCLASSW type{};
    type.lpfnWndProc = curtainProc;
    type.hInstance = instance;
    type.lpszClassName = windowClass;
    if (!RegisterClassW(&type)) return unavailable;
    EmergencyKey key;
    const auto *hotkey = key.registerKey();
    if (!hotkey) {
        OutputDebugStringW(L"[warning] Aurora privacy overlay: neither emergency hotkey could be registered.\n");
        lease.reportHotkeyUnavailable();
    }

    auto displayChangeDue = CoverageGrace::Clock::time_point::max();
    std::list<Cover> covers;
    for (const auto &monitor : monitors) {
        if (!lease.running()) return unavailable;
        if (const int failure = createCover(instance, artwork, covers.emplace_back(monitor, displayChangeDue), hotkey))
            return failure;
    }
    for (const auto &cover : covers) {
        const HWND window = cover.window.get();
        if (!lease.running() || !captureExcluded(window) || !showCover(window)) {
            return coverShowFailed;
        }
    }
    if (FAILED(DwmFlush())) return compositionFailed;
    if (const int failure = coverageFailure(desktopMonitors(), covers)) return failure;
    if (!lease.reportReady()) return readySignalFailed;
    const int result = runLoop(instance, lease, artwork, updates, covers, displayChangeDue, hotkey);
    covers.clear();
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
