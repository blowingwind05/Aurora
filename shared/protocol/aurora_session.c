// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_session.h"
#include "aurora_bitrate.h"
#include <stdio.h>
#include <string.h>

static bool session_token_equals(const char *line, size_t length, const char *value) {
    return line && length == strlen(value) && !memcmp(line, value, length);
}

int aurora_privacy_parse(const char *line, size_t length, bool status_query) {
    for (int mode = AURORA_PRIVACY_OFF; mode <= AURORA_PRIVACY_DISPLAY_OFF; ++mode)
        if (session_token_equals(line, length, aurora_privacy_action(mode))) return mode;
    if (session_token_equals(line, length, "unavailable")) return AURORA_PRIVACY_UNAVAILABLE;
    if (status_query && session_token_equals(line, length, "unsupported")) return AURORA_PRIVACY_UNSUPPORTED;
    return AURORA_PRIVACY_INVALID;
}


int aurora_privacy_save_result(int status, const char *line, size_t length) {
    if (status == 204 && !length) return AURORA_PRIVACY_SAVED;
    if (status == 0) {
        if (session_token_equals(line, length, "saved-live")) return AURORA_PRIVACY_SAVED_LIVE;
        if (session_token_equals(line, length, "saved")) return AURORA_PRIVACY_SAVED;
    }
    return AURORA_PRIVACY_UNCONFIRMED;
}

int aurora_privacy_http_mode(int status, const char *body, size_t length, bool query) {
    if (status == 404 && query) return AURORA_PRIVACY_UNSUPPORTED;
    return status == 200 ? aurora_privacy_parse(body, length, false) : AURORA_PRIVACY_INVALID;
}

int aurora_privacy_http_save(int status, size_t length, const char *apply, size_t apply_length) {
    if (status == 404) return AURORA_PRIVACY_IMAGE_UNSUPPORTED;
    if (status <= 0) return AURORA_PRIVACY_UNCONFIRMED;
    if (!aurora_privacy_save_result(status, NULL, length)) return AURORA_PRIVACY_IMAGE_FAILED;
    return session_token_equals(apply, apply_length, "live-update") ? AURORA_PRIVACY_SAVED_LIVE : AURORA_PRIVACY_SAVED;
}

aurora_privacy_session_t aurora_privacy_initial(void) {
    aurora_privacy_session_t s = {0, 0, AURORA_PRIVACY_INVALID, AURORA_PRIVACY_INVALID, 0, false};
    return s;
}

void aurora_privacy_revoke(aurora_privacy_session_t *s) {
    const uint64_t sequence = s->sequence;
    *s = aurora_privacy_initial();
    s->sequence = sequence;
}

bool aurora_privacy_confirmed(int mode) {
    return mode >= AURORA_PRIVACY_OFF && mode <= AURORA_PRIVACY_DISPLAY_OFF;
}

uint64_t aurora_privacy_begin(aurora_privacy_session_t *s, int action, bool writable, bool display_off) {
    if (!writable || s->pending != AURORA_PRIVACY_INVALID || s->mode == AURORA_PRIVACY_UNSUPPORTED)
        return 0;
    if (action == AURORA_PRIVACY_READ_IMAGE || action == AURORA_PRIVACY_WRITE_IMAGE) {
        if (!aurora_privacy_confirmed(s->mode)) return 0;
    } else if (action == AURORA_PRIVACY_STATUS) {
        if (aurora_privacy_confirmed(s->mode)) return 0;
    } else {
        if (!aurora_privacy_confirmed(action) || action == s->mode ||
            (action == AURORA_PRIVACY_DISPLAY_OFF && !display_off)) return 0;
        if (action != AURORA_PRIVACY_ON) s->restore_until_ms = 0;
    }
    s->pending = action;
    if (++s->sequence == 0) ++s->sequence;
    return s->sequence;
}

