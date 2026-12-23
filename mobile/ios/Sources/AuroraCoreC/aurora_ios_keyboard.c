// SPDX-License-Identifier: GPL-3.0-only
#include "include/aurora_ios_keyboard.h"

// Moonlight modifier bits, with left-side VKs as used by the desktop player.
static const struct { uint8_t bit, vk; } modifiers[] = {
    {2, 0xA2}, {4, 0xA4}, {1, 0xA0}, {8, 0x5B}
};
enum { count = sizeof(modifiers) / sizeof(modifiers[0]) };

static bool emit(aurora_ios_enqueue_t send, int vk, bool down, uint8_t mask,
                 int stage, aurora_ios_key_result_t *result) {
    const int rc = send((int16_t)(0x8000u | (unsigned)vk), down, mask, false);
    if (rc && !result->error) *result = (aurora_ios_key_result_t){stage, rc};
    return rc == 0;
}

int aurora_ios_desktop_vk(int usage, int mods) {
    // Never override app switching, Spotlight, Home, screenshots, the Dock
    // or keyboard/input-source navigation. Unmapped/system keys pass through.
    if (mods & ~15) return 0;
    if ((mods & 8) && (usage == 43 || usage == 44 || usage == 11 || usage == 20 ||
        usage == 16 || usage == 53 || usage == 55 || ((usage == 7 || usage == 41) && (mods & 4)) ||
        ((mods & 1) && usage >= 32 && usage <= 34))) return 0;
    if ((mods & 2) && usage == 44) return 0;
    if (usage >= 4 && usage <= 29) return 0x41 + usage - 4;
    if (usage >= 30 && usage <= 39) return 0x30 + (usage - 29) % 10;
    if (usage >= 58 && usage <= 69) return 0x70 + usage - 58;
    static const uint8_t map[] = {
        [40]=13, [41]=27, [42]=8, [43]=9, [44]=32, [45]=0xbd, [46]=0xbb,
        [47]=0xdb, [48]=0xdd, [49]=0xdc, [51]=0xba, [52]=0xde, [53]=0xc0,
        [54]=0xbc, [55]=0xbe, [56]=0xbf, [73]=45, [74]=36, [75]=33,
        [76]=46, [77]=35, [78]=34, [79]=39, [80]=37, [81]=40, [82]=38,
        [84]=111, [85]=106, [86]=109, [87]=107, [88]=13, [98]=96, [99]=110
    };
    if (usage >= 89 && usage <= 97) return 97 + usage - 89;
    return usage > 0 && (unsigned)usage < sizeof(map) ? map[usage] : 0;
}

enum { held = 16, release = 32, touch = 64 };

static bool ordinary(int vk) {
    return vk >= 1 && vk <= 255 && !(vk >= 0x10 && vk <= 0x12) &&
           !(vk >= 0xA0 && vk <= 0xA5) && vk != 0x5B && vk != 0x5C;
}

// Release only keys we successfully queued. Physical chords and sticky keys
// can borrow the same modifier; neither releases the other's ownership.
static void drain(aurora_ios_keys_t *s, aurora_ios_enqueue_t send, aurora_ios_key_result_t *result) {
    uint8_t keep = (s->sticky & ~s->releasing) | s->fingers;
    s->pending = false;
    s->active = s->fingers != 0;
    for (int k = 1; k < 256; ++k) {
        if (s->keys[k] == release) {
            if (emit(send, k, false, s->pressed, AIK_KEY_UP, result)) s->keys[k] = 0;
            else s->pending = true;
        } else if (s->keys[k] & held) {
            keep |= s->keys[k] & 15;
            s->active = true;
        }
    }
    for (int i = count - 1; i >= 0; --i) {
        const uint8_t bit = modifiers[i].bit;
        if ((s->pressed & bit) && !(keep & bit)) {
            if (!emit(send, modifiers[i].vk, false, s->pressed & ~bit, AIK_MOD_UP, result)) {
                s->pending = true;
                continue;
            }
            s->pressed &= ~bit;
        }
        if (s->releasing & bit) {
            s->sticky &= ~bit;
            s->releasing &= ~bit;
        }
    }
}

