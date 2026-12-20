// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_unlock.h"
#include <algorithm>
#include <climits>
#include <cstdint>

bool aurora_unlock_valid_secret(const char *utf8, size_t bytes)
{
    if (!utf8 || !bytes || bytes > AU_MAX_SECRET_BYTES) return false;
    const auto *data = reinterpret_cast<const unsigned char *>(utf8);
    for (size_t i = 0; i < bytes;) {
        uint32_t cp = data[i++];
        size_t continuation = 0;
        uint32_t minimum = 0;
        if (cp >= 0xC2 && cp <= 0xDF) {
            cp &= 0x1F;
            continuation = 1;
            minimum = 0x80;
        } else if (cp >= 0xE0 && cp <= 0xEF) {
            cp &= 0x0F;
            continuation = 2;
            minimum = 0x800;
        } else if (cp >= 0xF0 && cp <= 0xF4) {
            cp &= 0x07;
            continuation = 3;
            minimum = 0x10000;
        } else if (cp >= 0x80) {
            return false;
        }
        if (continuation > bytes - i) return false;
        for (size_t j = 0; j < continuation; ++j) {
            const auto next = data[i++];
            if ((next & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (next & 0x3F);
        }
        if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) ||
            cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0x2028 || cp == 0x2029)
            return false;
    }
    return true;
}

namespace {
enum class Stage { Idle, Checking, Waking, FocusWaiting, Focusing, Waiting, Verifying, Done };
enum class Delivery { None, Pending, Delivered, Rejected };

aurora_unlock_result_t result(aurora_unlock_action_t action = AU_ACT_NONE, int delay = 0, int deadline = 0)
{
    return {action, AU_MODE_GENERIC, AU_STATUS_NONE, delay, deadline, false};
}

int deadline(int delay, int count)
{
    return static_cast<int>(std::min<int64_t>(INT_MAX, int64_t(delay) * count + AU_WAKE_TIMEOUT_MS));
}
}

struct aurora_unlock {
    aurora_unlock_config_t config;
    Stage stage = Stage::Idle;
    Delivery delivery = Delivery::None;
    int verification_reads = 0;
    int focus_polls = 0;

    void reset()
    {
        stage = Stage::Idle;
        delivery = Delivery::None;
        verification_reads = 0;
        focus_polls = 0;
    }

    aurora_unlock_result_t finish(aurora_unlock_status_t status = AU_STATUS_NONE)
    {
        stage = Stage::Done;
        return {AU_ACT_NONE, AU_MODE_GENERIC, status, 0, 0, true};
    }

    aurora_unlock_result_t wait_focus()
    {
        stage = Stage::FocusWaiting;
        return result(AU_ACT_WAIT_TIMER, config.focus_poll_ms);
    }

    aurora_unlock_result_t wait_verify()
    {
        stage = Stage::Waiting;
        return result(AU_ACT_WAIT_TIMER, config.verify_delay_ms);
    }

    aurora_unlock_result_t wake()
    {
        stage = Stage::Waking;
        return result(AU_ACT_SEND_WAKE, 0, AU_WAKE_TIMEOUT_MS);
    }

    aurora_unlock_result_t secret(aurora_unlock_mode_t mode)
    {
        stage = Stage::Waiting;
        delivery = Delivery::Pending;
        return {AU_ACT_SEND_SECRET, mode, AU_STATUS_NONE, 0, 0, false};
    }

    aurora_unlock_result_t lock_reply(aurora_unlock_sample_t sample)
    {
        if (stage == Stage::Verifying) {
            if ((sample.locked || !sample.supported || sample.query_failed) && verification_reads < 3)
                return wait_verify();
            if (sample.query_failed || !sample.supported) return finish(AU_STATUS_UNSUPPORTED);
            return finish(sample.locked ? AU_STATUS_FAILED : AU_STATUS_UNLOCKED);
        }
        if (stage != Stage::Checking && stage != Stage::Focusing) return result();

        const bool checking = stage == Stage::Checking;
        const bool more_focus_polls = focus_polls < config.max_focus_polls;
        if (checking) {
            if (sample.query_failed && verification_reads < 2) {
                ++verification_reads;
                return result(AU_ACT_WAIT_TIMER, config.verify_delay_ms);
            }
            verification_reads = 0;
        }
        // WTS confirms the session is locked on the Default desktop. Wait for
        // Winlogon and its focused password field before submitting a secret.
        if (!sample.query_failed && !sample.supported && sample.session_state_known && sample.locked) {
            if (checking) return wake();
            return more_focus_polls ? wait_focus() : finish(AU_STATUS_NO_FOCUS);
        }
        if (sample.query_failed || !sample.supported) {
            if (!checking && more_focus_polls) return wait_focus();
            return finish(AU_STATUS_UNSUPPORTED);
        }
        if (!sample.locked) return finish(checking ? AU_STATUS_NONE : AU_STATUS_UNLOCKED);
        // Legacy hosts may lack a focus probe at the initial check. Once a
        // wake is needed, require positive password focus before submission.
        if (checking && !sample.focus_supported)
            return secret(config.remote_is_windows ? AU_MODE_WINDOWS_FALLBACK : AU_MODE_GENERIC);
        if (sample.focus_supported && sample.password_focused) return secret(AU_MODE_DIRECT);
        if (checking) return wake();
        return more_focus_polls ? wait_focus() : finish(AU_STATUS_NO_FOCUS);
    }
};

