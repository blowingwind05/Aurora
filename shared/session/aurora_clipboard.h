// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct aurora_clipboard aurora_clipboard_t;
enum { ACB_POLL_MS = 1200, ACB_MAX_BYTES = 256 * 1024 };

// Decoded clipboard.get/set text, in UTF-8 bytes excluding the terminator.
// Missing or non-string fields are invalid. An empty string is valid.
bool aurora_clipboard_valid_text(const char *utf8, size_t bytes);

// Skip encoding concealed data. If UTF-16 length alone exceeds the
// limit, report that lower bound without allocating a UTF-8 copy.
typedef struct aurora_clipboard_sample {
    size_t bytes;
    uint8_t sha256[32];
    bool concealed;
    bool failed;
} aurora_clipboard_sample_t;

// Call first with a lower bound (e.g. UTF-16 units), then with UTF-8
// bytes before hashing. No need to encode or hash rejected samples.
bool aurora_clipboard_needs_digest(aurora_clipboard_sample_t sample);

typedef enum aurora_clipboard_event {
    ACB_ENABLE, ACB_DISABLE, ACB_POLL, ACB_RETRY, ACB_LOCAL_CHANGED,
    ACB_LOCAL_READ, ACB_REMOTE_READ, ACB_LOCAL_WRITTEN, ACB_REMOTE_WRITTEN,
    // Mobile foreground session: observe the existing item without importing it.
    ACB_ENABLE_FRESH
} aurora_clipboard_event_t;

typedef enum aurora_clipboard_action {
    ACB_IDLE, ACB_READ_LOCAL, ACB_READ_REMOTE, ACB_WRITE_LOCAL, ACB_WRITE_REMOTE
} aurora_clipboard_action_t;

typedef enum aurora_clipboard_message {
    ACB_KEEP, ACB_CLEAR, ACB_TOO_LARGE, ACB_ERROR
} aurora_clipboard_message_t;

typedef struct aurora_clipboard_result {
    aurora_clipboard_action_t action;
    aurora_clipboard_message_t message;
    int retry_ms;
    bool available;
} aurora_clipboard_result_t;

aurora_clipboard_t *aurora_clipboard_create(void);
void aurora_clipboard_destroy(aurora_clipboard_t *state);
bool aurora_clipboard_enabled(const aurora_clipboard_t *state);

// Serialize events. Complete each action once, including across toggles.
// Local I/O is synchronous and may emit LOCAL_CHANGED. Writes use the
// caller's text from the immediately preceding read. Stop timers on disable.
aurora_clipboard_result_t aurora_clipboard_step(aurora_clipboard_t *state,
    aurora_clipboard_event_t event, aurora_clipboard_sample_t sample);


// V3 transmits raw PNG bodies. Block limits only apply to local adapters.
enum { ACB_BLOCK_BYTES = 1048576, ACB_INLINE_BYTES = 2097152,
       ACB_PNG_BYTES = 33554432, ACB_WINDOW = 16 };
enum { ACB_TEXT = 1, ACB_PNG = 2 };
bool acb_image_size(int width, int height);
// text_bytes = -1 when the text field is absent.
bool acb_valid_offer(int kind, int64_t size, int64_t text_bytes);
bool acb_valid_chunk(int64_t total, int64_t received, int64_t offset, size_t length);
int acb_transfer_window(int64_t remaining);
#ifdef __cplusplus
}
#endif
