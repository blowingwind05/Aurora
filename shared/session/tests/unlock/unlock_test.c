// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_unlock.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)
#define STEP(event, sample) aurora_unlock_step(state, event, sample)
#define ACTION(event, sample, expected) CHECK(STEP(event, sample).action == (expected))
#define FINISH(event, sample, expected) do { \
    const aurora_unlock_result_t r = STEP(event, sample); \
    CHECK(r.finished && r.status == (expected) && r.action == AU_ACT_NONE); \
    CHECK(!aurora_unlock_is_busy(state) && !aurora_unlock_is_idle(state)); \
} while (0)

static const aurora_unlock_sample_t empty = {0};
static const aurora_unlock_sample_t delivered = {.delivered = true};
static const aurora_unlock_sample_t error = {.query_failed = true};
static const aurora_unlock_sample_t unlocked = {.supported = true, .session_state_known = true};
static const aurora_unlock_sample_t locked = {.locked = true, .supported = true};
static const aurora_unlock_sample_t curtain = {.locked = true, .session_state_known = true};
static const aurora_unlock_sample_t unfocused = {.locked = true, .supported = true, .focus_supported = true};
static const aurora_unlock_sample_t focused = {.locked = true, .supported = true, .focus_supported = true,
                                                .password_focused = true, .session_state_known = true};

static int secret_validation(void)
{
    char payload[AU_MAX_SECRET_BYTES + 1];
    memset(payload, 'x', sizeof payload);
    CHECK(!aurora_unlock_valid_secret(NULL, 1));
    CHECK(!aurora_unlock_valid_secret("", 0));
    CHECK(aurora_unlock_valid_secret(payload, AU_MAX_SECRET_BYTES));
    CHECK(!aurora_unlock_valid_secret(payload, sizeof payload));
    CHECK(aurora_unlock_valid_secret(" \x7E", 2));
    CHECK(aurora_unlock_valid_secret("\xC2\xA1\xE4\xB8\xAD\xF0\x9F\x98\x80", 9));
    CHECK(aurora_unlock_valid_secret("\xF4\x8F\xBF\xBF", 4));
    CHECK(aurora_unlock_valid_secret("\xED\x9F\xBF\xEE\x80\x80", 6));
    for (unsigned int cp = 0; cp < 0x20; ++cp) {
        const char control = (char)cp;
        CHECK(!aurora_unlock_valid_secret(&control, 1));
    }
    CHECK(!aurora_unlock_valid_secret("a\0b", 3));
    CHECK(!aurora_unlock_valid_secret("\x7F", 1));
    for (unsigned int cp = 0x80; cp <= 0x9F; ++cp) {
        const char control[] = {(char)0xC2, (char)cp};
        CHECK(!aurora_unlock_valid_secret(control, sizeof control));
    }
    const char *invalid[] = {"\x80", "\xC0\xAF", "\xC1\xBF", "\xE0\x9F\xBF", "\xF0\x8F\xBF\xBF",
        "\xED\xA1\x80", "\xED\xBF\xBF", "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xFF",
        "\xC2", "\xE4\xB8", "\xF0\x9F\x98", "\xE4\x41\x80", "\xE2\x80\xA8", "\xE2\x80\xA9"};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i)
        CHECK(!aurora_unlock_valid_secret(invalid[i], strlen(invalid[i])));
    return 0;
}

