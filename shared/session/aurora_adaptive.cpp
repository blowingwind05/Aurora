// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_adaptive.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <string_view>
#include <cmath>
#include <new>

static constexpr std::string_view reportPrefix = "aurora-connection/1,";

aurora_receive_rates_t aurora_receive_rates(uint32_t frames, uint64_t bytes, uint64_t elapsed_ms)
{
    if (!elapsed_ms || !frames) return {};
    return {int(uint64_t(frames) * 100000 / elapsed_ms), int(bytes * 8 / elapsed_ms)};
}

static constexpr uint64_t receiveExpiryMs = 3000;

uint32_t aurora_missing_frames(uint32_t previous, uint32_t current)
{
    const uint32_t advance = current - previous;
    return advance > 1 && advance <= INT32_MAX ? advance - 1 : 0;
}

int aurora_frame_loss(uint64_t missing, uint64_t total)
{
    return total && missing <= total ? int(missing * 10000 / total) : -1;
}

int aurora_average_decode_us(uint64_t elapsed_us, uint32_t decoded)
{
    return decoded ? int(std::min<uint64_t>(elapsed_us / decoded, INT32_MAX)) : -1;
}

void aurora_receive_frame(aurora_receive_window_t *w, uint64_t now, uint32_t bytes)
{
    if (!bytes) return;
    const auto elapsed = now - w->start_ms;
    if (!w->frames || elapsed >= receiveExpiryMs) {
        *w = {now, bytes, 1, {}};
        return;
    }
    if (elapsed >= 1000) {
        const auto rates = aurora_receive_rates(w->frames, w->bytes, elapsed);
        *w = {now, bytes, 1, rates};
        return;
    }
    w->frames++;
    w->bytes += bytes;
}

bool aurora_receive_read(const aurora_receive_window_t *w, uint64_t now, aurora_receive_rates_t *out)
{
    if (!w->latest.fpsHundredths || now - w->start_ms >= receiveExpiryMs) return false;
    *out = w->latest;
    return true;
}

bool aurora_connection_parse(const char *line, size_t size, aurora_connection_report_t *out)
{
    if (!line || !out || size > AURORA_CONNECTION_REPORT_LIMIT) return false;
    const std::string_view input(line, size);
    if (input.substr(0, reportPrefix.size()) != reportPrefix) return false;
    const auto end = line + size;
    auto cursor = line + reportPrefix.size();
    int fields[9];
    for (int i = 0; i < 9; ++i) {
        if (cursor == end) return false;
        if (*cursor == '+') {
            ++cursor;
            if (cursor == end || *cursor < '0' || *cursor > '9') return false;
        }
        const auto parsed = std::from_chars(cursor, end, fields[i]);
        if (parsed.ec != std::errc{}) return false;
        cursor = parsed.ptr;
        if (i < 8 && (cursor == end || *cursor++ != ',')) return false;
    }
    if (cursor != end) return false;
    *out = {fields[0], fields[1], fields[2],
        {fields[3], fields[4], fields[5], fields[6], fields[7], fields[8] == 1}};
    return true;
}

size_t aurora_connection_write(char *out, size_t capacity, const aurora_connection_report_t *r)
{
    if (!out || !capacity || !r) return 0;
    const auto &n = r->network;
    const int count = std::snprintf(out, capacity, "%s%d,%d,%d,%d,%d,%d,%d,%d,%d",
        reportPrefix.data(), r->width, r->height, r->codec, n.fpsHundredths, n.receivedKbps,
        n.lossHundredths, n.decodeUs, n.rttMs, n.poor ? 1 : 0);
    return count > 0 && size_t(count) < capacity ? size_t(count) : 0;
}

int aurora_default_bitrate(int preset_height, int fps)
{
    const int factor = preset_height == 2160 ? 40 : preset_height == 1440 ? 20 :
                       preset_height == 1080 ? 10 : 5;
    if (fps < 30 || fps > 240) fps = 60;
    const double rate = fps <= 60 ? fps / 30.0 : 2.0 * std::sqrt(fps / 60.0);
    return std::min(150000, int(std::lround(factor * 2 * rate)) * 500);
}

