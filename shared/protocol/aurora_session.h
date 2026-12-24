// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "aurora_bitrate.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AURORA_PRIVACY_INVALID = -1,
    AURORA_PRIVACY_OFF = 0, AURORA_PRIVACY_ON = 1, AURORA_PRIVACY_DISPLAY_OFF = 2,
    AURORA_PRIVACY_STATUS, AURORA_PRIVACY_UNAVAILABLE, AURORA_PRIVACY_UNSUPPORTED
};
const char *aurora_privacy_action(int mode);
int aurora_privacy_parse(const char *line, size_t length, bool status_query);
const char *aurora_privacy_appearance_action(bool reset);
enum { AURORA_PRIVACY_UNCONFIRMED, AURORA_PRIVACY_SAVED, AURORA_PRIVACY_SAVED_LIVE };
// HTTP 204 has no body. A successful desktop worker (status 0) emits a confirmation line.
int aurora_privacy_save_result(int status, const char *line, size_t length);
enum { AURORA_PRIVACY_READ_IMAGE = 6, AURORA_PRIVACY_WRITE_IMAGE, AURORA_PRIVACY_RESET_IMAGE };
int aurora_privacy_request(const char *query, size_t length);
// Stable wire IDs, independent of labels and presentation order. Zero is not a preset.
enum { AURORA_PRIVACY_PRESET_COUNT = 8, AURORA_PRIVACY_STYLE_QUERY_SIZE = 96 };
int aurora_privacy_preset_number(const char *name);
const char *aurora_privacy_preset_name(int preset);
int aurora_privacy_preset_id(const char *query, size_t length);
bool aurora_privacy_cache_query(const char *query, size_t length);
int aurora_privacy_style_query(int preset, const char *digest, char *out, size_t capacity);
// x/y are displacements of the image centre measured in viewport units.
bool aurora_privacy_crop(int width, int height, double scale, double x, double y, int rect[4]);
enum { AURORA_PRIVACY_IMAGE_READY = 3, AURORA_PRIVACY_IMAGE_UNSUPPORTED, AURORA_PRIVACY_IMAGE_FAILED };
int aurora_privacy_http_mode(int status, const char *body, size_t length, bool query);
int aurora_privacy_http_save(int status, size_t length, const char *apply, size_t apply_length);

// One serialized lane per session. Keep the sequence on revoke to invalidate late replies.
// Timers use a monotonic clock. Only a status read may be retried, never a mutation.
typedef struct aurora_privacy_session {
    uint64_t sequence;
    int64_t restore_until_ms;
    int mode, pending, attempts;
    bool missing_status;
} aurora_privacy_session_t;
typedef struct aurora_privacy_result {
    bool accepted, applied, mismatch, restore_finished;
    int receipt;
} aurora_privacy_result_t;

aurora_privacy_session_t aurora_privacy_initial(void);
void aurora_privacy_revoke(aurora_privacy_session_t *s);
bool aurora_privacy_confirmed(int mode);
uint64_t aurora_privacy_begin(aurora_privacy_session_t *s, int action, bool writable, bool display_off);
aurora_privacy_result_t aurora_privacy_finish(aurora_privacy_session_t *s, uint64_t ticket,
                                              int reply, int64_t now_ms);
int aurora_privacy_next_read(aurora_privacy_session_t *s, int64_t now_ms);


typedef struct aurora_safety_state {
    bool muted, restore_audio, lock_on_end;
    bool mute_available, keep_muted_available, lock_available;
    bool starting;
} aurora_safety_state_t;

bool aurora_safety_parse(const char *line, size_t length, aurora_safety_state_t *state);
// Returns -1 for malformed input. Zero is a valid volume.
int aurora_gain_parse(const char *line, size_t length);

