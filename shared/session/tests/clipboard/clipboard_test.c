// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_clipboard.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)
#define STEP(event, sample) aurora_clipboard_step(state, event, sample)

int main(void)
{
    static char payload[ACB_MAX_BYTES + 1];
    memset(payload, 'x', sizeof payload);
    CHECK(!aurora_clipboard_valid_text(NULL, 0));
    CHECK(aurora_clipboard_valid_text("", 0));
    CHECK(aurora_clipboard_valid_text(payload, ACB_MAX_BYTES));
    CHECK(!aurora_clipboard_valid_text(payload, sizeof payload));
    payload[ACB_MAX_BYTES - 1] = 0;
    CHECK(!aurora_clipboard_valid_text(payload, ACB_MAX_BYTES));
    CHECK(!aurora_clipboard_valid_text("a\0b", 3));
    CHECK(!aurora_clipboard_valid_text("\0", 1));

    aurora_clipboard_t *state = aurora_clipboard_create();
    const aurora_clipboard_sample_t empty = {0};
    const aurora_clipboard_sample_t item = {ACB_MAX_BYTES, {42}, false, false};
    const aurora_clipboard_sample_t hidden = {1, {1}, true, false};
    const aurora_clipboard_sample_t large = {ACB_MAX_BYTES + 1, {0}, false, false};
    const aurora_clipboard_sample_t error = {0, {0}, false, true};
    CHECK(!aurora_clipboard_needs_digest(hidden));
    CHECK(!aurora_clipboard_needs_digest(large));
    CHECK(aurora_clipboard_needs_digest(item));
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_IDLE);
    CHECK(STEP(ACB_ENABLE, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_WRITE_LOCAL);
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_READ_LOCAL);
    CHECK(STEP(ACB_LOCAL_READ, item).action == ACB_IDLE);
    CHECK(STEP(ACB_LOCAL_WRITTEN, error).message == ACB_ERROR);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_WRITE_LOCAL);
    CHECK(STEP(ACB_LOCAL_WRITTEN, empty).available);
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_READ_LOCAL);
    CHECK(STEP(ACB_LOCAL_READ, large).message == ACB_TOO_LARGE);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).message == ACB_TOO_LARGE);
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_READ_LOCAL);
    CHECK(STEP(ACB_LOCAL_READ, hidden).message == ACB_CLEAR);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    const int delays[] = {2000, 4000, 8000, 8000};
    for (int i = 0; i < 4; ++i) {
        CHECK(STEP(ACB_REMOTE_READ, error).retry_ms == delays[i]);
        CHECK(STEP(ACB_POLL, empty).action == ACB_IDLE);
        CHECK(STEP(ACB_RETRY, empty).action == ACB_READ_REMOTE);
    }
    CHECK(STEP(ACB_DISABLE, empty).action == ACB_IDLE);
    CHECK(STEP(ACB_ENABLE, empty).action == ACB_IDLE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, error).retry_ms == 2000);
    CHECK(STEP(ACB_RETRY, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_WRITE_LOCAL);
    CHECK(STEP(ACB_LOCAL_WRITTEN, empty).available);
    const aurora_clipboard_sample_t newer = {4, {43}, false, false};
    CHECK(STEP(ACB_DISABLE, empty).action == ACB_IDLE);
    CHECK(STEP(ACB_ENABLE_FRESH, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, error).retry_ms == 2000);
    CHECK(STEP(ACB_RETRY, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_IDLE);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, item).action == ACB_IDLE);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, newer).action == ACB_WRITE_LOCAL);
    CHECK(STEP(ACB_LOCAL_WRITTEN, empty).available);
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_READ_LOCAL);
    CHECK(STEP(ACB_LOCAL_READ, newer).action == ACB_IDLE);
    CHECK(STEP(ACB_DISABLE, empty).action == ACB_IDLE);
    CHECK(STEP(ACB_ENABLE_FRESH, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_LOCAL_CHANGED, empty).action == ACB_READ_LOCAL);
    CHECK(STEP(ACB_LOCAL_READ, item).action == ACB_WRITE_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, newer).action == ACB_IDLE);
    CHECK(STEP(ACB_REMOTE_WRITTEN, empty).available);
    CHECK(STEP(ACB_POLL, empty).action == ACB_READ_REMOTE);
    CHECK(STEP(ACB_REMOTE_READ, newer).action == ACB_WRITE_LOCAL);
    CHECK(STEP(ACB_LOCAL_WRITTEN, empty).available);
    aurora_clipboard_destroy(state);
    return 0;
}
