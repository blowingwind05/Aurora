// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "PrivacyLease.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aurora::privacy {

class Artwork {
    using Header = std::array<std::uint32_t, 4>;
    static_assert(sizeof(Header) == 16);

    struct UnmapView {
        void operator()(const void *data) const noexcept { UnmapViewOfFile(data); }
    };
    using View = std::unique_ptr<const void, UnmapView>;

    // A view can fault during a read even after MapViewOfFile succeeds.
    static bool copyMappedBytes(void *destination, const void *source, std::size_t size) noexcept
    {
        __try {
            std::memcpy(destination, source, size);
            return true;
        } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ||
                    GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
                        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
            return false;
        }
    }

public:
    static Artwork read(const std::wstring &prefix)
    {
        try {
            // AuroraHostPrivacyImage.h publishes APIM v1, then opaque top-down BGRX.
            const Handle mapping(OpenFileMappingW(FILE_MAP_READ, FALSE, (prefix + L".image").c_str()));
            if (!mapping) return {};
            Header header{};
            {
                const View view(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof header));
                if (!view || !copyMappedBytes(header.data(), view.get(), sizeof header)) return {};
            }
            const auto [magic, version, width, height] = header;
            constexpr std::uint32_t maxSide = 8192;
            constexpr std::uint32_t maxPixels = 16 * 1024 * 1024;
            if (magic != 0x4D495041 || version != 1 || !width || !height ||
                width > maxSide || height > maxSide || width * height > maxPixels) {
                return {};
            }

            const std::size_t size = static_cast<std::size_t>(width) * height * 4;
            const View view(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof header + size));
            Header fullHeader{};
            if (!view || !copyMappedBytes(fullHeader.data(), view.get(), sizeof fullHeader) || fullHeader != header) {
                return {};
            }
            Artwork result;
            result.pixels_.resize(size);
            const auto *pixels = static_cast<const BYTE *>(view.get()) + sizeof header;
            if (!copyMappedBytes(result.pixels_.data(), pixels, size)) return {};
            for (std::size_t alpha = 3; alpha < size; alpha += 4) {
                if (result.pixels_[alpha] != 255) return {};
            }
            result.width_ = static_cast<int>(width);
            result.height_ = static_cast<int>(height);
            return result;
        } catch (const std::bad_alloc &) {
            return {};
        }
    }

    explicit operator bool() const noexcept { return !pixels_.empty(); }

    bool paint(HDC dc, const RECT &bounds) const noexcept
    {
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        if (pixels_.empty() || width <= 0 || height <= 0) return false;

        const auto scaledWidth = static_cast<std::int64_t>(height) * width_;
        const auto scaledHeight = static_cast<std::int64_t>(width) * height_;
        const int cropWidth = scaledWidth > scaledHeight
            ? (std::max)(1, static_cast<int>((scaledHeight + height / 2) / height)) : width_;
        const int cropHeight = scaledHeight > scaledWidth
            ? (std::max)(1, static_cast<int>((scaledWidth + width / 2) / width)) : height_;
        BITMAPINFO dib{};
        dib.bmiHeader.biSize = sizeof dib.bmiHeader;
        dib.bmiHeader.biWidth = width_;
        dib.bmiHeader.biHeight = -height_;
        dib.bmiHeader.biPlanes = 1;
        dib.bmiHeader.biBitCount = 32;
        dib.bmiHeader.biCompression = BI_RGB;

        const int saved = SaveDC(dc);
        if (!saved) return false;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        const int lines = StretchDIBits(dc, bounds.left, bounds.top, width, height,
            (width_ - cropWidth) / 2, (height_ - cropHeight) / 2, cropWidth, cropHeight,
            pixels_.data(), &dib, DIB_RGB_COLORS, SRCCOPY);
        RestoreDC(dc, saved);
        return lines != 0 && lines != static_cast<int>(GDI_ERROR);
    }

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<BYTE> pixels_;
};

// Optional extension of the existing lease. Neither an old host nor a
// failed image read may prevent startup or signal loss of coverage.
class ArtworkUpdates {
public:
    explicit ArtworkUpdates(const std::wstring &prefix) : prefix_(prefix)
    {
        changed_.reset(OpenEventW(SYNCHRONIZE, FALSE, (prefix + L".image-changed").c_str()));
        consumed_.reset(OpenEventW(EVENT_MODIFY_STATE, FALSE, (prefix + L".image-consumed").c_str()));
        if (!changed_ || !consumed_ || !SetEvent(consumed_.get())) changed_.reset();
    }

    HANDLE signal() const noexcept { return changed_.get(); }

    Artwork receive() const
    {
        auto candidate = Artwork::read(prefix_);
        // The private copy no longer depends on the mapping, even on failure.
        SetEvent(consumed_.get());
        return candidate;
    }

private:
    std::wstring prefix_;
    Handle changed_, consumed_;
};

} // namespace aurora::privacy