aurora_ios_key_result_t aurora_ios_keyboard(aurora_ios_keys_t *s, int operation,
                                            int vk, int mods, aurora_ios_enqueue_t send) {
    const aurora_ios_key_result_t invalid = {AIK_VALIDATE, -1};
    if (!s || !send || (mods & ~15)) return invalid;
    aurora_ios_key_result_t result = {0};
    if (operation == AIK_CLOSE || operation == AIK_BLUR) {
        s->releasing |= s->sticky;
        s->fingers = 0;
        for (int k = 1; k < 256; ++k)
            if (s->keys[k] && (operation == AIK_BLUR || (s->keys[k] & touch))) s->keys[k] = release;
    }
    if ((operation == AIK_UP || operation == AIK_TOUCH_UP) && ordinary(vk) && (s->keys[vk] & held) &&
        ((operation == AIK_TOUCH_UP) == !!(s->keys[vk] & touch))) s->keys[vk] = release;
    if (operation == AIK_RELEASE_MOD) s->fingers &= ~mods;
    const bool retrying = operation == AIK_TOGGLE && (mods & s->releasing);
    drain(s, send, &result);
    if (result.error || retrying || operation == AIK_CLOSE || operation == AIK_BLUR ||
        operation == AIK_DRAIN || operation == AIK_UP || operation == AIK_TOUCH_UP ||
        operation == AIK_RELEASE_MOD) return result;
    if (operation == AIK_PRESS_MOD) {
        for (int i = 0; i < count; ++i) {
            if (modifiers[i].bit != mods) continue;
            if ((s->pressed & mods) || emit(send, modifiers[i].vk, true, s->pressed | mods, AIK_MOD_DOWN, &result)) {
                s->pressed |= mods;
                s->fingers |= mods;
                s->active = true;
            }
            return result;
        }
        return invalid;
    }
    if (operation == AIK_TOGGLE) {
        for (int i = 0; i < count; ++i) {
            if (mods != modifiers[i].bit) continue;
            if (s->sticky & mods) {
                s->releasing |= mods;
                drain(s, send, &result);
            } else if ((s->pressed & mods) ||
                       emit(send, modifiers[i].vk, true, s->pressed | mods, AIK_MOD_DOWN, &result)) {
                s->pressed |= mods;
                s->sticky |= mods;
            }
            return result;
        }
        return invalid;
    }
    if ((operation != AIK_TAP && operation != AIK_DOWN && operation != AIK_TOUCH_DOWN) || !ordinary(vk) ||
        (vk == 0x2E && ((mods | s->pressed) & 6) == 6)) return invalid;
    if (s->keys[vk]) return result;
    for (int i = 0; i < count; ++i) {
        const uint8_t bit = modifiers[i].bit;
        if (!(mods & bit) || (s->pressed & bit)) continue;
        if (!emit(send, modifiers[i].vk, true, s->pressed | bit, AIK_MOD_DOWN, &result)) break;
        s->pressed |= bit;
    }
    if (!result.error && emit(send, vk, true, s->pressed, AIK_KEY_DOWN, &result))
        s->keys[vk] = operation == AIK_TAP ? release : (held | mods | (operation == AIK_TOUCH_DOWN ? touch : 0));
    drain(s, send, &result);
    return result;
}

// One connection lock covers this entire chord. Validate every key before
// sending, then release only successfully queued downs in reverse order.
aurora_ios_key_result_t aurora_ios_chord(aurora_ios_keys_t *s, const uint8_t *keys, int n,
                                         int mods, aurora_ios_enqueue_t send) {
    const aurora_ios_key_result_t invalid = {AIK_VALIDATE, -1};
    if (!s || !send || n < 0 || n > 255 || (n && !keys) || (!n && !mods) ||
        (mods & ~15) || s->pending || s->active || s->pressed) return invalid;
    bool seen[256] = {false};
    for (int i = 0; i < n; ++i) {
        const int key = keys[i];
        if (!ordinary(key) || seen[key] || (key == 46 && (mods & 6) == 6)) return invalid;
        seen[key] = true;
    }
    aurora_ios_key_result_t result = {0};
    for (int i = 0; i < count; ++i) {
        const int bit = modifiers[i].bit;
        if (!(mods & bit)) continue;
        if (!emit(send, modifiers[i].vk, true, s->pressed | bit, AIK_MOD_DOWN, &result)) break;
        s->pressed |= bit;
    }
    int down = 0;
    while (!result.error && down < n && emit(send, keys[down], true, s->pressed, AIK_KEY_DOWN, &result))
        ++down;
    bool retry = false;
    while (down) {
        const int key = keys[--down];
        if (!emit(send, key, false, s->pressed, AIK_KEY_UP, &result)) {
            s->keys[key] = release;
            retry = true;
        }
    }
    // Failed ups are retried by the existing drain path, never the chord.
    if (retry) s->pending = true;
    else drain(s, send, &result);
    return result;
}