aurora_unlock_t *aurora_unlock_create(aurora_unlock_config_t config)
{
    config.verify_delay_ms = std::max(0, config.verify_delay_ms);
    config.focus_poll_ms = std::max(0, config.focus_poll_ms);
    config.max_focus_polls = std::clamp(config.max_focus_polls, 1, int(AU_MAX_FOCUS_POLLS_CAP));
    return new aurora_unlock{config};
}

void aurora_unlock_destroy(aurora_unlock_t *state) { delete state; }

void aurora_unlock_set_remote_windows(aurora_unlock_t *state, bool remote_is_windows)
{
    state->config.remote_is_windows = remote_is_windows;
}

bool aurora_unlock_is_idle(const aurora_unlock_t *state) { return state->stage == Stage::Idle; }

bool aurora_unlock_is_busy(const aurora_unlock_t *state)
{
    return state->stage != Stage::Idle && state->stage != Stage::Done;
}

aurora_unlock_result_t aurora_unlock_step(aurora_unlock_t *state, aurora_unlock_event_t event,
                                          aurora_unlock_sample_t sample)
{
    auto &s = *state;
    switch (event) {
    case AU_EVT_RESET:
        s.reset();
        break;
    case AU_EVT_START_AUTO:
    case AU_EVT_START_MANUAL:
        if (s.stage == Stage::Idle || (event == AU_EVT_START_MANUAL && s.stage == Stage::Done)) {
            s.reset();
            s.stage = Stage::Checking;
            return result(AU_ACT_QUERY_LOCK);
        }
        break;
    case AU_EVT_PLAYBACK_LOST:
        if (s.stage == Stage::Checking) s.reset();
        else if (s.stage == Stage::Waking || s.stage == Stage::FocusWaiting || s.stage == Stage::Focusing)
            return s.finish();
        break;
    case AU_EVT_DISABLED:
        if (aurora_unlock_is_busy(state)) return s.finish();
        break;
    case AU_EVT_LOCK_REPLY:
        return s.lock_reply(sample);
    case AU_EVT_WAKE_SENT:
        if (s.stage == Stage::Waking && !sample.delivered) return s.finish(AU_STATUS_REJECTED);
        break;
    case AU_EVT_WAKE_ACK:
        if (s.stage == Stage::Waking) {
            if (!sample.delivered) return s.finish(AU_STATUS_REJECTED);
            auto next = s.wait_focus();
            next.deadline_ms = deadline(s.config.focus_poll_ms, s.config.max_focus_polls);
            return next;
        }
        break;
    case AU_EVT_SECRET_SENT:
        if (s.stage == Stage::Waiting) {
            if (!sample.delivered) {
                s.delivery = Delivery::None;
                return s.finish(AU_STATUS_FAILED);
            }
            auto next = s.wait_verify();
            next.deadline_ms = deadline(s.config.verify_delay_ms, 3);
            return next;
        }
        break;
    case AU_EVT_INPUT_ACK:
        if (s.delivery == Delivery::Pending) {
            s.delivery = sample.delivered ? Delivery::Delivered : Delivery::Rejected;
            if (!sample.delivered && aurora_unlock_is_busy(state)) return s.finish(AU_STATUS_REJECTED);
        }
        break;
    case AU_EVT_TIMER:
        if (s.stage == Stage::Waking) return s.finish(AU_STATUS_FAILED);
        if (sample.query_failed) {
            if (s.stage == Stage::FocusWaiting || s.stage == Stage::Focusing ||
                s.stage == Stage::Waiting || s.stage == Stage::Verifying)
                return s.finish(AU_STATUS_UNSUPPORTED);
            break;
        }
        if (s.stage == Stage::Checking) return result(AU_ACT_QUERY_LOCK);
        if (s.stage == Stage::FocusWaiting) {
            ++s.focus_polls;
            s.stage = Stage::Focusing;
            return result(AU_ACT_QUERY_LOCK);
        }
        if (s.stage == Stage::Waiting) {
            ++s.verification_reads;
            s.stage = Stage::Verifying;
            return result(AU_ACT_QUERY_LOCK);
        }
        break;
    }
    return result();
}
