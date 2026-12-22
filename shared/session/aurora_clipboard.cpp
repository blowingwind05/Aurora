// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_clipboard.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

bool aurora_clipboard_valid_text(const char *utf8, size_t bytes)
{
    return utf8 && bytes <= ACB_MAX_BYTES && !std::memchr(utf8, 0, bytes);
}

bool aurora_clipboard_needs_digest(aurora_clipboard_sample_t sample)
{
    return !sample.failed && !sample.concealed && sample.bytes && sample.bytes <= ACB_MAX_BYTES;
}

using Digest = std::array<uint8_t, 32>;
enum class Request { Idle, Active, Stale };

struct aurora_clipboard {
    bool enabled = false;
    bool available = false;
    bool pending = false;
    bool oversized = false;
    bool warning = false;
    bool waiting = false;
    int delay = 2000;
    Request reading = Request::Idle;
    Request writing = Request::Idle;
    bool superseded = false;
    bool baseline = false;
    std::optional<Digest> synced;
    std::optional<Digest> outgoing;
    std::optional<Digest> applying;

    aurora_clipboard_result_t result(aurora_clipboard_action_t action = ACB_IDLE,
                                     aurora_clipboard_message_t message = ACB_KEEP, int retry = 0)
    {
        if (message != ACB_KEEP)
            warning = message == ACB_TOO_LARGE;
        return {action, message, retry, available};
    }

    aurora_clipboard_result_t fail()
    {
        available = false;
        waiting = true;
        const int retry = delay;
        delay = std::min(8000, delay * 2);
        return result(ACB_IDLE, ACB_ERROR, retry);
    }

    aurora_clipboard_result_t poll(bool localOnly = false, aurora_clipboard_message_t message = ACB_KEEP)
    {
        if (!enabled || waiting || writing != Request::Idle)
            return result(ACB_IDLE, message);
        if (pending) {
            pending = false;
            return result(ACB_READ_LOCAL, message);
        }
        if (localOnly || reading != Request::Idle || applying)
            return result(ACB_IDLE, message);
        reading = Request::Active;
        superseded = false;
        return result(ACB_READ_REMOTE, message);
    }

    aurora_clipboard_result_t read(bool local, const aurora_clipboard_sample_t &sample)
    {
        if (sample.failed) {
            pending = local;
            return fail();
        }
        if (local)
            oversized = false;
        else {
            available = true;
            delay = 2000;
            if (baseline) {
                baseline = false;
                if (aurora_clipboard_needs_digest(sample))
                    std::copy_n(sample.sha256, Digest{}.size(), synced.emplace().begin());
                return result(ACB_IDLE, ACB_CLEAR);
            }
        }
        if (!sample.concealed && sample.bytes) {
            if (!aurora_clipboard_needs_digest(sample)) {
                if (local)
                    oversized = true;
                return result(ACB_IDLE, ACB_TOO_LARGE);
            }
            Digest hash;
            std::copy_n(sample.sha256, hash.size(), hash.begin());
            // setText can notify before the local write completes.
            if (hash != (applying ? applying : synced)) {
                if (local) {
                    writing = Request::Active;
                    outgoing = hash;
                    return result(ACB_WRITE_REMOTE);
                }
                applying = hash;
                return result(ACB_WRITE_LOCAL);
            }
        }
        if (local)
            return result(ACB_IDLE, warning ? ACB_CLEAR : ACB_KEEP);
        return result(ACB_IDLE, oversized ? ACB_TOO_LARGE : ACB_CLEAR);
    }
};

aurora_clipboard_t *aurora_clipboard_create() { return new aurora_clipboard{}; }
void aurora_clipboard_destroy(aurora_clipboard_t *state) { delete state; }
bool aurora_clipboard_enabled(const aurora_clipboard_t *state) { return state->enabled; }

aurora_clipboard_result_t aurora_clipboard_step(aurora_clipboard_t *state,
    aurora_clipboard_event_t event, aurora_clipboard_sample_t sample)
{
    auto &s = *state;
    switch (event) {
    case ACB_ENABLE:
    case ACB_ENABLE_FRESH:
    case ACB_DISABLE: {
        const bool enable = event != ACB_DISABLE;
        if (enable == s.enabled)
            break;
        // Preserve only transport occupancy until each old callback drains.
        aurora_clipboard next;
        next.enabled = enable;
        next.baseline = event == ACB_ENABLE_FRESH;
        if (s.reading != Request::Idle)
            next.reading = Request::Stale;
        if (s.writing != Request::Idle)
            next.writing = Request::Stale;
        s = next;
        return s.poll(false, ACB_CLEAR);
    }
    case ACB_RETRY:
        if (!s.waiting)
            break;
        s.waiting = false;
        return s.poll();
    case ACB_POLL:
        return s.poll();
    case ACB_LOCAL_CHANGED:
        if (!s.enabled)
            break;
        s.pending = true;
        s.superseded = true;
        return s.poll(true);
    case ACB_LOCAL_READ:
        if (s.enabled)
            return s.read(true, sample);
        break;
    case ACB_REMOTE_READ: {
        const auto request = s.reading;
        s.reading = Request::Idle;
        if (request == Request::Stale)
            return s.poll();
        if (request == Request::Active && !s.superseded)
            return s.read(false, sample);
        break;
    }
    case ACB_LOCAL_WRITTEN:
        if (!s.applying)
            break;
        if (!sample.failed) {
            s.synced = s.applying;
            s.oversized = false;
        }
        s.applying.reset();
        return s.result(ACB_IDLE, sample.failed ? ACB_ERROR : ACB_CLEAR);
    case ACB_REMOTE_WRITTEN: {
        const auto request = s.writing;
        s.writing = Request::Idle;
        if (request == Request::Stale)
            return s.poll();
        if (request != Request::Active)
            break;
        if (sample.failed) {
            s.outgoing.reset();
            s.pending = true; // Retry the current item, never retain text.
            return s.fail();
        }
        s.synced = s.outgoing;
        s.baseline = false;
        s.outgoing.reset();
        s.delay = 2000;
        s.available = true;
        return s.poll(true, ACB_CLEAR);
    }
    }
    return s.result();
}

bool acb_valid_offer(int kind, int64_t size, int64_t text_bytes)
{
    if (size <= 0) return false;
    if (kind == ACB_TEXT) return size <= ACB_MAX_BYTES && text_bytes == size;
    return kind == ACB_PNG && size <= ACB_PNG_BYTES && text_bytes == -1;
}

bool acb_image_size(int w, int h) {
    return w > 0 && h > 0 && w <= 16384 && h <= 16384 && int64_t(w)*h <= 32*1024*1024;
}

bool acb_valid_chunk(int64_t total, int64_t received, int64_t offset, size_t length) {
    return received >= 0 && received == offset && total > received && length &&
           length <= ACB_BLOCK_BYTES && int64_t(length) <= total - received;
}

int acb_transfer_window(int64_t remaining) {
    return remaining <= 0 ? 1 : int(std::min<int64_t>(ACB_WINDOW, 1 + (remaining - 1) / ACB_BLOCK_BYTES));
}
