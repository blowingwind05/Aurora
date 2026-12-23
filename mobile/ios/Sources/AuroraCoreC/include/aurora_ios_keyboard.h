// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One state per connected playback. Only successful enqueues establish ownership.
typedef struct {
    uint8_t sticky, pressed, releasing, fingers;
    bool pending, active;
    uint8_t keys[256];
} aurora_ios_keys_t;

enum {
    AIK_TAP, AIK_TOGGLE, AIK_CLOSE, AIK_DRAIN, AIK_DOWN, AIK_UP, AIK_BLUR,
    AIK_TOUCH_DOWN, AIK_TOUCH_UP, AIK_PRESS_MOD, AIK_RELEASE_MOD, AIK_CHORD
};
enum {
    AIK_VALIDATE, AIK_MOD_DOWN, AIK_KEY_DOWN, AIK_KEY_UP, AIK_MOD_UP
};
typedef struct { int stage, error; } aurora_ios_key_result_t;
typedef int (*aurora_ios_enqueue_t)(int16_t key, bool down, uint8_t modifiers, bool raw);

// USB HID keyboard usage to VK. Zero leaves the press with UIKit.
int aurora_ios_desktop_vk(int usage, int mods);

aurora_ios_key_result_t aurora_ios_chord(aurora_ios_keys_t *state, const uint8_t *keys, int count,
                                         int mods, aurora_ios_enqueue_t enqueue);

aurora_ios_key_result_t aurora_ios_keyboard(aurora_ios_keys_t *state, int operation,
                                            int vk, int mods, aurora_ios_enqueue_t enqueue);
#ifdef __cplusplus
}
#endif