// Stable order for preference replay and the mobile bindings.
enum { AURORA_SAFETY_STATUS = -1, AURORA_SAFETY_LOCK, AURORA_SAFETY_MUTE, AURORA_SAFETY_RESTORE, AURORA_SAFETY_GAIN };
enum { AURORA_SAFETY_SAS = -5, AURORA_SAFETY_INVALID = -4, AURORA_SAFETY_FINISH, AURORA_SAFETY_GAIN_STATUS };
typedef struct aurora_safety_request {
    const char *session; // 32 bytes borrowed from the query, not NUL terminated
    int option, target;
} aurora_safety_request_t;
bool aurora_safety_request(const char *query, size_t length, aurora_safety_request_t *out);
size_t aurora_safety_encode(char *out, size_t capacity, const aurora_safety_state_t *state);
typedef struct aurora_safety_option {
    int id;
    const char *name, *value, *available, *enable, *disable;
} aurora_safety_option_t;
extern const aurora_safety_option_t aurora_safety_switches[3];

typedef struct aurora_safety_view {
    int value; // -1 when unknown, including a starting snapshot
    bool available, valid, change;
} aurora_safety_view_t;
aurora_safety_view_t aurora_safety_view(const aurora_safety_state_t *state, int gain,
                                        int option, int target, bool blocked);
// Caller supplies 16 bytes for gain-N. Invalid options or values have no action.
const char *aurora_safety_action(int option, int target, char buffer[16]);
bool aurora_safety_action_valid(const char *action, size_t length);

enum {
    AURORA_SAFE_MISSING, AURORA_SAFE_OK, AURORA_SAFE_GAIN, AURORA_SAFE_STARTING,
    AURORA_SAFE_PENDING, AURORA_SAFE_UNAVAILABLE, AURORA_SAFE_UNSUPPORTED,
    AURORA_SAFE_REJECTED, AURORA_SAFE_FAILED, AURORA_SAFE_INVALID
};
// Decode an exact body from the platform's authenticated transport.
int aurora_safety_response(const char *body, size_t length, aurora_safety_state_t *state, int *gain);
enum { AURORA_SAFE_DESKTOP, AURORA_SAFE_ANDROID, AURORA_SAFE_IOS };
enum { AURORA_SAFE_READ, AURORA_SAFE_WRITE, AURORA_SAFE_VERIFY };
typedef struct aurora_safety_step {
    int policy, phase, option, target;
    int reply, original; // original write outcome survives verification
    int attempt, missing;
    bool previous_unsupported;
} aurora_safety_step_t;
typedef struct aurora_safety_decision {
    bool confirmed, matched, refused, unsupported;
    bool refresh; // resume normal status polling after a failed mutation
    bool verify_now; // immediate gain read before draining the desktop slider queue
    bool exhausted; // bounded verification ended without a definitive reply
    int delay_ms; // positive for a scheduled status read
    int missing;
    bool previous_unsupported;
} aurora_safety_decision_t;
aurora_safety_decision_t aurora_safety_decide(aurora_safety_step_t step,
                                              const aurora_safety_state_t *state, int gain);

// Queued desktop changes may only be retried after a fresh status.
enum { AURORA_SAFE_WAIT, AURORA_SAFE_APPLIED, AURORA_SAFE_DROP, AURORA_SAFE_SEND };
enum { AURORA_SAFE_CHANGE_TIMEOUT_SECONDS = 20 };
int aurora_safety_pending(const aurora_safety_state_t *state, int option, int target,
                          unsigned attempts, bool expired, bool refused);

// Two to four nonnegative Int32 components, zero-filled. Only trimmed release tags allow v/V.
bool aurora_version_parse(const char *text, size_t length, bool release_tag, int32_t out[4]);
// With latest on the left, +1 means update available, 0 current, -1 ahead.
int aurora_version_compare(const int32_t lhs[4], const int32_t rhs[4]);

