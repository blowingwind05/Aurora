// SPDX-License-Identifier: GPL-3.0-only
// Exercise the production layered-window path without installing a UIAccess binary.
#include "PrivacyOverlay.cpp"
#include "../AuroraHostPrivacyOverlay.h"
#include <cstdio>

namespace fs = std::filesystem;
using namespace aurora::privacy;
using aurora::host::PrivacyScreensaverImage;

// The storage layer has its own tests. Supply real WIC snapshots from the fixtures.
bool aurora::privacy_appearance::load_curtain_image(const fs::path &profile,
                                                   std::optional<PrivacyScreensaverImage> &current)
{
    auto loaded = PrivacyScreensaverImage::load(profile);
    if (!loaded) return false;
    current = std::move(loaded);
    return true;
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s (%lu)\n", \
    __LINE__, #expr, GetLastError()); return 1; } } while (false)

int wmain(int argc, wchar_t **argv)
{
    CHECK(argc == 2);
    const fs::path root(argv[1]);
    const auto profile = root / L"opaque";
    const auto assets = root / L"assets";
    fs::create_directory(assets);
    fs::copy_file(profile / L"privacy-screensaver.png", assets / L"1.png");
    CHECK(PrivacyScreensaverImage::load(assets, L"1.png"));
    CHECK(!PrivacyScreensaverImage::load(assets));
    CHECK(!PrivacyScreensaverImage::load(profile, L"../assets/1.png"));

    const auto prefix = L"Local\\Aurora.Privacy.Test." + std::to_wstring(GetCurrentProcessId());
    CHECK(!ArtworkUpdates(prefix).signal());
    {
        aurora::host::PrivacyArtworkPublisher legacy;
        legacy.prepare(prefix);
        legacy.start(profile, prefix, {});
        CHECK(!legacy.request());
    }

    aurora::host::PrivacyArtworkPublisher publisher;
    publisher.prepare(prefix);
    auto initial = PrivacyScreensaverImage::load(profile);
    CHECK(initial);
    auto startup = initial->share(prefix + L".image");
    CHECK(startup);
    auto current = Artwork::read(prefix);
    CHECK(current);
    ArtworkUpdates updates(prefix);
    CHECK(updates.signal());
    startup.reset();
    publisher.start(profile, prefix, std::move(initial));

    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = curtainProc;
    type.hInstance = instance;
    type.lpszClassName = windowClass;
    CHECK(RegisterClassW(&type));
    Monitor monitor;
    monitor.info.rcMonitor = {0, 0, 80, 60};
    auto due = CoverageGrace::Clock::time_point::max();
    std::list<Cover> covers;
    CHECK(!createCover(instance, current, covers.emplace_back(monitor, due), nullptr));
    monitor.info.rcMonitor = {80, 0, 140, 80};
    CHECK(!createCover(instance, current, covers.emplace_back(monitor, due), nullptr));
    const auto window = covers.front().window.get();
    const auto second = covers.back().window.get();
    const auto replace = [&](const wchar_t *fixture) {
        fs::copy_file(root / fixture / L"privacy-screensaver.png", profile / L"privacy-screensaver.png",
                      fs::copy_options::overwrite_existing);
        return publisher.request();
    };
    CHECK(replace(L"opaque-rgba"));
    CHECK(WaitForSingleObject(updates.signal(), 3000) == WAIT_OBJECT_0);
    CHECK(publisher.request() && publisher.request());
    CHECK(WaitForSingleObject(updates.signal(), 50) == WAIT_TIMEOUT);
    CHECK(refreshCovers(covers, current, updates.receive(), nullptr));
    CHECK(window == covers.front().window.get() && captureExcluded(window));
    CHECK(WaitForSingleObject(updates.signal(), 3000) == WAIT_OBJECT_0);
    CHECK(second == covers.back().window.get() && captureExcluded(second));
    // A second surface that cannot be staged must leave the first one intact.
    covers.back().repaint = true;
    CHECK(!refreshCovers(covers, current, updates.receive(), nullptr));
    covers.back().repaint = false;
    CHECK(publisher.request());
    CHECK(WaitForSingleObject(updates.signal(), 3000) == WAIT_OBJECT_0);
    {
        // Simulate a damaged APIM payload after publication but before the helper copies it.
        Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, (prefix + L".image").c_str()));
        CHECK(mapping);
        auto bytes = static_cast<BYTE *>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, 20));
        CHECK(bytes);
        bytes[19] = 0;
        UnmapViewOfFile(bytes);
    }
    CHECK(!refreshCovers(covers, current, updates.receive(), nullptr));
    CHECK(replace(L"corrupt"));
    CHECK(WaitForSingleObject(updates.signal(), 250) == WAIT_TIMEOUT);
    CHECK(!refreshCovers(covers, current, {}, nullptr));
    CoverFrame frame;
    CHECK(frame.prepare(window, current, nullptr));
    CHECK(GetPixel(frame.memory, 20, 20) == RGB(8, 20, 40));
    CHECK(window == covers.front().window.get() && captureExcluded(window));
    fs::copy_file(assets / L"1.png", profile / L"privacy-screensaver.png", fs::copy_options::overwrite_existing);
    CHECK(publisher.request());
    CHECK(WaitForSingleObject(updates.signal(), 3000) == WAIT_OBJECT_0);
    CHECK(refreshCovers(covers, current, updates.receive(), nullptr));
    CHECK(window == covers.front().window.get() && captureExcluded(window));
    CHECK(publisher.request());
    CHECK(WaitForSingleObject(updates.signal(), 3000) == WAIT_OBJECT_0);
    CHECK(second == covers.back().window.get() && captureExcluded(second));
    // No final acknowledgement: teardown must cancel the blocked publisher.
    return 0;
}