aurora_privacy_result_t aurora_privacy_finish(aurora_privacy_session_t *s, uint64_t ticket,
                                              int reply, int64_t now_ms) {
    aurora_privacy_result_t r = {false, false, false, false, AURORA_PRIVACY_UNCONFIRMED};
    const int action = s->pending;
    if (!ticket || s->sequence != ticket || action == AURORA_PRIVACY_INVALID) return r;
    r.accepted = true;
    s->pending = AURORA_PRIVACY_INVALID;
    if (action == AURORA_PRIVACY_READ_IMAGE || action == AURORA_PRIVACY_WRITE_IMAGE) {
        const bool valid = action == AURORA_PRIVACY_READ_IMAGE ? reply == AURORA_PRIVACY_IMAGE_READY :
            (reply == AURORA_PRIVACY_SAVED || reply == AURORA_PRIVACY_SAVED_LIVE);
        r.receipt = valid || reply == AURORA_PRIVACY_IMAGE_UNSUPPORTED || reply == AURORA_PRIVACY_UNCONFIRMED
            ? reply : AURORA_PRIVACY_IMAGE_FAILED;
        return r;
    }
    const bool reopening = action == AURORA_PRIVACY_ON && s->mode == AURORA_PRIVACY_DISPLAY_OFF;
    const bool unsupported = reply == AURORA_PRIVACY_UNSUPPORTED;
    const bool missing = unsupported && action == AURORA_PRIVACY_STATUS;
    const bool confirmed = aurora_privacy_confirmed(reply);
    s->mode = confirmed || reply == AURORA_PRIVACY_UNAVAILABLE ? reply :
        missing && s->missing_status ? AURORA_PRIVACY_UNSUPPORTED : AURORA_PRIVACY_INVALID;
    s->missing_status = missing;
    if (confirmed || s->mode == AURORA_PRIVACY_UNSUPPORTED) s->attempts = 0;
    if (reopening && !unsupported && !confirmed) s->restore_until_ms = now_ms + 22000;
    if (s->restore_until_ms && (confirmed || unsupported || now_ms >= s->restore_until_ms)) {
        r.restore_finished = true;
        s->restore_until_ms = 0;
    }
    r.applied = confirmed && (action == reply || (r.restore_finished && reply == AURORA_PRIVACY_ON));
    r.mismatch = !s->restore_until_ms && ((action != AURORA_PRIVACY_STATUS && action != reply) ||
        (r.restore_finished && reply != AURORA_PRIVACY_ON));
    return r;
}

int aurora_privacy_next_read(aurora_privacy_session_t *s, int64_t now_ms) {
    if (s->pending != AURORA_PRIVACY_INVALID || aurora_privacy_confirmed(s->mode) ||
        s->mode == AURORA_PRIVACY_UNSUPPORTED) return 0;
    if (s->restore_until_ms > now_ms) return 750;
    const int delay = aurora_retry_delay_ms(s->attempts, true);
    if (delay) ++s->attempts;
    return delay;
}

bool aurora_safety_parse(const char *line, size_t length, aurora_safety_state_t *state) {
    if (!line || !state) return false;
    const bool starting = length == 20 && !memcmp(line, "starting ", 9);
    if (!starting && (length != 14 || memcmp(line, "ok ", 3))) return false;
    const char *fields = line + (starting ? 9 : 3);
    for (int i = 0; i < 11; ++i) {
        if ((i & 1) ? fields[i] != ' ' : (fields[i] != '0' && fields[i] != '1')) return false;
    }
    state->muted = fields[0] == '1';
    state->restore_audio = fields[2] == '1';
    state->lock_on_end = fields[4] == '1';
    state->mute_available = fields[6] == '1';
    state->keep_muted_available = fields[8] == '1';
    state->lock_available = fields[10] == '1';
    state->starting = starting;
    return true;
}

int aurora_gain_parse(const char *line, size_t length) {
    if (!line || length < 6 || length > 8 || memcmp(line, "gain ", 5)) return -1;
    if (length > 6 && line[5] == '0') return -1;
    int n = 0;
    for (size_t i = 5; i < length; ++i) {
        if (line[i] < '0' || line[i] > '9') return -1;
        n = n * 10 + (line[i] - '0');
    }
    return n <= 100 ? n : -1;
}


