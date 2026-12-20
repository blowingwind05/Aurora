// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct aurora_unlock aurora_unlock_t;

enum {
    AU_MAX_SECRET_BYTES = 512,
    AU_DEFAULT_VERIFY_DELAY_MS = 1600,
    AU_DEFAULT_FOCUS_POLL_MS = 120,
    AU_DEFAULT_MAX_FOCUS_POLLS = 20,
    AU_MAX_FOCUS_POLLS_CAP = 25,
    AU_WAKE_TIMEOUT_MS = 1600,
    AU_WAKE_SPACE_VK = 0x20,
    AU_WAKE_BACKSPACE_VK = 0x08,
    AU_CTRL_LEFT_VK = 0xA2,
    AU_KEY_A_VK = 0x41,
    AU_ENTER_VK = 0x0D,
    AU_WIN_CLEAR_DELAY_MS = 480,
    AU_WIN_TEXT_DELAY_MS = 60,
    AU_GENERIC_TEXT_DELAY_MS = 450,
    AU_ENTER_DELAY_MS = 80
};

// Printable UTF-8, in bytes excluding the terminator.
bool aurora_unlock_valid_secret(const char *utf8, size_t bytes);

typedef enum aurora_unlock_mode {
    AU_MODE_GENERIC = 0, AU_MODE_DIRECT = 1, AU_MODE_WINDOWS_FALLBACK = 2
} aurora_unlock_mode_t;

typedef enum aurora_unlock_event {
    AU_EVT_RESET = 0, AU_EVT_START_AUTO, AU_EVT_START_MANUAL, AU_EVT_PLAYBACK_LOST,
    AU_EVT_DISABLED, AU_EVT_LOCK_REPLY, AU_EVT_WAKE_SENT, AU_EVT_WAKE_ACK,
    AU_EVT_SECRET_SENT, AU_EVT_INPUT_ACK, AU_EVT_TIMER
} aurora_unlock_event_t;

typedef enum aurora_unlock_action {
    AU_ACT_NONE = 0, AU_ACT_QUERY_LOCK, AU_ACT_SEND_WAKE, AU_ACT_SEND_SECRET, AU_ACT_WAIT_TIMER
} aurora_unlock_action_t;

typedef enum aurora_unlock_status {
    AU_STATUS_NONE = 0, AU_STATUS_UNLOCKED, AU_STATUS_NO_FOCUS, AU_STATUS_UNSUPPORTED,
    AU_STATUS_REJECTED, AU_STATUS_FAILED
} aurora_unlock_status_t;

typedef struct aurora_unlock_sample {
    bool locked;
    bool supported;
    bool focus_supported;
    bool password_focused;
    bool session_state_known;
    bool query_failed;
    bool delivered;
} aurora_unlock_sample_t;

typedef struct aurora_unlock_config {
    int verify_delay_ms;
    int focus_poll_ms;
    int max_focus_polls;
    bool remote_is_windows;
} aurora_unlock_config_t;

typedef struct aurora_unlock_result {
    aurora_unlock_action_t action;
    aurora_unlock_mode_t mode;
    aurora_unlock_status_t status;
    int delay_ms;
    int deadline_ms;
    bool finished;
} aurora_unlock_result_t;

aurora_unlock_t *aurora_unlock_create(aurora_unlock_config_t config);
void aurora_unlock_destroy(aurora_unlock_t *state);
void aurora_unlock_set_remote_windows(aurora_unlock_t *state, bool remote_is_windows);
bool aurora_unlock_is_idle(const aurora_unlock_t *state);
bool aurora_unlock_is_busy(const aurora_unlock_t *state);

// Serialize events and complete each action once. Discard stale callbacks on
// reset, cancellation or completion. No secret bytes are kept in this machine.
// WAIT_TIMER uses delay_ms (including zero); a positive deadline_ms starts a
// separate phase timeout. For the phase timeout, send TIMER with query_failed
// set. Cancel the previous deadline when advancing from wake to focus, from
// focus to secret submission, or when the attempt ends.
// finished is true on transition to Done, even when status is NONE.
aurora_unlock_result_t aurora_unlock_step(aurora_unlock_t *state,
    aurora_unlock_event_t event, aurora_unlock_sample_t sample);

#ifdef __cplusplus
}
#endif