struct aurora_adaptive {
    void reset() { *this = aurora_adaptive{}; }

    // Zero means hold. The current bitrate is always an encoder-confirmed budget.
    int suggest(int64_t now, aurora_network_sample_t s, int current, int encoder, int ceiling)
    {
        if (now < 0 || now > INT64_MAX - 6000 || current < 500 || encoder <= 0 || current > ceiling || ceiling > 150000)
            return 0;
        if (last_ >= 0 && now - last_ < 700) return 0;
        if (last_ >= 0 && now - last_ > 3000) reset();
        last_ = now;
        if (s.rttMs <= 0 || s.rttMs > 10000 || s.lossHundredths < 0 || s.lossHundredths > 10000 ||
            s.fpsHundredths <= 0 || s.fpsHundredths > 100000 || s.receivedKbps <= 0 ||
            s.receivedKbps > 1000000 || s.decodeUs < 0) {
            bad_ = good_ = 0;
            return 0;
        }
        // A 30 s window with at least 700 ms between samples fits in 43 slots.
        rtt_[next_] = {now, s.rttMs};
        next_ = (next_ + 1) % rtt_.size();
        int base = s.rttMs;
        for (const auto &point : rtt_)
            if (point.ms >= 0 && now - point.ms <= 30000) base = std::min(base, point.rtt);
        const int queue = s.rttMs - base;
        const bool delayed = queue >= std::max(25, base / 2);
        const bool severe = s.lossHundredths >= 1500 && s.poor;
        const bool busy = s.receivedKbps >= encoder / 2;
        const bool decoderSlow = int64_t(s.decodeUs) * s.fpsHundredths >= 100000000;
        const bool congestion = severe || (delayed && (s.lossHundredths >= 200 ||
            (busy && !decoderSlow && queue >= 80 && !delayOnlyCut_)));
        // Low motion and slow decoding alone say nothing about link capacity.
        const bool healthy = !s.poor && !decoderSlow && s.lossHundredths < 100 &&
            queue <= std::max(10, base / 5) && s.fpsHundredths >= 1000 && busy;
        if (healthy) delayOnlyCut_ = false;
        bad_ = congestion ? std::min(3, bad_ + 1) : 0;
        good_ = healthy ? std::min(6, good_ + 1) : 0;
        if (bad_ >= 2 && now >= nextCut_) {
            bad_ = 0;
            nextCut_ = now + 2000;
            nextRise_ = now + 6000;
            delayOnlyCut_ = s.lossHundredths < 200;
            // Estimate the wire budget from payload only as a relative ratio:
            // the host already charges audio, FEC and headers against the budget.
            const auto estimate = int64_t(current) * s.receivedKbps * 9 / (int64_t(encoder) * 10);
            const auto target = std::clamp<int>(int(std::min<int64_t>(estimate, current)), current / 2, current * 8 / 10);
            const int cut = std::max(500, target / 100 * 100);
            return cut < current ? cut : 0;
        }
        if (good_ >= 6 && now >= nextRise_ && current < ceiling) {
            nextRise_ = now + 3000;
            return std::min(ceiling, current + std::max(500, current / 8));
        }
        return 0;
    }

private:
    struct Point { int64_t ms = -1; int rtt = 0; };
    std::array<Point, 30000 / 700 + 1> rtt_{};
    std::size_t next_ = 0;
    int64_t last_ = -1, nextCut_ = 0, nextRise_ = 0;
    int bad_ = 0, good_ = 0;
    bool delayOnlyCut_ = false;
};

aurora_adaptive_t *aurora_adaptive_create(void) { return new (std::nothrow) aurora_adaptive; }
void aurora_adaptive_destroy(aurora_adaptive_t *state) { delete state; }
void aurora_adaptive_reset(aurora_adaptive_t *state) { if (state) state->reset(); }

int aurora_adaptive_suggest(aurora_adaptive_t *state, int64_t now, aurora_network_sample_t sample,
                            int current_kbps, int encoder_kbps, int ceiling_kbps) {
    return state ? state->suggest(now, sample, current_kbps, encoder_kbps, ceiling_kbps) : 0;
}