static bool safety_valid(int option, int value) {
    return option >= AURORA_SAFETY_LOCK && option <= AURORA_SAFETY_GAIN &&
           value >= 0 && value <= (option == AURORA_SAFETY_GAIN ? 100 : 1);
}

const char *aurora_safety_action(int option, int target, char buffer[16]) {
    if (!safety_valid(option, target)) return NULL;
    if (option == AURORA_SAFETY_GAIN) {
        if (!buffer) return NULL;
        snprintf(buffer, 16, "gain-%d", target);
        return buffer;
    }
    return target ? aurora_safety_switches[option].enable : aurora_safety_switches[option].disable;
}

aurora_safety_view_t aurora_safety_view(const aurora_safety_state_t *s, int gain,
                                        int option, int target, bool blocked) {
    aurora_safety_view_t v = {-1, false, safety_valid(option, target), false};
    if (option == AURORA_SAFETY_GAIN && safety_valid(option, gain)) {
        v.value = gain;
        v.available = true;
    } else if (s && !s->starting) {
        switch (option) {
        case AURORA_SAFETY_LOCK: v.value = s->lock_on_end; v.available = s->lock_available; break;
        case AURORA_SAFETY_MUTE: v.value = s->muted; v.available = s->mute_available; break;
        case AURORA_SAFETY_RESTORE: v.value = s->restore_audio; v.available = s->keep_muted_available; break;
        }
    }
    v.available = v.available && !blocked;
    v.change = v.available && v.valid && v.value != target;
    return v;
}

int aurora_safety_pending(const aurora_safety_state_t *state, int option, int target,
                          unsigned attempts, bool expired, bool refused) {
    const aurora_safety_view_t v = aurora_safety_view(state, -1, option, target, false);
    if (option == AURORA_SAFETY_GAIN || !v.valid) return AURORA_SAFE_DROP;
    if (v.value == target) return AURORA_SAFE_APPLIED;
    if (expired || refused) return AURORA_SAFE_DROP;
    if (v.value < 0) return AURORA_SAFE_WAIT;
    return v.change && attempts < 3 ? AURORA_SAFE_SEND : AURORA_SAFE_DROP;
}

int aurora_safety_response(const char *body, size_t length, aurora_safety_state_t *state, int *gain) {
    if (!body || !state || !gain) return AURORA_SAFE_INVALID;
    if (length == 7 && !memcmp(body, "pending", 7)) return AURORA_SAFE_PENDING;
    if (length == 11 && !memcmp(body, "unavailable", 11)) return AURORA_SAFE_UNAVAILABLE;
    if (length == 11 && !memcmp(body, "unsupported", 11)) return AURORA_SAFE_UNSUPPORTED;
    if (length == 8 && !memcmp(body, "rejected", 8)) return AURORA_SAFE_REJECTED;
    if (length == 6 && !memcmp(body, "failed", 6)) return AURORA_SAFE_FAILED;
    *gain = aurora_gain_parse(body, length);
    if (*gain >= 0) return AURORA_SAFE_GAIN;
    if (!aurora_safety_parse(body, length, state)) return AURORA_SAFE_INVALID;
    return state->starting ? AURORA_SAFE_STARTING : AURORA_SAFE_OK;
}