enum {
    AURORA_UPDATE_NO_STABLE = 0, AURORA_UPDATE_INVALID_TAG = 1,
    AURORA_UPDATE_AVAILABLE = 2, AURORA_UPDATE_CURRENT = 3, AURORA_UPDATE_AHEAD = 4
};
// JSON booleans: false = 0, true = 1, missing or wrong type = -1.
// Pass NULL for a missing/non-string tag, non-NULL even for an empty string.
// latest is written only for AVAILABLE, CURRENT or AHEAD.
int aurora_update_release(const int32_t current[4], int draft, int prerelease,
                          const char *tag, size_t length, int32_t latest[4]);

// Attempts are zero-based. A bounded readback returns zero when exhausted.
int aurora_retry_delay_ms(int attempt, bool bounded);

// Positive: confirmed kbps. Zero: terminal failure. Negative: delay (ms)
// before rereading status. Never repeat a write after an ambiguous response.
int aurora_bitrate_reconcile(const char *status, size_t status_size, int32_t target,
                             const char *reply, size_t reply_size, int attempt);
// One playback instance owns this state. The adapter keeps the opaque session
// token and passes only whether the reply belongs to the same instance.
typedef struct aurora_rate_flow {
    int ceiling_kbps, retries;
    bool reported, missing_once;
} aurora_rate_flow_t;
typedef struct aurora_rate_reply {
    aurora_bitrate_status_t status;
    int target, actual;
    uint32_t previous_revision, revision;
    bool had_rate, same_session, automatic;
} aurora_rate_reply_t;
typedef struct aurora_rate_step {
    int poll_ms;
    bool accept, applied, clear, refresh;
} aurora_rate_step_t;
aurora_rate_step_t aurora_rate_advance(aurora_rate_flow_t *flow, aurora_rate_reply_t reply);

int aurora_bitrate_step(int32_t requested);
// A drag updates only the preview. Replace the previous intent even when
// dragging back to the saved value, since an earlier write may be in flight.
enum { AURORA_RATE_DEBOUNCE_MS = 200, AURORA_RATE_SUPERSEDED = -1 };
int aurora_rate_preview(int saved, int pending, int requested);
// Supply the result of the revision check, never an unverified transport reply.
// -1 keeps a newer preview, 0 rolls back, a positive value can be persisted.
int aurora_rate_finish(int pending, int requested, int confirmed);

// Check an observation from the same session. Only the exact successor
// revision confirms a write. An unchanged revision needs another status read.
int aurora_bitrate_observed(uint32_t previous, int32_t target, uint32_t observed, int32_t actual);

// Companion service. Feed decoded strings with their exact byte lengths.
#define AURORA_AGENT_PROTOCOL "AURORA/AGENT/1"
#define AURORA_AGENT_JSONRPC "2.0"
#define AURORA_AGENT_CLIPBOARD "clipboard"
#define AURORA_AGENT_FILES "files"
#define AURORA_AGENT_POWER "power"
#define AURORA_AGENT_LOCK_STATE "lockState"
#define AURORA_AGENT_LOCK_METHOD "system.lockState"
// Read-only presentation. Only the host's explicit observation determines state.
enum { AURORA_LOCK_UNKNOWN = -1, AURORA_LOCK_OPEN = 0, AURORA_LOCK_LOCKED = 1 };
int aurora_agent_lock_state(bool known, bool locked);
#define AURORA_AGENT_TERMINAL "terminal"
typedef struct {
    bool verified, clipboard, files, power, lock_state, terminal;
} aurora_agent_capabilities_t;
aurora_agent_capabilities_t aurora_agent_capabilities(const char *protocol, size_t length);
void aurora_agent_feature(aurora_agent_capabilities_t *caps, const char *name, size_t length);

// JSON null is present but not an object. The transport resolves typed IDs
// against its pending request(s) before handing the frame to the classifier.
enum { AURORA_RPC_INVALID, AURORA_RPC_RESULT, AURORA_RPC_ERROR };
int aurora_agent_response(const char *version, size_t length, bool id_matches,
                          bool has_result, bool result_object, bool has_error, bool error_object);

#ifdef __cplusplus
}
#endif
