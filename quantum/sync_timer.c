/*
Copyright (C) 2020 Ryan Caltabiano <https://github.com/XScorpion2>

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

If you happen to meet one of the copyright holders in a bar you are obligated
to buy them one pint of beer.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

#include "sync_timer.h"
#include "keyboard.h"

#if defined(SPLIT_KEYBOARD) && !defined(DISABLE_SYNC_TIMER)
#    ifdef SPLIT_MATRIX_NOTIFY
#        include "transport.h"
#    endif
volatile int32_t sync_timer_ms;

#    ifdef SPLIT_NOTIFY_MAINTENANCE
#        include "atomic_util.h"
#        include "timer_avr.h"
static uint32_t sync_timer_local_at;

bool split_notify_expand_clock(uint32_t local, uint8_t low, uint32_t *remote) {
    if (local - sync_timer_local_at > NOTIFY_SYNC_LEASE_MS) return false;
    // A 1 s sync gap at 2% relative drift is comfortably inside this window.
    const uint32_t predicted = local + sync_timer_ms;
    const int8_t delta = low - (uint8_t)predicted;
    if ((uint8_t)(delta + 48) > 96) return false;
    *remote = predicted + delta;
    return true;
}

void split_notify_sync_clock(uint32_t remote, uint32_t local, int16_t phase, bool moving) {
    // The two stamps share the same wire edge; round the offset to Timer0 ticks.
    const int16_t half = TIMER_RAW_TOP / 2;
    uint32_t offset = remote - local + (phase > half) - (phase < -half);
    if (moving) {
        // Keep the animation clock one tick ahead, as for the full timer transfer.
        offset++;
    } else {
        const int32_t drift = offset - (uint32_t)sync_timer_ms;
        if (drift > 2) offset++;
        if (drift < -2) offset--;
    }
    sync_timer_ms = offset;
    sync_timer_local_at = local;
}
#    endif

void sync_timer_init(void) {
    sync_timer_ms = 0;
}

void sync_timer_update(uint32_t time) {
    if (is_keyboard_master()) return;
    const uint32_t local = timer_read32();
#ifdef SPLIT_NOTIFY_MAINTENANCE
    // The serial interrupt also updates this pair.
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        sync_timer_ms       = time - local;
        sync_timer_local_at = local;
    }
#else
    sync_timer_ms = time - local;
#endif
}

uint16_t sync_timer_read(void) {
    if (is_keyboard_master()) return timer_read();
    return sync_timer_read32();
}

uint32_t sync_timer_read32(void) {
#ifdef SPLIT_MATRIX_NOTIFY
    // The role is fixed after boot. Only the target needs to apply an offset.
    const uint32_t now = timer_read32();
#    ifdef SPLIT_NOTIFY_MAINTENANCE
    if (is_keyboard_master()) return now;
    uint32_t offset;
    // The serial interrupt can move the offset between byte loads.
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        offset = sync_timer_ms;
    }
    return now + offset;
#    else
    return is_keyboard_master() ? now : now + sync_timer_ms;
#    endif
#else
    if (is_keyboard_master()) return timer_read32();
    return sync_timer_ms + timer_read32();
#endif
}

uint16_t sync_timer_elapsed(uint16_t last) {
    if (is_keyboard_master()) return timer_elapsed(last);
    return TIMER_DIFF_16(sync_timer_read(), last);
}

uint32_t sync_timer_elapsed32(uint32_t last) {
    if (is_keyboard_master()) return timer_elapsed32(last);
    return TIMER_DIFF_32(sync_timer_read32(), last);
}
#endif