aurora_safety_decision_t aurora_safety_decide(aurora_safety_step_t x,
                                              const aurora_safety_state_t *state, int gain) {
    aurora_safety_decision_t d = {0};
    const bool volume = x.option == AURORA_SAFETY_GAIN;
    const bool writing = x.phase == AURORA_SAFE_WRITE;
    const bool mutation = x.phase != AURORA_SAFE_READ;
    const bool unsupported = x.reply == AURORA_SAFE_UNSUPPORTED;
    const aurora_safety_view_t v = aurora_safety_view(state, gain, x.option, x.target, false);
    d.confirmed = volume ? (x.reply == AURORA_SAFE_GAIN && v.value >= 0)
                         : (x.reply == AURORA_SAFE_OK && state && !state->starting);
    d.matched = mutation && d.confirmed && v.valid && v.value == x.target;
    d.refused = unsupported || x.reply == AURORA_SAFE_REJECTED;
    d.previous_unsupported = !writing && unsupported;
    d.unsupported = d.previous_unsupported && x.previous_unsupported;
    d.missing = x.missing;
    bool retry = false, bounded = false;
    switch (x.policy) {
    case AURORA_SAFE_DESKTOP:
        // Typed worker failures may also carry a fresh switch snapshot.
        if (!volume && state && !state->starting) d.confirmed = true;
        // A conflicting gain echo is ambiguous. Verify before draining the slider queue.
        d.verify_now = volume && writing && !d.matched;
        if (d.verify_now) d.confirmed = false;
        d.refresh = !d.confirmed && !d.unsupported && !d.verify_now;
        retry = d.refresh;
        break;
    case AURORA_SAFE_ANDROID:
        d.matched = d.matched && v.available;
        d.unsupported = d.refused;
        bounded = mutation;
        retry = !d.confirmed && !d.refused && (!mutation || x.reply != AURORA_SAFE_FAILED);
        break;
    case AURORA_SAFE_IOS:
        // A later read can restore the UI after explicit failure, but cannot commit that write.
        if (x.phase == AURORA_SAFE_VERIFY && x.original != AURORA_SAFE_PENDING &&
            x.original != AURORA_SAFE_MISSING && x.original != AURORA_SAFE_OK &&
            x.original != AURORA_SAFE_GAIN) d.matched = false;
        bounded = mutation;
        if (writing) retry = !d.confirmed;
        else if (x.reply == AURORA_SAFE_MISSING) {
            if (d.missing < 5) ++d.missing;
            retry = d.missing < 5;
        }
        else retry = x.reply == AURORA_SAFE_PENDING || x.reply == AURORA_SAFE_STARTING ||
                     x.reply == AURORA_SAFE_UNAVAILABLE || (unsupported && !d.unsupported);
        break;
    }
    if (retry) d.delay_ms = aurora_retry_delay_ms(x.attempt, bounded);
    d.exhausted = retry && bounded && !d.delay_ms;
    if (x.policy == AURORA_SAFE_ANDROID)
        d.refresh = mutation && !d.confirmed && !d.refused && !d.delay_ms;
    return d;
}

static bool version_space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool aurora_version_parse(const char *text, size_t length, bool release_tag, int32_t out[4]) {
    if (!text || !length || !out) return false;
    size_t i = release_tag && (text[0] == 'v' || text[0] == 'V') ? 1 : 0;
    int32_t parts[4] = {0};
    for (int part = 0; part < 4; ++part) {
        while (i < length && version_space(text[i])) ++i;
        const bool negative = i < length && text[i] == '-';
        if (negative || (i < length && text[i] == '+')) ++i;
        const size_t start = i;
        int32_t value = 0;
        while (i < length && text[i] >= '0' && text[i] <= '9') {
            const int digit = text[i++] - '0';
            if (value > (INT32_MAX - digit) / 10) return false;
            value = value * 10 + digit;
        }
        if (i == start || (negative && value != 0)) return false;
        parts[part] = value;
        while (i < length && version_space(text[i])) ++i;
        // System.Version permits trailing NULs per component.
        while (i < length && text[i] == '\0') ++i;
        if (i == length) {
            if (part == 0) return false;
            memcpy(out, parts, sizeof(parts));
            return true;
        }
        if (text[i++] != '.') return false;
    }
    return false;
}

int aurora_version_compare(const int32_t lhs[4], const int32_t rhs[4]) {
    for (int i = 0; i < 4; ++i) {
        if (lhs[i] != rhs[i]) return lhs[i] > rhs[i] ? 1 : -1;
    }
    return 0;
}