static int curtain_transitions(aurora_unlock_t *state)
{
    ACTION(AU_EVT_RESET, empty, AU_ACT_NONE);
    CHECK(aurora_unlock_is_idle(state));
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_QUERY_LOCK);
    CHECK(aurora_unlock_is_busy(state));
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_NONE);
    aurora_unlock_result_t r = STEP(AU_EVT_LOCK_REPLY, curtain);
    CHECK(r.action == AU_ACT_SEND_WAKE && r.deadline_ms == AU_WAKE_TIMEOUT_MS);
    ACTION(AU_EVT_WAKE_SENT, delivered, AU_ACT_NONE);
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_NONE);
    r = STEP(AU_EVT_WAKE_ACK, delivered);
    CHECK(r.action == AU_ACT_WAIT_TIMER && r.delay_ms == 120 && r.deadline_ms == 120 * 4 + 1600);
    ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_NONE);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    r = STEP(AU_EVT_LOCK_REPLY, curtain);
    CHECK(r.action == AU_ACT_WAIT_TIMER && r.delay_ms == 120 && !r.deadline_ms);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, empty, AU_ACT_WAIT_TIMER); // Unsupported during desktop switch.
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, unfocused, AU_ACT_WAIT_TIMER);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    r = STEP(AU_EVT_LOCK_REPLY, focused);
    CHECK(r.action == AU_ACT_SEND_SECRET && r.mode == AU_MODE_DIRECT);
    ACTION(AU_EVT_LOCK_REPLY, focused, AU_ACT_NONE);
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_NONE);
    r = STEP(AU_EVT_SECRET_SENT, delivered);
    CHECK(r.action == AU_ACT_WAIT_TIMER && r.delay_ms == 1600 && r.deadline_ms == 3 * 1600 + 1600);
    ACTION(AU_EVT_INPUT_ACK, delivered, AU_ACT_NONE);
    ACTION(AU_EVT_PLAYBACK_LOST, empty, AU_ACT_NONE);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_PLAYBACK_LOST, empty, AU_ACT_NONE);
    FINISH(AU_EVT_LOCK_REPLY, unlocked, AU_STATUS_UNLOCKED);
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_NONE);
    ACTION(AU_EVT_INPUT_ACK, empty, AU_ACT_NONE);
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_LOCK_REPLY, unlocked, AU_STATUS_NONE);
    return 0;
}

static int focus_failures(aurora_unlock_t *state)
{
    const aurora_unlock_sample_t cases[] = {curtain, unfocused, locked, empty, error};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, curtain, AU_ACT_SEND_WAKE);
        ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_WAIT_TIMER);
        for (int poll = 1; poll <= 4; ++poll) {
            ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
            if (poll < 4) ACTION(AU_EVT_LOCK_REPLY, cases[i], AU_ACT_WAIT_TIMER);
            else FINISH(AU_EVT_LOCK_REPLY, cases[i], i < 3 ? AU_STATUS_NO_FOCUS : AU_STATUS_UNSUPPORTED);
        }
    }
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, unfocused, AU_ACT_SEND_WAKE);
    ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_WAIT_TIMER);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_LOCK_REPLY, unlocked, AU_STATUS_UNLOCKED);

    const aurora_unlock_sample_t uac = {.session_state_known = true};
    const aurora_unlock_sample_t legacy = {.locked = true};
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_LOCK_REPLY, uac, AU_STATUS_UNSUPPORTED);
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_LOCK_REPLY, legacy, AU_STATUS_UNSUPPORTED);
    return 0;
}

static int retries_and_modes(aurora_unlock_t *state)
{
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    for (int i = 0; i < 2; ++i) {
        const aurora_unlock_result_t r = STEP(AU_EVT_LOCK_REPLY, error);
        CHECK(r.action == AU_ACT_WAIT_TIMER && r.delay_ms == 1600);
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    }
    FINISH(AU_EVT_LOCK_REPLY, error, AU_STATUS_UNSUPPORTED);
    for (int windows = 0; windows <= 1; ++windows) {
        aurora_unlock_set_remote_windows(state, windows != 0);
        ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, error, AU_ACT_WAIT_TIMER);
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        const aurora_unlock_result_t r = STEP(AU_EVT_LOCK_REPLY, locked);
        CHECK(r.action == AU_ACT_SEND_SECRET && r.mode == (windows ? AU_MODE_WINDOWS_FALLBACK : AU_MODE_GENERIC));
        ACTION(AU_EVT_SECRET_SENT, delivered, AU_ACT_WAIT_TIMER);
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, error, AU_ACT_WAIT_TIMER);
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, locked, AU_ACT_WAIT_TIMER);
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        FINISH(AU_EVT_LOCK_REPLY, locked, AU_STATUS_FAILED);
        ACTION(AU_EVT_INPUT_ACK, empty, AU_ACT_NONE); // Late rejection is ignored.
        ACTION(AU_EVT_START_AUTO, empty, AU_ACT_NONE);
    }
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, focused, AU_ACT_SEND_SECRET);
    ACTION(AU_EVT_SECRET_SENT, delivered, AU_ACT_WAIT_TIMER);
    for (int i = 0; i < 2; ++i) {
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, empty, AU_ACT_WAIT_TIMER);
    }
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_LOCK_REPLY, error, AU_STATUS_UNSUPPORTED);
    return 0;
}

