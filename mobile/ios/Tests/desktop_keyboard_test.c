// SPDX-License-Identifier: GPL-3.0-only
// Host-side test of the same queue state machine compiled by AuroraCoreC.
#include "../Sources/AuroraCoreC/include/aurora_ios_keyboard.h"
#include <assert.h>
#include <stdio.h>

static aurora_ios_keys_t state;
static int events[128], masks[128], n, fail_at;
static int enqueue(int16_t vk, bool down, uint8_t mask, bool raw) {
    assert(!raw && ((uint16_t)vk & 0xff00) == 0x8000 && n < 128);
    events[n] = (down ? 1 : -1) * (vk & 255);
    masks[n++] = mask;
    return fail_at == n ? 2 : 0;
}

static aurora_ios_key_result_t run(int action, int vk, int mods) {
    n = 0;
    return aurora_ios_keyboard(&state, action, vk, mods, enqueue);
}

static void clear(void) {
    assert(!state.sticky && !state.pressed && !state.pending && !state.active);
    assert(!run(AIK_BLUR, 0, 0).error && !n);
}

int main(void) {
    const uint8_t chord[] = {'K', 'C'};
    assert(!aurora_ios_chord(&state, chord, 2, 2, enqueue).error && n == 6);
    assert(events[0] == 0xa2 && events[1] == 'K' && events[2] == 'C');
    assert(events[3] == -'C' && events[4] == -'K' && events[5] == -0xa2);
    clear();
    assert(!aurora_ios_chord(&state, (uint8_t[]){'A','S'}, 2, 0, enqueue).error && n == 4);
    assert(events[0] == 'A' && events[1] == 'S' && events[2] == -'S' && events[3] == -'A');
    clear();
    assert(aurora_ios_chord(&state, (uint8_t[]){'A','A'}, 2, 0, enqueue).error && !n);
    assert(aurora_ios_chord(&state, (uint8_t[]){46}, 1, 6, enqueue).error && !n);
    assert(!aurora_ios_chord(&state, NULL, 0, 8, enqueue).error && n == 2);
    assert(events[0] == 0x5b && events[1] == -0x5b);
    clear();
    for (int failure = 1; failure <= 6; ++failure) {
        fail_at = failure;
        assert(aurora_ios_chord(&state, chord, 2, 2, enqueue).error);
        fail_at = 0;
        assert(!run(AIK_DRAIN, 0, 0).error);
        for (int i = 0; i < n; ++i) assert(events[i] < 0);
        clear();
    }
    assert(!run(AIK_PRESS_MOD, 0, 2).error && n == 1 && events[0] == 0xa2);
    assert(!run(AIK_TOUCH_DOWN, 'A', 0).error && n == 1 && masks[0] == 2);
    assert(!run(AIK_TOUCH_DOWN, 'S', 0).error && n == 1 && state.active);
    assert(!run(AIK_RELEASE_MOD, 0, 2).error && n == 1 && events[0] == -0xa2);
    assert(!run(AIK_UP, 'A', 0).error && !n);
    assert(!run(AIK_TOUCH_UP, 'A', 0).error && n == 1 && events[0] == -'A' && state.active);
    assert(!run(AIK_TOUCH_DOWN, 'A', 0).error && n == 1 && events[0] == 'A');
    assert(!run(AIK_CLOSE, 0, 0).error && n == 2 && events[0] == -'A' && events[1] == -'S');
    clear();
    assert(!run(AIK_TOUCH_DOWN, 27, 3).error && n == 3 && masks[2] == 3);
    assert(!run(AIK_TOUCH_UP, 27, 0).error && n == 3 && events[0] == -27);
    clear();
    assert(!run(AIK_PRESS_MOD, 0, 8).error && events[0] == 0x5b);
    assert(!run(AIK_BLUR, 0, 0).error && n == 1 && events[0] == -0x5b);
    clear();
    assert(!run(AIK_TAP, 'C', 2).error && n == 4);
    assert(events[0] == 0xa2 && events[1] == 'C' && events[2] == -'C' && events[3] == -0xa2);
    assert(masks[0] == 2 && masks[1] == 2 && masks[2] == 2 && masks[3] == 0);
    assert(!run(AIK_TAP, 9, 4).error && events[0] == 0xa4 && events[3] == -0xa4);
    assert(!run(AIK_TAP, 46, 0).error && n == 2 && events[0] == 46 && events[1] == -46);
    assert(run(AIK_TAP, 46, 6).error && !n);
    assert(run(AIK_DOWN, 46, 6).error && !n);
    assert(!run(AIK_TAP, '3', 9).error && n == 6);
    assert(events[0] == 0xa0 && events[1] == 0x5b && events[2] == '3' && masks[2] == 9);
    assert(events[3] == -'3' && events[4] == -0x5b && events[5] == -0xa0);
    assert(!run(AIK_TAP, 44, 0).error && n == 2 && events[0] == 44 && events[1] == -44);
    assert(!aurora_ios_desktop_vk(32, 9)); // iOS reserves the physical screenshot shortcut.
    clear();
    assert(run(AIK_TAP, 256, 0).error && !n);
    assert(run(AIK_TOGGLE, 0, 3).error && !n);
    for (int vk = 'C'; vk <= 'D'; ++vk) {
        assert(!run(AIK_TAP, vk, 8).error && n == 4);
        assert(events[0] == 0x5b && events[1] == vk && events[2] == -vk && events[3] == -0x5b);
        assert(!run(AIK_TOGGLE, 0, 8).error && n == 1 && events[0] == 0x5b);
        assert(!run(AIK_TAP, vk, 0).error && n == 2 && masks[0] == 8 && state.sticky == 8);
        assert(!run(AIK_TAP, vk, 8).error && n == 2 && state.sticky == 8);
        assert(!run(AIK_CLOSE, 0, 0).error && n == 1 && events[0] == -0x5b);
        clear();
    }
    assert(!run(AIK_TOGGLE, 0, 2).error);
    assert(!run(AIK_TOGGLE, 0, 4).error);
    assert(run(AIK_TAP, 46, 0).error && !n);
    assert(!run(AIK_TAP, 'A', 7).error && n == 4 && events[0] == 0xa0 && events[3] == -0xa0);
    assert(masks[1] == 7 && masks[3] == 6 && state.sticky == 6);
    assert(!run(AIK_CLOSE, 0, 0).error && n == 2 && events[0] == -0xa4 && events[1] == -0xa2);
    clear();

    // Each possible failure: no later presses, cleanup only, no duplicate downs.
    for (int failed = 1; failed <= 10; ++failed) {
        fail_at = failed;
        aurora_ios_key_result_t result = run(AIK_TAP, 'X', 15);
        assert(result.error == 2);
        assert(result.stage == (failed <= 4 ? AIK_MOD_DOWN : failed == 5 ? AIK_KEY_DOWN :
                                failed == 6 ? AIK_KEY_UP : AIK_MOD_UP));
        for (int j = failed; j < n; ++j) assert(events[j] < 0);
        assert(state.pending == (failed >= 6));
        int rejected = events[failed - 1];
        fail_at = 0;
        assert(!run(AIK_DRAIN, 0, 0).error);
        assert(failed < 6 ? n == 0 : n == 1 && events[0] == rejected);
        clear();
    }
    fail_at = 1;
    assert(run(AIK_TOGGLE, 0, 2).error && !state.sticky);
    fail_at = 0;
    assert(!run(AIK_TOGGLE, 0, 2).error);
    fail_at = 1;
    assert(run(AIK_CLOSE, 0, 0).error && state.pending && state.sticky == 2);
    fail_at = 0;
    assert(!run(AIK_DRAIN, 0, 0).error && n == 1 && events[0] == -0xa2);
    clear();

    // Held hardware keys, auto-repeat, overlapping sticky ownership, focus loss.
    assert(!run(AIK_DOWN, 'C', 8).error && n == 2);
    assert(!run(AIK_DOWN, 'C', 8).error && !n);
    assert(!run(AIK_TOGGLE, 0, 8).error && !n);
    assert(!run(AIK_UP, 'C', 0).error && n == 1 && events[0] == -'C');
    assert(!run(AIK_DOWN, 'V', 8).error && n == 1);
    assert(!run(AIK_CLOSE, 0, 0).error && !n && !state.sticky && state.pressed == 8);
    assert(!run(AIK_DOWN, 'X', 8).error && n == 1);
    assert(!run(AIK_BLUR, 0, 0).error && n == 3 && events[2] == -0x5b);
    assert(!run(AIK_UP, 'V', 0).error && !n);
    clear();
    // System IME controls share the normal desktop tap path.
    const int ime_keys[] = {8, 13, 32, 9};
    for (int i = 0; i < 4; ++i) {
        const int vk = ime_keys[i];
        assert(!run(AIK_TAP, vk, 0).error && n == 2);
        assert(events[0] == vk && events[1] == -vk && !masks[0] && !masks[1]);
        clear();
    }
    assert(aurora_ios_desktop_vk(6, 8) == 'C');
    assert(aurora_ios_desktop_vk(7, 8) == 'D');
    assert(aurora_ios_desktop_vk(43, 4) == 9);
    assert(aurora_ios_desktop_vk(76, 0) == 46);
    assert(aurora_ios_desktop_vk(42, 0) == 8);
    assert(!aurora_ios_desktop_vk(43, 8) && !aurora_ios_desktop_vk(44, 8));
    assert(!aurora_ios_desktop_vk(11, 8) && !aurora_ios_desktop_vk(32, 9));
    assert(!aurora_ios_desktop_vk(0xe3, 8) && !aurora_ios_desktop_vk(0x100, 0));
    puts("Desktop keyboard: simultaneous chords, touch ownership, failure cleanup, hardware focus and HID passed");
}