// Unicode White_Space at the edges of a decoded UTF-8 tag. Leave the
// component grammar (including internal ASCII whitespace) to version_parse.
static size_t tag_space(const unsigned char *s, size_t n) {
    if (version_space((char)s[0])) return 1;
    if (n >= 2 && s[0] == 0xc2 && (s[1] == 0x85 || s[1] == 0xa0)) return 2;
    if (n < 3) return 0;
    if ((s[0] == 0xe1 && s[1] == 0x9a && s[2] == 0x80) ||
        (s[0] == 0xe3 && s[1] == 0x80 && s[2] == 0x80) ||
        (s[0] == 0xe2 && s[1] == 0x81 && s[2] == 0x9f) ||
        (s[0] == 0xe2 && s[1] == 0x80 && ((s[2] >= 0x80 && s[2] <= 0x8a) ||
          s[2] == 0xa8 || s[2] == 0xa9 || s[2] == 0xaf))) return 3;
    return 0;
}

int aurora_update_release(const int32_t current[4], int draft, int prerelease,
                          const char *tag, size_t length, int32_t latest[4]) {
    if (draft != 0 || prerelease != 0 || !tag) return AURORA_UPDATE_NO_STABLE;
    size_t start = 0, end = 0;
    for (size_t i = 0; i < length;) {
        size_t space = tag_space((const unsigned char *)tag + i, length - i);
        if (space) i += space;
        else {
            if (!end) start = i;
            end = ++i;
        }
    }
    int32_t parsed[4];
    if (!current || !latest || !aurora_version_parse(tag + start, end - start, true, parsed))
        return AURORA_UPDATE_INVALID_TAG;
    int order = aurora_version_compare(parsed, current);
    memcpy(latest, parsed, sizeof(parsed));
    return order > 0 ? AURORA_UPDATE_AVAILABLE :
           order < 0 ? AURORA_UPDATE_AHEAD : AURORA_UPDATE_CURRENT;
}

int aurora_retry_delay_ms(int attempt, bool bounded) {
    if (attempt < 0 || (bounded && attempt >= 4)) return 0;
    return attempt >= 4 ? 4000 : 350 << attempt;
}

int aurora_bitrate_step(int32_t requested) {
    if (requested < AURORA_BITRATE_MIN_KBPS) return AURORA_BITRATE_MIN_KBPS;
    if (requested > AURORA_BITRATE_MAX_KBPS) return AURORA_BITRATE_MAX_KBPS;
    return ((requested + 250) / 500) * 500;
}

int aurora_rate_preview(int saved, int pending, int requested) {
    const int next = aurora_bitrate_step(requested);
    return next == (pending > 0 ? pending : saved) ? 0 : next;
}

int aurora_rate_finish(int pending, int requested, int confirmed) {
    if (pending <= 0 || pending != requested) return AURORA_RATE_SUPERSEDED;
    return confirmed >= AURORA_BITRATE_MIN_KBPS && confirmed <= requested ? confirmed : 0;
}

int aurora_bitrate_observed(uint32_t previous, int32_t target, uint32_t observed, int32_t actual) {
    if (previous == UINT32_MAX) return 0;
    if (observed == previous) return -1;
    return observed == previous + 1 && target == actual ? 1 : 0;
}

static int rate_retry(aurora_rate_flow_t *flow) {
    const int delay = aurora_retry_delay_ms(flow->retries, true);
    if (delay) ++flow->retries;
    return delay;
}