static int cancellation_and_deadlines(aurora_unlock_t *state)
{
    ACTION(AU_EVT_RESET, empty, AU_ACT_NONE);
    ACTION(AU_EVT_DISABLED, empty, AU_ACT_NONE);
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_PLAYBACK_LOST, empty, AU_ACT_NONE);
    CHECK(aurora_unlock_is_idle(state));
    ACTION(AU_EVT_LOCK_REPLY, focused, AU_ACT_NONE);
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_DISABLED, empty, AU_STATUS_NONE);
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_NONE);

    for (int i = 0; i < 3; ++i) {
        ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, unfocused, AU_ACT_SEND_WAKE);
        if (i == 0) FINISH(AU_EVT_WAKE_SENT, empty, AU_STATUS_REJECTED);
        else if (i == 1) FINISH(AU_EVT_WAKE_ACK, empty, AU_STATUS_REJECTED);
        else FINISH(AU_EVT_TIMER, error, AU_STATUS_FAILED);
        ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_NONE);
    }
    for (int i = 0; i < 3; ++i) {
        ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, unfocused, AU_ACT_SEND_WAKE);
        if (i >= 1) ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_WAIT_TIMER);
        if (i >= 2) ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        FINISH(AU_EVT_PLAYBACK_LOST, empty, AU_STATUS_NONE);
        ACTION(AU_EVT_LOCK_REPLY, focused, AU_ACT_NONE);
    }
    ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, curtain, AU_ACT_SEND_WAKE);
    ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_WAIT_TIMER);
    ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
    FINISH(AU_EVT_TIMER, error, AU_STATUS_UNSUPPORTED);

    for (int i = 0; i < 4; ++i) {
        ACTION(AU_EVT_START_MANUAL, empty, AU_ACT_QUERY_LOCK);
        ACTION(AU_EVT_LOCK_REPLY, focused, AU_ACT_SEND_SECRET);
        if (i == 0) FINISH(AU_EVT_SECRET_SENT, empty, AU_STATUS_FAILED);
        else {
            ACTION(AU_EVT_SECRET_SENT, delivered, AU_ACT_WAIT_TIMER);
            if (i == 1) FINISH(AU_EVT_INPUT_ACK, empty, AU_STATUS_REJECTED);
            else if (i == 2) FINISH(AU_EVT_DISABLED, empty, AU_STATUS_NONE);
            else {
                ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
                FINISH(AU_EVT_TIMER, error, AU_STATUS_UNSUPPORTED);
            }
        }
        ACTION(AU_EVT_TIMER, empty, AU_ACT_NONE);
        ACTION(AU_EVT_LOCK_REPLY, unlocked, AU_ACT_NONE);
    }
    return 0;
}

int main(void)
{
    CHECK(secret_validation() == 0);
    aurora_unlock_t *state = aurora_unlock_create((aurora_unlock_config_t){1600, 120, 4, true});
    CHECK(curtain_transitions(state) == 0);
    CHECK(focus_failures(state) == 0);
    CHECK(retries_and_modes(state) == 0);
    CHECK(cancellation_and_deadlines(state) == 0);
    aurora_unlock_destroy(state);

    state = aurora_unlock_create((aurora_unlock_config_t){0, 0, 100, true});
    ACTION(AU_EVT_START_AUTO, empty, AU_ACT_QUERY_LOCK);
    ACTION(AU_EVT_LOCK_REPLY, curtain, AU_ACT_SEND_WAKE);
    ACTION(AU_EVT_WAKE_ACK, delivered, AU_ACT_WAIT_TIMER);
    for (int i = 1; i <= AU_MAX_FOCUS_POLLS_CAP; ++i) {
        ACTION(AU_EVT_TIMER, empty, AU_ACT_QUERY_LOCK);
        if (i < AU_MAX_FOCUS_POLLS_CAP) ACTION(AU_EVT_LOCK_REPLY, curtain, AU_ACT_WAIT_TIMER);
        else FINISH(AU_EVT_LOCK_REPLY, curtain, AU_STATUS_NO_FOCUS);
    }
    aurora_unlock_destroy(state);
    return 0;
}