aurora_rate_step_t aurora_rate_advance(aurora_rate_flow_t *flow, aurora_rate_reply_t r) {
    aurora_rate_step_t step = {0};
    const bool writing = r.target > 0;
    const bool current = r.actual > 0 && (!r.had_rate ||
        (r.same_session && r.revision >= r.previous_revision));
    const bool reading = r.status == AURORA_BITRATE_OK_STATUS;
    const int observed = writing && current && r.had_rate
        ? aurora_bitrate_observed(r.previous_revision, r.target, r.revision, r.actual) : 0;
    step.applied = observed > 0 && (reading || r.status == AURORA_BITRATE_OK_APPLIED);
    if (writing && !step.applied && (r.status == AURORA_BITRATE_PENDING ||
        r.status == AURORA_BITRATE_BUSY || r.status == AURORA_BITRATE_UNAVAILABLE ||
        (reading && observed < 0))) {
        step.poll_ms = rate_retry(flow);
        if (step.poll_ms) return step;
    }

    step.accept = current && (!writing || step.applied);
    if (step.accept && (!flow->ceiling_kbps || (step.applied && !r.automatic)))
        flow->ceiling_kbps = r.actual;
    const bool missing = !writing && r.status == AURORA_BITRATE_UNSUPPORTED;
    step.clear = missing && flow->missing_once;
    flow->missing_once = missing;
    const bool rejected = writing && (r.status == AURORA_BITRATE_EXPIRED ||
        r.status == AURORA_BITRATE_REJECTED || r.status == AURORA_BITRATE_FAILED);
    flow->reported = current || step.clear || (rejected && flow->reported);
    if (flow->reported) flow->retries = 0;
    step.refresh = writing && !step.applied && !rejected;
    if (step.refresh && r.automatic) flow->reported = false;
    if (!writing && !flow->reported) step.poll_ms = rate_retry(flow);
    return step;
}

int aurora_bitrate_reconcile(const char *status, size_t status_size, int32_t target,
                             const char *reply, size_t reply_size, int attempt) {
    aurora_bitrate_confirmation_t before, after;
    if (attempt < 0 || attempt > 4 ||
        aurora_wire_bitrate_reply(false, NULL, 0, 0, status, status_size, &before) != AURORA_BITRATE_OK_STATUS ||
        before.revision == UINT32_MAX) return 0;
    const int wanted = aurora_bitrate_target(target, before.maximum_kbps);
    if (wanted <= 0) return 0;
    aurora_rate_flow_t flow = {.retries=attempt};
    aurora_rate_reply_t update = {.status=AURORA_BITRATE_UNAVAILABLE, .target=wanted,
                                  .previous_revision=before.revision, .had_rate=true};
    if (reply) {
        update.status = aurora_wire_bitrate_reply(attempt == 0, before.session, wanted, before.revision,
                                                 reply, reply_size, &after);
        if (update.status == AURORA_BITRATE_OK_APPLIED || update.status == AURORA_BITRATE_OK_STATUS) {
            update.same_session = !strcmp(after.session, before.session);
            update.revision = after.revision;
            update.actual = after.requested_kbps;
        }
    }
    const aurora_rate_step_t step = aurora_rate_advance(&flow, update);
    return step.applied ? wanted : -step.poll_ms;
}

// Companion service capability declaration and JSON-RPC responses.
int aurora_agent_lock_state(bool known, bool locked) {
    return !known ? AURORA_LOCK_UNKNOWN : locked ? AURORA_LOCK_LOCKED : AURORA_LOCK_OPEN;
}

aurora_agent_capabilities_t aurora_agent_capabilities(const char *protocol, size_t length) {
    aurora_agent_capabilities_t caps = {0};
    caps.verified = session_token_equals(protocol, length, AURORA_AGENT_PROTOCOL);
    return caps;
}

void aurora_agent_feature(aurora_agent_capabilities_t *caps, const char *name, size_t length) {
    if (!caps || !caps->verified) return;
    if (session_token_equals(name, length, AURORA_AGENT_CLIPBOARD)) caps->clipboard = true;
    else if (session_token_equals(name, length, AURORA_AGENT_FILES)) caps->files = true;
    else if (session_token_equals(name, length, AURORA_AGENT_POWER)) caps->power = true;
    else if (session_token_equals(name, length, AURORA_AGENT_LOCK_STATE)) caps->lock_state = true;
    else if (session_token_equals(name, length, AURORA_AGENT_TERMINAL)) caps->terminal = true;
}

int aurora_agent_response(const char *version, size_t length, bool id_matches,
                          bool has_result, bool result_object, bool has_error, bool error_object) {
    if (!id_matches || !session_token_equals(version, length, AURORA_AGENT_JSONRPC)) return AURORA_RPC_INVALID;
    if (has_result && result_object && !has_error) return AURORA_RPC_RESULT;
    if (has_error && error_object && !has_result) return AURORA_RPC_ERROR;
    return AURORA_RPC_INVALID;
}
